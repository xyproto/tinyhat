#!/usr/bin/env python3
import fnmatch
import hashlib
import json
import os
import re
import sys
import tarfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import distro
import pkg

TOP = pkg.TOP
ENV_BASE = ["base-devel", "pacman", "fakeroot", "git", "ccache", "python", "perl"]
# What runs the builds in the build environment for another architecture, prebuilt even when the image gets its own
# build of it: bash runs the build scripts in the build environment
RUNS_BUILDS = ["bash"]
FILES_CACHE = os.path.join(TOP, "build", "cache", "files")
PKGCONF = distro.packages()
TABLES = distro.tables()
ARCHES = tuple(dict.fromkeys(pkg.LIKE.get(p["arch"], p["arch"]) for p in distro.section("platform").values()))
ENV_ONLY = {"python", "perl", "ruby", "nodejs", "lua", "tcl", "glibc", "gcc", "gcc-libs", "binutils",
             "llvm", "llvm-libs", "clang", "compiler-rt", "rust", "go"}


def parse(path):
    raw_base, raw_pkgs = pkg.read_srcinfo(path)
    constraints = {}

    def stripped(fields):
        out = {}
        for k, vals in fields.items():
            out[k] = [pkg.strip_ver(v) for v in vals]
            if k in ("depends", "depends_i486", "makedepends", "makedepends_i486"):
                for v in vals:
                    m = re.fullmatch(r"([^<>=]+)(>=|<=|=|>|<)(.+)", v)
                    if m:
                        constraints.setdefault(m.group(1), []).append((m.group(2), m.group(3)))
        return out

    base = stripped({k: v for k, v in raw_base.items() if k != "pkgbase"})
    if "pkgbase" in raw_base:
        base["pkgbase"] = raw_base["pkgbase"][0]
    pkgs = {name: stripped(fields) for name, fields in raw_pkgs.items()}

    def get(fields, key):
        return fields.get(key, base.get(key, [])) + fields.get(key + "_i486", base.get(key + "_i486", []))

    epoch = base.get("epoch", ["0"])
    info = {"pkgbase": base.get("pkgbase"), "pkgnames": list(pkgs), "depends": {}, "provides": {}, "arch": {}, "groups": {},
            "makedepends": get({}, "makedepends"), "makedepends_host": get({}, "makedepends_host"),
            "makedepends_by_arch": {a: base.get("makedepends", []) + base.get(f"makedepends_{a}", []) for a in ARCHES},
            "makedepends_build": get({}, "makedepends_build"),
            "makedepends_optional": get({}, "makedepends_optional"),
            "bootstrap_without": get({}, "bootstrap_without"),
            "constraints": constraints,
            "version": f"{epoch[0] if epoch else '0'}:{base.get('pkgver', [''])[0]}",
            "release": base.get("pkgrel", ["1"])[0]}
    info["depends_by_arch"] = {a: {} for a in ARCHES}
    for name, fields in pkgs.items():
        info["depends"][name] = get(fields, "depends")
        for a in ARCHES:
            info["depends_by_arch"][a][name] = (fields.get("depends", base.get("depends", []))
                                                + fields.get(f"depends_{a}", base.get(f"depends_{a}", [])))
        info["provides"][name] = get(fields, "provides")
        info["groups"][name] = fields.get("groups", base.get("groups", []))
        info["arch"][name] = fields.get("arch", base.get("arch", []))
    return info


def load():
    out = []
    root = os.path.join(TOP, "packages")
    skipped = distro.skipped() | distro.excluded()
    for base in sorted(os.listdir(root)):
        path = os.path.join(root, base, ".SRCINFO")
        if base in skipped or not os.path.exists(path):
            continue
        info = parse(path)
        info["dir"] = f"packages/{base}"
        info["base"] = base
        info["origin"] = "tinyhat" if PKGCONF.get(base, {}).get("source") == "sources" else "arch"
        out.append(info)
    return out


def package_index(infos, arches=("i486", "any")):
    """The packages that the TINYBUILDs of INFOS make for ARCHES (all with none), each mapped to its package
    directory."""
    idx = pkg.Index.new()
    for info in infos:
        for name in info["pkgnames"]:
            if arches and not set(info["arch"][name]) & set(arches):
                continue
            idx.add(name, info, info["provides"].get(name, []))
    return idx


def runtime_deps(idx):
    return lambda name: idx.pkgs[name]["depends"].get(name, [])


def exact_local(wanted, idx, skip=frozenset()):
    """The packages of WANTED and what they need at run time (as IDX knows them), without SKIP and what only those
    would bring in (the build environment's own tools)."""
    out = []
    for dep in wanted:
        name = idx.resolve(dep)
        if name is not None and name not in out and name not in skip:
            out.append(name)
    for name in idx.closure(out, runtime_deps(idx), skip):
        if name not in out:
            out.append(name)
    return out


UNMET = {}
HOST_PACKAGES = set()


def host_packages():
    """The packages of the x86_64 build environment that the 32-bit one runs, with what they provide ([host-x86_64] in
    distro.lock, from host_facts), and the names of [buildroot] provided and skip: dependencies that are met, or left
    out on purpose."""
    section = distro.section("buildroot")
    host = distro.lock().get("host-x86_64", {})
    if host.get("inputs") != host_inputs(distro.lock().get("buildroot-x86_64", {})):
        sys.exit("build_planner.py: distro.lock [host-x86_64] does not match [buildroot-x86_64] and [buildroot] in "
                 "distro.toml, run \"make lock-x86_64\"")
    return set(host.get("packages", [])) | set(section.get("provided", [])) | set(section.get("skip", []))


def host_inputs(buildroot):
    """What host_facts depends on, as a checksum: the x86_64 build environment and [buildroot] host_tools
    and host_dirs."""
    section = distro.section("buildroot")
    data = [sorted((n, p["version"]) for n, p in buildroot.items())] + \
        [section.get(k, []) for k in ("host_tools", "host_dirs")]
    return hashlib.sha256(json.dumps(data).encode()).hexdigest()


def host_facts(buildroot, dbidx):
    """[host-x86_64] for distro.lock: the packages of BUILDROOT (the x86_64 build environment) that have the programs of
    [buildroot] host_tools or the directories of host_dirs, by Arch Linux's file lists, with what
    they provide. Kept as it is while its inputs (host_inputs) do not change."""
    inputs = host_inputs(buildroot)
    old = distro.lock().get("host-x86_64", {})
    if old.get("inputs") == inputs:
        return old
    section = distro.section("buildroot")
    programs = {f"usr/bin/{t}" for t in section.get("host_tools", [])}
    dirs_rx = re.compile("|".join(fnmatch.translate(g) for g in section.get("host_dirs", [])) or "(?!)")
    files = {e["NAME"][0]: e.get("FILES", []) for e in arch_files(set(buildroot))}
    missing = sorted(set(buildroot) - set(files))
    if missing:
        sys.exit(f"build_planner.py: the x86_64 file lists have no {' '.join(missing)}, run \"make lock-x86_64 REFRESH=1\"")
    names = set()
    for name in buildroot:
        fs = [f.rstrip("/") for f in files[name]]
        if programs.intersection(fs) or any(map(dirs_rx.match, fs)):
            names.add(name)
            names.update(pkg.strip_ver(pv) for pv in dbidx.pkgs[name]["provides_full"])
    return {"inputs": inputs, "packages": sorted(names)}


def arch_files(names=None):
    """The entries (NAME, FILES, PROVIDES...) of Arch Linux's x86_64 file lists (build/cache/files, downloaded if
    missing or REFRESH is set), only those of NAMES if given."""
    os.makedirs(FILES_CACHE, exist_ok=True)
    src = pkg.ARCH_SOURCES["x86_64"]
    for repo in src["repos"]:
        path = os.path.join(FILES_CACHE, f"x86_64-{repo}.files")
        if os.environ.get("REFRESH") or not os.path.exists(path):
            pkg.download_any([f"{pkg.repo_url('x86_64', m, repo)}/{repo}.files" for m in src["mirrors"]], path)
        entries = {}
        with tarfile.open(path) as t:
            for m in t:
                d, _, kind = m.name.partition("/")
                if kind in ("desc", "files") and (names is None or d.rsplit("-", 2)[0] in names):
                    entries.setdefault(d, {}).update(pkg.parse_desc(t.extractfile(m).read().decode()))
        yield from (e for e in entries.values() if "NAME" in e)


# The versions of the packages in the build environments, by lock name ("buildroot" for the 32-bit one, from
# buildroot_index), for the keys of the builds (tool_versions)
ENV_VERSIONS = {}


def env_versions(lockname):
    if lockname not in ENV_VERSIONS:
        ENV_VERSIONS[lockname] = {n: p["version"] for n, p in distro.lock().get(lockname, {}).items()}
    return ENV_VERSIONS[lockname]


def buildroot_index(infos):
    """The 32-bit build environment (build/buildroot, scripts/mkbuildroot.sh): [buildroot] i486 and what those need at
    run time, as "make cross" builds them, indexed like a package database (name, base, version, depends). The i686
    builds are planned against it."""
    by_base = {i["base"]: i for i in infos}
    idx = package_index(infos)
    env = pkg.Index.new()
    todo = list(distro.section("buildroot").get("i486", []))
    while todo:
        dep = todo.pop()
        name = idx.resolve(dep)
        if name is None:
            sys.exit(f"build_planner.py: no TINYBUILD makes {dep}, which [buildroot] i486 needs")
        if name in env.pkgs:
            continue
        info = by_base[idx.pkgs[name]["base"]]
        deps = info["depends"].get(name, [])
        env.add(name, {"name": name, "base": info["base"], "version": build_version(info, name), "depends": deps},
                info["provides"][name])
        todo += deps
    return env


def satisfies(version, constraints):
    ops = {">=": lambda c: c >= 0, "<=": lambda c: c <= 0, "=": lambda c: c == 0, ">": lambda c: c > 0, "<": lambda c: c < 0}
    return all(ops[op](pkg.vercmp(version, req)) for op, req in constraints)


def local_first(idx, name):
    p = idx["i486"][0].get(name) if name else None
    return p is not None and name not in ENV_ONLY and (p["origin"] == "tinyhat" or PKGCONF.get(p["base"], {}).get("build_from_source", False))


def auto_local(info, env, idx, prefs, versions, cross_names=frozenset(), image=frozenset()):
    """The packages that the i486 build of INFO needs from other builds (hard), and the ones that it should be built
    after when they are newer than the build environment's (soft)."""
    hard, soft = [], []
    for dep in build_deps(info):
        envname = env.resolve(dep, prefs)
        localname = idx["i486"].resolve(dep, prefs)
        if envname is None and localname is None and dep not in HOST_PACKAGES \
                and dep not in info["makedepends_optional"]:
            UNMET.setdefault(info["base"], set()).add(dep)
        wants = info["constraints"].get(dep)
        too_old = bool(wants and envname in env[0] and localname is not None
                       and not satisfies(env[0][envname]["version"], wants))
        if localname in cross_names and envname is not None and not too_old:
            continue
        if envname is None or local_first(idx, localname) or too_old:
            if localname and localname in idx["i486"][0] and localname not in info["pkgnames"] and localname not in hard:
                hard.append(localname)
        elif localname in image and localname not in ENV_ONLY and localname in versions["local"] and envname in versions["env"] and \
                pkg.vercmp(versions["local"][localname], versions["env"][envname]) > 0:
            soft.append(localname)
    pkgs = idx["i486"][0]
    bases = {pkgs[n]["base"] for n in hard}
    for dep in build_deps(info):
        name = idx["i486"].resolve(dep, prefs)
        if name in pkgs and pkgs[name]["base"] in bases and name not in info["pkgnames"] and name not in hard:
            hard.append(name)
    soft = [n for n in soft if n in pkgs and n not in info["pkgnames"] and n not in hard]
    return hard, soft


def prune_declared(plans, full):
    """Leave out the run-time dependencies (depends, not makedepends) that a TINYBUILD says its build can do without
    (bootstrap_without): a build does not need them, so there is no cycle to break with a second build."""
    for b, (info, hard, soft) in list(plans.items()):
        # The package directories named: all their packages (like libwireplumber for wireplumber)
        without = {full.pkgs[n]["base"] for n in (full.resolve(w) for w in info["bootstrap_without"]) if n}
        build = {full.resolve(d) for d in info["makedepends"]}
        drop = {d for d in hard + soft if full.pkgs[d]["base"] in without and d not in build}
        if drop:
            plans[b] = (info, [d for d in hard if d not in drop], [d for d in soft if d not in drop])


def prune_runtime(plans, base_of, idx, prefs):
    """In a dependency cycle, leave out the run-time dependencies (depends, not makedepends) that a build cannot need:
    those on a package for any architecture (data, like ca-certificates), or of a package directory that only makes
    such packages. Other cycles are broken where a TINYBUILD says so (bootstrap_without, native_cycles): a run-time
    dependency is usually linked with, so it is never dropped on a guess."""
    pkgs = idx["i486"][0]
    any_pkg = lambda n: pkgs.get(n, {}).get("arch") == "any"
    graph = {b: {base_of[d] for d in hard} - {b} for b, (_, hard, _) in plans.items()}
    for comp in sccs(graph):
        if len(comp) < 2:
            continue
        for b in comp:
            info, hard, soft = plans[b]
            build = {idx["i486"].resolve(d, prefs) for d in info["makedepends"]}
            data_only = all(any_pkg(n) for n in info["pkgnames"])
            plans[b] = (info, [d for d in hard if base_of[d] not in comp or d in build
                               or not (data_only or any_pkg(d))], soft)


def reachable(graph, b):
    seen, todo = set(), [b]
    while todo:
        for n in graph.get(todo.pop(), ()):
            if n not in seen:
                seen.add(n)
                todo.append(n)
    return seen


def break_env(deps, base, env):
    deps = dict(deps)
    while True:
        graph = {b: {base(d) for d in ds} - {b} for b, ds in deps.items()}
        changed = False
        for comp in sccs(graph):
            if len(comp) < 2:
                continue
            for b in sorted(comp, key=lambda b: (len(reachable(graph, b)), b), reverse=True):
                keep = [d for d in deps[b] if base(d) not in comp or d not in env]
                if len(keep) < len(deps[b]):
                    deps[b] = keep
                    changed = True
                    break
        if not changed:
            return deps


def prune_env(plans, base_of, env):
    """Break the dependency cycles that remain by leaving out dependencies that the build environment has."""
    hard = break_env({b: h for b, (_, h, _) in plans.items()}, lambda d: base_of[d], env)
    for b, (info, _, soft) in list(plans.items()):
        plans[b] = (info, hard[b], soft)


def prune_soft(plans, base_of):
    while True:
        graph = {b: {base_of[d] for d in hard + soft} - {b} for b, (_, hard, soft) in plans.items()}
        drop = 0
        for comp in sccs(graph):
            if len(comp) < 2:
                continue
            for b in comp:
                info, hard, soft = plans[b]
                keep = [d for d in soft if base_of[d] not in comp]
                drop += len(soft) - len(keep)
                plans[b] = (info, hard, keep)
        if not drop:
            return


def native_cycles(plans, base_of, full, wanted=None):
    """How the dependency cycles that are left among the i486 builds (PLANS: base -> (info, hard, soft)) are broken:
    in each cycle, the package directories are built in order, and one whose dependencies in the cycle are not built
    yet must say that it can do without them (bootstrap_without in its TINYBUILD). It is built first without them
    (i486-boot/BASE), and again with everything after them (i486/BASE). Returns {base: the package directories of the
    cycle that its first build is without}, {(base, dependency): the kind of build of the dependency it needs}, and the
    package directories of cycles that no image needs (WANTED), which are left out instead."""
    graph = {b: {base_of[d] for d in hard + soft} - {b} for b, (_, hard, soft) in plans.items()}
    first, kind, unwanted = {}, {}, set()
    for comp in sccs(graph):
        if len(comp) < 2:
            continue
        if wanted is not None and not comp & wanted:
            unwanted |= comp
            continue
        inner = {b: graph[b] & comp for b in comp}
        can_skip = {b: {base_of[n] for n in (full.resolve(w) for w in plans[b][0]["bootstrap_without"]) if n}
                    for b in comp}
        order, built, left = [], set(), set(comp)
        while left:
            ready = sorted(b for b in left if inner[b] <= built)
            if not ready:
                ready = sorted(b for b in left if inner[b] - built <= can_skip[b])[:1]
            if not ready:
                sys.exit("build_planner.py: i486 dependency cycle with no bootstrap_without to break it: "
                         + " ".join(sorted(b for b in left if inner[b] & left)))
            order += ready
            built |= set(ready)
            left -= set(ready)
        pos = {b: i for i, b in enumerate(order)}
        for b in comp:
            later = {d for d in inner[b] if pos[d] > pos[b]}
            if later:
                first[b] = {d for d in comp if pos[d] > pos[b]}
        for b in comp:
            for d in inner[b]:
                kind[(b, d)] = "i486-boot" if d in first and pos[d] < pos[b] else "i486"
    return first, kind, unwanted


def all_deps(info, arch=None):
    deps = list(info["makedepends_by_arch"][arch] if arch else info["makedepends"])
    for name in info["pkgnames"]:
        deps += info["depends"].get(name, [])
    return deps


def build_deps(info):
    if info["pkgnames"] and all(info["arch"][n] == ["any"] for n in info["pkgnames"]):
        return list(info["makedepends"])
    return all_deps(info)


def base_arches(info):
    out = set()
    for name in info["pkgnames"]:
        out.update(info["arch"][name])
    return out


def indexes(infos):
    """The i486 packages of INFOS, as pkg.resolve_targets takes them: {"i486": index}."""
    idx = pkg.Index.new()
    for info in infos:
        for name in info["pkgnames"]:
            parch = info["arch"][name]
            label = "any" if "any" in parch else "i486" if "i486" in parch else None
            if label is not None:
                idx.add(name, {"name": name, "arch": label, "base": info["base"], "origin": info["origin"],
                               "depends": info["depends"][name]}, info["provides"][name])
    return {"i486": idx}


def stamp(kind, base):
    """The key of a build in the plan, and its stamp build/pkg/KIND/BASE."""
    return f"{kind}/{base}"


def sccs(graph):
    index, low, stack, on, out, counter = {}, {}, [], set(), [], [0]
    sys.setrecursionlimit(100000)

    def visit(v):
        index[v] = low[v] = counter[0]
        counter[0] += 1
        stack.append(v)
        on.add(v)
        for w in sorted(graph[v]):
            if w not in graph:
                continue
            if w not in index:
                visit(w)
                low[v] = min(low[v], low[w])
            elif w in on:
                low[v] = min(low[v], index[w])
        if low[v] == index[v]:
            comp = set()
            while True:
                w = stack.pop()
                on.discard(w)
                comp.add(w)
                if w == v:
                    break
            out.append(comp)

    for v in sorted(graph):
        if v not in index:
            visit(v)
    return out


PLAN = os.path.join(TOP, "build", "plan.json")
NINJA = os.path.join(TOP, "build", "pkgs.ninja")
# The package builds of the plan, "KIND/BASE" -> build (see rule), and the package names that the builds of each
# kind make (for the tool versions)
BUILDS = {}
NAME_BASE = {}


def name_bases(infos):
    """The package directory of each package name of INFOS, and of each name that they provide."""
    out = {n: info["base"] for info in infos for n in info["pkgnames"]}
    for info in infos:
        for n in info["pkgnames"]:
            for pv in info["provides"][n]:
                out.setdefault(pv, info["base"])
    return out


FETCH_TOOLS = {"git", "subversion", "mercurial", "breezy", "bzr", "fossil", "curl", "wget"}


def tool_versions(info, kind, deps, lockname):
    """NAME=VERSION for what the TINYBUILD names (makedepends and depends) that comes from the build environment
    (lockname in distro.lock) and not from the builds it depends on: a new version there rebuilds the package."""
    env = env_versions(lockname)
    built = {d.split("/", 1)[1] for d in deps}
    out = set()
    for name in all_deps(info):
        if name in info["pkgnames"] or name in FETCH_TOOLS or NAME_BASE.get(kind, {}).get(name) in built:
            continue
        if name in env:
            out.add(f"{name}={env[name]}")
    return sorted(out)


def rule(key, info, deps, args, name, lockname="buildroot"):
    """A package build: scripts/buildpackage.sh ARGS for the package directory of INFO, after the builds DEPS
    ("KIND/BASE"). Its cache key (buildpackage.sh) is what decides whether it builds; ninja runs it when one of its
    files, a build it depends on (when its packages changed) or its command (the tool versions too) changed."""
    kind = lockname.partition("-")[2] or "i486"
    deps = sorted(set(deps) - {key})
    conf = TABLES.get(info["base"], {})
    BUILDS[key] = {"kind": key.split("/")[0], "base": info["base"], "name": name, "mode": "built", "dir": info["dir"],
                   "deps": deps, "args": args,
                   "env": tool_versions(info, kind, deps, lockname),
                   "theme": bool(conf.get("theme")), "heavy": bool(conf.get("heavy"))}


def package_files(d):
    """The files of a package directory that its build depends on (its cache key has them too), not .SRCINFO."""
    out = []
    for root, dirs, files in os.walk(os.path.join(TOP, d)):
        dirs.sort()
        out += [os.path.relpath(os.path.join(root, f), TOP) for f in sorted(files) if f != ".SRCINFO"]
    return out


def ninja_path(p):
    return p.replace("$", "$$").replace(" ", "$ ").replace(":", "$:")


ANY_ORDER = ("x86_64", "x86_64_v3", "i686", "i486", "cross", "aarch64")


def share_any(by_base):
    """Build each package directory that only makes arch=any packages once: they are the same files in build/repo
    for every architecture, so the other builds of it take its stamp (like an i486 build that comes from the cross
    build) instead of building and overwriting the same files."""
    builders = {}
    for key, b in BUILDS.items():
        info = by_base.get(b["base"])
        if b["mode"] == "built" and info and info["pkgnames"] and all("any" in info["arch"][n] for n in info["pkgnames"]):
            builders.setdefault(b["base"], []).append(key)
    for base, keys in builders.items():
        if len(keys) < 2:
            continue
        rank = lambda k: (ANY_ORDER.index(BUILDS[k]["kind"]) if BUILDS[k]["kind"] in ANY_ORDER else len(ANY_ORDER), k)
        first = min(keys, key=rank)
        for key in keys:
            if key != first:
                BUILDS[key] = {"kind": BUILDS[key]["kind"], "base": base, "name": BUILDS[key]["name"], "mode": "cross",
                               "deps": [first]}


def drop_unbuildable(groups):
    """Leave out the builds that need one that is not in the plan, and what needs those, unless an image needs them.
    Returns GROUPS without them."""
    while True:
        gone = {k: [d for d in b["deps"] if d not in BUILDS] for k, b in BUILDS.items()}
        gone = {k: m for k, m in gone.items() if m}
        if not gone:
            break
        for k, m in sorted(gone.items()):
            if any(k in groups[g] for g in groups if g.startswith("rootfs-") or g == "cross"):
                sys.exit(f"build_planner.py: {k} is needed, but needs {' '.join(m)}, which is not in the plan")
            print(f"build_planner.py: leaving out {k}: it needs {' '.join(m)}, which is not in the plan", file=sys.stderr)
            del BUILDS[k]
    return {g: [k for k in keys if k in BUILDS] for g, keys in groups.items()}


def measured_minutes():
    """How long each package build took the last time it was built (build/duration, written by buildpackage.sh, or else
    build/.ninja_log, where a cache hit replaces the build), by build key and by package directory, in minutes."""
    by_key, by_base = {}, {}
    try:
        with open(os.path.join(TOP, "build", ".ninja_log")) as f:
            for line in f:
                p = line.rstrip("\n").split("\t")
                if len(p) < 4 or not p[3].startswith("build/pkg/") or p[3].startswith(("build/pkg/group/", "build/pkg/weight/")):
                    continue
                key = p[3][len("build/pkg/"):]
                by_key[key] = (int(p[1]) - int(p[0])) / 60000
    except (OSError, ValueError):
        pass
    root = os.path.join(TOP, "build", "duration")
    for d, _, files in os.walk(root):
        for f in files:
            try:
                with open(os.path.join(d, f)) as fh:
                    by_key[os.path.relpath(os.path.join(d, f), root)] = int(fh.read().strip()) / 60
            except (OSError, ValueError):
                pass
    for key, m in by_key.items():
        base = key.split("/", 1)[-1]
        by_base[base] = max(by_base.get(base, 0), m)
    return by_key, by_base


def weight_chains():
    """For each build that took 10 minutes or more the last time: the chain of weight steps after it (one per 10
    minutes), so that ninja, which starts the builds with the longest chains after them first, starts it early."""
    by_key, by_base = measured_minutes()
    chains = {}
    for key in sorted(BUILDS):
        if BUILDS[key]["mode"] == "cross":
            continue
        minutes = by_key.get(key, by_base.get(key.split("/", 1)[-1], 0))
        n = min(int(minutes // 10), 30)
        if n:
            chains[key] = [f"build/pkg/weight/{key}.{i}" for i in range(1, n + 1)]
    return chains


def write_plan(groups, extra):
    """build/plan.json (the plan as data, for the tools) and build/pkgs.ninja (the package builds, run by ninja through
    the Makefile), each written only when it changed."""
    plan = {"builds": BUILDS, "groups": groups, **extra}
    distro.write_if_changed(PLAN, json.dumps(plan, indent=1, sort_keys=True) + "\n")
    out = ["# The package builds, from scripts/build_planner.py (do not edit): run through the Makefile, as in make cross",
           "ninja_required_version = 1.10",
           "builddir = build",
           "# pool build and pool heavy (one heavy build at a time), from the Makefile (PKG_JOBS)",
           "include build/pools.ninja",
           "",
           "rule pkg",
           "  command = scripts/buildpackage.sh --stamp $out --name $name $args || { tail -n 40 build/log/$name.log; exit 1; }",
           "  description = $name",
           "  restat = 1",
           "",
           "# The stamp of a build or a group is rewritten only when it changed (restat), so that what depends on it",
           "# runs only then",
           "# An i486 package directory that \"make cross\" builds: its i486 packages are the ones of the cross build",
           "rule fromcross",
           "  command = cmp -s $in $out || cp -f $in $out",
           "  description = $name (from $in)",
           "  restat = 1",
           "",
           "# Ninja starts the builds with the longest chain of builds after them first: a chain of these after a build",
           "# that took long the last time (one per 10 minutes) starts it earlier",
           "rule weight",
           "  command = touch $out",
           "  description = $out",
           "",
           "rule group",
           "  command = cat $in > $out.new && { cmp -s $out.new $out && rm -f $out.new || mv -f $out.new $out; }",
           "  description = $out",
           "  restat = 1",
           ""]
    for key in sorted(BUILDS):
        b = BUILDS[key]
        deps = " ".join(f"build/pkg/{d}" for d in b["deps"])
        if b["mode"] == "cross":
            out += [f"build build/pkg/{key}: fromcross {deps}", f"  name = {b['name']}", ""]
            continue
        files = " ".join(ninja_path(f) for f in package_files(b["dir"]) + (["distro.toml"] if b["theme"] else []))
        args = (["--env", "'" + " ".join(b["env"]) + "'"] if b["env"] else []) + b["args"]
        root = "build/.buildroot" if b["kind"] in ("i486", "i486-boot", "i686") else "build/.buildroot-x86_64"
        out += [f"build build/pkg/{key}: pkg {files}" + (f" | {deps}" if deps else "") + f" || {root}",
                f"  name = {b['name']}",
                "  args = " + " ".join(args).replace("$", "$$"),
                f"  pool = {'heavy' if b['heavy'] else 'build'}", ""]
    weights = {}
    for key, chain in weight_chains().items():
        prev = f"build/pkg/{key}"
        for w in chain:
            out += [f"build {w}: weight {prev}", ""]
            prev = w
        weights[key] = prev
    for g in sorted(groups):
        order = " ".join(weights[k] for k in sorted(groups[g]) if k in weights)
        out += [f"build build/pkg/group/{g}: group " + " ".join(f"build/pkg/{k}" for k in sorted(groups[g])) +
                (f" || {order}" if order else ""), ""]
    out += ["include build/vars.ninja", "include build/images.ninja", ""]
    distro.write_if_changed(NINJA, "\n".join(out))


IMAGES_NINJA = os.path.join(TOP, "build", "images.ninja")
X86_BOOT = ["grub", "linux-firmware", "intel-ucode", "memtest86+", "tinyhat-freedos", "kbd"]
ROOTFS_TOOLS = ("scripts/mkrootfs.sh scripts/pkg.py scripts/inrootfs.sh scripts/mklocaldb.py scripts/fwprune.sh "
                "scripts/elfshrink.py")
ROOT_CHECKS = "scripts/forbidcheck.py scripts/libcheck.py scripts/symcheck.sh scripts/elfshrink.py"


def check_cmd(target, produce):
    return (f"{produce} > {target}.new && {{ cmp -s {target}.new {target} && rm -f {target}.new || "
            f"mv -f {target}.new {target}; }}")


def images_ninja(groups):
    out = ["rule run", "  command = $cmd", "  description = $desc", "",
           "rule check", "  command = $cmd", "  description = $desc", "  restat = 1", "",
           "rule bytime", "  command = $cmd", "  description = $desc", "  generator = 1", "",
           "build always: phony", ""]

    def build(target, rule, deps, cmd, desc=None, order=""):
        out.extend([f"build {target}: {rule} {deps}".rstrip() + (f" | {order}" if order else ""),
                    f"  cmd = {cmd}", f"  desc = {desc or target}", ""])

    build("build/version", "check", "", 'echo "$version" > build/version.new && { cmp -s build/version.new build/version && '
          'rm -f build/version.new || mv -f build/version.new build/version; }', "version $version", "always")
    build("build/compression.mode", "check", "", 'echo "fast=$$TINYHAT_FAST_COMPRESSION" > build/compression.mode.new && '
          '{ cmp -s build/compression.mode.new build/compression.mode && rm -f build/compression.mode.new || '
          'mv -f build/compression.mode.new build/compression.mode; }', "compression mode", "always")
    build("build/sources.list", "check", "", "python3 scripts/distro.py sources | awk '{ print $$1 }' > build/sources.list.want "
          "&& while read -r f; do [ -e vendor/src/$$f ] || python3 scripts/pkg.py source vendor/src $$f || exit 1; done "
          "< build/sources.list.want && mv -f build/sources.list.want build/sources.list.new && { cmp -s "
          "build/sources.list.new build/sources.list && rm -f build/sources.list.new || mv -f build/sources.list.new "
          "build/sources.list; }", "package sources", "always")
    rust = sorted(n for n in distro.sources() if re.match(r"rust-[0-9.]+-i686-unknown-linux-gnu\.|rust-src-[0-9.]+\.tar", n))
    for n in rust:
        build(f"vendor/src/{n}", "run", "", f"python3 scripts/pkg.py source vendor/src {n}")
    build("$sb_keys/tinyhat.cer", "run", "", "scripts/mksbkey.sh $sb_keys", "Secure Boot key")
    for v in ("theme", "image"):
        build(f"build/{v}.toml", "check", "distro.toml scripts/distro.py", f"python3 scripts/distro.py view {v} build/{v}.toml")
    for a in ("x86_64", "aarch64"):
        lock = f"build/buildroot-{a}.lock"
        build(lock, "check", "distro.lock build/plan.json scripts/distro.py",
              f"python3 scripts/distro.py lockfile buildroot-{a} {lock}")
        build(f"build/.fetched-buildroot-{a}", "run", lock,
              f"python3 scripts/pkg.py fetch {lock} vendor/pkg-{a} {a} && touch build/.fetched-buildroot-{a}",
              f"fetching the {a} build environment")
        post = " && scripts/postinstall.sh build/buildroot-x86_64 build/buildroot-x86_64.lock vendor/pkg-x86_64" \
            if a == "x86_64" else ""
        build(f"build/.buildroot-{a}", "run", f"build/.fetched-buildroot-{a}" + (" scripts/postinstall.sh" if post else ""),
              f"chmod -R u+rwX build/buildroot-{a} 2>/dev/null; rm -rf build/buildroot-{a} && python3 scripts/pkg.py "
              f"extract {lock} vendor/pkg-{a} build/buildroot-{a}{post} && touch build/.buildroot-{a}",
              f"the {a} build environment")
    build("build/buildroot.inputs", "check", "build/pkg/group/cross",
          check_cmd("build/buildroot.inputs", "scripts/mkbuildroot.sh --inputs"), "build/buildroot.inputs", "always")
    rustfiles = " ".join(f"vendor/src/{n}" for n in rust)
    build("build/.buildroot", "run", "build/buildroot.inputs build/.buildroot-x86_64 scripts/mkbuildroot.sh "
          f"scripts/makeinfo-stub scripts/postinstall.sh scripts/installrust.sh scripts/rust32/cargo scripts/rust32/i386-unknown-linux-gnu.json {rustfiles}",
          f"scripts/mkbuildroot.sh && scripts/installrust.sh build/buildroot {rustfiles} && touch build/.buildroot",
          "the 32-bit build environment")

    plats = distro.section("platform")
    ready = {}
    for name, p in plats.items():
        arch, kpkg = p["arch"], p["kernel"]
        group = f"rootfs-{name}" if p["build_env"] == "i486" else arch
        own = pkg.like_bases(arch)
        karch = arch if own is None or kpkg in own else pkg.LIKE[arch]
        missing = [x for x in (f"group {group}" if group not in groups else "",
                               f"{karch}/{kpkg}" if f"{karch}/{kpkg}" not in BUILDS else "") if x]
        if missing:
            print(f"build_planner.py: platform {name}: no " + " and no ".join(missing) + " yet, leaving its image out")
            continue
        ready[name] = p
    x86 = [n for n in distro.platforms("x86") if n in ready]
    arm = [n for n, p in ready.items() if p["arch"] == "aarch64"]
    unknown = sorted(set(ready) - set(x86) - set(arm))
    if unknown:
        sys.exit(f"build_planner.py: no image steps for the architecture of platform {' '.join(unknown)}")
    boot = " ".join(f"build/pkg/i486/{b}" for b in X86_BOOT)
    if x86:
        with open(os.path.join(TOP, "scripts", "mkinitramfs.sh")) as f:
            names = re.findall(r"^x ([\w.+-]+)", f.read(), re.M)
        bases = ["tinyhat-mountroot", "tinyhat-splash", "tinyhat-guru"]
        for n in names:
            base = NAME_BASE.get("i486", {}).get(n, n)
            if f"i486/{base}" not in BUILDS:
                sys.exit(f"build_planner.py: the initramfs needs {n}, which no i486 build makes")
            bases.append(base)
        deps = " ".join(f"build/pkg/i486/{b}" for b in dict.fromkeys(bases))
        build("build/initramfs.img", "run", f"{deps} scripts/mkinitramfs.sh", "scripts/mkinitramfs.sh build/initramfs.img")
    def board(q):
        a = q["arch"]
        return {b for b in (q["kernel"], f"u-boot-{q['_name']}") if f"{a}/{b}" in BUILDS}

    for n, q in plats.items():
        q["_name"] = n

    def image_group(target, arch, skip):
        keys = [k for g in [arch] + ([pkg.LIKE[arch]] if arch in pkg.LIKE else []) for k in groups.get(g, [])
                if k.split("/", 1)[1] not in skip or k.split("/", 1)[0] != arch]
        order = " ".join(chains[k][-1] for k in sorted(keys) if k in chains)
        out.extend([f"build {target}: group " + " ".join(f"build/pkg/{k}" for k in sorted(keys)) +
                    (f" || {order}" if order else ""), ""])

    chains = weight_chains()

    def image_skip(name, p):
        return set().union(*[board(q) for n, q in plats.items() if q["arch"] == p["arch"] and n != name]) - board(p)

    if arm:
        common = set().union(*[board(plats[n]) for n in arm])
        image_group("build/pkg/group/image-common-aarch64", "aarch64", common)
        build("build/rootfs-aarch64-common.lock", "check", "build/pkg/group/image-common-aarch64 distro.lock",
              f"python3 scripts/pkg.py archrepo aarch64 build/repo-aarch64 build/rootfs-aarch64-common.lock --skip={','.join(sorted(common))}")
        build("build/arch-incompatible-aarch64-common.txt", "run",
              "build/rootfs-aarch64-common.lock scripts/abicheck.sh scripts/pkg.py",
              "scripts/abicheck.sh aarch64 --list build/arch-incompatible-aarch64-common.txt --lock build/rootfs-aarch64-common.lock",
              "Arch compatibility (ARM)")
        build("build/initramfs-aarch64.img", "run", "build/rootfs-aarch64-common.lock build/pkg/aarch64/tinyhat-mountroot "
              "scripts/mkinitramfs.sh", "scripts/mkinitramfs.sh build/initramfs-aarch64.img aarch64")
    out.append('mkrootfs = TINYHAT_VERSION="$version" scripts/userns.sh scripts/mkrootfs.sh\n')
    for name, p in ready.items():
        arch, kpkg = p["arch"], p["kernel"]
        own = pkg.like_bases(arch)
        karch = arch if own is None or kpkg in own else pkg.LIKE[arch]
        kbuild = f"build/pkg/{karch}/{kpkg}"
        fam = "x86" if name in x86 else "arm"
        img = f"build/tinyhat-{name}"
        lock, rootfs, rootimg = f"build/rootfs-{name}.lock", f"build/rootfs-{name}", f"build/root-{name}.sfs"
        lic, licstamp, base = f"build/licenses-{name}", f"build/.licenses-{name}", f"build/rootfs-{name}.base.stamp"
        kernel = f"build/vmlinuz-{name}" if fam == "x86" else f"build/Image-{name}"
        efi64 = "efi64" in p["boot"]
        if p["build_env"] == "i486":
            build(lock, "check", f"build/pkg/group/rootfs-{name} build/image.toml {kbuild}",
                  f"python3 scripts/pkg.py local {p['packages']} {lock} build/repo {arch} && python3 scripts/pkg.py addpkg {lock} "
                  f"build/repo {arch} {kpkg}")
        else:
            variant = {"efi-aa64": " uefi", "rpi": " rpi"}.get(p["boot"][0], "")
            skip = image_skip(name, p)
            image_group(f"build/pkg/group/image-{name}", arch, skip)
            skiparg = f" --skip={','.join(sorted(skip))}" if skip else ""
            build(lock, "check", f"build/pkg/group/image-{name} distro.lock",
                  f"python3 scripts/pkg.py archrepo {arch} build/repo-{arch} {lock}{variant}{skiparg} && "
                  f"python3 scripts/pkg.py addpkg {lock} build/repo-{arch} {karch} {kpkg}")
        build(kernel, "run", f"{kbuild} scripts/kernelpkg.sh", f"scripts/kernelpkg.sh {karch} {kernel} {kpkg}")
        if fam == "x86":
            libdeps = f"{boot} build/pkg/i486/tinyhat-mountroot build/pkg/i486/tinyhat-splash build/pkg/i486/licenses"
            libdeps += " build/pkg/i486/grub-efi64" if efi64 else ""
        else:
            libdeps = "build/pkg/i486/licenses"
        build(licstamp, "run", f"{lock} {libdeps} build/sources.list scripts/mklicenses.py {kbuild}",
              f"python3 scripts/mklicenses.py {lock} {lic} {arch} {arch} && touch {licstamp}", f"licenses ({name})")
        build(f"build/platform-{name}.toml", "check", "distro.toml scripts/distro.py",
              f"python3 scripts/distro.py view platform-{name} build/platform-{name}.toml")
        build(base, "run", f"build/.buildroot-x86_64 scripts/x86_64-tool.sh build/image.toml build/theme.toml "
              f"build/platform-{name}.toml {ROOTFS_TOOLS} {lock}", f"$mkrootfs base {rootfs} {rootimg} {lock} {lic} && touch {base}",
              f"root file system ({name})")
        incompat = ""
        if arch in ("x86_64", "x86_64_v3", "aarch64"):
            incompat = f" build/arch-incompatible-{name}.txt"
            if name in arm:
                build(incompat[1:], "run", "build/arch-incompatible-aarch64-common.txt",
                      f"cp -f build/arch-incompatible-aarch64-common.txt {incompat[1:]}")
            else:
                build(incompat[1:], "run", f"{lock} scripts/abicheck.sh scripts/pkg.py",
                      f"scripts/abicheck.sh {arch} --list {incompat[1:]} --lock {lock}", f"Arch compatibility ({name})")
        build(rootimg, "bytime" if fam == "arm" else "run", f"{base} build/compression.mode build/version build/theme.toml "
              f"{ROOT_CHECKS} {licstamp}{incompat}", f"$mkrootfs finalize {rootfs} {rootimg} {lock} {lic}")
        if fam == "x86":
            deps = (f"{kernel} build/initramfs.img {rootimg} build/theme.toml config/grub.cfg config/grub-early.cfg "
                    f"scripts/mkimg.sh scripts/mkreleasecpio.sh scripts/mkbootfat.sh scripts/mkdisk.sh scripts/mkgrubtheme.py scripts/mbr.py "
                    f"scripts/xfsnormalize.py {boot} "
                    "build/.buildroot-x86_64 build/pkg/x86_64/mtools build/version")
            if p.get("vga"):
                deps += " build/pkg/i486/burnfont"
            if efi64:
                deps += " build/pkg/i486/grub-efi64 build/pkg/i486/sbsigntools vendor/shim/shim-x64-16.1-10.x86_64.rpm $sb_keys/tinyhat.cer"
            cmd = (f"TINYHAT_VERSION=\"$version\" TINYHAT_ARCH={name} scripts/mkimg.sh {img}.img {kernel} build/initramfs.img {rootimg}"
                   + (" efi64 $sb_keys" if efi64 else ""))
        elif "rpi" in p["boot"]:
            deps = (f"{kernel} build/initramfs-aarch64.img {rootimg} build/.buildroot-x86_64 "
                    "build/pkg/x86_64/mtools build/pkg/i486/tinyhat-freedos build/version scripts/mkimg-rpi.sh scripts/mkreleasecpio.sh "
                    "scripts/mkbootfat.sh scripts/mkdisk.sh scripts/xfsnormalize.py config/rpi/config.txt config/rpi/config-gpi1.txt config/rpi/cmdline.txt")
            cmd = f"TINYHAT_VERSION=\"$version\" TINYHAT_ARCH={name} scripts/mkimg-rpi.sh {img}.img build/initramfs-aarch64.img {rootimg} {kernel}"
        elif "rockchip" in p["boot"]:
            deps = (f"{kernel} build/initramfs-aarch64.img {rootimg} build/.buildroot-x86_64 "
                    f"build/pkg/x86_64/mtools build/pkg/aarch64/u-boot-rk3326 build/version build/platform-{name}.toml scripts/mkimg-rockchip.sh scripts/mkreleasecpio.sh "
                    f"scripts/mkbootfat.sh scripts/mkdisk.sh scripts/xfsnormalize.py config/rockchip/extlinux.conf")
            cmd = f"TINYHAT_VERSION=\"$version\" TINYHAT_ARCH={name} scripts/mkimg-rockchip.sh {img}.img build/initramfs-aarch64.img {rootimg} {kernel}"
        else:
            deps = (f"{kernel} build/initramfs-aarch64.img {rootimg} build/.buildroot-aarch64 "
                    "build/.buildroot-x86_64 build/pkg/x86_64/mtools build/pkg/aarch64/grub "
                    "build/pkg/aarch64/kbd build/pkg/i486/tinyhat-freedos build/version scripts/mkimg-aarch64.sh scripts/mkreleasecpio.sh "
                    "scripts/mkbootfat.sh scripts/mkdisk.sh scripts/xfsnormalize.py scripts/mkgrubtheme.py config/grub.cfg "
                    "config/grub-early.cfg")
            cmd = f"TINYHAT_VERSION=\"$version\" TINYHAT_ARCH={name} scripts/mkimg-aarch64.sh {img}.img build/initramfs-aarch64.img {rootimg} {kernel}"
        build(f"{img}.img", "run", deps, f"{cmd} && ls -l {img}.img")
        if "iso" in p["formats"]:
            build(f"{img}.iso", "run", f"{img}.img scripts/mkiso.sh scripts/x86_64-tool.sh config/grub.cfg "
                  "config/grub-early.cfg", f"scripts/mkiso.sh {img}.img {img}.iso")
        if "ova" in p["formats"]:
            ostype = "ArchLinux_64" if arch.startswith("x86_64") else "ArchLinux"
            build(f"{img}.ova", "run", f"{img}.img scripts/mkova.sh scripts/x86_64-tool.sh build/.buildroot-x86_64",
                  f"scripts/mkova.sh {img}.img {img}.ova {ostype} $version $disk_size && ls -l {img}.ova")
    if "i686" in ready:
        build("build/test-usb.img", "run", "build/tinyhat-i686.img",
              "cp --sparse=always build/tinyhat-i686.img build/test-usb.img && truncate -s 4G build/test-usb.img")
    return "\n".join(out)


def keys_for(sel):
    return sorted({stamp("i486", p["base"]) for p in sel})


def cmd_mk():
    infos = load()
    by_base = {i["base"]: i for i in infos}
    full = package_index(infos)
    base_of = {n: info["base"] for n, info in full.pkgs.items()}
    prefs = distro.providers()
    idx = indexes(infos)
    env = buildroot_index(infos)
    HOST_PACKAGES.update(host_packages())
    ENV_VERSIONS["buildroot"] = {n: p["version"] for n, p in env.pkgs.items()}
    versions = {"local": {n: i["version"] for i in infos for n in i["pkgnames"]}, "env": ENV_VERSIONS["buildroot"]}
    i486_keys, tinyhat = [], []

    targets, lprefs, skip = pkg.list_config("image")
    plats32 = {n: p for n, p in distro.section("platform").items() if p["build_env"] == "i486"}
    rootfs = {}
    for n, p in plats32.items():
        plat_targets, plat_prefs, plat_skip = pkg.list_config(p["packages"])
        rootfs[n] = pkg.resolve_targets(plat_targets, idx, "i486", plat_prefs, plat_skip)
    image = {p["name"] for sel in rootfs.values() for p in sel}
    # The i486 packages that "make cross" builds (the Orbiton image, the boot medium and the build environment) are
    # not built again: the i486 build of such a package directory is its cross build (fromcross)
    cross_built = cross_bases(by_base, cross_roots())[1]
    cross_names = {n for b in cross_built for n in by_base[b]["pkgnames"]}

    NAME_BASE["i486"] = name_bases(infos)
    i486_plans = {}
    shells = {full.resolve(n) for n in distro.section("buildroot").get("provided", [])} - {None}
    for info in infos:
        arches = base_arches(info)
        if not arches & {"i486", "any"}:
            continue
        own = set(info["pkgnames"])
        if info["origin"] == "tinyhat":
            tinyhat += info["pkgnames"]
        if info["base"] in cross_built:
            target = stamp("i486", info["base"])
            i486_keys.append(target)
            BUILDS[target] = {"kind": "i486", "base": info["base"], "name": f"i486-{info['base']}", "mode": "cross",
                              "deps": [stamp("cross", info["base"])]}
            continue
        hard, soft = auto_local(info, env, idx, prefs, versions, cross_names, image)
        # The shell that runs the builds and the build tools of [buildroot] provided are the build environment's
        # (scripts/mkbuildroot.sh), never a dependency
        deps = [d for d in exact_local(hard, full, shells) if d not in own]
        soft = [d for d in exact_local(soft, full, shells) if d not in own and d not in deps]
        i486_plans[info["base"]] = (info, deps, soft)
    prune_declared(i486_plans, full)
    prune_runtime(i486_plans, base_of, idx, prefs)
    prune_env(i486_plans, base_of, set(env.pkgs))
    prune_soft(i486_plans, base_of)
    # A dependency cycle among package directories that no image needs is not broken: they are left out
    image_bases = {p["base"] for sel in rootfs.values() for p in sel}
    boot_first, dep_kind, unwanted = native_cycles(i486_plans, base_of, full, needed_package_dirs(infos, image_bases))
    if unwanted:
        print(f"build_planner.py: leaving out {' '.join(sorted(unwanted))}: a dependency cycle that no image needs",
              file=sys.stderr)
        for b in unwanted:
            del i486_plans[b]

    final = {}
    for info, deps, soft in i486_plans.values():
        deps = deps + soft
        b = info["base"]
        final[b] = deps
        if b in boot_first:
            # The first build in a dependency cycle, without what is built after it
            early = [d for d in deps if base_of[d] not in boot_first[b]]
            rule(stamp("i486-boot", b), info, [stamp(dep_kind.get((b, base_of[d]), "i486"), base_of[d]) for d in early],
                 [info["dir"]] + [f"i486/{d}" for d in early], f"i486-boot-{b}")
        args = [info["dir"]] + [f"i486/{d}" for d in deps]
        prereqs = [stamp(dep_kind.get((b, base_of[d]), "i486"), base_of[d]) for d in deps]
        target = stamp("i486", info["base"])
        i486_keys.append(target)
        rule(target, info, prereqs, args, f"i486-{info['base']}")

    # The i686 packages (SSE2) of the i686 image: each one built in the 32-bit build environment with the i486 builds
    # of what it needs, which have the same ABI
    i686_keys, i686_built = [], set()
    sse_bases = {p["base"] for n, sel in rootfs.items() if plats32[n]["arch"] == "i686" for p in sel} | {p["kernel"] for p in distro.section("platform").values()
                                                    if p["arch"] == "i686"}
    for b in sorted(sse_bases):
        info = by_base.get(b)
        if info is None or "i686" not in base_arches(info):
            continue
        if b in final:
            deps = list(final[b])
        else:
            hard, soft = auto_local(info, env, idx, prefs, versions, cross_names, image)
            deps = [d for d in exact_local(hard + soft, full, shells) if d not in info["pkgnames"]]
        extra = [d for d in info["makedepends_by_arch"]["i686"] if d not in info["makedepends_by_arch"]["i486"]]
        deps += [d for d in exact_local(extra, full, shells) if d not in deps and d not in info["pkgnames"]]
        missing = [d for d in deps if stamp("i486", base_of[d]) not in BUILDS]
        if missing:
            sys.exit(f"build_planner.py: the i686 build of {b} needs {' '.join(missing)}, which no i486 build makes")
        target = stamp("i686", b)
        i686_keys.append(target)
        i686_built.add(b)
        rule(target, info, [stamp("i486", base_of[d]) for d in deps],
             ["--arch", "i686", info["dir"]] + [f"i486/{d}" for d in deps], f"i686-{b}")

    x86_64_keys = arch_rules("x86_64", by_base, prefs)
    x86_64_v3_keys = arch_rules("x86_64_v3", by_base, prefs)
    aarch64_keys = cross_rules(by_base, aarch64_roots(), "aarch64")
    cross_keys = cross_rules(by_base, cross_roots())
    rootfs = {f"rootfs-{n}": sorted({stamp("i686" if p["base"] in i686_built else "i486", p["base"]) for p in sel})
              if plats32[n]["arch"] == "i686" else keys_for(sel) for n, sel in rootfs.items()}
    share_any(by_base)
    groups = drop_unbuildable({"i486": i486_keys, "i686": i686_keys, "aarch64": aarch64_keys, "x86_64": x86_64_keys,
                               "x86_64_v3": x86_64_v3_keys, "cross": cross_keys, **rootfs})
    images = images_ninja(groups)
    # used: the 32-bit package directories that the root file systems and the image steps use, with what builds them;
    # needed: those and everything the TINYBUILDs of the images depend on, for every architecture (for autoupdate.py)
    used = needed_bases([k for keys in rootfs.values() for k in keys] + re.findall(r"build/pkg/((?:i486|i686)/[^\s|:]+)", images))
    need = needed_package_dirs(infos, used)
    if unwanted & need:
        sys.exit(f"build_planner.py: the images need {' '.join(sorted(unwanted & need))}, a dependency cycle with no "
                 f"bootstrap_without to break it")
    groups["packages"] = [k for k in groups["i486"] + groups["i686"] if k.split("/", 1)[1] in need]
    write_plan(groups, {"tinyhat_pkgs": sorted(tinyhat), "needed": sorted(need), "used": sorted(used)})
    distro.write_if_changed(IMAGES_NINJA, images)
    built = {k.split("/", 1)[1] for k in groups["packages"]}
    unmet = {b: sorted(d) for b, d in sorted(UNMET.items()) if b in built}
    report = os.path.join(TOP, "build", "log", "unmet-deps.txt")
    os.makedirs(os.path.dirname(report), exist_ok=True)
    distro.write_if_changed(report, "".join(f"{b}: {' '.join(d)}\n" for b, d in unmet.items()))
    if unmet:
        sys.exit(f"build_planner.py: {len(unmet)} package directories declare dependencies that the 32-bit builds do not "
                 f"get (nothing in the build environment, our builds or host_tools has them), see {report}: add what "
                 f"is needed to [buildroot] in distro.toml or as a package, and name what a build can do without in "
                 f"its TINYBUILD (makedepends_optional = NAME...)")


def arch_rules(arch, by_base, prefs):
    """Rules for the package directories that "make lock-ARCH" decided to build for another architecture ([build-ARCH] in
    distro.lock). Each one gets the other packages built for that architecture that it needs. An architecture in
    pkg.LIKE (x86_64_v3) builds only the package directories marked for it in distro.toml (x86_64_v3 = true), against
    the builds of the one it is like for the rest."""
    like = pkg.LIKE.get(arch, arch)
    own_bases = pkg.like_bases(arch)
    built = [by_base[b] for b in sorted(distro.lock().get(f"build-{like}", {}))
             if b in by_base and b not in pkg.NOT_LIKE.get(arch, ())]
    here = package_index(built, arches=())
    names = here.pkgs
    plans = {}
    for info in built:
        own = set(info["pkgnames"])
        plans[info["base"]] = (here.closure(all_deps(info, like), runtime_deps(here), own),
                               here.closure(info["makedepends_by_arch"][like], runtime_deps(here), own))
    graph = {b: {names[d]["base"] for d in deps} - {b} for b, (deps, _) in plans.items()}
    for comp in sccs(graph):
        for b in comp if len(comp) > 1 else ():
            deps, make = plans[b]
            plans[b] = ([d for d in deps if names[d]["base"] not in comp or d in make], make)
    in_env = set(distro.lock().get(f"buildroot-{like}", {}))
    provided = set(distro.section("buildroot").get("provided", []))
    env = in_env | {n for n in names if n in provided or set(names[n]["provides"].get(n, [])) & provided}
    env |= {n for n in names if "tinyhat-replaceable" in names[n]["groups"].get(n, [])
            and set(names[n]["provides"].get(n, [])) & in_env}
    env -= set(distro.section("buildroot").get("prefer_built", []))
    plans = {b: ([d for d in deps if d not in env], make) for b, (deps, make) in plans.items()}
    stamps = []
    NAME_BASE[arch] = name_bases(built)
    for info in built:
        if own_bases is not None and info["base"] not in own_bases:
            continue
        deps = plans[info["base"]][0]
        target = stamp(arch, info["base"])
        stamps.append(target)
        on = {d: arch if own_bases is None or names[d]["base"] in own_bases else like for d in deps}
        rule(target, info, [stamp(on[d], names[d]["base"]) for d in deps],
             ["--arch", arch, info["dir"]] + [f"{on[d]}/{d}" for d in deps], f"{arch}-{info['base']}", f"buildroot-{like}")
    return stamps


def needed_bases(roots):
    """The 32-bit package directories that ROOTS (keys of builds: those of the root file systems and the image steps)
    need, with the builds it takes to build them."""
    deps = {}
    for key, b in BUILDS.items():
        if b["kind"] in ("i486", "i686"):
            deps.setdefault(b["base"], set()).update(d.split("/", 1)[1] for d in b["deps"])
    need, todo = set(), list({k.split("/", 1)[1] for k in roots})
    while todo:
        b = todo.pop()
        if b not in need:
            need.add(b)
            todo += deps.get(b, ())
    return need


def needed_package_dirs(infos, bases):
    """The package directories needed for the images: BASES (the ones the images use) and the aarch64
    and x86_64 builds, and everything their TINYBUILDs depend on, at build time or at run time, whether or not that
    ends up built here."""
    full = package_index(infos)
    by_base = {i["base"]: i for i in infos}
    need = set(bases) | set(distro.lock().get("build-aarch64", {})) | set(distro.lock().get("build-x86_64", {}))
    todo = [b for b in need if b in by_base]
    while todo:
        info = by_base[todo.pop()]
        for dep in all_deps(info):
            name = full.resolve(dep)
            base = full.pkgs[name]["base"] if name else None
            if base is not None and base not in need:
                need.add(base)
                todo.append(base)
    return need


def builds_against(files):
    """Whether a package with FILES is something to build against (headers, pkg-config or CMake files, libraries). A
    pkg-config file in usr/share/pkgconfig is built against (directories and data, like systemd's or
    wayland-protocols'), unless it is named after one of the package's programs (scdoc.pc for usr/bin/scdoc only finds
    the program)."""
    programs = {m.group(1) for m in map(PROGRAM_FILE.match, files) if m}
    data_pc = {m.group(1) for m in map(DATA_PC_FILE.match, files) if m}
    return any(LIBRARY_FILE.match(f) for f in files) or bool(data_pc - programs)


def cmd_toolpkgs():
    """Lock (toolpkgs in distro.lock) the packages that our TINYBUILDs name that are build tools, nothing to build
    against, by Arch Linux's file lists (is_library)."""
    dbnames, tools, tool_provides = set(), set(), set()
    for e in arch_files():
        dbnames.add(e["NAME"][0])
        if not builds_against(e.get("FILES", [])):
            tools.add(e["NAME"][0])
            tool_provides.update(pkg.strip_ver(pv) for pv in e.get("PROVIDES", []))
    infos = load()
    named = {n for info in infos for n in info["pkgnames"] + all_deps(info)}
    named |= {pv for info in infos for pvs in info["provides"].values() for pv in pvs}
    tools |= tool_provides - dbnames
    distro.write_lock(toolpkgs=sorted(tools & named))


def cmd_lock_arch(arch, check=False):
    """Lock what the image for another architecture ([image-ARCH] in distro.toml) builds, and its build environment.

    The image is [image] with the packages in remove left out and the ones in add added, all built from our TINYBUILDs
    for ARCH, like the i686 image. Only the build environment comes prebuilt (pkg.ARCH_SOURCES). Writes the package
    directories to build ([build-ARCH]) and the prebuilt build environment ([buildroot-ARCH]) to distro.lock."""
    section = f"image-{arch}"
    targets, prefs, skip = pkg.list_config(section)
    dbidx = pkg.arch_db(arch)
    infos = load()
    by_base = {i["base"]: i for i in infos}
    own = pkg.Index.new()
    for info in infos:
        for name in info["pkgnames"]:
            if set(info["arch"][name]) & {arch, "i686", "any"}:
                own.add(name, {"name": name, "arch": arch, "base": info["base"], "origin": info["origin"],
                               "depends": info["depends_by_arch"][arch][name]}, info["provides"][name])
    missing = [t for t in targets if own.resolve(t, prefs) is None]
    if missing:
        sys.exit(f"build_planner.py: {section}: no TINYBUILD makes {' '.join(missing)}")
    sel = pkg.resolve_targets(targets, {arch: own}, arch, prefs, skip)
    prefs = {k: v for k, v in prefs.items() if k not in dbidx.pkgs}

    built = {}
    # The x86_64 build environment builds the i486 and aarch64 packages too, with the cross toolchains (cross_rules)
    if arch == "x86_64":
        built["i486-cross"] = []
        built["aarch64-cross"] = []
    for p in sel:
        built.setdefault(p["base"], []).append(p["name"])
    for b in distro.section(section).get("boot", []):
        built.setdefault(b, [])
    tools = package_index(infos, arches=(arch, "any"))

    def build_tools(deps):
        """Build for this architecture what DEPS need that is not available prebuilt; the package directories that
        are added."""
        added = []
        for dep in deps:
            name = tools.resolve(dep) if dbidx.resolve(dep, prefs) is None else None
            if name is not None and tools.pkgs[name]["base"] not in built:
                info = tools.pkgs[name]
                built[info["base"]] = [n for n in info["pkgnames"] if set(info["arch"][n]) & {arch, "any"}]
                added.append(info["base"])
        return added

    todo = [b for b in built if b in by_base]
    # The tools that the i486 cross builds run (like metatar and mtools), when no prebuilt package has them
    host = cross_tools(by_base) if arch == "x86_64" else []
    todo += build_tools(host)
    if arch == "x86_64":
        _, wanted = cross_bases(by_base, aarch64_roots(), "aarch64")
        for b in sorted(wanted | {"licenses"}):
            info = by_base[b]
            if b not in built and info["pkgnames"] and all(info["arch"][n] == ["any"] for n in info["pkgnames"]):
                built[b] = list(info["pkgnames"])
                todo.append(b)
    while todo:
        todo += build_tools(all_deps(by_base[todo.pop()], arch))
    built = {b: sorted(names) for b, names in sorted(built.items())}
    buildroot = arch_buildroot(arch, [by_base[b] for b in built], dbidx, prefs, host)
    sections = {f"buildroot-{arch}": buildroot, f"build-{arch}": built}
    if arch == "x86_64":
        sections["host-x86_64"] = host_facts(buildroot, dbidx)
    if check:
        stale = [s for s, v in sections.items() if distro.lock().get(s, {}) != v]
        if stale:
            sys.exit(f"build_planner.py: distro.lock {' '.join(f'[{s}]' for s in stale)} no longer matches the TINYBUILDs "
                     f"and distro.toml, run \"make lock-{arch}\"")
        return
    distro.write_lock(**sections)
    pkg.prune(arch)
    print(f"build_planner.py: {section}: {len(built)} package directories to build: " + " ".join(built), file=sys.stderr)
    print(f"build_planner.py: buildroot-{arch}: {len(buildroot)} prebuilt packages locked", file=sys.stderr)


def arch_buildroot(arch, built, db, prefs, tools=()):
    """The prebuilt packages of the build environment for another architecture: the [buildroot] packages,
    makepkg and everything the packages built for that architecture need, except what those packages are."""
    own = {n for info in built for n in info["pkgnames"]}
    own |= {pv for info in built for n in info["pkgnames"] for pv in info["provides"][n]}
    br = distro.section("buildroot")
    skip = set(br.get("skip", []))
    wanted = list(ENV_BASE) + list(br.get("packages", [])) + list(distro.section(f"image-{arch}").get("buildroot", []))
    always = set(wanted) | set(tools)
    for info in built:
        wanted += [d for d in all_deps(info, arch) if d not in wanted]
    # And what the i486 cross builds run (cross_tools)
    wanted += [d for d in tools if d not in wanted]
    targets = list(RUNS_BUILDS)
    for dep in wanted:
        if (dep in own and dep not in always) or dep in skip or dep.startswith("lib32-") or dep in targets:
            continue
        if db.resolve(dep, prefs) is None:
            print(f"build_planner.py: buildroot-{arch}: {dep} is not available prebuilt, leaving it out", file=sys.stderr)
            continue
        targets.append(dep)
    sel = pkg.resolve_targets(targets, {arch: db}, arch, prefs, skip)
    return {p["name"]: {"repo": p["repo"], "version": p["version"], "file": p["filename"], "sha256": p["sha256"]}
            for p in sel}


def build_version(info, name):
    """The full version (epoch:pkgver-pkgrel) that a TINYBUILD gives a package."""
    epoch, _, ver = info["version"].partition(":")
    v = f"{ver}-{info['release']}"
    return v if epoch == "0" else f"{epoch}:{v}"


def cmd_pkgfile(repodir, arch, name):
    """The package file that our TINYBUILD builds for NAME, in the version it gives."""
    infos = load()
    by_base = {i["base"]: i for i in infos}
    idx = package_index(infos)
    pname = idx.resolve(name)
    if pname is None:
        sys.exit(f"build_planner.py: no TINYBUILD makes {name}")
    info = by_base[idx.pkgs[pname]["base"]]
    parch = "any" if "any" in info["arch"][pname] else arch
    path = os.path.join(repodir, f"{pname}-{build_version(info, pname)}-{parch}.pkg.tar.zst")
    if not os.path.exists(path):
        sys.exit(f"build_planner.py: {os.path.basename(path)} is not built yet (packages/{info['base']})")
    print(path)


def toolchain_provided(idx, arch="i486"):
    """The packages that a cross build does not get from our builds: shells (the build environment has its own) and
    gcc's packages (the cross toolchain has the compiler and its run-time libraries, libgcc, libstdc++...). For
    aarch64 also glibc's and the kernel headers' (the aarch64-cross sysroot has them; i486 builds use our own)."""
    shells = {idx.resolve(n) for n in ("bash", "sh")} - {None}
    bases = ("gcc",) if arch == "i486" else ("gcc", "glibc", "linux-api-headers")
    return lambda name: name in shells or idx.pkgs[name]["base"] in bases


def cmd_pkgfiles(repodir, arch, names, without=(), image=False):
    """The package files that our TINYBUILDs build for NAMES and everything they need at run time, the versions
    that they give, never a prebuilt package: for the sysroot of scripts/buildpackage.sh --cross, where shells and
    gcc's run-time libraries come along only when named (toolchain_provided), or with IMAGE for a root file system
    (scripts/mkimg-orbiton.sh), which has no toolchain and gets all of them. Packages of the package directories in
    WITHOUT are left out, for the first build of a package in a dependency cycle. For a sysroot, a dependency of a
    dependency that is not built yet is left out too: the plan builds every other one first, so it is one that a
    dependency cycle needs only at run time (like mesa for libglvnd)."""
    infos = load()
    by_base = {i["base"]: i for i in infos}
    idx = package_index(infos)
    provided = (lambda name: False) if image else toolchain_provided(idx, arch)
    seen, todo, out = set(), [(n, True) for n in names], []
    while todo:
        dep, named = todo.pop()
        name = idx.resolve(dep)
        if name is None:
            sys.exit(f"build_planner.py: no TINYBUILD makes {dep}")
        if name in seen or idx.pkgs[name]["base"] in without or (not named and provided(name)):
            continue
        seen.add(name)
        info = by_base[idx.pkgs[name]["base"]]
        ver = build_version(info, name)
        parch = "any" if "any" in info["arch"][name] else arch
        path = os.path.join(repodir, f"{name}-{ver}-{parch}.pkg.tar.zst")
        if not os.path.exists(path):
            if not image and not named:
                continue
            sys.exit(f"build_planner.py: {os.path.basename(path)} is not built yet (packages/{info['base']})")
        out.append(path)
        todo += [(d, False) for d in info["depends"].get(name, [])]
    print("\n".join(sorted(out)))


def cross_bases(by_base, roots, arch="i486"):
    """The package index of all TINYBUILDs, and the package directories that ROOTS need for i486 (cross_rules)."""
    idx = package_index(list(by_base.values()), ("i486", "any") + ((arch,) if arch != "i486" else ()))
    need, todo = set(), list(roots)
    while todo:
        name = idx.resolve(todo.pop())
        if name is None or name in need:
            continue
        need.add(name)
        info = by_base[idx.pkgs[name]["base"]]
        todo += info["makedepends_host"]
        if arch != "i486":
            todo += [d for d in info["makedepends"] if d not in info["makedepends_build"] and is_library(d, idx)]
        for split, deps in info["depends_by_arch"][arch].items():
            todo += deps + [split]
    return idx, {idx.pkgs[n]["base"] for n in need}


def aarch64_roots():
    """What the aarch64 cross builds are for: the packages of the package directories in [build-aarch64], and the
    package directories there without image packages (like linux-tinyhat and grub, which the Makefile uses)."""
    return sorted({n for base, names in distro.lock().get("build-aarch64", {}).items() for n in (names or [base])})


def cross_roots():
    """What the i486 cross builds are for: [image-orbiton] packages (its root file system) and boot (the boot medium),
    and [buildroot] i486 (the 32-bit build environment, scripts/mkbuildroot.sh), where everything else is built."""
    conf = distro.section("image-orbiton")
    return conf.get("packages", []) + conf.get("boot", []) + distro.section("buildroot").get("i486", [])


def cross_tools(by_base):
    """What the cross builds of [image-orbiton] run during the build, from the x86_64 build environment: their
    makedepends, without the libraries they are built against (makedepends_host)."""
    _, bases = cross_bases(by_base, cross_roots())
    _, more = cross_bases(by_base, aarch64_roots(), "aarch64")
    bases = bases | more
    out = []
    for b in sorted(bases):
        info = by_base[b]
        out += [d for d in info["makedepends"] if d not in info["makedepends_host"] and d not in out]
    return out


LIBRARY_FILE = re.compile(r"usr/(include/|lib/pkgconfig/|lib/cmake/|lib/lib[^/]*\.(so|a)($|\.))")
DATA_PC_FILE = re.compile(r"usr/share/pkgconfig/([^/]+)\.pc$")
PROGRAM_FILE = re.compile(r"usr/bin/([^/]+)$")


def is_library(name, idx):
    """Whether package NAME is something to build against, by the Arch Linux packages that distro.lock (toolpkgs)
    knows to be build tools; build tools run from the x86_64 build environment instead. Unknown packages count as
    libraries."""
    tools = set(distro.lock().get("toolpkgs", []))
    return (idx.resolve(name) or name) not in tools and name not in tools


def cross_rules(by_base, roots, arch="i486"):
    """Rules for the i486 packages that ROOTS ([image-orbiton] packages) need, built in the x86_64 build environment
    with the i486-cross toolchain (scripts/buildpackage.sh --cross), from our TINYBUILDs only.

    A package directory builds all its packages, so what any of them needs at run time is needed too, and so are the
    libraries it is built against (makedepends_host); build tools come from the x86_64 build environment. What a
    cross build gets from our builds: the packages of the set that its TINYBUILD names, without the ones that the
    toolchain provides (toolchain_provided). A dependency cycle (like util-linux and systemd) is broken where a TINYBUILD
    says that its build can do without a dependency (bootstrap_without): that package directory is built twice, first
    without the package directories of the cycle that are not built yet ($(B)/pkg/cross-boot/BASE), then with
    everything ($(B)/pkg/cross/BASE)."""
    idx, bases = cross_bases(by_base, roots, arch)
    provided = toolchain_provided(idx, arch)
    deps, graph, soft, declared = {}, {}, {}, {}
    for b in bases:
        # Not makedepends_build: those run during the build, and come from the x86_64 build environment
        info = by_base[b]
        if arch == "i486":
            wanted = [d for d in all_deps(info) if d not in info["makedepends_build"]]
            make = set()
        else:
            # Other architectures build against the libraries among the makedepends; the rest are tools from the x86_64
            # build environment, and what is only needed at run time can come later in a cycle
            libs = [d for d in info["makedepends"] if d not in info["makedepends_build"]
                    and (d in info["makedepends_host"] or is_library(d, idx))]
            wanted = libs + [d for n in info["pkgnames"] for d in info["depends_by_arch"][arch].get(n, [])]
            make = {idx.resolve(d) for d in libs} - {None}
        names = {idx.resolve(d) for d in wanted} - {None}
        deps[b] = sorted(n for n in names if idx.pkgs[n]["base"] in bases and idx.pkgs[n]["base"] != b and not provided(n))
        graph[b] = {idx.pkgs[n]["base"] for n in deps[b]}
        without = {idx.resolve(w) for w in by_base[b]["bootstrap_without"]}
        declared[b] = {d for d in graph[b] if all(n in without for n in deps[b] if idx.pkgs[n]["base"] == d)}
        if arch != "i486":
            without |= {n for n in deps[b] if n not in make}
        soft[b] = {d for d in graph[b] if all(n in without for n in deps[b] if idx.pkgs[n]["base"] == d)}
    # Build order: what is ready first; in a cycle, a package directory that can do without the rest, preferably one
    # whose TINYBUILD says so (bootstrap_without), else one that only needs the rest at run time
    order, built, left = [], set(), set(bases)
    while left:
        ready = sorted(b for b in left if graph[b] <= built)
        if not ready:
            cyclic = {b for comp in sccs({b: graph[b] & left for b in left}) if len(comp) > 1 for b in comp}
            ready = sorted(b for b in cyclic if graph[b] - built <= declared[b])[:1]
        if not ready:
            def missing_libs(b):
                return sum(1 for n in deps[b] if idx.pkgs[n]["base"] in graph[b] - built and is_library(n, idx))
            ready = sorted((b for b in cyclic if graph[b] - built <= soft[b]), key=lambda b: (missing_libs(b), b))[:1]
        if not ready:
            cycle = sorted(b for b in left if graph[b] & left)
            sys.exit("build_planner.py: dependency cycle with no bootstrap_without to break it: " + " ".join(cycle))
        for b in ready:
            order.append(b)
            built.add(b)
            left.discard(b)
    pos = {b: i for i, b in enumerate(order)}
    boot = {b for b in bases if any(pos[d] > pos[b] for d in graph[b])}
    # Build tools that we build for x86_64 ([build-x86_64]) and that the x86_64 build environment has no prebuilt copy
    # of (like mtools and metatar): a cross build gets those it names as x86_64 packages, and the i486-cross toolchain
    in_env = {p["name"] for p in distro.locked("buildroot-x86_64")}
    x86_names = {n: b["base"] for k, b in BUILDS.items() if b["kind"] == "x86_64" for n in by_base[b["base"]]["pkgnames"]
                 if n not in in_env}
    main, early = ("cross", "cross-boot") if arch == "i486" else (arch, f"{arch}-boot")
    # Package directories with only arch=any packages that a native plan builds: their packages are the same files
    native = {}
    for nb in BUILDS.values():
        if nb["kind"] in ("i486", "x86_64") and native.get(nb["base"]) != "x86_64":
            native[nb["base"]] = nb["kind"]
    shared = {b: native[b] for b in bases if b in native
              and all("any" in by_base[b]["arch"][n] for n in by_base[b]["pkgnames"])}
    if arch == "i486":
        shared = {}

    def kind_of(d, b):
        if d in shared:
            return (shared[d], d)
        return (early if d in boot and pos[d] < pos[b] else main, d)
    # Each build: (target, package directory, i486 packages, the stamps of the package directories that build them)
    builds = []
    for b in order:
        if b in shared:
            continue
        if b in boot:
            later = {d for d in graph[b] if pos[d] > pos[b]}
            first = [n for n in deps[b] if idx.pkgs[n]["base"] not in later]
            builds.append(((early, b), b, first, [(shared[d], d) if d in shared else (early if d in boot else main, d)
                                                  for d in sorted({idx.pkgs[n]["base"] for n in first})]))
        pre = [kind_of(d, b) for d in sorted(graph[b])]
        builds.append(((main, b), b, deps[b], pre + ([(early, b)] if b in boot else [])))
    # The package directories that are surely built before each build (its prerequisites, transitively)
    prereqs = {t: p for t, _, _, p in builds}
    done = {}

    def before(t):
        if t not in done:
            done[t] = set()
            for p in prereqs.get(t, []):
                done[t] |= {p[1]} | before(p)
        return done[t]

    cycle_of = {b: comp for comp in sccs(graph) for b in comp}
    stamps = []
    for target, b, names, pre in builds:
        info = by_base[b]
        names_here = [d for d in info["makedepends"] if d not in info["makedepends_host"]]
        host = [f"{arch}-cross"] + sorted({n for n in names_here if n in x86_names} - {f"{arch}-cross"})
        host_args = [f"x86_64/{t}" for t in host]
        host_pre = sorted({stamp("x86_64", x86_names[t]) for t in host if t in x86_names})
        # Tool versions for the build tools only: the i486 dependencies are builds of their own
        tool_info = dict(info, depends={}, makedepends=[d for d in info["makedepends"] if d not in info["makedepends_host"]])
        # Leave out the package directories of the cycle that are not surely built yet: what the packages here need
        # at run time can lead to them (pam, built first without systemd, still names systemd-libs)
        without = sorted(cycle_of[b] - before(target) - {b})
        args = ["--cross"] + (["--arch", arch] if arch != "i486" else []) + \
            (["--without", ",".join(without)] if without else []) + [info["dir"]]
        kind = target[0]
        if kind == main:
            stamps.append(stamp(*target))
        rule(stamp(*target), tool_info, host_pre + [stamp(*p) for p in pre],
             args + host_args + [f"{arch}/{n}" for n in names], f"{kind}-{b}", "buildroot-x86_64")
    return stamps + sorted(stamp(k, b) for b, k in shared.items())


def provided_bases():
    """The package directories of [buildroot] provided: the build environment has those tools from /host."""
    infos = load()
    idx = package_index(infos)
    names = {idx.resolve(n) for n in distro.section("buildroot").get("provided", [])} - {None}
    return sorted({idx.pkgs[n]["base"] for n in names})


def cmd_query(what):
    """Facts of build/plan.json for shell scripts, one per line: tinyhat-pkgs (the packages of Tiny Hat's own
    TINYBUILDs), built-pkgnames (the packages of the i486 package directories that are built),
    needed (the package directories the images need), provided-bases (what [buildroot] provided names)."""
    p = distro.plan()
    if p is None:
        sys.exit("build_planner.py: build/plan.json is missing, run make first")
    if what == "tinyhat-pkgs":
        out = p["tinyhat_pkgs"]
    elif what == "built-pkgnames":
        by_base = {i["base"]: i for i in load()}
        out = sorted({n for b in p["builds"].values() if b["kind"] == "i486" and b["mode"] in ("built", "cross")
                      and b["base"] in by_base for n in by_base[b["base"]]["pkgnames"]})
    elif what == "needed":
        out = p["needed"]
    elif what == "provided-bases":
        out = provided_bases()
    else:
        sys.exit(f"build_planner.py: unknown query {what}")
    print("\n".join(out))


def main():
    cmd = sys.argv[1] if len(sys.argv) > 1 else "mk"
    if cmd == "mk":
        cmd_mk()
    elif cmd == "toolpkgs":
        cmd_toolpkgs()
    elif cmd == "pkgfile" and len(sys.argv) == 5:
        cmd_pkgfile(*sys.argv[2:])
    elif cmd == "pkgfiles" and len(sys.argv) > 7 and sys.argv[2:4] == ["--image", "--without"]:
        cmd_pkgfiles(sys.argv[5], sys.argv[6], sys.argv[7:], without=set(sys.argv[4].split(",")), image=True)
    elif cmd == "pkgfiles" and len(sys.argv) > 5 and sys.argv[2] == "--image":
        cmd_pkgfiles(sys.argv[3], sys.argv[4], sys.argv[5:], image=True)
    elif cmd == "pkgfiles" and len(sys.argv) > 6 and sys.argv[2] == "--without":
        cmd_pkgfiles(sys.argv[4], sys.argv[5], sys.argv[6:], without=set(sys.argv[3].split(",")))
    elif cmd == "pkgfiles" and len(sys.argv) > 4:
        cmd_pkgfiles(sys.argv[2], sys.argv[3], sys.argv[4:])
    elif cmd == "query" and len(sys.argv) == 3:
        cmd_query(sys.argv[2])
    elif cmd == "lock-arch" and len(sys.argv) in (3, 4) and sys.argv[3:] in ([], ["--check"]):
        cmd_lock_arch(sys.argv[2], sys.argv[3:] == ["--check"])
    else:
        sys.exit("usage: build_planner.py mk | toolpkgs | query tinyhat-pkgs|built-pkgnames|needed | lock-arch ARCH [--check] | pkgfile REPODIR ARCH NAME | pkgfiles [--image] [--without BASE,...] REPODIR ARCH NAME...")


if __name__ == "__main__":
    main()
