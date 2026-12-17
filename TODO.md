## Plans

- [ ] Add a creative hub web page, where users can browse, run, vote for and share
      programs for SNES, C64, TIC80 etc, with a C+GTK4 application for browsing,
      downloading and running them.
- [ ] Add Tiled, or a similar application written in C+GTK4.
- [ ] `sudo pacman -S kitty`, `sudo pacman -S firefox` and `sudo pacman -S lutris` work after booting tinyhat32 (once
      the versioned provides above are in place), and there is a menu entry for installing and starting Lutris.
      The same goes for Wine.
- [ ] Add Hare as the memory-safe, C-like language, patched for i486/i686: an i386 QBE backend with x87 floats,
      a linux/i386 runtime for the Hare standard library, and harec fixes for 32-bit sizes. Do it in a fork
      (with QBE forked too): upstream does not accept AI-assisted code.
- [ ] Support JPEG XL everywhere: viewing, thumbnails and saving in every image-capable program (gdk-pixbuf loader for
      GTK4 apps like tinyhat-view and Tiny Hat Files, imlib2's jxl loader, SDL3_image, TinySurf/NetSurfy, LibreSprite,
      GrafX2, raylib), with `.jxl` file associations. libjxl (and highway) are packaged but denied in the image today
      (distro.toml `[deny] image` and the imlib2 `jxl.so` exclude); weigh the size and RAM cost on i486 first.
- [ ] In the Game Explorer, only wine/package jobs needs to wait for each other, the rest can run
      in parallel without a "Please wait, another installation is running" message.
- [ ] If a file is edited after booting FreeDOS, make sure that can be persistent too.
      Also, it should show up in ~/freedos when booting Tiny Hat, if possible.
- [ ] Add an installer program to the live image, for installing Tiny Hat to a harddrive.
      This could be launchable from the GRUB menu and be a unique installation experience,
      that uses graphical mode and asks for timezone + keyboard layout + audio settings + partitions.
      Also include generating a configuration code for the timezone + keyboard layout + audio settings,
      and also reading such a code. The GRUB installation MUST warn before overwriting anything.

### Performance

- [ ] Check if sasteroids still have performance issues on the sempron test machine.
- [ ] Check if koules still have timing/sound issues on the sempron test machine.

### Virtualization

- [ ] Enable 3D acceleration by default for the OVA, and check that kitty, GLFW and similar programs still work.

### Refactoring

- [ ] Split out all custom Tiny Hat programs into one or more separate repos.
- [ ] Evaluate possible solutions for vendoring. Is the `vendor` tag still needed?

### Buildpath

- [ ] LLVM: libLTO.so and libRemarks.so still contain /startdir/ (the build path), so llvm has "options leakpath" for now.
      libclc has it too: its libclc.a bitcode archives contain the build path.
      Find where it comes from (readelf -d, strings) and remove it, then drop "options leakpath".

### External

- [ ] Report all the issues found in Arch Linux packages as part of creating Tiny Hat to the Arch Linux GitLab page.
- [ ] Make it possible to install a `tinyhat-desktop` package on Arch Linux and get a similar experience on Arch.
- [ ] python-pyxel with thin LTO on i586 without SSE fails in LLVM (Rust 1.99.1) with "Do not know how to split this
      operator's operand!"; the TINYBUILD sets CARGO_PROFILE_RELEASE_LTO=false. Reduce it to a small test case and
      report it to Rust/LLVM.
- [ ] Ask fish upstream to update chacha20 to 0.10.2 in Cargo.lock: 0.10.0 uses SSE4.1 in its SSE2 code, so fish
      crashed with SIGILL on CPUs with SSE2 but without SSE4.1. The TINYBUILD updates it for now.
