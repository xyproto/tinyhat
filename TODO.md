## Plans

### For 1.0.14

- [ ] Check if the x86_64 ISO images fit on a 703 MiB CD, and adjust `iso_max_mib` or trim the second Mesa library if not.
- [ ] Update screenshots.

### For 1.0.15

- [ ] Add a `rg351pm` edition for the Anbernic RG351P and RG351M.
- [ ] Add a `rk3566` edition for the Anbernic RG353, RG503 and RG ARC.
- [ ] Add a `rg351mp` edition for the Anbernic RG351MP.
- [ ] Build the Windows code in Wine with clang.
- [ ] Support Chinese, Japanese and Korean, including the fonts and ScummVM.
- [ ] Find out why the desktop starts slowly on the RG351V.

### For a future release

- [ ] Write a tutorial for each platform, including music and graphics.
- [ ] Move all Tiny Hat utilities to their own repositories.

### For upstream projects

- [ ] Move the run directory patch to tinyhat bootsplash, and tag a new version.
- [ ] Make the ZSNES Makefile find the sysroot when cross compiling with clang.
- [ ] Report the LLVM crash when building Pyxel with thin LTO for i586.
- [ ] Ask fish to update chacha20 to 0.10.2, for CPUs without SSE4.1.
- [ ] Report the issues found in Arch Linux packages.

### Maybe

- [ ] Make the Tiny Hat desktop installable on Arch Linux.

### Tests, checks and measurements

- [ ] Test on the Sempron and the RG351V, and decide if the MGLRU-FG kernel patch should stay.
- [ ] Check if DOSBox-X + fullscreen is more stable on rpi4 now, ref. issue #11.
- [ ] Measure the compressed size of each package in the image with `build/qmt/size.py`, and list what can be skipped, combined or replaced with something lighter (not the xyproto projects).
- [ ] Boot all images in QEMU, and do one complete installation.
