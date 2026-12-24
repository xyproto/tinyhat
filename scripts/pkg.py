#!/usr/bin/env python3
from typing import NamedTuple
import collections
import fnmatch
import hashlib
import json
import os
import pathlib
import re
import subprocess
import sys
import tarfile
import urllib.error
import urllib.parse
import urllib.request

import distro

os.umask(0o022)

TOP = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
# Prebuilt packages for the build environments and the images of the 64-bit architectures. The 32-bit packages are all
# built here
ARCH_SOURCES = {
    "aarch64": {
        "mirrors": os.environ.get("ALARM_MIRRORS", "http://dk.mirror.archlinuxarm.org/aarch64 "
                                  "http://de4.mirror.archlinuxarm.org/aarch64 "
                                  "http://fr.mirror.archlinuxarm.org/aarch64").split(),
        "repos": ["core", "extra", "alarm"],
        "dbdir": os.path.join(TOP, "vendor", "db", "aarch64"),
        "vendordir": os.path.join(TOP, "vendor", "archlinuxarm"),
        "any_from": "x86_64",
    },
    "x86_64": {
        "mirrors": os.environ.get("ARCH_MIRRORS", "https://geo.mirror.pkgbuild.com "
                                  "https://mirrors.kernel.org/archlinux").split(),
        "layout": "{repo}/os/x86_64",
        "archive": "https://archive.archlinux.org/packages",
        "repos": ["core", "extra"],
        "dbdir": os.path.join(TOP, "vendor", "db", "x86_64"),
        "vendordir": os.path.join(TOP, "vendor", "archlinux"),
    },
}


def repo_url(arch, mirror, repo):
    """The URL of a repository of another architecture on a mirror (Arch Linux and Arch Linux ARM differ)."""
    return f"{mirror}/" + ARCH_SOURCES[arch].get("layout", "{repo}").format(repo=repo)


def die(msg):
    sys.exit(f"pkg.py: {msg}")


def download(url, dest, tries=4):
    tmp = f"{dest}.part.{os.getpid()}"
    print(f"  get {url}", file=sys.stderr)
    req = urllib.request.Request(url, headers={"User-Agent": "tinyhat-build/1.0"})
    try:
        for attempt in range(tries):
            try:
                with urllib.request.urlopen(req, timeout=120) as r, open(tmp, "wb") as f:
                    while chunk := r.read(1 << 20):
                        f.write(chunk)
                break
            except urllib.error.HTTPError:
                raise
            except OSError as e:
                if attempt == tries - 1:
                    raise
                print(f"  retrying {url}: {e}", file=sys.stderr)
        os.replace(tmp, dest)
    finally:
        if os.path.exists(tmp):
            os.unlink(tmp)


def download_any(urls, dest):
    """Download from the first of urls that works."""
    for i, url in enumerate(urls):
        try:
            return download(url, dest, tries=2)
        except OSError as e:
            if i == len(urls) - 1:
                raise
            print(f"  {url}: {e}", file=sys.stderr)


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        while chunk := f.read(1 << 20):
            h.update(chunk)
    return h.hexdigest()


VERSION_OP = re.compile(r"[<>=]")


def strip_ver(dep):
    m = VERSION_OP.search(dep)
    return dep if m is None else dep[:m.start()]


def rpmvercmp(a, b):
    if a == b:
        return 0
    p1 = p2 = 0
    while p1 < len(a) and p2 < len(b):
        s1, s2 = p1, p2
        while p1 < len(a) and not a[p1].isalnum():
            p1 += 1
        while p2 < len(b) and not b[p2].isalnum():
            p2 += 1
        if p1 >= len(a) or p2 >= len(b):
            break
        if p1 - s1 != p2 - s2:
            return -1 if p1 - s1 < p2 - s2 else 1
        s1, s2 = p1, p2
        isnum = a[p1].isdigit()
        test = str.isdigit if isnum else str.isalpha
        while p1 < len(a) and test(a[p1]):
            p1 += 1
        while p2 < len(b) and test(b[p2]):
            p2 += 1
        seg1, seg2 = a[s1:p1], b[s2:p2]
        if not seg2:
            return 1 if isnum else -1
        if isnum:
            seg1, seg2 = seg1.lstrip("0"), seg2.lstrip("0")
            if len(seg1) != len(seg2):
                return 1 if len(seg1) > len(seg2) else -1
        if seg1 != seg2:
            return 1 if seg1 > seg2 else -1
    if p1 >= len(a) and p2 >= len(b):
        return 0
    if (p1 >= len(a) and not b[p2].isalpha()) or (p1 < len(a) and a[p1].isalpha()):
        return -1
    return 1


def vercmp(a, b):
    """Compare two pacman versions [epoch:]version[-release]; the release only counts when both have one."""
    def split(v):
        epoch, _, rest = v.rpartition(":")
        version, _, release = rest.partition("-")
        return int(epoch or 0), version, release
    (e1, v1, r1), (e2, v2, r2) = split(a), split(b)
    if e1 != e2:
        return -1 if e1 < e2 else 1
    return rpmvercmp(v1, v2) or (rpmvercmp(r1, r2) if r1 and r2 else 0)


def deny_rules():
    """[deny] image entries as (name pattern, operator, version): "perl*" or "llvm<23"."""
    out = []
    for e in distro.deny_image():
        m = re.fullmatch(r"([^<>=]+)(<=|<)(.+)", e)
        out.append((m.group(1), m.group(2), m.group(3)) if m else (e, None, None))
    return out + [(name, None, None) for name in sorted(distro.excluded())]


def denied(name, version=None, rules=None):
    """Whether a package (with this version, if known) matches [deny] image. Version rules only match known versions."""
    for pat, op, ver in deny_rules() if rules is None else rules:
        if not fnmatch.fnmatchcase(name, pat):
            continue
        if op is None:
            return True
        if version is not None:
            c = rpmvercmp(version.rpartition(":")[2].rsplit("-", 1)[0], ver)
            if c < 0 or (op == "<=" and c == 0):
                return True
    return False


def parse_desc(text):
    """The fields of a repository database desc (or depends) file, as lists of lines."""
    fields, key = {}, None
    for line in text.splitlines():
        if line.startswith("%") and line.endswith("%"):
            key = line[1:-1]
            fields[key] = []
        elif line and key:
            fields[key].append(line)
    return fields


def parse_pkginfo(text):
    info = {}
    for line in text.splitlines():
        if " = " in line and not line.startswith("#"):
            k, v = line.split(" = ", 1)
            info.setdefault(k, []).append(v)
    return info


_PROVIDERS = []


def default_providers():
    """[providers] of distro.toml, read once."""
    if not _PROVIDERS:
        _PROVIDERS.append(distro.providers())
    return _PROVIDERS[0]


class Index(NamedTuple):
    """Packages by name, and for each provided name the packages that provide it."""
    pkgs: dict
    provides: dict

    @classmethod
    def new(cls):
        return cls({}, {})

    def add(self, name, value, provs=()):
        if name in self.pkgs:
            return
        self.pkgs[name] = value
        for pv in provs:
            self.link(pv, name)

    def link(self, pv, name):
        names = self.provides.setdefault(strip_ver(pv), [])
        if name not in names:
            names.append(name)

    def remove(self, name):
        self.pkgs.pop(name, None)
        for names in self.provides.values():
            while name in names:
                names.remove(name)

    def provided_by(self, name):
        return [pv for pv, names in self.provides.items() if name in names]

    def resolve(self, dep, prefs=None, chosen=()):
        """The package that satisfies dep: the preferred provider, the package itself, a provider already
        chosen, or else the first provider by name."""
        dep = strip_ver(dep)
        if prefs is None:
            prefs = default_providers()
        if prefs and dep in prefs and prefs[dep] in self.pkgs:
            return prefs[dep]
        if dep in self.pkgs:
            return dep
        cands = sorted(self.provides.get(dep, ()))
        return next((c for c in cands if c in chosen), cands[0] if cands else None)

    def closure(self, wanted, deps_of, skip=()):
        """The packages that wanted resolves to, and what they need, in breadth-first order."""
        out, seen, queue = [], set(), collections.deque(wanted)
        while queue:
            name = self.resolve(queue.popleft())
            if name is None or name in skip or name in seen:
                continue
            seen.add(name)
            out.append(name)
            queue.extend(deps_of(name))
        return out


DB_INDEX = os.path.join(TOP, "build", "cache", "dbindex")


def read_db(path, repo):
    """The packages of a repository database as (name, fields, provides), cached by the database's size and mtime
    in build/cache/dbindex."""
    st = os.stat(path)
    prefix = os.path.relpath(path, TOP).replace("/", "_")
    cached = os.path.join(DB_INDEX, f"{prefix}.{st.st_size}.{st.st_mtime_ns}.json")
    try:
        with open(cached) as f:
            return json.load(f)
    except FileNotFoundError:
        pass
    # Older databases (like Arch Linux ARM's) keep %DEPENDS% and %PROVIDES% in a separate "depends" file
    entries = {}
    with tarfile.open(path) as t:
        for m in t:
            d, _, kind = m.name.rpartition("/")
            if kind not in ("desc", "depends") or not m.isfile():
                continue
            entries.setdefault(d, {}).update(parse_desc(t.extractfile(m).read().decode()))
    out = []
    for fields in entries.values():
        if "NAME" not in fields:
            continue
        out.append((fields["NAME"][0], {
            "name": fields["NAME"][0],
            "base": fields.get("BASE", fields["NAME"])[0],
            "repo": repo,
            "version": fields["VERSION"][0],
            "filename": fields["FILENAME"][0],
            "sha256": fields["SHA256SUM"][0],
            "depends": [strip_ver(d) for d in fields.get("DEPENDS", [])],
            "provides_full": fields.get("PROVIDES", []),
        }, fields.get("PROVIDES", [])))
    os.makedirs(DB_INDEX, exist_ok=True)
    for old in os.listdir(DB_INDEX):
        if old.startswith(prefix + ".") and old.endswith(".json"):
            os.unlink(os.path.join(DB_INDEX, old))
    distro.write_if_changed(cached, json.dumps(out))
    return out


def load_db(dbdir, repos):
    """The index of the package databases REPOS in dbdir."""
    idx = Index.new()
    for repo in repos:
        path = os.path.join(dbdir, f"{repo}.db")
        if not os.path.exists(path):
            die(f"missing {path}")
        for name, fields, provides in read_db(path, repo):
            idx.add(name, fields, provides)
    return idx


def pkginfo(path):
    with tarfile.open(path) as t:
        for m in t:
            if m.name == ".PKGINFO":
                return parse_pkginfo(t.extractfile(m).read().decode())
    die(f"no .PKGINFO in {path}")


def split_filename(fn):
    m = re.match(r"^(.+)-([^-]+)-([^-]+)-([^-]+)\.pkg\.tar\.[a-z0-9]+$", fn)
    if not m:
        return None
    return m.group(1), f"{m.group(2)}-{m.group(3)}", m.group(4)


_PLANNED = None
_PLANNED_ARCHES = {}


def read_srcinfo(path):
    """The fields of a .SRCINFO: those of the pkgbase section and those of each pkgname section, as dicts of
    key -> list of values (a key with an empty value gets an empty list)."""
    base, pkgs, cur = {}, {}, None
    with open(path) as f:
        for line in f:
            if not line.strip():
                continue
            k, _, v = line.strip().partition(" =")
            v = v.strip()
            if not line.startswith("\t"):
                if k == "pkgname":
                    cur = pkgs.setdefault(v, {})
                elif k == "pkgbase":
                    base["pkgbase"] = [v]
                continue
            fields = (base if cur is None else cur).setdefault(k, [])
            if v:
                fields.append(v)
    return base, pkgs


def planned_versions():
    """The version of each package that its TINYBUILD makes, by name, as in package file names."""
    global _PLANNED
    if _PLANNED is None:
        _PLANNED = {}
        for d in os.listdir(os.path.join(TOP, "packages")):
            path = os.path.join(TOP, "packages", d, ".SRCINFO")
            if not os.path.exists(path):
                continue
            base, pkgs = read_srcinfo(path)
            first = {k: v[0] for k, v in base.items() if v}
            if "pkgver" in first and "pkgrel" in first:
                ver = (first["epoch"] + ":" if first.get("epoch") else "") + f"{first['pkgver']}-{first['pkgrel']}"
                for n in pkgs:
                    _PLANNED[n] = ver
                    if base.get("arch"):
                        _PLANNED_ARCHES[n] = set(base["arch"])
    return _PLANNED


def repo_files(repodir):
    """The package file for each (name, arch) in repodir: for a package in the build plan only the version that the
    plan uses, never an older file, and for any other package the newest file (a prebuilt package)."""
    chosen = {}
    if not os.path.isdir(repodir):
        return chosen
    planned = planned_versions()
    for fn in os.listdir(repodir):
        parts = split_filename(fn)
        if parts is None:
            continue
        want = planned.get(parts[0])
        if want is not None and parts[1] != want:
            continue
        if parts[2] == "any" and "any" not in _PLANNED_ARCHES.get(parts[0], {"any"}):
            continue
        key = (parts[0], parts[2])
        path = os.path.join(repodir, fn)
        if not os.path.exists(path):
            continue
        old = chosen.get(key)
        if old is None or (want is None and os.path.getmtime(path) > os.path.getmtime(old)):
            chosen[key] = path
    return chosen


def arch_files(repodir, arch):
    out = {}
    for (name, a), path in repo_files(repodir).items():
        if a == arch or (a == "any" and name not in out):
            out[name] = path
    return out


def load_repo(repodir, arch="i686"):
    """Our built packages for ARCH in repodir (and arch any). For i486, i686 and x32, only the versions that our
    TINYBUILDs make, never older files that earlier builds left in the repository."""
    idx = Index.new()
    planned = planned_versions() if arch in ("i486", "i686", "x32") else None
    for name, path in sorted(arch_files(repodir, arch).items()):
        if planned is not None and split_filename(os.path.basename(path))[1] != planned.get(name):
            continue
        info = pkginfo(path)
        idx.add(info["pkgname"][0], {
            "name": info["pkgname"][0],
            "arch": info["arch"][0],
            "repo": "tinyhat",
            "version": info["pkgver"][0],
            "filename": os.path.basename(path),
            "sha256": sha256(path),
            "depends": [strip_ver(d) for d in info.get("depend", [])],
        }, info.get("provides", []))
    return idx


def resolve_targets(targets, indexes, arch, prefs, skip):
    chosen, names, seen, queue = {}, set(), set(), [(t, arch) for t in targets]
    while queue:
        dep, ctx = queue.pop(0)
        if (dep, ctx) in seen or dep in skip:
            continue
        seen.add((dep, ctx))
        p = None
        for a in ([ctx, "i486"] if ctx == "x32" else [ctx]):
            name = indexes[a].resolve(dep, prefs, names)
            if name is not None:
                p = indexes[a][0][name]
                break
        if p is None:
            die(f"cannot resolve '{dep}' for {ctx}")
        if p["name"] in skip:
            continue
        key = (p["name"], p.get("arch", ctx))
        if key in chosen:
            continue
        chosen[key] = p
        names.add(p["name"])
        nctx = ctx if key[1] == "any" else key[1]
        queue.extend((d, nctx) for d in p["depends"])
    return [chosen[k] for k in sorted(chosen)]


def list_config(name):
    s = distro.section(name)
    targets = list(s.get("packages", []))
    skip = set(s.get("skip", []))
    if name.startswith("image-"):
        base = distro.section("image")
        remove = set(s.get("remove", []))
        targets = [t for t in base.get("packages", []) if t not in remove]
        targets += [t for t in s.get("add", []) if t not in targets]
        targets += [t for v in VARIANTS for t in s.get(v, []) if t not in targets]
        skip |= set(base.get("skip", []))
        skip -= set(s.get("add", []))
    skipped = distro.skipped()
    for mark, names in (("skip_for_now", skipped), ("excluded", distro.excluded())):
        listed = sorted(set(targets) & names)
        if listed:
            die(f"[{name}] lists {' '.join(listed)}, which distro.toml marks {mark}")
    return targets, distro.providers(), skip | skipped


def resolve(name, repodir, arch="i686"):
    targets, prefs, skip = list_config(name)
    indexes = {a: load_repo(repodir, a) for a in ({"i486", arch} if arch == "x32" else {arch})}
    sel = resolve_targets(targets, indexes, arch, prefs, skip)
    check_excluded(name, sel)
    return sel


def check_excluded(name, sel):
    """Stop if a package that [deny] keeps out of images got into the selection, naming what pulled it in."""
    patterns = [e for e in distro.deny_image() if not re.search(r"[<>=]", e)] if name.startswith("image") else []
    bad = {p["name"] for p in sel if p["name"] in distro.excluded()
           or any(fnmatch.fnmatchcase(p["name"], pat) for pat in patterns)}
    if not bad:
        return
    by = {}
    for p in sel:
        for d in p.get("depends", []):
            by.setdefault(strip_ver(d), []).append(p["name"])
    lines = []
    for n in sorted(bad):
        users = sorted(set(by.get(n, [])))
        lines.append(f"  {n}: needed by {', '.join(users)}" if users else f"  {n}: listed for [{name}]")
    die(f"[{name}] would contain packages that [deny] keeps out:\n" + "\n".join(lines))


def lock_line(p, repo=None):
    return f"{repo or p['repo']} {p['name']} {p['version']} {p['filename']} {p['sha256']}\n"


def parse_lock_line(line):
    repo, name, ver, fn, h = line.split()
    return {"repo": repo, "name": name, "version": ver, "filename": fn, "sha256": h}


def write_lock(sel, lockfile):
    native = {p["name"] for p in sel if p.get("arch") == "x32"}
    lines = []
    for p in sel:
        repo = p["repo"]
        if native and p.get("arch") == "i686":
            repo = "lib32" if p["name"] in native else "i686"
        lines.append(lock_line(p, repo))
    distro.write_if_changed(lockfile, "".join(lines))
    print(f"{lockfile}: {len(sel)} packages", file=sys.stderr)


_ARCH_DB = {}


def arch_db(arch):
    """The package databases for another architecture (see ARCH_SOURCES), downloaded if missing or REFRESH is set."""
    if arch in _ARCH_DB:
        return _ARCH_DB[arch]
    src = ARCH_SOURCES[arch]
    dbdir = os.path.join(os.environ["TINYHAT_ARCH_DBS"], arch) if "TINYHAT_ARCH_DBS" in os.environ else src["dbdir"]
    os.makedirs(dbdir, exist_ok=True)
    for repo in src["repos"]:
        path = os.path.join(dbdir, f"{repo}.db")
        if os.environ.get("REFRESH") or not os.path.exists(path):
            download_any([f"{repo_url(arch, m, repo)}/{repo}.db" for m in src["mirrors"]], path)
    idx = load_db(dbdir, src["repos"])
    if "any_from" in src:
        other = arch_db(src["any_from"])
        for name, p in other.pkgs.items():
            if name not in idx.pkgs and re.search(r"-any\.pkg\.tar\.[a-z0-9]+$", p["filename"]):
                idx.add(name, dict(p, repo=f"{src['any_from']}:{p['repo']}"), p["provides_full"])
    _ARCH_DB[arch] = idx
    return idx


def cmd_local(name, lockfile, repodir, arch="i686"):
    if f"{name}-{arch}" in distro.load():
        name = f"{name}-{arch}"
    write_lock(resolve(name, repodir, arch), lockfile)


def pkgbase(path, name):
    """The pkgbase of the package file, with the name as fallback."""
    try:
        return pkginfo(path).get("pkgbase", (name,))[0]
    except (OSError, tarfile.TarError):
        return name


SEEDS = {"aarch64": "buildroot-aarch64", "x86_64": "buildroot-x86_64", "x86_64_v3": "buildroot-x86_64"}
LIKE = {"x86_64_v3": "x86_64"}
NOT_LIKE = {"x86_64_v3": ("i486-cross", "aarch64-cross")}
VARIANTS = ("uefi", "rpi")


def like_bases(arch):
    """The package directories that ARCH (one in LIKE) builds itself, marked ARCH = true in distro.toml; the other
    packages come from the architecture it is like. None for the other architectures."""
    if arch not in LIKE:
        return None
    return {b for b, t in distro.tables().items() if t.get(arch)}


def seed_versions(arch):
    """The versions of the packages in the chroot seed of arch, as locked in distro.lock."""
    return {n: e.get("version") for n, e in distro.lock().get(SEEDS.get(arch, ""), {}).items()
            if isinstance(e, dict)}


def base_files(files, *names, seed=None):
    """The files of all packages with the same pkgbase as the requested names, plus the transitive closure
    of their dependencies that exist in the repo, in sorted order.

    Needed because buildpackage.sh only installs the explicitly listed packages: without this, a package would
    build against prebuilt versions of its dependencies even when locally built (newer) ones are in the
    repo, breaking pkg-config chains like pango -> harfbuzz, or against stale sibling versions of split
    packages whose shared files (like the gobject-introspection .pc files) moved to other subpackages."""
    def needs(info):
        """The dependency fields of a (7.x) pkginfo, so also 'depends' of makepkg <= 6."""
        return [d for k in info for d in info[k] if k in ("depend", "depends")]
    infos, bybase, idx = {}, {}, Index.new()
    for name, path in files.items():
        info = repo_info(path)
        infos[name] = info
        bybase.setdefault(info.get("pkgbase", (name,))[0], []).append(name)
        idx.add(name, info, info.get("provides", []))
    todo, seen = list(names), set()
    while todo:
        short = strip_ver(todo.pop())
        depname = short.split("=", 1)[0]
        if depname.startswith("/"):
            continue  # a file dependency, not a package name (the chroot seed provides it)
        depname = idx.resolve(depname)
        if depname is None:
            continue  # not in the repo: the prebuilt version in the chroot seed is fine
        if depname in seen:
            continue
        if seed and depname not in names and seed.get(depname) == repo_info(files[depname]).get("pkgver", ("",))[0]:
            continue  # the same version is already in the chroot seed
        seen.add(depname)
        todo += [d for n in bybase.get(repo_info(files[depname]).get("pkgbase", (depname,))[0], [depname])
                 for d in needs(infos[n])]
    return sorted(seen)


def repo_info(path):
    """The pkginfo of a repo package file, or a stub if unreadable."""
    try:
        return pkginfo(path)
    except (OSError, tarfile.TarError):
        stub = os.path.basename(path).rsplit("-", 3)[0]
        return {"pkgname": (stub,), "pkgbase": (stub,)}


def cmd_repofiles(repodir, arch, *names):
    files = arch_files(repodir, arch)
    for name in names:
        if name not in files:
            die(f"package {name} ({arch}) was not found in {repodir}")
    for name in base_files(files, *names, seed=seed_versions(arch)):
        print(files[name])


def cmd_keyfiles(repodir, arch, *names):
    """The files of the requested packages, what a build waits for in pkgs.ninja and so what its cache key has,
    while repofiles also gives what they need at run time."""
    files = arch_files(repodir, arch)
    idx = Index.new()
    for name, path in files.items():
        idx.add(name, path, repo_info(path).get("provides", []))
    out = set()
    for want in names:
        name = idx.resolve(want)
        if name is None:
            die(f"package {want} ({arch}) was not found in {repodir}")
        out.add(files[name])
    for path in sorted(out):
        print(path)


def cmd_repofile(repodir, arch, name):
    """The package file for NAME in repodir; with TINYHAT_OWN=1 only what our TINYBUILDs build, in the versions
    they give, never prebuilt packages."""
    if os.environ.get("TINYHAT_OWN"):
        import build_planner
        return build_planner.cmd_pkgfile(repodir, arch, name)
    files = arch_files(repodir, arch)
    if name not in files:
        die(f"package {name} ({arch}) was not found in {repodir}")
    print(files[name])


def read_lock(lockfile):
    with open(lockfile) as f:
        return [parse_lock_line(line) for line in f if line.strip()]


def link(src, dest):
    """Point dest at src with a relative symlink instead of storing a second copy. The sandboxes in
    buildpackage.sh mount vendor/ at /vendor, so links from build/repo resolve inside them too."""
    tmp = f"{dest}.{os.getpid()}.tmp"
    os.symlink(os.path.relpath(os.path.realpath(src), os.path.dirname(os.path.abspath(dest))), tmp)
    os.replace(tmp, dest)


def fetch_pkg(p, pkgdir, arch):
    dest = os.path.join(pkgdir, p["filename"])
    if os.path.exists(dest) and sha256(dest) == p["sha256"]:
        return
    cached = os.path.join(TOP, "vendor", "pkg", p["filename"])
    vendordir = ARCH_SOURCES[arch]["vendordir"]
    vendored = os.path.join(vendordir, p["name"], p["filename"])
    for src in (cached, vendored):
        if os.path.abspath(pkgdir) == os.path.dirname(os.path.abspath(src)):
            continue
        if os.path.exists(src) and sha256(src) == p["sha256"]:
            link(src, dest)
            return
    os.makedirs(os.path.dirname(vendored), exist_ok=True)
    fn = urllib.parse.quote(p["filename"])
    repo = p["repo"]
    if ":" in repo:
        arch, repo = repo.split(":", 1)
    urls = [f"{repo_url(arch, m, repo)}/{fn}" for m in ARCH_SOURCES[arch]["mirrors"]]
    # Arch Linux mirrors only keep the newest version, the archive keeps them all
    if "archive" in ARCH_SOURCES[arch]:
        urls.append(f"{ARCH_SOURCES[arch]['archive']}/{p['name'][0]}/{p['name']}/{fn}")
    try:
        download_any(urls, vendored)
    except OSError as e:
        if "archive" in ARCH_SOURCES[arch]:
            raise
        die(f"{p['filename']} is gone from the {arch} mirrors ({e}); run make lock-{arch} REFRESH=1")
    if sha256(vendored) != p["sha256"]:
        os.unlink(vendored)
        die(f"checksum mismatch for {p['filename']}")
    link(vendored, dest)


VCS = ("bzr", "fossil", "git", "hg", "svn")


def source_name(v):
    """The file name of a source entry, as makepkg's get_filename() names it: in SRCDEST for a download, in the
    package directory for a local file."""
    if "::" in v:
        return v.split("::", 1)[0]
    if "://" not in v:
        return v
    proto = v.split("://", 1)[0].split("+", 1)[0]
    if proto not in VCS:
        return v.rsplit("/", 1)[-1]
    name = v.split("#", 1)[0].split("?", 1)[0].removesuffix("/").rsplit("/", 1)[-1]
    if proto == "bzr":
        return name.split("lp:", 1)[-1]
    if proto == "fossil":
        return name + ".fossil"
    if proto == "git":
        return name.split(".git", 1)[0]
    return name


def srcdest_names(srcinfo):
    """The names that downloaded sources get in SRCDEST."""
    base, _ = read_srcinfo(srcinfo)
    return {source_name(v) for k, vals in base.items() if re.fullmatch(r"source(_\w+)?", k) for v in vals if "://" in v}


def cmd_ourfiles(arch):
    """Print NAME FILE for each package that our TINYBUILDs build for ARCH and that is built in build/repo."""
    planned = planned_versions()
    for name, path in sorted(arch_files(os.path.join(TOP, "build", "repo"), arch).items()):
        if name in planned:
            print(name, path)


def cmd_archfile(arch, name, pkgdir):
    """Download the package NAME from Arch Linux (ARM) for ARCH into pkgdir and print its path, or fail when that
    distribution has no package of that name (exit status 3)."""
    p = arch_db(arch).pkgs.get(name)
    if p is None or p["name"] != name:
        sys.exit(3)
    os.makedirs(pkgdir, exist_ok=True)
    fetch_pkg(p, pkgdir, arch)
    print(os.path.join(pkgdir, p["filename"]))


def cmd_sums(srcinfo):
    """Print KIND|NAME|SHA256|SHA512|B2 for each source of a .SRCINFO: KIND is vcs, remote (NAME is in SRCDEST) or
    local (NAME is in the package directory)."""
    base, _ = read_srcinfo(srcinfo)
    for key, sources in base.items():
        m = re.fullmatch(r"source(_\w+)?", key)
        if not m:
            continue
        suffix = m.group(1) or ""
        sums = [base.get(f"{kind}sums{suffix}", []) for kind in ("sha256", "sha512", "b2")]
        for i, v in enumerate(sources):
            url = v.split("::", 1)[-1]
            kind = "local" if "://" not in url else "vcs" if url.split("://", 1)[0].split("+", 1)[0] in VCS else "remote"
            print("|".join([kind, source_name(v)] + [s[i] if i < len(s) else "" for s in sums]))


def all_srcinfos():
    for d in sorted(os.listdir(os.path.join(TOP, "packages"))):
        info = os.path.join(TOP, "packages", d, ".SRCINFO")
        if os.path.exists(info):
            yield os.path.join(TOP, "packages", d), info


def cmd_fetchgroups(*dirs):
    """Print the package directories DIRS in groups, one group per line: the ones that share a downloaded source are
    in the same group, so that fetching the groups at the same time never downloads one file twice at once."""
    parent = {}

    def find(x):
        while parent.setdefault(x, x) != x:
            parent[x] = parent[parent[x]]
            x = parent[x]
        return x

    for d in dirs:
        find(("dir", d))
        info = os.path.join(TOP, d, ".SRCINFO")
        for name in srcdest_names(info) if os.path.exists(info) else ():
            parent[find(("src", name))] = find(("dir", d))
    groups = {}
    for d in dirs:
        groups.setdefault(find(("dir", d)), []).append(d)
    for g in sorted(groups.values(), key=lambda g: (-len(g), g)):
        print(" ".join(g))


def cmd_unreferenced(srcdest):
    """Print what SRCDEST has that no .SRCINFO and no distro.toml [sources] uses (and leftovers of makep --fetch)."""
    used = set(distro.section("sources"))
    for _, info in all_srcinfos():
        used |= srcdest_names(info)
    for name in sorted(os.listdir(srcdest)):
        if name.startswith(".fetch-") or not name.startswith(".") and name not in used:
            print(name)


def build_locks():
    """The (filename, sha256) pairs pinned by the lock files in build/."""
    builddir = os.path.join(TOP, "build")
    out = set()
    for name in sorted(os.listdir(builddir)) if os.path.isdir(builddir) else []:
        if name.endswith(".lock"):
            for line in open(os.path.join(builddir, name)):
                f = line.split()
                if len(f) == 5 and re.fullmatch(r"[0-9a-f]{64}", f[4]):
                    out.add((f[3], f[4]))
    return out


def prune(arch):
    """Remove the vendored packages of arch that neither distro.lock nor build/*.lock pins."""
    vendordir = ARCH_SOURCES[arch]["vendordir"]
    keep = {p["file"] for sect in distro.lock().values() if isinstance(sect, dict)
            for p in sect.values() if isinstance(p, dict) and "file" in p}
    keep |= {f for f, _ in build_locks()}
    removed = 0
    for dirpath, dirnames, filenames in os.walk(vendordir):
        dirnames.sort()
        for name in sorted(filenames):
            if name in keep or not re.fullmatch(r".+\.pkg\.tar\.[a-z0-9]+", name):
                continue
            os.unlink(os.path.join(dirpath, name))
            removed += 1
        if dirpath != vendordir and not os.listdir(dirpath):
            os.rmdir(dirpath)
    print(f"pkg.py: prune {arch}: {removed} unpinned packages removed from {os.path.relpath(vendordir, TOP)}",
          file=sys.stderr)


def cmd_fetch(lockfile, pkgdir, arch):
    os.makedirs(pkgdir, exist_ok=True)
    for p in read_lock(lockfile):
        fetch_pkg(p, pkgdir, arch)


def cmd_archrepo(arch, repodir, lockfile, *rest):
    """Fill repodir with the prebuilt packages of [image-ARCH] and the packages built for ARCH ([build-ARCH] in
    distro.lock), and write the lock file for the root file system of that image, with only the packages that
    the image packages need, since [build-ARCH] also holds what is only needed for building.

    [image-ARCH] can list packages for one variant of the image under a variant key (VARIANTS). The lock holds
    the packages of all variants; with a variant, the root file system keeps only what the shared packages and
    that variant's packages need."""
    skip = {b for r in rest if r.startswith("--skip=") for b in r[len("--skip="):].split(",") if b}
    rest = [r for r in rest if not r.startswith("--skip=")]
    variant = rest[0] if rest else None
    os.makedirs(repodir, exist_ok=True)
    like = LIKE.get(arch, arch)
    sel = []
    for e in distro.locked(f"image-{like}"):
        p = {"repo": e["repo"], "name": e["name"], "version": e["version"], "filename": e["file"], "sha256": e["sha256"]}
        fetch_pkg(p, repodir, like)
        sel.append(p)
    own = like_bases(arch)
    files = {a: arch_files(os.path.join(TOP, "build", "repo"), a) for a in {arch, like}}
    for base, names in distro.lock().get(f"build-{like}", {}).items():
        if base in NOT_LIKE.get(arch, ()) or base in skip:
            continue
        built = files[arch if own is None or base in own else like]
        for name in names:
            if name not in built:
                die(f"{name} ({arch}) has not been built")
            fn = os.path.basename(built[name])
            link(built[name], os.path.join(repodir, fn))
            sel.append({"repo": "tinyhat", "name": name, "version": pkginfo(built[name])["pkgver"][0],
                        "filename": fn, "sha256": sha256(built[name])})
    if variant is not None and variant not in VARIANTS:
        die(f"unknown image variant {variant} (expected one of {' '.join(VARIANTS)})")
    conf = distro.section(f"image-{like}")
    others = {t for v in VARIANTS if v != variant for t in conf.get(v, [])}
    roots = [t for t in list_config(f"image-{like}")[0] if t not in others]
    sel = reachable(sel, repodir, roots)
    write_lock(sorted(sel, key=lambda p: p["name"]), lockfile)


def cmd_addpkg(lockfile, repodir, arch, name):
    built = arch_files(os.path.join(TOP, "build", "repo"), arch)
    if name not in built:
        die(f"{name} ({arch}) has not been built")
    path = built[name]
    fn = os.path.basename(path)
    dest = os.path.join(repodir, fn)
    if os.path.realpath(dest) != os.path.realpath(path):
        link(path, dest)
    sel = [p for p in read_lock(lockfile) if p["name"] != name]
    sel.append({"repo": "tinyhat", "name": name, "version": pkginfo(path)["pkgver"][0], "filename": fn,
                "sha256": sha256(path)})
    write_lock(sorted(sel, key=lambda p: p["name"]), lockfile)


def reachable(sel, repodir, roots):
    """The packages of sel that the roots need, following depends and provides."""
    idx = Index.new()
    for p in sel:
        info = repo_info(os.path.join(repodir, p["filename"]))
        idx.add(p["name"], info, info.get("provides", []))
    keep = idx.closure(roots, lambda n: [d for k in ("depend", "depends") for d in idx.pkgs[n].get(k, [])])
    return [p for p in sel if p["name"] in keep]


def cmd_source(srcdir, *names):
    src = distro.sources()
    os.makedirs(srcdir, exist_ok=True)
    for name in names or src:
        if name not in src:
            die(f"{name} is not listed in distro.toml [sources]")
        h, url = src[name]
        dest = os.path.join(srcdir, name)
        if os.path.exists(dest) and sha256(dest) == h:
            continue
        download(url, dest)
        if sha256(dest) != h:
            os.unlink(dest)
            die(f"checksum mismatch for {name}")


def cmd_extract(lockfile, pkgdir, root, excludes=(), everywhere=()):
    os.makedirs(root, exist_ok=True)
    own = set((distro.plan() or {}).get("tinyhat_pkgs", []))
    base = [".PKGINFO", ".BUILDINFO", ".MTREE", ".INSTALL", ".CHANGELOG"] + list(everywhere)
    owner = ["-p", "--numeric-owner"] if os.geteuid() == 0 else []
    order = {"i686": 1, "lib32": 2}
    owners = {}
    for p in read_lock(lockfile):
        if p["repo"] in order:
            continue
        names = subprocess.run(["bsdtar", "-tf", os.path.join(pkgdir, p["filename"])], check=True,
                               capture_output=True, text=True).stdout.splitlines()
        for name in names:
            if name and not name.endswith("/") and not name.startswith("."):
                owners.setdefault(name, []).append(p["name"])
    shared = sorted(f"{name} ({', '.join(names)})" for name, names in owners.items() if len(names) > 1)
    if shared:
        die("these files are in more than one package:\n  " + "\n  ".join(shared))
    for p in sorted(read_lock(lockfile), key=lambda p: order.get(p["repo"], 0)):
        path = os.path.join(pkgdir, p["filename"])
        pats = base if p["name"] in own else base + list(excludes)
        if p["repo"] in order:
            extract_lib32(path, root, p["repo"] == "lib32", pats)
            continue
        args = [a for pat in pats for a in ("--exclude", pat)]
        subprocess.run(["bsdtar", "--no-xattrs", "--no-acls", "--no-fflags", "-xf", path, "-C", root] + args + owner,
                       check=True)


def cmd_keep(lockfile, pkgdir, root, section):
    keep = dict(distro.section("image").get("keep", {}))
    if section != "image":
        keep.update(distro.section(section).get("keep", {}))
    owner = ["-p", "--numeric-owner"] if os.geteuid() == 0 else []
    for p in read_lock(lockfile):
        pats = keep.get(p["name"])
        if not pats or p["repo"] == "lib32":
            continue
        path = os.path.join(pkgdir, p["filename"])
        with tarfile.open(path) as t:
            names = [m.name for m in t if not m.isdir() and any(pathlib.PurePosixPath(m.name).full_match(pat) for pat in pats)]
        if names:
            subprocess.run(["bsdtar", "--no-xattrs", "--no-acls", "--no-fflags", "-xf", path, "-C", root] + owner + names,
                           check=True)


def extract_lib32(path, root, libs_only, excludes):
    with tarfile.open(path) as t:
        for m in t:
            name = m.name
            if any(fnmatch.fnmatch(name, pat) or fnmatch.fnmatch(name, pat + "/*") for pat in excludes):
                continue
            lib = re.fullmatch(r"usr/lib/[^/]+\.so[^/]*", name) and name != "usr/lib/ld-linux.so.2"
            if libs_only and not lib and name != "usr/lib/ld-linux.so.2":
                continue
            if lib:
                m.name = "usr/lib32/" + name[len("usr/lib/"):]
            if m.islnk() and re.fullmatch(r"usr/lib/[^/]+\.so[^/]*", m.linkname):
                m.linkname = "usr/lib32/" + m.linkname[len("usr/lib/"):]
            dest = os.path.join(root, m.name)
            if m.isdir() and os.path.isdir(dest):
                continue
            if os.path.lexists(dest) and not os.path.isdir(dest):
                os.unlink(dest)
            t.extract(m, root, numeric_owner=True, filter="fully_trusted")


def main():
    if len(sys.argv) < 2:
        die("usage: pkg.py local SECTION LOCK REPODIR [ARCH] | repofiles REPODIR ARCH NAME... | keyfiles REPODIR ARCH NAME... | repofile REPODIR ARCH NAME | "
            "fetch LOCK DIR ARCH | archrepo ARCH REPODIR LOCK [uefi|rpi] | addpkg LOCK REPODIR ARCH NAME | keep LOCK DIR ROOT SECTION | extract LOCK DIR ROOT [SECTION] | source DIR [NAME...] | prunable PKGDIR")
    cmd, args = sys.argv[1], sys.argv[2:]
    if cmd == "local":
        cmd_local(*args)
    elif cmd == "repofiles":
        cmd_repofiles(*args)
    elif cmd == "keyfiles":
        cmd_keyfiles(*args)
    elif cmd == "repofile":
        cmd_repofile(*args)
    elif cmd == "sums":
        cmd_sums(*args)
    elif cmd == "ourfiles":
        cmd_ourfiles(*args)
    elif cmd == "archfile":
        cmd_archfile(*args)
    elif cmd == "fetch":
        cmd_fetch(*args)
    elif cmd == "archrepo":
        cmd_archrepo(*args)
    elif cmd == "addpkg":
        cmd_addpkg(*args)
    elif cmd == "source":
        cmd_source(*args)
    elif cmd == "fetchgroups":
        cmd_fetchgroups(*args)
    elif cmd == "unreferenced":
        cmd_unreferenced(*args)
    elif cmd == "keep":
        cmd_keep(*args)
    elif cmd == "extract":
        ex, everywhere = [], []
        if len(args) > 3:
            ex = distro.section(args[3]).get("exclude", [])
            everywhere = distro.section(args[3]).get("exclude_all", [])
            if args[3].startswith("image-"):
                ex = distro.section("image").get("exclude", []) + ex
                everywhere = distro.section("image").get("exclude_all", []) + everywhere
        cmd_extract(args[0], args[1], args[2], ex, everywhere)
    else:
        die(f"unknown command {cmd}")


if __name__ == "__main__":
    main()
