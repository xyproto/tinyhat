## Plans

### For 1.0.13

- [ ] Include the Gravis Ultrasound support for DOS and turn it on by default, instead of installing it from the menu.
- [ ] Add the Ultima engines and data files back to ScummVM.
- [ ] Support JPEG XL in all programs that handle images.

### For 1.0.14

- [ ] Add a `rk3566` edition for the Anbernic RG353, RG503 and RG ARC.
- [ ] Add a `rg351pm` edition for the Anbernic RG351P and RG351M.
- [ ] Add a `rg351mp` edition for the Anbernic RG351MP.
- [ ] Build the Windows code in Wine with clang.
- [ ] Start 32 bit Windows programs that need the Universal C Runtime on aarch64.
- [ ] Build Algernon with gccgo to save space.
- [ ] Support Chinese, including the fonts and ScummVM.
- [ ] Find the three programs that use the most memory after boot, and trim them.
- [ ] Make the `rpi3` edition start on the Raspberry Pi Zero 2 W and the Raspberry Pi 2 v1.2 too.

### For a future release

- [ ] Add a web page and a GTK4 program for sharing homebrew games.
- [ ] Make TinySurf work with more of the major web pages.
- [ ] Write a tutorial for each platform, including music and graphics.
- [ ] Move the Tiny Hat programs to their own repositories.
- [ ] Make the Tiny Hat desktop installable on Arch Linux.
- [ ] Add a riscv64 edition.
- [ ] Look into adding tiny edition for the ESP32 S31, or another microcontroller.

### For upstream projects

- [ ] Move the run directory patch to tinyhat bootsplash, and tag a new version.
- [ ] Make the ZSNES Makefile find the sysroot when cross compiling with clang.
- [ ] Report the LLVM crash when building Pyxel with thin LTO for i586.
- [ ] Ask fish to update chacha20 to 0.10.2, for CPUs without SSE4.1.
- [ ] Report the issues found in Arch Linux packages.
