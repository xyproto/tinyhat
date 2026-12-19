## Plans

### For 1.0.11

- [ ] Not all windows can be maximized. Do nothing for the ones that would end up with the same
      window size.
- [ ] Check that `sudo pacman -S kitty`, `firefox` and `lutris` work after boot.
- [ ] Check if `sasteroids` still have performance issues on the sempron test machine.
- [ ] Check if `koules` still have timing/sound issues on the sempron test machine (I think it's solved, but double check).
- [ ] Add an `ok` alias or symlink for `true`.
- [ ] Let the i486 QEMU test on an emulated 486 CPU pass on the serial login, instead of waiting for the desktop.
- [ ] Find out why the aarch64 QEMU test reaches the desktop but gives no health report.
- [ ] Make koules save `.koules-levels` and `.koules-sdl-controls` in `~/.config/koules` instead of in `$HOME`.

### For 1.0.12

- [ ] Use tiny386 with the wine patch + tinywine v0.0.2.
- [ ] Support Windows games also on aarch64 and RISC-V by using `tinywine`.
- [ ] Add a RISC-V (riscv64) release of Tiny Hat.
- [ ] On the SSH server mouseover, add the IP address, like "The SSH server is running (x.x.x.x)".
- [ ] Split out all custom Tiny Hat programs into one or more separate repos.
- [ ] In the Game Explorer, only wine/package jobs needs to wait for each other, the rest can run
      in parallel without a "Please wait, another installation is running" message.
- [ ] Add `tinyhat-tiles`, a C+GTK4 or C+SDL3 tile editor that reads and writes Tiled TMJ/TMX
      and exports C arrays for GBA and SNES.
- [ ] Make DOSBox-X run `keyb` with the current keyboard layout at start, like `keyb no` for Norwegian.
- [ ] Treat the "Experimental development packages" warning as first time help, hidden when first time help is off.
- [ ] Remove DXVK from existing Wine prefixes in the Game Library when there is no Vulkan driver.
- [ ] Do not strip the RISC-V and C67 runtime libraries in the tcc package.
- [ ] Use `lowres-launcher` for more slow SDL games, like for `sasteroids` and `koules`.
- [ ] Add a fallback mirror for locking the aarch64 build environment, for when one ALARM mirror fails.
- [ ] Add `hello` and `turtle` Brim projects, using SDL3 or raylib, to the default `~/brimprojects`.
- [ ] Create `/run/user/1000` and set `XDG_RUNTIME_DIR` at boot when booting straight into Orbiton (needed by ZSNES, VICE and others).
- [ ] Make Alt+Shift+W quit every fullscreen emulator that Orbiton can start (VICE, octo, mGBA, Fuse, DOSBox-X, ZSNES, Nestopia), patched per emulator.
- [ ] Make the CHIP-8 example run when booting into Orbiton directly, where it now shows only a mouse pointer.
- [ ] Stop DOSBox-X from defaulting to `SDL_VIDEODRIVER=x11` on Linux, so that it runs on KMS when booting into Orbiton.
- [ ] Add a one-program mode to dwl, so that Orbiton can start GTK programs like zathura when booting into Orbiton.
- [ ] Stop low-RAM thrashing freezes (like Battle.net + Files on 463 MB) by setting `/sys/kernel/mm/lru_gen/min_ttl_ms` at boot.
- [ ] Make earlyoom kill Wine programs first and avoid dwl, the session and systemd (`--prefer` and `--avoid`).
- [ ] Kill the largest program on long memory pressure stalls (PSI), with systemd-oomd or a small C daemon, if a freeze remains.
- [ ] Use a smaller zram swap (a quarter of RAM) on computers with less than 512 MB RAM.
- [ ] Show clearly which program was killed or frozen, and why (low memory), when the OOM killer or a pressure kill acts.
- [ ] Fix the VICE errors when it is started from Orbiton: `tinyhat-usable`, `vice.log` and DriveROM.

### For a future version

- [ ] Consider enabling 3D acceleration for the OVA files, together with checking if kitty, GLFW etc still work.
- [ ] Support JPEG XL everywhere: viewing, thumbnails and saving in every image-capable program (gdk-pixbuf loader for
      GTK4 apps like tinyhat-view and Tiny Hat Files, imlib2's jxl loader, SDL3_image, TinySurf/NetSurfy, LibreSprite,
      GrafX2, raylib), with `.jxl` file associations. libjxl (and highway) are packaged but denied in the image today
      (distro.toml `[deny] image` and the imlib2 `jxl.so` exclude); weigh the size and RAM cost on i486 first.
- [ ] Add a creative hub web page, where users can browse, run, vote for and share
      programs for SNES, C64, TIC80 etc, with a C+GTK4 application for browsing,
      downloading and running them. Perhaps using an existing page like [itch.io](https://itch.io)?
- [ ] Make a complete workflows + tutorial for each platform, including music and graphics.

### Issues that should be fixed and/or reported upsteam.

- [ ] Report all issues found in Arch Linux packages, as part of creating Tiny Hat, upstream.
- [ ] python-pyxel with thin LTO on i586 without SSE fails in LLVM (Rust 1.99.1) with "Do not know how to split this
      operator's operand!"; the TINYBUILD sets CARGO_PROFILE_RELEASE_LTO=false. Reduce it to a small test case and
      report it to Rust/LLVM.
- [ ] Ask fish upstream to update chacha20 to 0.10.2 in Cargo.lock: 0.10.0 uses SSE4.1 in its SSE2 code, so fish
      crashed with SIGILL on CPUs with SSE2 but without SSE4.1. The TINYBUILD updates it for now.

### Maybe

- [ ] Make it possible to install a `tinyhat-desktop` package on Arch Linux and get a similar experience on Arch.
