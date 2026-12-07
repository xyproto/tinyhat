## Plans

- [ ] Add a GRUB program called "Boot Options", where users can select which GRUB option should be default,
      how long the boot menu timeout should be and also if the system should be attempted loaded to RAM or not.
- [ ] Fix a typo in the background image help text so that it says "Left click a window title" instead of right.
- [ ] The C64 example program does not appear to run properly in the `x86_64_v3` edition. This needs a fix.
- [ ] Add `lg` as default alias for `lazygit` and/or a symlink.
- [ ] Upgrade FreeDOS 1.4 to T2610 or later.
- [ ] Add Tiled, or a similar application written in C+GTK4.
- [ ] When closing LibreSprite with alt-shift-w and it asks if the user wants to save,
      don't close the window after N seconds. LibreSprite is an exception.
- [ ] Fix the desktop shortcut to "Interactive Way To Go" in TinyFox, and to "Algernon documentation".
      `xdg-open` related?
- [ ] Ape Toss when launched under `DOSBox-X` misses a row of pixels at the top? This needs a fix.
- [ ] `sudo pacman -S kitty`, `sudo pacman -S firefox` and `sudo pacman -S lutris` work after booting tinyfoxhat32 (once
      the versioned provides above are in place), and there is a menu entry for installing and starting Lutris.
      The same goes for Wine.
- [ ] Add the resolution chooser to the hat right-click menu.
- [ ] If the machine has a slow GPU, change the desktop description for Bonzomatic. Otherwise, let it be just "Bonzomatic".
- [ ] If a file is edited after booting FreeDOS, make sure that can be persistent too.
      Also, it should show up in ~/freedos when booting Tiny Hat, if possible.
- [ ] Skip the "Install audio packages" menu option.
- [ ] Don't let `sudo pacman -S pro-audio` on i686 try to ask for the username for gitlab.archlinux.org.
- [ ] Add an installer program to the live image, for installing Tiny Hat to a harddrive.
      This could be launchable from the GRUB menu and be a unique installation experience,
      that uses graphical mode and asks for timezone + keyboard layout + audio settings + partitions.
      Also include generating a configuration code for the timezone + keyboard layout + audio settings,
      and also reading such a code. The GRUB installation MUST warn before overwriting anything.
- [ ] Make it easy to find a set of chiptune-like samples from the included music trackers.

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
- [ ] Make it possible to install a `tinyfoxhat-desktop` package on Arch Linux and get a similar experience on Arch.
- [ ] python-pyxel with thin LTO on i586 without SSE fails in LLVM (Rust 1.99.1) with "Do not know how to split this
      operator's operand!"; the TINYBUILD sets CARGO_PROFILE_RELEASE_LTO=false. Reduce it to a small test case and
      report it to Rust/LLVM.
- [ ] Ask fish upstream to update chacha20 to 0.10.2 in Cargo.lock: 0.10.0 uses SSE4.1 in its SSE2 code, so fish
      crashed with SIGILL on CPUs with SSE2 but without SSE4.1. The fish TINYBUILD updates it for now.
