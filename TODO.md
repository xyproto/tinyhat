## Plans

### For 1.0.11

- [ ] Not all windows can be maximized. Do nothing for the ones that would end up with the same
      window size.
- [ ] Check that `sudo pacman -S kitty`, `firefox` and `lutris` work after boot.
- [ ] Check if `sasteroids` still have performance issues on the sempron test machine.
- [ ] Check if `koules` still have timing/sound issues on the sempron test machine (I think it's solved, but double check).
- [ ] Add an `ok` alias or symlink for `true`.

### For 1.0.12

- [ ] Use tiny386 with the wine patch + tinywine v0.0.1.
- [ ] Support Windows games also on aarch64 and RISC-V by using `tinywine`.
- [ ] Add a RISC-V (riscv64) release of Tiny Hat.
- [ ] On the SSH server mouseover, add the IP address, like "The SSH server is running (x.x.x.x)".
- [ ] Split out all custom Tiny Hat programs into one or more separate repos.
- [ ] In the Game Explorer, only wine/package jobs needs to wait for each other, the rest can run
      in parallel without a "Please wait, another installation is running" message.
- [ ] Add Tiled, or a similar application written in C+GTK4.
- [ ] Make DOSBox-X run `keyb` with the current keyboard layout at start, like `keyb no` for Norwegian.

### For a future version

- [ ] Consider enabling 3D acceleration for the OVA files, together with checking if kitty, GLFW etc still work.
- [ ] Support JPEG XL everywhere: viewing, thumbnails and saving in every image-capable program (gdk-pixbuf loader for
      GTK4 apps like tinyhat-view and Tiny Hat Files, imlib2's jxl loader, SDL3_image, TinySurf/NetSurfy, LibreSprite,
      GrafX2, raylib), with `.jxl` file associations. libjxl (and highway) are packaged but denied in the image today
      (distro.toml `[deny] image` and the imlib2 `jxl.so` exclude); weigh the size and RAM cost on i486 first.
- [ ] Add a creative hub web page, where users can browse, run, vote for and share
      programs for SNES, C64, TIC80 etc, with a C+GTK4 application for browsing,
      downloading and running them. Perhaps using an existing page like itch.io?

### Issues that should be fixed and/or reported upsteam.

- [ ] Report all issues found in Arch Linux packages, as part of creating Tiny Hat, upstream.
- [ ] python-pyxel with thin LTO on i586 without SSE fails in LLVM (Rust 1.99.1) with "Do not know how to split this
      operator's operand!"; the TINYBUILD sets CARGO_PROFILE_RELEASE_LTO=false. Reduce it to a small test case and
      report it to Rust/LLVM.
- [ ] Ask fish upstream to update chacha20 to 0.10.2 in Cargo.lock: 0.10.0 uses SSE4.1 in its SSE2 code, so fish
      crashed with SIGILL on CPUs with SSE2 but without SSE4.1. The TINYBUILD updates it for now.

### Maybe

- [ ] Make it possible to install a `tinyhat-desktop` package on Arch Linux and get a similar experience on Arch.
