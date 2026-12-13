#!/bin/sh
main() {
set -eu
umask 022
top=$(dirname "$(dirname "$(readlink -f "$0")")")
: "${SOURCE_DATE_EPOCH:?is not set; make, build.sh and scripts/rebuild.sh set it}"
export SOURCE_DATE_EPOCH
out=$1
initrd=$2
sfs=$3
kernel=$4
work=$top/build/img/$(basename "$out" .img)
boot_mib=128
pkg() { python3 "$top/scripts/pkg.py" repofile "$top/build/repo-aarch64" aarch64 "$1"; }
rm -rf "$work"
mkdir -p "$work/root/tinyhat"
bsdtar -xf "$(pkg raspberrypi-bootloader)" -C "$work" boot
cp "$kernel" "$work/boot/kernel8.img"
cp "$kernel".dtbs/*.dtb "$work/boot/"
for pair in bcm2837-rpi-3-b:bcm2710-rpi-3-b bcm2837-rpi-3-b-plus:bcm2710-rpi-3-b-plus \
  bcm2837-rpi-3-a-plus:bcm2710-rpi-3-a-plus bcm2837-rpi-zero-2-w:bcm2710-rpi-zero-2-w \
  bcm2837-rpi-cm3-io3:bcm2710-rpi-cm3 bcm2712-d-rpi-5-b:bcm2712d0-rpi-5-b; do
  [ ! -f "$work/boot/${pair%%:*}.dtb" ] || cp "$work/boot/${pair%%:*}.dtb" "$work/boot/${pair#*:}.dtb"
done
cp "$top/config/rpi/config.txt" "$top/config/rpi/cmdline.txt" "$work/boot/"
cp "$initrd" "$work/boot/initramfs.img"
cp "$sfs" "$work/root/tinyhat/root.sfs"
find "$work" -exec touch -h -d "@$SOURCE_DATE_EPOCH" {} +
truncate -s "${boot_mib}M" "$work/boot.img"
mtools=$(python3 -c 'import sys; sys.path.insert(0, sys.argv[1]); import pkg; print(pkg.arch_files(sys.argv[2], "x86_64")["mtools"])' "$top/scripts" "$top/build/repo")
mkdir -p "$work/mtools"
bsdtar -xf "$mtools" -C "$work/mtools" usr/bin
"$top/scripts/inbuildroot.sh" "$top/build/buildroot-x86_64" --bind "$work" /img \
  /bin/sh -ec 'mkfs.fat --invariant -F 32 -n TINYHATBOOT /img/boot.img >/dev/null; /img/mtools/usr/bin/mcopy -s -m -i /img/boot.img /img/boot/* ::/'
rm -rf "$work/mtools"
rm -f "$out.tmp"
"$top/scripts/mkdisk.sh" "$out.tmp" "$work/root" "$work/boot.img" c "$boot_mib" "$(python3 "$top/scripts/distro.py" get image-aarch64 rpi_max_mib)"
mv "$out.tmp" "$out"
rm -rf "$work"
}
main "$@"; exit
