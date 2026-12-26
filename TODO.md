## Plans

### For 1.0.13

- [ ] Include the Gravis Ultrasound support for DOS and turn it on by default, instead of installing it from the menu.
- [ ] Add the Ultima engines and data files back to ScummVM.
- [ ] Support JPEG XL in all programs that handle images.
- [ ] Add an easy way to switch the audio output, for example to HDMI.

### For 1.0.14

- [ ] Add a `rg351pm` edition for the Anbernic RG351P and RG351M.
- [ ] Build the Windows code in Wine with clang.
- [ ] Build Algernon with gccgo to save space.

### For 1.0.15

- [ ] Add a `rk3566` edition for the Anbernic RG353, RG503 and RG ARC.
- [ ] Add a `rg351mp` edition for the Anbernic RG351MP.
- [ ] Support Chinese, Japanese and Korean, including the fonts and ScummVM.

### For a future release

- [ ] Add a GTK4 program for sharing homebrew games, graphics and music, through existing pages.
- [ ] Make TinySurf work with more of the major web pages.
- [ ] Write a tutorial for each platform, including music and graphics.
- [ ] Move all Tiny Hat utilities to their own repositories.
- [ ] Make the Tiny Hat desktop installable on Arch Linux.
- [ ] Add a `riscv64` edition.
- [ ] Look into adding tiny edition for the ESP32-S31, or another microcontroller.

### For upstream projects

- [ ] Move the run directory patch to tinyhat bootsplash, and tag a new version.
- [ ] Make the ZSNES Makefile find the sysroot when cross compiling with clang.
- [ ] Report the LLVM crash when building Pyxel with thin LTO for i586.
- [ ] Ask fish to update chacha20 to 0.10.2, for CPUs without SSE4.1.
- [ ] Report the issues found in Arch Linux packages.
