## Plans

### Testing

- [ ] Check that `sudo pacman -S kitty`, `firefox` and `lutris` work after boot.
- [ ] Check on the Sempron that Wine games like Eternal Daughter stay fullscreen and scaled, now that dwl keeps the display mode for Wine.
- [ ] Check that Alt+Shift+W quits the emulators started from Orbiton when booting into Orbiton directly.
- [ ] Check that Robot Fight runs smoothly in its new low resolution fullscreen mode on the Sempron.
- [ ] Check that koules is no longer shifted down at 640x480 on the Sempron after the monitor's auto-adjust.
- [ ] Check the gamepad: A+B middle click, the radial menu order, and Y again for the Window menu (all actions).
- [ ] Check that the fuzzel scrollbar can be clicked with the mouse and with the gamepad pointer.
- [ ] Check that Homebrew Search downloads and ROMs in `~/roms` appear in the Game Library and start the right emulator.
- [ ] Check that 16-bit SkiFree runs from the Game Library on the x86 editions.
- [ ] Check that the "Example Win16 program in C" menu entry builds and runs Snow Slope with Ctrl+Space twice.
- [ ] Check hello.exe, 32-bit SkiFree and 16-bit SKI.EXE on the aarch64 image in QEMU, then on the rpi4.
- [ ] Check that a gamepad still works in Wine games on the Sempron, now that Wine only opens gamepads (no keyboards).
- [ ] Check in QEMU with 512 MB that `tinyhat-memstall` ends a thrashing program after about 10 s, with a notice.
- [ ] Check the new per-platform cover images in the Game Library, and the SkiFree icon on "SkiFree (Win16)".
- [ ] Check that Settings for a DOS game lists its SETUP/INSTALL programs (or none) and no Wine options.
- [ ] Check on the Sempron that holding L or R slows the gamepad pointer, and that "Close game" after Start+Select closes ScummVM.
- [ ] Check Homebrew Search: the window title, the Win16 platform, and that "prince of persia" for DOS picks a floppy-sized download.
- [ ] Check that Eternal Daughter starts on the Sempron again with the larger zram swap.
- [ ] Check that Super Neat Boy, Glitch Ghost and Danm8ku run at full speed with their own colours.
- [ ] Check that Robot Fight has clean black bars at the top and bottom in fullscreen on the Sempron.
- [ ] Check that sasteroids can be played with a gamepad: stick or d-pad to steer, A fire, B hyperspace, X brake, Y new ship, Start pause.
- [ ] Check Raptor's DOS setup with a gamepad: d-pad/stick are arrows, B Enter, A Esc, Y Space, X F10.
- [ ] Check that Raptor starts after setup, and that a DOS game that quits at once falls back to the next program, then a DOS prompt.

### For 1.0.12

- [ ] Support Windows games also on aarch64 by using `tinywine`.
- [ ] Run 16-bit Windows (Win16) programs on aarch64 by adding LDT and 16-bit segment support to `tinywine`.
- [ ] Run native ARM64 Windows programs with Wine on aarch64.
- [ ] Replace the default icon with something nicer, possibly something CC0 licensed from OpenGameArt.

### For 1.0.13

- [ ] Make the CHIP-8 example run when booting into Orbiton directly, where it now shows only a mouse pointer.
- [ ] Support JPEG XL everywhere: viewing, thumbnails and saving in every image-capable program (gdk-pixbuf loader for
      GTK4 apps like tinyhat-view and Tiny Hat Files, imlib2's jxl loader, SDL3_image, TinySurf/NetSurfy, LibreSprite,
      GrafX2, raylib), with `.jxl` file associations. libjxl (and highway) are packaged but denied in the image today
      (distro.toml `[deny] image` and the imlib2 `jxl.so` exclude); weigh the size and RAM cost on i486 first.
- [ ] Add `tinyhat-tiles`, a C+GTK4 or C+SDL3 tile editor that reads and writes Tiled TMJ/TMX
      and exports C arrays for GBA and SNES.
- [ ] All applications, both in dwl, fullscreen and launched after booting straigth into Fish or Orbiton,
      or DOS applications, should quit if alt-shift-w is pressed. This makes alt-shift-w a hotkey that users can rely
      on for every single Tiny Hat application, for the entire system.
- [ ] Let dwl decorate Wine windows. Patch winewayland to hide the Wine-drawn caption and border (keeping menu bars),
      like winex11's `Decorated` mode, with a registry switch to get the Wine caption back.
- [ ] When only a gamepad is connected (no mouse, no keyboard), the hotkey help on the wallpaper lists only gamepad
      controls: B left click, A right click, A+B middle click, D-pad/stick moves the pointer, Y radial menu
      (Y again for window operations), X keyboard overlay, Start+Select takes back control from a game.
      Show it the first time the hat menu is clicked or a doodle is drawn on the wallpaper, and switch between
      the gamepad and keyboard overviews live as gamepads and keyboards are connected or disconnected.
- [ ] Skip the first-time hotkey overview for ie. ScummVM when no keyboard is connected.
- [ ] Make "Close game" in the Start+Select gamepad overlay send Alt+Shift+W instead of Alt+F4, so it quits ScummVM too.

### For a future version

- [ ] Add a RISC-V (riscv64) release of Tiny Hat.
- [ ] Split out all custom Tiny Hat programs into one or more separate repos.
- [ ] Add a creative hub web page, where users can browse, run, vote for and share
      programs for SNES, C64, TIC80 etc, with a C+GTK4 application for browsing,
      downloading and running them. Perhaps using an existing page like [itch.io](https://itch.io)?
- [ ] Make a complete workflows + tutorial for each platform, including music and graphics.

### Issues that should be fixed, packaged and/or reported upsteam

- [ ] Report all issues found in Arch Linux packages, as part of creating Tiny Hat, upstream.
- [ ] python-pyxel with thin LTO on i586 without SSE fails in LLVM (Rust 1.99.1) with "Do not know how to split this
      operator's operand!"; the TINYBUILD sets CARGO_PROFILE_RELEASE_LTO=false. Reduce it to a small test case and
      report it to Rust/LLVM.
- [ ] Ask fish upstream to update chacha20 to 0.10.2 in Cargo.lock: 0.10.0 uses SSE4.1 in its SSE2 code, so fish
      crashed with SIGILL on CPUs with SSE2 but without SSE4.1. The TINYBUILD updates it for now.
- [ ] Make it possible to install a `tinyhat-desktop` package on Arch Linux and get a similar experience on Arch.
