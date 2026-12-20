## Plans

### For 1.0.12

- [ ] Make 32-bit Windows programs that import `api-ms-win-crt-*` (UCRT) start on aarch64 with `tinywine`.
- [ ] Also add comments about 2x ctrl-space at the top of the Win16, Win32 and Win64 example programs + all the other example programs.
- [ ] Make the Win16 example program compile and run from Orbiton.
- [ ] When the boot SD card or USB stick is pulled out while Tiny Hat runs, draw a skull (like the skull emoji) on the dwl background.
- [ ] Let dwl decorate Wine windows. Patch winewayland to hide the Wine-drawn caption and border (keeping menu bars),
      like winex11's `Decorated` mode, with a registry switch to get the Wine caption back.

### For 1.0.13

- [ ] In the Piano example, use an FT2 like piano/keyboard layout, with black and white keys.
- [ ] Right click to stop the ssh server + mouseover text for this.
- [ ] Find out why the card game Solitude performs horribly (at least on the Sempron) and fix it.
- [ ] Make the CHIP-8 example run when booting into Orbiton directly, where it now shows only a mouse pointer.
- [ ] Support JPEG XL everywhere: viewing, thumbnails and saving in every image-capable program (gdk-pixbuf loader for
      GTK4 apps like tinyhat-view and Tiny Hat Files, imlib2's jxl loader, SDL3_image, TinySurf/NetSurfy, LibreSprite,
      GrafX2, raylib), with `.jxl` file associations. libjxl (and highway) are packaged but denied in the image today
      (distro.toml `[deny] image` and the imlib2 `jxl.so` exclude); weigh the size and RAM cost on i486 first.
- [ ] All applications, both in dwl, fullscreen and launched after booting straigth into Fish or Orbiton,
      or DOS applications, should quit if alt-shift-w is pressed. This makes alt-shift-w a hotkey that users can rely
      on for every single Tiny Hat application, for the entire system.

### For a future version

- [ ] Add `tinyhat-tiles`, a C+GTK4 or C+SDL3 tile editor that reads and writes Tiled TMJ/TMX
      and exports C arrays for GBA and SNES.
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

### Testing

- [ ] Check that Alt+Space in a fullscreen Wine game opens the Application Menu and no Wine window menu.
- [ ] Check that X and Start advance the dialogue in Eternal Daughter (TINYHAT_PAD_KEYS sends Ctrl).
- [ ] Check that Super Neat Boy downloads in a Game Library opened from the gamepad menu.
- [ ] Check that an empty Game Library shows Explore, also when clicking Games.
- [ ] Check that Libbet and the Magic Floor opens in a 40-70% window with whole-pixel scaling, and Alt+Enter fills the screen.
- [ ] Check that Alt+Shift+W quits the emulators started from Orbiton when booting into Orbiton directly.
- [ ] Check the gamepad: A+B middle click, the radial menu order, and Y again for the Window menu (all actions).
- [ ] Check that the gamepad Window menu toggles title bars both ways and that Maximize applies to the active window.
- [ ] Check that shifted letters typed with the gamepad on-screen keyboard come out as capitals.
- [ ] Check the handheld state on the Sempron: with only a gamepad pressed, the wallpaper help lists gamepad buttons, a key press switches it to keyboard hotkeys, and a gamepad press switches it back.
- [ ] Check in the handheld state that ScummVM starts without the hotkey overview, and that hiding the wallpaper help and then clicking the hat shows the gamepad help once.
- [ ] Check Win+Left/Up/Right/Down (quarters), Win+M (maximize), Win+T/Win+F (tiled/floating), Win+E (File Manager) and Win+C (fan/CPU mode).
- [ ] Check that the text in the Fennel and LÖVE example (Ctrl+Alt+F) is sharp on the Sempron.
- [ ] Check "DOSBox-X Prompt" in the Game Library menu of a DOS game: the prompt should open in the game folder.
- [ ] Check that the fuzzel scrollbar can be clicked with the mouse and with the gamepad pointer.
- [ ] Check that Homebrew Search downloads and ROMs in `~/roms` appear in the Game Library and start the right emulator.
- [ ] Check that 16-bit SkiFree runs from the Game Library on the x86 editions.
- [ ] Check that the "Example Win16 program in C" menu entry builds and runs Snow Slope with Ctrl+Space twice.
- [ ] Check hello.exe, 32-bit SkiFree and 16-bit SKI.EXE on the aarch64 image in QEMU, then on the rpi4.
- [ ] Check that a gamepad still works in Wine games on the Sempron, now that Wine only opens gamepads (no keyboards).
- [ ] Check in QEMU with 512 MB that `tinyhat-memstall` ends a thrashing program after about 10 s, with a notice.
- [ ] Check the new per-platform cover images in the Game Library, and the SkiFree icon on "SkiFree (Win16)".
- [ ] Check that Settings for a DOS game lists its SETUP/INSTALL programs (or none) and no Wine options.
- [ ] Check on the Sempron that "Close game" after Start+Select closes ScummVM.
- [ ] Check Homebrew Search: the window title, the Win16 platform, and that "prince of persia" for DOS picks a floppy-sized download.
- [ ] Check that Super Neat Boy, Glitch Ghost and Danm8ku run at full speed with their own colours.
- [ ] Check that Robot Fight has clean black bars at the top and bottom in fullscreen on the Sempron.
- [ ] Check Raptor's DOS setup with a gamepad: d-pad/stick are arrows, B Enter, A Esc, Y Space, X F10.
- [ ] Check that Raptor starts after setup, and that a DOS game that quits at once falls back to the next program, then a DOS prompt.
