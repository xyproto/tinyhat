## Plans

### For 1.0.16

- [ ] Compile the kernels with `-w`, for faster builds and smaller logs.
- [ ] Build more packages with `-O3`, as long as there is space in the images.
- [ ] Add a `h700` edition for the Anbernic RG35XX Plus, H, SP and 2024.
- [ ] Use LuaJIT instead of Lua where possible.
- [ ] Consider dropping `lua54`, unless `nmap` really needs it.
- [ ] Write a simpler gamepad test application.
- [ ] Include `yacc`, `lex`, `pax` and `ctags` (lightweight versions that does not need perl)
- [ ] Let idle CPU cores sleep deeper on the RK3326 handhelds, and test it carefully on the RG351V.
- [ ] Show a warning in the i486 edition when the disk is full.
- [ ] Add a menu entry for sharing a folder on the local network with Windows and macOS, off by default.
- [ ] Open shared folders on Windows and macOS machines.
- [ ] Merge the `tinyhat-cgoban`, `tinyhat-cool-retro-term`, `tinyhat-steam`, `tinyhat-waydroid` and `tinyhat-wine` packages into one package with a shared installer script.
- [ ] Build `tinyhat-play` and `tinyhat-retro` from one package directory, with the patches in one place.
- [ ] Merge the `tinyhat-pipewire-wait`, `tinyhat-speaker` and `tinyhat-sounds` packages.
- [ ] Let `keyb` be the only program that stores the keyboard layout.

### For 1.0.17

- [ ] Add a book reader / book search program, a bit like Homebrew Search but for books.
- [ ] Add support for Tinyverse, for sharing pixel art, music and gemini:// posts.
- [ ] Make the boot and shutdown animations configurable and shareable.

### For a future release

- [ ] Add support for printing.
- [ ] Support multiple languages and character sets.
- [ ] Write a tutorial for each platform, including music and graphics.
- [ ] Add a `h618` edition for the Orange Pi Zero 2, Zero 2W and Zero 3.

### Related applications

- [ ] Make `tinywin16` more capable.
- [ ] Make `tinysurf` more capable.

### Maybe

- [ ] Make the Tiny Hat desktop installable on Arch Linux too.
