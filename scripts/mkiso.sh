#!/bin/sh
main() {
set -eu
umask 022
top=$(dirname "$(dirname "$(readlink -f "$0")")")
: "${SOURCE_DATE_EPOCH:?is not set; make, build.sh and scripts/rebuild.sh set it}"
export SOURCE_DATE_EPOCH
img=$1
out=$2
name=$(basename "$img" .img)
work=$top/build/img/$name
br=$top/build/buildroot
isod=$work/iso
tools=$work/isotools
esp_mib=4
pkg() { python3 "$top/scripts/pkg.py" repofile "$top/build/repo" i486 "$1"; }
efi_modules="fat part_msdos part_gpt part_apple iso9660 efi_gop font gfxterm gfxmenu png search search_label normal linux echo test sleep reboot halt configfile cpuid loadenv probe smbios regexp"
pc_modules="biosdisk iso9660 search search_label normal linux linux16 chain drivemap vbe echo test sleep reboot halt configfile cpuid font gfxterm gfxmenu png loadenv probe smbios regexp"
arm_modules="fat part_msdos part_gpt iso9660 efi_gop font gfxterm gfxmenu png search search_label normal linux echo test sleep reboot halt configfile loadenv probe smbios regexp"
[ -f "$work/root/boot/vmlinuz" ] || {
  echo "missing boot tree in $work (is $name.img built?)" >&2
  exit 1
}
rm -rf "$isod" "$tools" "$out.tmp"
mkdir -p "$isod/boot/grub/i386-pc" "$isod/efi/boot" "$isod/.disk" "$tools/grub" "$tools/grub64"
cp -a "$work/root/." "$isod/"
number=$(python3 "$top/scripts/distro.py" platforms | tr ' ' '\n' | grep -nx "${name#tinyhat-}" | cut -d: -f1)
uuid=$(date -u -d "@$SOURCE_DATE_EPOCH" +%Y-%m-%d-%H-%M-%S)-$(printf %02d "${number:-0}")
isodate=$(echo "$uuid" | tr -d -)
: > "$isod/.disk/$uuid.uuid"
part() { sfdisk -d "$img" | sed -n "s/.*img$1 : start= *\([0-9]*\), size= *\([0-9]*\),.*/\1 \2/p"; }
dos=$(part 1)
{ dd if="$img" bs=512 count=2048 status=none; dd if="$img" bs=512 skip="${dos% *}" count="${dos#* }" status=none; } |
  gzip -9n > "$isod/tinyhat/disk.gz"
echo "$dos $(part 2)" > "$isod/tinyhat/layout"
printf 'search --set=root --file /.disk/%s.uuid\nset prefix=($root)/boot/grub\nset th_mode=none\nset th_iso=1\n' "$uuid" > "$tools/eficfg"
printf 'set th_mode=none\nset th_iso=1\n# tinyhat\n' > "$tools/pccfg"
bsdtar -xf "$(pkg grub)" -C "$tools/grub" usr/bin/grub-mkimage usr/lib/grub/i386-pc usr/lib/grub/i386-efi
efi64=
python3 "$top/scripts/distro.py" platform "${name#tinyhat-}" boot | grep -qw efi64 && efi64=1
if [ "$name" = tinyhat-aarch64 ]; then
  mkdir -p "$tools/grubarm/usr/lib/grub"
  cp -a "$top/build/buildroot-aarch64/usr/lib/grub/arm64-efi" "$tools/grubarm/usr/lib/grub/"
  "$top/scripts/inbuildroot.sh" "$br" --bind "$work" /img \
    /img/isotools/grub/usr/bin/grub-mkimage -d /img/isotools/grubarm/usr/lib/grub/arm64-efi -O arm64-efi \
    -o /img/iso/efi/boot/bootaa64.efi -c /img/isotools/eficfg -p /boot/grub $arm_modules
  truncate -s "${esp_mib}M" "$isod/efi.img"
  "$top/scripts/x86_64-tool.sh" mkfs.fat --invariant -F 16 -s 1 "$isod/efi.img" >/dev/null
  "$top/scripts/x86_64-tool.sh" mcopy -s -i "$isod/efi.img" "$isod/efi" ::/
  find "$isod" -exec touch -h -d "@$SOURCE_DATE_EPOCH" {} +
  "$top/scripts/x86_64-tool.sh" xorriso -as mkisofs -rational-rock \
    --modification-date="$isodate" \
    -V TINYHAT -A TINYHAT \
    --efi-boot efi.img -efi-boot-part --efi-boot-image \
    -o "$out.tmp" "$isod"
  mv "$out.tmp" "$out"
  rm -rf "$isod" "$tools"
  exit 0
fi
if [ -n "$efi64" ]; then
  bsdtar -xf "$(pkg grub-efi64)" -C "$tools/grub64" opt/grub-efi64/usr/bin/grub-mkimage opt/grub-efi64/usr/lib/grub/x86_64-efi
fi
"$top/scripts/inbuildroot.sh" "$br" --bind "$work" /img \
  /img/isotools/grub/usr/bin/grub-mkimage -d /img/isotools/grub/usr/lib/grub/i386-efi -O i386-efi \
  -o /img/iso/efi/boot/bootia32.efi -c /img/isotools/eficfg -p /boot/grub $efi_modules
"$top/scripts/inbuildroot.sh" "$br" --bind "$work" /img \
  /img/isotools/grub/usr/bin/grub-mkimage -d /img/isotools/grub/usr/lib/grub/i386-pc -O i386-pc-eltorito \
  -o /img/iso/boot/grub/i386-pc/eltorito.img -c /img/isotools/pccfg -p /boot/grub $pc_modules
if [ -n "$efi64" ]; then
  "$top/scripts/inbuildroot.sh" "$br" --bind "$work" /img \
    /img/isotools/grub64/opt/grub-efi64/usr/bin/grub-mkimage -d /img/isotools/grub64/opt/grub-efi64/usr/lib/grub/x86_64-efi -O x86_64-efi \
    -o /img/iso/efi/boot/bootx64.efi -c /img/isotools/eficfg -p /boot/grub $efi_modules
fi
truncate -s "${esp_mib}M" "$isod/efi.img"
"$top/scripts/x86_64-tool.sh" mkfs.fat --invariant -F 16 -s 1 "$isod/efi.img" >/dev/null
"$top/scripts/x86_64-tool.sh" mcopy -s -i "$isod/efi.img" "$isod/efi" ::/
find "$isod" -exec touch -h -d "@$SOURCE_DATE_EPOCH" {} +
"$top/scripts/x86_64-tool.sh" xorriso -as mkisofs -rational-rock \
  --modification-date="$isodate" \
  -V TINYHAT -A TINYHAT \
  -b boot/grub/i386-pc/eltorito.img -no-emul-boot -boot-load-size 4 -boot-info-table \
  --grub2-boot-info --grub2-mbr "$tools/grub/usr/lib/grub/i386-pc/boot_hybrid.img" \
  --efi-boot efi.img -efi-boot-part --efi-boot-image \
  -o "$out.tmp" "$isod"
max_mib=$(python3 "$top/scripts/distro.py" platform "${name#tinyhat-}" iso_max_mib)
iso_mib=$((($(stat -c %s "$out.tmp") + 1048575) / 1048576))
[ "${TINYHAT_FAST_COMPRESSION:-}" = 1 ] || [ "$iso_mib" -le "$max_mib" ] || {
  echo "mkiso.sh: $out is $iso_mib MiB, over the $max_mib MiB limit (iso_max_mib in distro.toml)" >&2
  exit 1
}
mv "$out.tmp" "$out"
rm -rf "$isod" "$tools"
}
main "$@"; exit
