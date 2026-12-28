## Plans

### For 1.0.14

- [ ] Check if DOSBox-X + fullscreen is more stable on rpi4 now, and fix it if not (issue #11).
- [x] Show a notification in the status bar on port scans and SSH brute force attempts.
- [x] Block addresses that brute force SSH, by default when the SSH server is running.

### For 1.0.15

- [ ] Add a `rg351pm` edition for the Anbernic RG351P and RG351M.
- [ ] Add a `rk3566` edition for the Anbernic RG353, RG503 and RG ARC.
- [ ] Add a `rg351mp` edition for the Anbernic RG351MP.
- [ ] Build the Windows code in Wine with clang.
- [ ] Support Chinese, Japanese and Korean, including the fonts and ScummVM.

### For 1.0.16

- [ ] Let a running Tiny Hat system offer other PCs to boot Tiny Hat over the network with PXE.

### For a future release

- [ ] Make TinySurf work with more of the major web pages.
- [ ] Write a tutorial for each platform, including music and graphics.
- [ ] Move all Tiny Hat utilities to their own repositories.
- [ ] Make the Tiny Hat desktop installable on Arch Linux.

### For upstream projects

- [ ] Move the run directory patch to tinyhat bootsplash, and tag a new version.
- [ ] Make the ZSNES Makefile find the sysroot when cross compiling with clang.
- [ ] Report the LLVM crash when building Pyxel with thin LTO for i586.
- [ ] Ask fish to update chacha20 to 0.10.2, for CPUs without SSE4.1.
- [ ] Report the issues found in Arch Linux packages.
