<img alt="Logo" src="img/tinyhat.svg" width=32>

# Tiny Hat

This is a Linux distro based on Arch Linux, archlinux32 and Arch Linux ARM, with a few custom packages on top.

Tiny Hat uses only 50 to 92 MiB of RAM after booting (50 for `i686`, 77 for `x86_64` and 92 for the Anbernic RG351V, with a terminal and `htop` running), and can be booted from a >= 1GB USB stick.

It comes with a few small games, an easy way to install and run more games and several example programs for getting into retro game development.

It also uses a modern stack of libraries, with dwl / Wayland, SDL3 and GTK4.

One possible use is to buy a cheap x86 machine for younger members of a family, to ~completely brain wash~ inspire them into getting into graphics programming and appreciating retro games, perhaps as a Christmas present.

* There's an article about Tiny Hat here: [The Register - Tiny Hat puts old PCs back in the game](https://www.theregister.com/os-platforms/2026/12/03/tiny-hat-puts-old-pcs-back-in-the-game/5313940).
* And one here, in Norwegian: [kode24](https://www.kode24.no/artikkel/nordmann-bak-linux-distroen-tiny-hat-veldig-godt-mottatt/281646).
* Tiny Hat also reached the Hacker News front page the 24th of December 2026.
* Tiny Hat is on [DistroWatch](https://distrowatch.com/table.php?distribution=tinyhat) too.

### Main features

* Uses between 50 and 92 MiB of RAM after booting into the `dwl` desktop.
* Modern libraries like SDL3 and GTK4.
* Latest Linux kernel, configured and patched specifically for Tiny Hat.
* Comes with example programs for many platforms and an easy way to open, build and run them.
* Compiles as much as possible with `clang`.
* Uses only KMSCON + Wayland, not X.
* "Homebrew Search" makes it easy to download and run programs.
* Few distractions: no upgrade notifications and no video streaming out of the box (uses the more limited TinySurf browser, but it's possible to install other browsers).
* Supports a wide range of devices, from old-ish x86 computers to Raspberry Pi to handhelds.
* Is mainly about *developing* retro games, but also supports retro gaming.

### Editions

The supported platforms right now are:

* `i686` (32-bit x86 with SSE2)
* `x86_64` (64-bit x86 without AVX2)
* `x86_64_v3` (64-bit x86 with AVX2)
* `aarch64` (64-bit ARM)
* `rpi3` (Raspberry Pi 3, 3A+ and 3B+)
* `rpi4` (Raspberry Pi 4 and 400)
* `rpi5` (Raspberry Pi 5)
* `rk3326` (Anbernic RG351V, handheld)

And these are newly added / experimental, and need more testing:

* `gpi1` (Raspberry Pi Zero 2 W in a Retroflag GPi Case 1)
* `rk3326` on the Anbernic RG351P, RG351M and RG351MP, R36S, ODROID-GO Advance, ODROID-GO Super and GameForce Chi. The model is detected when it starts. If the screen stays black on an R36S or RG351MP, copy one of the files in `screens` on the SD card to `screen.dtbo` next to that folder and try again.
* `i486` (486 computers and 486 emulators, 320x200 with 256 colors, 32 MiB of RAM or more, lighter applications, more lazy loaded services)

### Screenshots

| Tiny Hat i686                                                                           | Tiny Hat x86_64                                                                             | Tiny Hat aarch64                                                                                 |
|----------------------------------------------------------------------------------------------------|------------------------------------------------------------------------------------------------|---------------------------------------------------------------------------------------------------|
| <img width="1280" height="800" alt="Tiny Hat 1.0.14 on i686" src="img/tinyhat-i686-1.0.14.png" /> | <img width="1280" height="800" alt="Tiny Hat 1.0.14 on x86_64" src="img/tinyhat-x86_64-1.0.14.png" /> | <img width="1280" height="800" alt="Tiny Hat 1.0.14 on ARM" src="img/tinyhat-aarch64-1.0.14.png" /> |


### Goals

The goals for this distro are:

* Use less than 100 MiB of memory after booting.
* Use around 700M of disk space (currently uses a bit more, but still usable on a 1GB USB stick).
* Use modern libraries, frameworks and protocols (SDL3, Wayland).
* To be possible to use on a 32-bit or 64-bit x86 machine with little ram and disk space, for:
  * Retro gaming (ScummVM, DosBox-X and ZSNES).
  * Playing whichever DOS games are on the first harddrive, after booting from an USB stick.
  * Creating graphics / pixel art (LibreSprite, Grafx2).
  * Creating music / tracking (Fast Tracker II /ft2-clone, Protracker 2 / pt2-clone, Furnace, Impulse Tracker / schismtracker, littlegptracker).
  * Programming in C with SDL3 and/or Raylib and/or fluidsynth, with tab completion in Orbiton.
  * Debugging with gdb and Orbiton.
  * Catching out-of-bounds bugs in C with `cc --config=bounds-safety.cfg`, which traps out-of-bounds array access and buffer overflows in the C library functions. `<ptrcheck.h>` lets code written for clang's `-fbounds-safety` build too.
  * Programming in Assembly with nasm.
  * Programming for SNES with cc65.
  * Game programming with Fennel and LÖVE.
  * Using a simple browser (TinySurf) + packet sniffer (jomon) + ssh client / server / scp (dropbear).
  * Running old Windows games and programs (Wine).
  * Programming in C.
* Be straightforward to use for old DOS and Arch Linux users alike.
* Be not impossible to use for brand new users.
* Have reproducible builds.

Its boot menu also has MemTest86+ and FreeDOS with free DOS games, EDIT, NASM and DEBUG. FreeDOS runs from the TINYDOS drive (the boot partition), so what is saved there stays, and Tiny Hat shows the same files in `~/freedos`.

The design of Tiny Hat is a bit opinionated, with no GTK2, GTK3, SDL1, SDL2, Qt, perl, python2, X11 or Xorg packages installed by default. It comes with GTK4, SDL3 and good Wayland support, though. The packages are compiled with clang/lld, with the latest available Linux kernel (either stable, or rc if it contains patches that might be useful) and fish as the default shell for users.

### Emulators and compilers

Emulators and game engines:

* DOSBox-X (DOS), ScummVM (adventure games), ZSNES (SNES), mGBA (Game Boy Advance), VICE (Commodore 64 and other Commodore computers)
* Nestopia (NES), BlastEm (Mega Drive / Genesis) and Fuse (ZX Spectrum), as libretro cores run by `tinyhat-play`
* TIC-80 (fantasy console) and Octo (CHIP-8)
* Wine (Windows programs)

Compilers and languages:

* C and C++: clang and lld (the default compiler), tcc, Brim, gdb, make and ccache
* Assembly: nasm
* Retro targets: cc65 (6502: NES, C64 and others), pvsneslib (SNES), clang with gba-dev (GBA), z88dk (Z80, ZX Spectrum) and Open Watcom (DOS)
* Windows: `winegcc` builds Win32 and Win64 programs (see `~/cprojects/win32` and `~/cprojects/win64`)
* Scripting: Python (with Pyxel and turtle), LÖVE with Lua and Fennel, bwBASIC, fish and bash

### Reproducible builds

* Each release has a `SHA256SUMS` file with the SHA256 hash sum, as well as a detached GPG signature for the hash sum named `SHA256SUMS.asc`.
* One can verify the image hash sum file with `gpg --verify SHA256SUMS.asc SHA256SUMS` and then `sha256sum -c SHA256SUMS`.
* Each build of an image (like `build/tinyhat-1.0.9-i686.img`) is reproducible and bit-identical.

### Dependencies for building the images from scratch

Building needs an Arch Linux host with `base` and `base-devel`. The other build tools come from the build environment
that the build sets up from prebuilt Arch Linux packages. `make` checks for the packages below and names any that are
missing.

For `make i486`, `make i686`, `make x86_64`, `make x86_64_v3`, `make aarch64`, `make rpi3`, `make gpi1`, `make rpi4`, `make rpi5` and `make rk3326`:

    bash bubblewrap cpio git ninja python rust

Every package is built from source, from a `TINYBUILD` file in `packages/`. `makep` builds them, in a bubblewrap
sandbox, and both are written in [tinyshell](https://github.com/xyproto/tinyshell), a small shell for packaging. clang is
the default compiler. There are three build environments: x86_64 (for the x86_64 and x86_64_v3 editions), i486 (for
the i486 and i686 editions, bootstrapped from x86_64) and aarch64 (for the ARM editions, cross-compiled from x86_64).

`make dist` also needs a GnuPG secret key, for signing `SHA256SUMS`.

For `make run`, `make qemutest` and `make boottest`, these packages are also needed:

    edk2-aarch64 imagemagick qemu-system-aarch64 qemu-system-x86

For `make autoupdate`, these packages are needed along with `git` and `python`:

    nvchecker pacman-contrib python-jq python-lxml

### Installation

#### From Linux, UNIX or FreeBSD

* Download the image for your computer from the [release page](https://github.com/xyproto/tinyhat/releases): `tinyhat-x86_64_v3-1.0.15.img.gz` for a 64-bit PC from about 2015 or newer (AVX2), `tinyhat-x86_64-1.0.15.img.gz` for other 64-bit PCs, `tinyhat-i686-1.0.15.img.gz` for a 32-bit PC with SSE2 and `tinyhat-i486-1.0.15.img.gz` for older ones, down to a 486 (or clone this repo, install the dependencies and run `make i686` and so on).
* Run `sudo fdisk -l` to list all drives, try to identify the USB drive you want to flash the image to.
* Remember the drive name, for example `/dev/sdq`. Be 100% sure to use the USB drive and not an internal harddrive!
* The `.img.gz` file is compressed, so never `dd` it directly to the drive. Unpack it on the fly instead, with this command, but replace `sdq` with your drive. Please wait and think for 3 seconds and double check the `of` value before pressing return:
   * `gzip -dc tinyhat-i686-1.0.15.img.gz | sudo dd of=/dev/sdq bs=4M iflag=fullblock conv=fsync status=progress`
* Or use `./burn.sh sdq tinyhat-i686-1.0.15.img.gz`, which unpacks the image by itself and refuses to write to drives that look like internal harddrives.

#### From Windows

* Download the `.img.gz` file from the [release page](https://github.com/xyproto/tinyhat/releases).
* Write it to a USB drive with [Rufus](https://rufus.ie/) or [Raspberry Pi Imager](https://www.raspberrypi.com/software/) (choose "Use custom"). Both are signed programs that most Windows systems, including company administered ones, allow.
* Or skip the USB drive and run the `.ova` file in [VirtualBox](https://www.virtualbox.org/).

### Booting

* Just plop the USB drive into the x86 computer you wish to boot and turn on the computer.
* The `.iso` file can be burned to a CD, or used in a virtual machine.
* For a Raspberry Pi or a handheld, write `tinyhat-rpi3-1.0.15.img.gz`, `tinyhat-gpi1-1.0.15.img.gz`, `tinyhat-rpi4-1.0.15.img.gz`, `tinyhat-rpi5-1.0.15.img.gz` or `tinyhat-rk3326-1.0.15.img.gz` to an SD card instead (unpacked, as above, or with Raspberry Pi Imager, which unpacks it by itself), and plop that in. `tinyhat-aarch64-1.0.15.img.gz` is for other 64-bit ARM computers with UEFI.
* If needed, press F10, Del or F2 repeatedly at boot to get into the BIOS, where it is possible to select that the system should boot from the USB drive before the harddrive.

### Tooling

This `README.md` file, design choices and package selection is human made. AI tooling has been used for creating the `Makefile`, adding test scripts, debugging why some program fails to start etc. Time consuming testing on real hardware has been done by a human (me).

### Upgrading

* Currently, the best way to upgrade Tiny Hat is to backup files and then place the latest version on a memory stick or SD card.
* Upgrading with `pacman` on x86_64, aarch64, rpi3, gpi1, rpi4, rpi5 and rk3326 should work.
* `i486`, `i686` and `x86_64_v3` may rely more on building packages from source, since there are no up to date Arch Linux package repositories for these (archlinux32 requires SSE and some of the packages are out of date).
* It should also be possible to select "Upgrade Tiny Hat to main" from the menu, but this feature is experimental.

### Installing Firefox

Select "Install Firefox" from the application menu.

### Licenses

The licenses are generated during the build (`make licenses` writes them to `build/licenses`). In Tiny Hat they are in `/usr/share/licenses/tinyhat`, and each release includes them as `tinyhat-licenses-<version>.tar.gz`.

### Contributing to Tiny Hat

See [CONTRIBUTING.md](CONTRIBUTING.md).

### General

* Version: 1.0.15
* License: BSD-3
