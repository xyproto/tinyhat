#!/usr/bin/env python3
import json
import os
import re
import shlex
import sys
import tomllib

TOP = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DISTRO = os.path.join(TOP, "distro.toml")
LOCK = os.path.join(TOP, "distro.lock")
SECTIONS = ["image", "image-orbiton", "image-x32", "image-aarch64", "image-x86_64", "image-i486", "buildroot", "providers", "mirrors", "arch_mirrors",
            "sources", "deny", "platform"]
FACTS = ("version",)
THEME = ("name", "hat_color", "hat_highlight_color")
TESTING = ("alias", "summary", "tests", "qemu")
TESTS = {"kvm": "KVM", "486": "an emulated 486", "emulated": "emulated"}

_cache = {}


def _load(path):
    st = os.stat(path) if os.path.exists(path) else None
    key = (path, st and st.st_mtime_ns)
    if key not in _cache:
        if st is None:
            _cache[key] = {}
        else:
            with open(path, "rb") as f:
                _cache[key] = tomllib.load(f)
    return _cache[key]


def load():
    return _load(DISTRO)


def lock():
    return _load(LOCK)


def tables():
    return {k: v for k, v in load().items() if isinstance(v, dict) and k not in SECTIONS}


def packages():
    imports, tabs = lock().get("imports", {}), tables()
    return {base: {"source": "arch", **imports.get(base, {}), **tabs.get(base, {})}
            for base in sorted(set(tabs) | set(imports))}


NVCHECKER_LINE = re.compile(r"^nvchecker = .*$", re.M)
BARE_WORD = re.compile(r"[A-Za-z0-9_.,:/@+=-]+")


def tinyshell_quote(word):
    """A key=value word for a tinyshell list, quoting the value only when it needs it."""
    if BARE_WORD.fullmatch(word):
        return word
    k, sep, v = word.partition("=")
    if sep and BARE_WORD.fullmatch(k):
        return k + "=" + shlex.quote(v)
    return shlex.quote(word)


def tinybuild_path(base):
    return os.path.join(TOP, "packages", base, "TINYBUILD")


def nvchecker(base):
    """The nvchecker settings of a package directory, from 'nvchecker = key=value...' in its TINYBUILD, or None."""
    path = tinybuild_path(base)
    if not os.path.exists(path):
        return None
    with open(path) as f:
        m = NVCHECKER_LINE.search(f.read())
    if not m:
        return None
    out = {}
    for word in shlex.split(m.group(0)[len("nvchecker = "):]):
        k, sep, v = word.partition("=")
        if sep:
            out[k] = {"true": True, "false": False}.get(v, v)
    return out or None


def nvchecker_line(table):
    items = sorted(table.items(), key=lambda kv: kv[0] != "source")
    return "nvchecker = " + " ".join(tinyshell_quote(f"{k}={str(v).lower() if isinstance(v, bool) else v}") for k, v in items)


def set_nvchecker(base, table):
    """Write the nvchecker settings into the TINYBUILD of a package directory, after its url= line."""
    path = tinybuild_path(base)
    with open(path) as f:
        text = f.read()
    line = nvchecker_line(table)
    if NVCHECKER_LINE.search(text):
        new = NVCHECKER_LINE.sub(lambda m: line, text, count=1)
    else:
        for anchor in ("url", "pkgdesc", "pkgver"):
            m = re.search(rf"^{anchor} = .*$", text, re.M)
            if m:
                break
        if not m:
            raise ValueError(f"{path}: no url = line to put the nvchecker settings after")
        new = text[:m.end()] + "\n" + line + text[m.end():]
    write_if_changed(path, new)


def nvchecker_from_toml(text):
    """The first table of an nvchecker TOML file (like Arch's .nvchecker.toml), or None."""
    tabs = [v for v in tomllib.loads(text).values() if isinstance(v, dict) and "source" in v]
    return tabs[0] if tabs else None


def plan():
    """build/plan.json, the build plan that scripts/build_planner.py mk writes, or None before the first make."""
    path = os.path.join(TOP, "build", "plan.json")
    if not os.path.exists(path):
        return None
    with open(path) as f:
        return json.load(f)


def section(name):
    return load().get(name, {})


def providers():
    return dict(section("providers"))


def unignored():
    return sorted(base for base, t in tables().items() if t.get("pacman_ignore") is False)


def skipped():
    return {base for base, t in tables().items() if t.get("skip_for_now")}


def excluded():
    return set(section("deny").get("everywhere", []))


def deny_image():
    return list(section("deny").get("image", []))


def deny_files():
    return list(section("deny").get("files", []))


def sources():
    return {name: (s["sha256"], s["url"]) for name, s in section("sources").items()}


def caps(root):
    names = {}
    out = []
    with open("/usr/include/linux/capability.h") as f:
        for line in f:
            w = line.split()
            if len(w) == 3 and w[0] == "#define" and w[1].startswith("CAP_") and w[2].isdigit():
                names[w[1].lower()] = int(w[2])
    for t in tables().values():
        for path, cs in t.get("caps", {}).items():
            if os.path.isfile(os.path.join(root, path)):
                bits = sum(1 << names[c] for c in cs.split(","))
                v = (0x02000001).to_bytes(4, "little") + (bits & 0xffffffff).to_bytes(4, "little") + bytes(4) + (bits >> 32).to_bytes(4, "little") + bytes(4)
                out.append(f"/{path} x security.capability=0x{v.hex()}")
    return out


def locked(name):
    return [dict(p, name=n) for n, p in sorted(lock().get(name, {}).items())]


def key(name):
    ok = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_"
    return name if name and all(c in ok for c in name) else json.dumps(name)


def value(v):
    if isinstance(v, bool):
        return "true" if v else "false"
    if isinstance(v, dict):
        return "{ " + ", ".join(f"{key(k)} = {value(x)}" for k, x in v.items()) + " }"
    if isinstance(v, list):
        return "[" + ", ".join(value(x) for x in v) + "]"
    return json.dumps(v, ensure_ascii=False)


def write_if_changed(path, text):
    try:
        with open(path) as f:
            if f.read() == text:
                return
    except FileNotFoundError:
        pass
    tmp = f"{path}.tmp.{os.getpid()}"
    with open(tmp, "w") as f:
        f.write(text)
    os.replace(tmp, path)
    # Writes in quick succession can keep the same mtime, so drop the cached copy explicitly
    for k in [k for k in _cache if k[0] == path]:
        del _cache[k]


def write_lock(**changes):
    data = {**lock(), **changes}
    out = []
    for name in sorted(k for k, v in data.items() if isinstance(v, list)):
        out.append(f"{name} = [\n" + "".join(f"    {value(n)},\n" for n in data[name]) + "]\n")
    for sect in sorted(k for k, v in data.items() if isinstance(v, dict)):
        if data[sect]:
            out.append(f"[{sect}]\n" + "".join(f"{key(n)} = {value(e)}\n" for n, e in sorted(data[sect].items())))
    write_if_changed(LOCK, "\n".join(out))


def lock_lines(name):
    return "".join(f"{p['repo']} {p['name']} {p['version']} {p['file']} {p['sha256']}\n" for p in locked(name))


def view(name):
    d = load()
    if name == "theme":
        return "".join(f"{k} = {value(d[k])}\n" for k in THEME if k in d)
    if name == "image":
        return f"image = {value(section('image'))}\nimage-x32 = {value(section('image-x32'))}\nproviders = {value(providers())}\n"
    if name.startswith("platform-"):
        p = section("platform")[name[len("platform-"):]]
        return "".join(f"{k} = {value(p[k])}\n" for k in sorted(p) if k not in TESTING)
    sys.exit(f"distro.py: unknown view {name}")


def platforms(kind=""):
    """The platform names: all of them, or only the x86 ones."""
    return [n for n, p in section("platform").items() if kind != "x86" or "bios" in p["boot"]]


def platform_named(name):
    plats = section("platform")
    return name if name in plats else next((n for n, p in plats.items() if p.get("alias") == name), None)


def platform_help():
    rows = [("", "", "tested with")]
    for n, p in section("platform").items():
        names = n + (f" or {p['alias']}" if p.get("alias") else "")
        what = p["label"] + (f" ({p['summary']})" if p.get("summary") else "")
        rows.append((names, what, " and ".join(TESTS[t] for t in p["tests"]) or "not tested"))
    a, b = (max(len(r[i]) for r in rows) for i in (0, 1))
    return "\n".join(f"  {r[0]:{a}}  {r[1]:{b}}  {r[2]}".rstrip() for r in rows)


def theme_env(base):
    """Shell exports of the theme for a package directory that sets theme = true in distro.toml, as TINYHAT_THEME_KEY."""
    if not tables().get(base, {}).get("theme"):
        return ""
    d = load()
    return "".join(f"export TINYHAT_THEME_{k.upper()}={shlex.quote(str(d[k]))}\n" for k in THEME if k in d)


def main():
    cmd, args = (sys.argv[1], sys.argv[2:]) if len(sys.argv) > 1 else ("", [])
    if cmd == "view":
        write_if_changed(args[1], view(args[0]))
    elif cmd == "lockfile":
        write_if_changed(args[1], lock_lines(args[0]))
    elif cmd == "mirrors":
        for prefix, urls in section("mirrors").items():
            print(prefix, " ".join(urls))
    elif cmd == "sources":
        for name, (h, url) in sources().items():
            print(name, h, url)
    elif cmd == "unignored":
        print("\n".join(unignored()))
    elif cmd == "packages":
        # packages SECTION [KEY]: a list of a section, "packages" by default (like buildroot i686)
        print(" ".join(section(args[0]).get(args[1] if len(args) > 1 else "packages", [])))
    elif cmd == "get":
        print(section(args[0])[args[1]])
    elif cmd == "platforms":
        print(" ".join(platforms(*args[:1])))
    elif cmd == "platform-name":
        print(platform_named(args[0]) or sys.exit(f"distro.py: unknown platform {args[0]}"))
    elif cmd == "platform-json":
        print(json.dumps([{"name": n, "arch": p["arch"], "kernel": p["kernel"]} for n, p in section("platform").items()]))
    elif cmd == "platform-help":
        print(platform_help())
    elif cmd == "arch-mirrors":
        print("\n".join(section("arch_mirrors")[args[0]]))
    elif cmd == "platform":
        p = section("platform")[args[0]]
        v = p[args[1]] if len(args) > 1 else p
        print(" ".join(map(str, v)) if isinstance(v, list) else v)
    elif cmd == "heavy":
        print(1 if tables().get(args[0], {}).get("heavy") else 0)
    elif cmd == "theme-env":
        sys.stdout.write(theme_env(args[0]))
    elif cmd == "caps":
        print("\n".join(caps(args[0])))
    else:
        sys.exit("usage: distro.py view theme|image OUT | lockfile SECTION OUT | source BASE | mirrors | sources | unignored | platforms [x86] | platform NAME [KEY] | platform-name NAME | platform-json | platform-help | arch-mirrors ARCH | caps ROOT | heavy BASE | packages SECTION | local SECTION | get SECTION KEY | theme-env BASE")


if __name__ == "__main__":
    main()
