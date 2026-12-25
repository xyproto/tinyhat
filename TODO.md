## Plans

### For 1.0.13

- [ ] Show the full text of notices on small screens.
- [ ] Build the display drivers into the rg351v kernel, so that the boot animation shows.
- [ ] Remove drivers for PC hardware from the rg351v kernel.
- [ ] Remove the Broadcom firmware from the rg351v image.
- [ ] Blink the red LED on the rg351v when the battery is low.
- [ ] Suspend when the battery is almost empty.
- [ ] Warn about a low battery in the console modes too, and power off in time.
- [ ] Let Homebrew Search and the Game Library share one SQLite database.
- [ ] Add a ROM browser for gamepads to the Game Library, fast enough for thousands of games.
- [ ] Add search, recent games and favourites to the ROM browser.
- [ ] Show tidy names in the ROM browser, and versions of the same game as one entry.
- [ ] Offer to open the ROM browser when a card with games is inserted.
- [ ] Add the m8c frontend for the Dirtywave M8.
- [ ] Update mGBA to 0.11.0 and include the debugger.
- [ ] Add the Ultima engines and data files back to ScummVM.
- [ ] Let Orbiton save automatically in book mode.
- [ ] Let `Alt+Shift+W` quit programs in the console modes too.
- [ ] Start the SSH server after a restart, when the restart was ordered over SSH.
- [ ] Build gcc for i686 in one stage instead of three.
- [ ] Check the Arch compatibility once for all ARM images, since they share the same packages.
- [ ] Compress the common part of the ARM images only once.
- [ ] Let keyboard games use the gamepad, with sensible default keys.
- [ ] Let users change which key a gamepad button sends, per game, from the Start+Select menu.
- [ ] Add a small on screen keyboard with only numbers.
- [ ] Let the arrow keys change the angle and speed in Ape Toss.

### For 1.0.14

- [ ] Add a `rk3566` edition for the Anbernic RG353, RG503 and RG ARC.
- [ ] Add a `rg351pm` edition for the Anbernic RG351P and RG351M.
- [ ] Add a `gpi1` edition for the Raspberry Pi Zero 2 W in a GPi Case 1.
- [ ] Make the menus and the on screen keyboard fit 320x240.
- [ ] Include the Gravis Ultrasound support for DOS and turn it on by default, instead of installing it from the menu.
- [ ] Save disk space elsewhere, to make room for the Gravis Ultrasound instruments.
- [ ] Build the Windows code in Wine with clang.
- [ ] Let dwl draw the title bars of Wine windows.
- [ ] Start 32 bit Windows programs that need the Universal C Runtime on aarch64.
- [ ] Build Algernon with gccgo to save space.
- [ ] Support Chinese, including the fonts and ScummVM.
- [ ] Show the CHIP 8 example when it is started from Orbiton without a desktop.
- [ ] Find the three programs that use the most memory after boot, and trim them.

### For 1.0.15

- [ ] Make the `rpi3` edition start on the Raspberry Pi Zero 2 W and the Raspberry Pi 2 v1.2 too.

### For a future release

- [ ] Add a web page and a GTK4 program for sharing homebrew games.
- [ ] Support JPEG XL in all programs that handle images.
- [ ] Make TinySurf work with more of the major web pages.
- [ ] Write a tutorial for each platform, including music and graphics.
- [ ] Move the Tiny Hat programs to their own repositories.
- [ ] Make the Tiny Hat desktop installable on Arch Linux.
- [ ] Add a riscv64 edition.

### For upstream projects

- [ ] Move the run directory patch to tinyhat bootsplash, and tag a new version.
- [ ] Make the ZSNES Makefile find the sysroot when cross compiling with clang.
- [ ] Report the LLVM crash when building Pyxel with thin LTO for i586.
- [ ] Ask fish to update chacha20 to 0.10.2, for CPUs without SSE4.1.
- [ ] Report the issues found in Arch Linux packages.
