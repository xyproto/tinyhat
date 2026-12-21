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
