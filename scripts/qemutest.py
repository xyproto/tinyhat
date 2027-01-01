#!/usr/bin/env python3
import functools, http.server, os, re, shutil, socket, subprocess, sys, threading, time

import distro

TOP = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TESTS = os.path.join(TOP, "build", "test")


def monitor(sock, cmd):
    s = socket.socket(socket.AF_UNIX)
    s.connect(sock)
    s.send(cmd.encode() + b"\n")
    time.sleep(1)
    s.close()


KEYS = {" ": "spc", "\n": "ret", "-": "minus", "=": "equal", "/": "slash", ".": "dot", ",": "comma",
        ";": "semicolon", "'": "apostrophe", "\\": "backslash", "_": "shift-minus", "|": "shift-backslash",
        ">": "shift-dot", "<": "shift-comma", "(": "shift-9", ")": "shift-0", "&": "shift-7", ":": "shift-semicolon",
        "?": "shift-slash", "+": "shift-equal", '"': "shift-apostrophe", "$": "shift-4", "~": "shift-grave_accent",
        "#": "shift-3", "{": "shift-bracket_left", "}": "shift-bracket_right", "[": "bracket_left",
        "]": "bracket_right", "!": "shift-1", "*": "shift-8", "%": "shift-5", "@": "shift-2", "^": "shift-6",
        "`": "grave_accent"}
EXAMPLES = ("sh -c 'mkdir -p /tmp/th-ex; for d in $HOME/cprojects/* $HOME/brimprojects/* $HOME/asmprojects/*; do test -d $d || continue; n=${{d##*/}}; "
            "f=$(cd $d && ls main.c main.b hello.c hello.s hello.8o intro.asm main.lua main.py 2>/dev/null | head -n 1); test -n \"$f\" || continue; cp -r $d /tmp/th-ex/; "
            "case $f in main.lua) set -- 15 o -b;; main.py) set -- 15 python3 main.py;; *) set -- 300 o -b;; esac; "
            "(cd /tmp/th-ex/$n && timeout \"$@\" >/tmp/th-ex/$n.log 2>&1); r=$?; "
            "if test $r = 0 || test $1.$r = 15.124; then echo $n=ok; else echo $n=failed; "
            "tail -n 4 /tmp/th-ex/$n.log | cut -c1-160; fi; done >/tmp/th-ex.txt 2>&1'; ")
REPORT = (EXAMPLES + "/usr/lib/tinyhat/startcheck >/tmp/th-start.txt 2>&1; doas sh -c '(echo TH-FAILED; systemctl --failed --no-legend --plain --no-pager; echo TH-MEMORY; grep -E \"^(MemTotal|MemFree|Buffers|Cached|SReclaimable|AnonPages|Shmem):\" /proc/meminfo; "
          "echo TH-PROCESSES; ps -eo rss=,comm= --sort=-rss | head -15; echo TH-PSS; for p in /proc/[0-9]*; do echo $(sed -n \"s/^Pss: *//p\" $p/smaps_rollup 2>/dev/null) $(cat $p/comm 2>/dev/null); done | sort -rn | head -20; echo TH-BOOT; systemd-analyze | head -1; "
          "systemd-analyze blame --no-pager | head -8; systemd-analyze critical-chain --no-pager | tail -n +3 | head -12; echo TH-COMPILE; R=/usr/share/tinyhat-bootsplash; "
          "for c in cc tcc; do command -v $c >/dev/null || continue; $c -o /tmp/th-$c -I$R/runtime $R/templates/basic/anim.c "
          "$R/runtime/draw.c $R/runtime/main.c -lm >/dev/null 2>&1 && echo $c=ok || echo $c=failed; done; "
          "if command -v c++ >/dev/null; then printf \"#include <iostream>\\nint main(){{std::cout<<1;}}\\n\" >/tmp/th-cxx.cpp; "
          "c++ -o /tmp/th-cxx /tmp/th-cxx.cpp >/dev/null 2>&1 && test \"$(/tmp/th-cxx)\" = 1 && echo c++=ok || echo c++=failed; fi; "
          "if command -v winegcc >/dev/null; then printf \"#include <windows.h>\\nint main(void){{return GetTickCount()==0;}}\\n\" >/tmp/th-w.c; "
          "for d in /usr/lib/wine/*-windows; do b=${{d##*/}}; b=${{b%-windows}}; test $b = i386 && b=i686; "
          "winegcc -b $b-w64-mingw32 -o /tmp/th-w-$b.exe /tmp/th-w.c >/dev/null 2>&1 && test \"$(head -c 2 /tmp/th-w-$b.exe)\" = MZ "
          "&& echo win-$b=ok || echo win-$b=failed; done; fi; "
          "echo TH-EXAMPLES; cat /tmp/th-ex.txt; echo TH-START; cat /tmp/th-start.txt; echo TH-END) >/dev/{tty} 2>&1'\n")
SEARCH = "https://html.duckduckgo.com/html/?q=tiny+hat+linux"
LOBSTERS = "https://lobste.rs"
TINYSURF = ("sh -c 'tinysurf -v \"" + SEARCH + "\" 2>/tmp/th-ns1.log & sleep 30; kill $!; "
            "tinysurf -v " + LOBSTERS + " 2>/tmp/th-ns2.log & sleep 30; kill $!; "
            "doas sh -c \"(echo TH-TINYSURF; grep -c ip3/ /tmp/th-ns1.log; grep -c done.https://lobste.rs /tmp/th-ns2.log; "
            "grep -i -e curl -e ssl -e cert -e error -e llcache /tmp/th-ns1.log | head -n 40 | cut -c1-220; "
            "echo TH-TINYSURF-TAIL; tail -n 25 /tmp/th-ns1.log | cut -c1-220; "
            "echo TH-TINYSURF-END) >/dev/ttyS0\"' &\n")
QEMU_RPI4_SUPPLIES = [("/emmc2-bus@fe000000/mmc@7e340000", "vqmmc-supply"), ("/emmc2-bus@fe000000/mmc@7e340000", "vmmc-supply"),
                      ("/soc/mmc@7e300000", "mmc-pwrseq")]
QEMU_RPI4_MISSING = ["/soc/clock@7ef00000", "/soc/interrupt-controller@7ef00100", "/soc/i2c@7ef04500", "/soc/i2c@7ef09500"]
OVMF_X64 = "/usr/share/edk2/x64/OVMF_CODE.4m.fd"
OVMF_X64_VARS = "/usr/share/edk2/x64/OVMF_VARS.4m.fd"
AAVMF = "/usr/share/edk2/aarch64/QEMU_EFI.fd"


def kind(img):
    """The QEMU settings of an image, from the platform in distro.toml that it is named after."""
    name = os.path.basename(img)
    p = distro.section("platform").get(name.removeprefix("tinyhat-").removesuffix(".img"), {"qemu": {"system": "i386", "timeout": 240}})
    if "qemu" not in p:
        sys.exit(f"qemutest.py: {name}: QEMU has no {p['label']}")
    return {"machine": "", "dtb": "", "x86": p["qemu"]["system"] != "aarch64", "old": p.get("kernel") == "linux-tinyhat-486", **p["qemu"]}


def pi_boot_files(disk, k):
    """The kernel, device tree, initramfs and command line from the FAT boot partition of a Raspberry Pi image."""
    out = {}
    for name in ("kernel8.img", k["dtb"], "initramfs.img", "cmdline.txt"):
        dest = disk[:-4] + "-" + name
        subprocess.run(["mcopy", "-o", "-n", "-i", f"{disk}@@1M", f"::{name}", dest], check=True)
        out[name] = dest
    return out


def qemu_command(img, disk, uefi, serial, sock):
    k = kind(img)
    common = ["-display", "none", "-serial", f"file:{serial}", "-monitor", f"unix:{sock},server,nowait"]
    if k["dtb"]:
        f = pi_boot_files(disk, k)
        cmdline = open(f["cmdline.txt"]).read().strip()
        cmdline = re.sub(r" ?console=(serial0|ttyS\d+)(,\S*)?", "", cmdline).replace(" quiet", "")
        cmdline = re.sub(r"systemd\.show_status=\S+", "systemd.show_status=1", cmdline) + " console=ttyAMA0,115200 tinyhat.toram=0"
        dtb = f[k["dtb"]]
        if k["machine"] == "raspi4b":
            for node in QEMU_RPI4_MISSING:
                subprocess.run(["fdtput", "-t", "s", dtb, node, "status", "disabled"], check=True)
            for node, prop in QEMU_RPI4_SUPPLIES:
                subprocess.run(["fdtput", "-d", dtb, node, prop], stderr=subprocess.DEVNULL)
            subprocess.run(["fdtput", "-r", dtb, "/soc/mmc@7e300000/wifi@1"], stderr=subprocess.DEVNULL)
        usb = []
        if k["machine"] == "raspi3b":
            cmdline = re.sub(r"loglevel=\d+", "loglevel=7", cmdline)
            usb = ["-usb", "-device", "usb-kbd", "-device", "usb-mouse"]
        return ["qemu-system-aarch64", "-M", k["machine"], "-kernel", f["kernel8.img"], "-dtb", dtb,
                "-initrd", f["initramfs.img"], "-append", cmdline,
                "-drive", f"if=sd,file={disk},format=raw"] + usb + common
    if not k["x86"]:
        return ["qemu-system-aarch64", "-M", k["machine"], "-cpu", "max", "-smp", "2", "-m", "1024", "-bios", AAVMF,
                "-drive", f"if=none,id=stick,file={disk},format=raw",
                "-device", "qemu-xhci", "-device", "usb-storage,drive=stick,bootindex=0",
                "-device", "usb-kbd", "-device", "usb-tablet", "-device", "virtio-gpu-pci",
                "-nic", "user,model=virtio-net-pci"] + common
    qemu = "qemu-system-" + k["system"]
    firmware = []
    if uefi:
        vars_copy = disk[:-4] + ".vars"
        shutil.copyfile(OVMF_X64_VARS, vars_copy)
        firmware = ["-machine", "q35", "-drive", f"if=pflash,format=raw,readonly=on,file={OVMF_X64}",
                    "-drive", f"if=pflash,format=raw,file={vars_copy}"]
    if k["old"]:
        return [qemu, "-enable-kvm", "-cpu", "486", "-m", os.environ.get("QEMU_MEM", "64"), "-vga", "cirrus",
                "-drive", f"if=none,id=stick,file={disk},format=raw", "-device", "piix3-usb-uhci,id=usb",
                "-device", "usb-storage,bus=usb.0,drive=stick,bootindex=0", "-audiodev", "none,id=snd", "-device", "sb16,audiodev=snd",
                "-netdev", "user,id=net", "-device", "ne2k_isa,netdev=net,irq=9,iobase=0x300"] + common
    cpu = os.environ.get("QEMU_CPU")
    accel = ["-accel", "tcg,thread=multi", "-cpu", cpu] if cpu else ["-enable-kvm", "-cpu", "host"]
    return [qemu] + accel + ["-smp", "1" if cpu == "486" else "2", "-m", os.environ.get("QEMU_MEM", "1024")] + firmware + [
        "-drive", f"if=none,id=stick,file={disk},format=raw",
        "-device", "qemu-xhci", "-device", "usb-storage,drive=stick,bootindex=0",
        "-device", "usb-tablet", "-vga", "std",
        "-audiodev", "none,id=snd", "-device", "intel-hda", "-device", "hda-duplex,audiodev=snd",
        "-nic", "user,model=e1000"] + common


def type_text(sock, text):
    s = socket.socket(socket.AF_UNIX)
    s.connect(sock)
    for ch in text:
        key = KEYS.get(ch) or ("shift-" + ch.lower() if ch.isupper() else ch)
        s.send(f"sendkey {key}\n".encode())
        time.sleep(0.04)
    time.sleep(0.5)
    s.close()


def health(serial):
    text = open(serial, errors="replace").read() if os.path.exists(serial) else ""
    text = re.sub(r"(?i)\bth-(failed|memory|processes|pss|boot|compile|examples|start|end)\b", lambda m: "TH-" + m.group(1).upper(), text)
    m = text.rfind("TH-FAILED")
    if m < 0 or "TH-END" not in text[m:]:
        return None
    block = text[m:text.index("TH-END", m)].replace("\r", "")
    sections = {}
    for name in ("TH-FAILED", "TH-MEMORY", "TH-PROCESSES", "TH-PSS", "TH-BOOT", "TH-COMPILE", "TH-EXAMPLES", "TH-START"):
        if name not in block:
            sections[name] = []
            continue
        start = block.index(name) + len(name)
        ends = [block.index(n) for n in ("TH-MEMORY", "TH-PROCESSES", "TH-PSS", "TH-BOOT", "TH-COMPILE", "TH-EXAMPLES", "TH-START") if n in block and block.index(n) > start]
        sections[name] = [l for l in block[start:min(ends) if ends else len(block)].splitlines() if l.strip()]
    return sections


def tinysurf_report(serial):
    text = open(serial, errors="replace").read().replace("\r", "") if os.path.exists(serial) else ""
    m = text.rfind("TH-TINYSURF\n")
    if m < 0 or "TH-TINYSURF-END" not in text[m:]:
        return None
    lines = text[m:text.index("TH-TINYSURF-END", m)].splitlines()[1:]
    counts = [int(n.strip()) if n.strip().isdigit() else 0 for n in lines[:2]] + [0, 0]
    return counts[:2] + [lines[2:]]


def link_pixels(ppm):
    """How many pixels have the blue of unvisited links, which a page that failed to render lacks."""
    try:
        data = open(ppm, "rb").read()
        pixels = data.split(b"\n", 3)[3]
    except (OSError, IndexError):
        return 0
    return sum(1 for o in range(0, len(pixels) - 2, 3) if pixels[o + 2] > 120 and pixels[o + 2] - max(pixels[o], pixels[o + 1]) > 70)


def desktop_up(ppm):
    try:
        data = open(ppm, "rb").read()
        parts = data.split(b"\n", 3)
        w = int(parts[1].split()[0])
        o = (12 * w + 20) * 3
        r, g, b = parts[3][o], parts[3][o + 1], parts[3][o + 2]
    except (OSError, IndexError, ValueError):
        return False
    return r > 120 and g < 80 and b < 80


class QuietHandler(http.server.SimpleHTTPRequestHandler):
    def log_message(self, *args):
        pass


def run_install(sock, serial):
    scripts = os.path.dirname(os.path.abspath(__file__))
    server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), functools.partial(QuietHandler, directory=scripts))
    threading.Thread(target=server.serve_forever, daemon=True).start()
    try:
        type_text(sock, f"curl -sf http://10.0.2.2:{server.server_address[1]}/installtest.sh | doas sh\n")
        for _ in range(7200):
            time.sleep(1)
            text = open(serial, errors="replace").read().replace("\r", "") if os.path.exists(serial) else ""
            if "TH-INSTALL-END" in text:
                block = text[text.rindex("TH-INSTALL\n"):]
                return ([l.split(" ", 3)[1:] for l in block.splitlines() if l.startswith("TH-RESULT ")],
                        [l[8:] for l in block.splitlines() if l.startswith("TH-INFO ")])
        return None
    finally:
        server.shutdown()


def main():
    args = [a for a in sys.argv[1:] if a not in ("--uefi", "--install")]
    uefi = "--uefi" in sys.argv[1:]
    install = "--install" in sys.argv[1:]
    if install:
        os.environ.setdefault("QEMU_MEM", "2048")
    img = args[0]
    k = kind(img)
    limit = int(args[1]) if len(args) > 1 else k["timeout"]
    if uefi and k["system"] == "i386":
        sys.exit("qemutest: no 32-bit (ia32) UEFI firmware for QEMU on this host, so only BIOS boot can be tested")
    boot = "direct kernel" if k["dtb"] else "UEFI" if uefi or not k["x86"] else "BIOS"
    label = f"{os.path.basename(img)} ({boot})"
    tag = f"{os.path.basename(img)[:-4]}-{boot.split()[0].lower()}" + (f"-{os.environ['QEMU_CPU']}" if os.environ.get("QEMU_CPU") else "")
    work = os.path.join(TESTS, tag)
    shutil.rmtree(work, ignore_errors=True)
    os.makedirs(work)
    disk = os.path.join(work, "disk.img")
    sock = os.path.join(work, "monitor")
    serial = os.path.join(work, "serial.log")
    shot = os.path.join(work, "last.ppm")
    web = [os.path.join(work, f"{name}.ppm") for name in ("search", "lobsters")]
    subprocess.run(["cp", "--sparse=always", "-f", img, disk], check=True)
    os.truncate(disk, (8 if install else 4) << 30)
    if not k["dtb"]:
        with open(disk, "rb") as f:
            f.seek(446 + 8)
            offset = int.from_bytes(f.read(4), "little") * 512
        env = os.path.join(work, "grubenv")
        block = "# GRUB Environment Block\nth_cmdline=tinyhat.keyboard=us\n"
        with open(env, "w") as f:
            f.write(block + "#" * (1024 - len(block)))
        subprocess.run(["mcopy", "-o", "-i", f"{disk}@@{offset}", env, "::/tinyhat/grubenv"], check=True)
    for f in [sock, shot, serial] + web:
        if os.path.exists(f):
            os.remove(f)
    proc = subprocess.Popen(qemu_command(img, disk, uefi, serial, sock))
    ok = False
    report = None
    web_report = None
    install_report = None
    start = time.time()
    login_only = os.environ.get("QEMU_CPU") == "486"
    try:
        while time.time() - start < limit and proc.poll() is None:
            time.sleep(1)
            if not os.path.exists(sock):
                continue
            monitor(sock, f"screendump {shot}")
            if k["dtb"] and os.path.exists(serial) and re.search(r"Started .*(Session \S+ of User|Tiny Hat desktop)", open(serial, errors="replace").read()):
                ok = True
                up = int(time.time() - start)
                break
            if login_only and os.path.exists(serial) and re.search(r"\btinyhat login: ", open(serial, errors="replace").read()):
                ok = True
                up = int(time.time() - start)
                break
            if desktop_up(shot):
                up = int(time.time() - start)
                time.sleep(5)
                monitor(sock, f"screendump {shot}")
                ok = True
                if k["dtb"] or login_only or k["old"]:
                    break
                slow = not k["x86"] or bool(os.environ.get("QEMU_CPU")) or os.getloadavg()[0] > (os.cpu_count() or 1) * 0.75
                monitor(sock, "sendkey ctrl-alt-r")
                time.sleep(20 if slow else 3)
                type_text(sock, REPORT.format(tty="ttyS0" if k["x86"] else "ttyAMA0"))
                for _ in range(1200 if not k["x86"] else 300):
                    time.sleep(1)
                    report = health(serial)
                    if report:
                        break
                if k["x86"]:
                    type_text(sock, TINYSURF)
                    time.sleep(25)
                    monitor(sock, f"screendump {web[0]}")
                    time.sleep(30)
                    monitor(sock, f"screendump {web[1]}")
                    for _ in range(20):
                        time.sleep(1)
                        web_report = tinysurf_report(serial)
                        if web_report:
                            break
                if install:
                    install_report = run_install(sock, serial)
                break
        if proc.poll() is None:
            monitor(sock, "quit")
    finally:
        try:
            proc.wait(timeout=20)
        except subprocess.TimeoutExpired:
            proc.terminate()
            proc.wait()
    for f in [shot] + web:
        if os.path.exists(f) and shutil.which("magick"):
            subprocess.run(["magick", f, f[:-4] + ".png"])
    if ok:
        reached = "the start of the desktop session" if k["dtb"] else "the serial login prompt" if login_only and not desktop_up(shot) else "the desktop"
        print(f"qemutest: {label} reached {reached} in {up} s (screenshot and serial log in build/test/{tag})")
        if k["machine"] == "raspi3b":
            log = open(serial, errors="replace").read()
            found = [d for d in ("Keyboard", "Mouse") if re.search(rf"input: QEMU QEMU USB {d}", log)]
            if len(found) == 2:
                print("qemutest: the USB keyboard and mouse were found (dwc2 works)")
            else:
                print(f"qemutest: USB input missing, found only {found or 'nothing'}: dwc2 or USB HID does not work")
                ok = False
        elif k["dtb"]:
            print("qemutest: the emulated Raspberry Pi 4 has no USB, so there is no health report")
        elif k["old"]:
            print("qemutest: the test programs need more than a 486, so there is no health report")
        elif login_only:
            print("qemutest: an emulated 486 is too slow for the desktop test, so there is no health report")
        elif report is None:
            print("qemutest: no health report on the serial port")
            ok = False
        else:
            mem = {l.split(":")[0].strip(): int(l.split()[1]) for l in report["TH-MEMORY"] if re.match(r"\s*\w+:\s+\d+ kB", l)}
            if {"MemTotal", "MemFree", "Buffers", "Cached", "SReclaimable", "AnonPages", "Shmem"} <= mem.keys():
                used = mem["MemTotal"] - mem["MemFree"] - mem["Buffers"] - mem["Cached"] - mem["SReclaimable"]
                print(f"qemutest: memory used {used // 1024} MiB of {mem['MemTotal'] // 1024} MiB: programs {mem['AnonPages'] // 1024}, "
                      f"kernel {(used - mem['AnonPages']) // 1024}, plus tmpfs {mem['Shmem'] // 1024}")
            else:
                print("qemutest: no memory figures in the health report")
                ok = False
            for line in report["TH-BOOT"]:
                print(f"qemutest: boot: {line.strip()}")
            print("qemutest: largest processes (RSS KiB):")
            for line in report["TH-PROCESSES"][:12]:
                print("  " + line.strip())
            if report.get("TH-PSS"):
                print("qemutest: largest processes (PSS, shared pages divided among their users):")
                for line in report["TH-PSS"][:20]:
                    print("  " + line.strip())
            if report["TH-FAILED"]:
                print("qemutest: failed units:")
                for line in report["TH-FAILED"]:
                    print("  " + line.strip())
                ok = False
            else:
                print("qemutest: no failed units")
            compiled = [l.strip() for l in report["TH-COMPILE"]]
            print("qemutest: building a C program: " + (", ".join(compiled) or "no compiler found"))
            if not compiled or any(l.endswith("=failed") for l in compiled):
                ok = False
            results = [l.strip() for l in report["TH-EXAMPLES"] if re.fullmatch(r"[\w.+-]+=(ok|failed)", l.strip())]
            built = [r for r in results if r.endswith("=ok")]
            print(f"qemutest: example projects that build or start: {len(built)} of {len(results)}")
            for line in report["TH-EXAMPLES"]:
                if line.strip().endswith("=failed") or line.strip() not in results:
                    print("  " + line.rstrip())
            if not results or len(built) < len(results):
                ok = False
            started = [l.strip() for l in report["TH-START"]]
            failed = [l for l in started if l.startswith("FAILED")]
            print(f"qemutest: programs that start: {len(started) - len(failed)} of {len(started)}")
            for line in failed:
                print("  " + line)
            if not started or failed:
                ok = False
        if k["x86"] and not login_only and not k["old"]:
            if web_report is None:
                print("qemutest: no TinySurf report on the serial port")
                ok = False
            else:
                results, lobsters = web_report[0], web_report[1]
                blue = [link_pixels(f) for f in web]
                print(f"qemutest: TinySurf found {results} DuckDuckGo results for \"tiny hat linux\" ({blue[0]} link pixels on screen)")
                print(f"qemutest: TinySurf {'loaded' if lobsters else 'did not load'} {LOBSTERS} ({blue[1]} link pixels on screen)")
                if results < 3 or not lobsters or min(blue) < 300:
                    print(f"qemutest: TinySurf failed (screenshots in build/test/{tag})")
                    for line in web_report[2]:
                        print("  " + line.strip())
                    ok = False
        if install:
            if install_report is None:
                print("qemutest: no install report on the serial port")
                ok = False
            else:
                results, infos = install_report
                for line in infos:
                    print(f"qemutest: install: {line}")
                failed = [r for r in results if r[0] != "ok"]
                print(f"qemutest: install checks that pass: {len(results) - len(failed)} of {len(results)}")
                for r in results:
                    print("  " + " ".join(x for x in r if x))
                if not results or failed:
                    ok = False
    else:
        print(f"qemutest: {label} did not reach the desktop within {limit} s (last screen in build/test/{tag})")
    if ok:
        for f in os.listdir(work):
            if f.startswith("disk"):
                os.remove(os.path.join(work, f))
    sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()
