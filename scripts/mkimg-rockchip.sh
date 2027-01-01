#!/bin/sh
main() {
set -eu
umask 022
top=$(dirname "$(dirname "$(readlink -f "$0")")")
: "${SOURCE_DATE_EPOCH:?is not set; make, build.sh and scripts/rebuild.sh set it}"
export SOURCE_DATE_EPOCH
out=$1
initrd=$2
rootimg=$3
kernel=$4
work=$top/build/img/$(basename "$out" .img)
boot_mib=64
lead_mib=16
pkg() { python3 "$top/scripts/pkg.py" repofile "$top/build/repo" aarch64 "$1"; }
rm -rf "$work"
mkdir -p "$work/root/tinyhat" "$work/boot/extlinux" "$work/boot/screens" "$work/u-boot"
bsdtar -xf "$(pkg u-boot-rk3326)" -C "$work/u-boot" usr/lib/u-boot/rk3326/u-boot-rockchip.bin
cp "$kernel" "$work/boot/Image"
cp "$kernel.dtbs/"rk3326-*.dtb "$work/boot/"
for screen in "$kernel.dtbs/"rk3326-screen-*.dtbo; do
  cp "$screen" "$work/boot/screens/${screen##*/rk3326-screen-}"
done
cp "$top/config/rockchip/extlinux.conf" "$work/boot/extlinux/"
"$top/scripts/mkreleasecpio.sh" "$initrd" "$work/boot/initramfs.img" "$TINYHAT_ARCH"
cp "$rootimg" "$work/root/tinyhat/root.sfs"
find "$work" -exec touch -h -d "@$SOURCE_DATE_EPOCH" {} +
"$top/scripts/mkbootfat.sh" "$work/boot.img" "$boot_mib" "$work/boot" >/dev/null
rm -f "$out.tmp"
"$top/scripts/mkdisk.sh" "$out.tmp" "$work/root" "$work/boot.img" c "$boot_mib" \
  "" "" "$lead_mib" first
uboot=$work/u-boot/usr/lib/u-boot/rk3326/u-boot-rockchip.bin
[ "$(stat -c %s "$uboot")" -le $((lead_mib * 1048576 - 32768)) ] || { echo "mkimg-rockchip.sh: U-Boot does not fit before the first partition" >&2; exit 1; }
dd if="$uboot" of="$out.tmp" bs=512 seek=64 conv=notrunc status=none
mv "$out.tmp" "$out"
rm -rf "$work"
}
main "$@"; exit
