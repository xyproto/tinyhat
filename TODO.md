## Plans

### For 1.0.13

- [ ] Drop the Broadcom Wi-Fi firmware for the rg351v image (rg351v uses MediaTek MT7601U).
- [ ] Make 32-bit Windows programs that import `api-ms-win-crt-*` (UCRT) start on aarch64 with `tinywine`.
- [ ] Remove PCIe support and PC hardware support from the rg351v kernel (NVMe, SATA, HDA and PCI sound, ACPI, vmwgfx,
      PCI Ethernet).
- [ ] Add the Ultima engines and data files back to ScummVM.
- [ ] Build Algernon with gccgo and `-Os`, to save space. It may need patches, or some parts left out.
- [ ] Build the Windows code in Wine with clang instead of mingw gcc, then test games on all platforms.
- [ ] Let dwl decorate Wine windows. Patch winewayland to hide the Wine-drawn caption and border (keeping menu bars),
      like winex11's `Decorated` mode, with a registry switch to get the Wine caption back. win32u already does the
      work (`get_visible_rect`, `decorated_mode` from `HKCU\Software\Wine\X11 Driver` "Decorated", also per app
      in AppDefaults): winewayland only needs a `pGetWindowStyleMasks` like `X11DRV_GetWindowStyleMasks` (top-level
      windows with WS_CAPTION, not tool or layered windows). dwl tabs are off by default, so dwl must then give
      these windows a title tab with a close button, or they lose their only title bar.
- [ ] Battery: sleep or hibernate at low power, let the red LED on the rg351v blink instead of just being on, and warn
      and power off in the console modes too (`tinyhat-status` does it for the desktop).
- [ ] Add a `rpi2w_gpi1` edition: Raspberry Pi Zero 2 W in a Retroflag GPi Case 1, based on rpi3. Needs the DPI screen
      (240x320, rotated to 320x240), PWM sound on GPIO 18 and 19, the power switch and a button map. Make the bar, the
      menus and the on-screen keyboard fit 320x240. See `tsoliman/Retroflag-GPi-case` and
      `Ri306/Retroflag-GPi-Case-Audio-Fix` on GitHub.
- [ ] Add m8c (Dirtywave M8 frontend, needs libserialport). Upstream already uses SDL3 and toggles fullscreen at
      `alt-enter`. Check that the audio goes through PipeWire.
- [ ] Build gcc for i686 with `--disable-bootstrap`, like for i486. The images only ship its libraries, and the LTO
      bootstrap takes about 3.5 hours.
- [ ] Lock the build directory of each package in `buildpackage.sh`, so that `rebuild.sh` waits when a full build is
      building the same package, instead of both failing.
- [ ] Reduce the memory use, disk use and boot speed further.
- [ ] Make `alt-shift-w` quit programs in the console modes too (dwl closes every window with it, and console fish
      exits on it): make Orbiton quit on ESC W (xyproto/vt key parsing) and check SDL KMSDRM programs started from
      the console.

### For 1.0.14

- [ ] Add a `rk3566` edition for the Anbernic RG353P/V/VS/PS, RG503 and RG ARC-D/S, and possibly the Powkiddy devices
      with the same chip (RGB30, RK2023, RGB10 Max 3, RGB20SX, X55). The device trees are in the kernel, and U-Boot has
      `anbernic-rgxx3-rk3566_defconfig`.
- [ ] Add a `rg351pm` edition for the Anbernic RG351P and RG351M, based on rg351v (same RK3326 chip and boot chain).
      Needs the `elida,kd35t133` panel (480x320, rotated), its device tree in U-Boot, and a check of the buttons, sound
      and battery.
- [ ] Add a creative hub web page, where users can browse, run, vote for and share
      programs for SNES, C64, TIC80 etc, with a C+GTK4 application for browsing,
      downloading and running them. Perhaps using an existing page like [itch.io](https://itch.io)?
      OpenGameArt? github?
- [ ] Support JPEG XL everywhere: viewing, thumbnails and saving in every image-capable program (gdk-pixbuf loader for
      GTK4 apps like tinyhat-view and Tiny Hat Files, imlib2's jxl loader, SDL3_image, TinySurf/NetSurfy, LibreSprite,
      GrafX2, raylib), with `.jxl` file associations. libjxl (and highway) are packaged but denied in the image today
      (distro.toml `[deny] image` and the imlib2 `jxl.so` exclude); weigh the size and RAM cost on i486 first.
- [ ] Add full support for more languages, like Chinese (including the Asian fonts for ScummVM, 38 MB).
- [ ] Make the CHIP-8 example run when booting into Orbiton directly, where it now shows only a mouse pointer.
- [ ] Split out all custom Tiny Hat programs into one or more separate repos.

### For a future version

- [ ] Improve the TinySurf browser so that more major web pages can work with it.
- [ ] Make a complete workflows + tutorial for each platform, including music and graphics.
- [ ] Add a RISC-V (riscv64) release of Tiny Hat.
- [ ] Add a Raspberry Pi Zero W2 release of Tiny Hat.

### Issues that should be fixed, packaged and/or reported upsteam

- [ ] Move `run-dir.patch` to tinyhat-bootsplash and tag a new version.
- [ ] Let the ZSNES Makefile use `$SYSROOT` when cross-compiling with clang, which has no `-print-sysroot`.
- [ ] Report all issues found in Arch Linux packages, as part of creating Tiny Hat, upstream.
- [ ] python-pyxel with thin LTO on i586 without SSE fails in LLVM (Rust 1.99.1) with "Do not know how to split this
      operator's operand!"; the TINYBUILD sets CARGO_PROFILE_RELEASE_LTO=false. Reduce it to a small test case and
      report it to Rust/LLVM.
- [ ] Ask fish upstream to update chacha20 to 0.10.2 in Cargo.lock: 0.10.0 uses SSE4.1 in its SSE2 code, so fish
      crashed with SIGILL on CPUs with SSE2 but without SSE4.1. The TINYBUILD updates it for now.
- [ ] Make it possible to install a `tinyhat-desktop` package on Arch Linux and get a similar experience on Arch.
