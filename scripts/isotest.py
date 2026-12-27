import os
import shutil
import subprocess
import sys
import tempfile
import time

import qemutest


def command(iso, uefi, usb, work, name):
    c = ["qemu-system-x86_64", "-enable-kvm", "-cpu", "pentium3" if "i486" in iso else "host", "-m", "1024", "-smp", "2",
         "-display", "none", "-vga", "std", "-nic", "none", "-monitor", f"unix:{work}/{name}.mon,server,nowait"]
    if uefi:
        shutil.copyfile(qemutest.OVMF_X64_VARS, f"{work}/{name}.vars")
        c += ["-machine", "q35", "-drive", f"if=pflash,format=raw,readonly=on,file={qemutest.OVMF_X64}",
              "-drive", f"if=pflash,format=raw,file={work}/{name}.vars"]
    if usb:
        return c + ["-device", "qemu-xhci", "-drive", f"if=none,id=stick,format=raw,readonly=on,file={iso}",
                    "-device", "usb-storage,drive=stick,bootindex=0"]
    return c + ["-cdrom", iso, "-boot", "d"]


def test(iso, limit=240):
    runs = [(uefi, usb) for uefi in ((0, 1) if "x86_64" in iso else (0,)) for usb in (0, 1)]
    name = os.path.basename(iso)
    failed = 0
    with tempfile.TemporaryDirectory(dir=os.path.dirname(os.path.abspath(iso))) as work:
        machines = {}
        for uefi, usb in runs:
            n = ("usb" if usb else "cd") + ("-uefi" if uefi else "-bios")
            machines[n] = subprocess.Popen(command(iso, uefi, usb, work, n))
        start = time.time()
        while machines and time.time() - start < limit:
            time.sleep(2)
            for n, p in list(machines.items()):
                ppm = f"{work}/{n}.ppm"
                try:
                    qemutest.monitor(f"{work}/{n}.mon", f"screendump {ppm}")
                except OSError:
                    if p.poll() is not None:
                        break
                    continue
                if qemutest.desktop_up(ppm):
                    print(f"qemutest: {name}: {n}: desktop after {time.time() - start:.0f} s", flush=True)
                    p.kill()
                    p.wait()
                    del machines[n]
        for n, p in machines.items():
            print(f"qemutest: {name}: {n}: FAILED, no desktop after {limit} s")
            p.kill()
            p.wait()
            failed = 1
    return failed


sys.exit(max([test(iso) for iso in sys.argv[1:]], default=0))
