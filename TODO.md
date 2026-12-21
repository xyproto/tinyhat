## Plans

### For 1.0.12

- [ ] Reduce the memory use, disk use and boot speed further.
- [ ] Find out why the card game Solitude performs horribly (at least on the Sempron) and fix it,
      or replace it with another card game.

### For 1.0.13

- [ ] Use Linux 7.4 for all platforms except i486.
- [ ] Make 32-bit Windows programs that import `api-ms-win-crt-*` (UCRT) start on aarch64 with `tinywine`.
- [ ] Let dwl decorate Wine windows. Patch winewayland to hide the Wine-drawn caption and border (keeping menu bars),
      like winex11's `Decorated` mode, with a registry switch to get the Wine caption back. win32u already does the
      work (`get_visible_rect`, `decorated_mode` from `HKCU\Software\Wine\X11 Driver` "Decorated", also per app
      in AppDefaults): winewayland only needs a `pGetWindowStyleMasks` like `X11DRV_GetWindowStyleMasks` (top-level
      windows with WS_CAPTION, not tool or layered windows). dwl tabs are off by default, so dwl must then give
      these windows a title tab with a close button, or they lose their only title bar.
- [ ] Support JPEG XL everywhere: viewing, thumbnails and saving in every image-capable program (gdk-pixbuf loader for
      GTK4 apps like tinyhat-view and Tiny Hat Files, imlib2's jxl loader, SDL3_image, TinySurf/NetSurfy, LibreSprite,
      GrafX2, raylib), with `.jxl` file associations. libjxl (and highway) are packaged but denied in the image today
      (distro.toml `[deny] image` and the imlib2 `jxl.so` exclude); weigh the size and RAM cost on i486 first.
- [ ] Add a creative hub web page, where users can browse, run, vote for and share
      programs for SNES, C64, TIC80 etc, with a C+GTK4 application for browsing,
      downloading and running them. Perhaps using an existing page like [itch.io](https://itch.io)?
      OpenGameArt? github?
- [ ] Improve the TinySurf browser so that more major web pages can work with it.

### For a future version

- [ ] Make `alt-shift-w` quit programs in the console modes too (dwl closes every window with it, and console fish
      exits on it): make Orbiton quit on ESC W (xyproto/vt key parsing) and check SDL KMSDRM programs started from
      the console.
- [ ] Make the CHIP-8 example run when booting into Orbiton directly, where it now shows only a mouse pointer.
- [ ] TinySurf on github.com: the hero stays at `opacity:0` because hydration fails. Adding `reportError`, an
      EventTarget fallback for AbortSignal (`EventTarget.prototype.addEventListener.call(signal, ...)`) and
      constructable stylesheets (`new CSSStyleSheet()`, `adoptedStyleSheets`) removes every JS error, but then the
      page needs 47 seconds of QuickJS time before anything shows. The diff is in
      build/qmt/surf/tinysurf-js-compat.diff; it needs a JS time budget or lazy script execution first.
- [ ] Add `tinyhat-tiles`, a C+GTK4 or C+SDL3 tile editor that reads and writes Tiled TMJ/TMX
      and exports C arrays for GBA and SNES.
- [ ] Add a RISC-V (riscv64) release of Tiny Hat.
- [ ] Split out all custom Tiny Hat programs into one or more separate repos.
- [ ] Make a complete workflows + tutorial for each platform, including music and graphics.

### Issues that should be fixed, packaged and/or reported upsteam

- [ ] Report all issues found in Arch Linux packages, as part of creating Tiny Hat, upstream.
- [ ] python-pyxel with thin LTO on i586 without SSE fails in LLVM (Rust 1.99.1) with "Do not know how to split this
      operator's operand!"; the TINYBUILD sets CARGO_PROFILE_RELEASE_LTO=false. Reduce it to a small test case and
      report it to Rust/LLVM.
- [ ] Ask fish upstream to update chacha20 to 0.10.2 in Cargo.lock: 0.10.0 uses SSE4.1 in its SSE2 code, so fish
      crashed with SIGILL on CPUs with SSE2 but without SSE4.1. The TINYBUILD updates it for now.
- [ ] Make it possible to install a `tinyhat-desktop` package on Arch Linux and get a similar experience on Arch.
