#!/bin/sh
main() {
set -eu
if [ $# -lt 3 ]; then
  echo "usage: $0 OUT MIB|grow DIR..." >&2
  exit 1
fi
top=$(dirname "$(dirname "$(readlink -f "$0")")")
: "${SOURCE_DATE_EPOCH:?is not set}"
out=$1
size=$2
shift 2
w=$out.d
rm -rf "$w"
mkdir -p "$w/fd" "$w/c" "$w/mtools"
bsdtar -xf "$(python3 "$top/scripts/pkg.py" repofile "$top/build/repo" i486 tinyhat-freedos)" -C "$w/fd" \
  -s ',^usr/share/tinyhat/,,' usr/share/tinyhat/freedos usr/share/tinyhat/freedos-fat16.bin usr/share/tinyhat/freedos-fat32.bin
cp -a "$w/fd/freedos/." "$w/c/"
for d in "$@"; do
  cp -a "$d/." "$w/c/"
done
menu=$w/c/freedos/bin/MENU.BAT
if [ -n "${TINYHAT_VERSION-}" ]; then
  pad=$(((${#TINYHAT_VERSION} + 2) / 2))
  sed -i "s/\" \{$pad\}\( *\)TinyHat - FreeDOS/\"\1TinyHat $TINYHAT_VERSION - FreeDOS/" "$menu"
  grep -q "TinyHat $TINYHAT_VERSION - FreeDOS" "$menu"
fi
find "$w/c" -exec touch -h -d "@$SOURCE_DATE_EPOCH" {} +
if [ "$size" = grow ]; then
  kib=$(find "$w/c" -printf '%y %s\n' | awk '{ k += $1 == "d" ? 1 : int(($2 + 1023) / 1024) } END { print k }')
  size=$(((kib + 1023) / 1024 + 2))
  bits=16
  grow=32
else
  bits=32
  grow=0
fi
bsdtar -xf "$(python3 -c 'import sys; sys.path.insert(0, sys.argv[1]); import pkg; print(pkg.arch_files(sys.argv[2], "x86_64")["mtools"])' "$top/scripts" "$top/build/repo")" -C "$w/mtools" usr/bin
rm -f "$out"
truncate -s "$((size + grow))M" "$w/fat.img"
"$top/scripts/inbuildroot.sh" "$top/build/buildroot-x86_64" --bind "$w" /w /bin/sh -ec '
  export MTOOLS_SKIP_CHECK=1
  m=/w/mtools/usr/bin
  f=/w/fat.img
  le32() { printf "$(printf "\\%03o" $(($1 & 255)) $(($1 >> 8 & 255)) $(($1 >> 16 & 255)) $(($1 >> 24)))"; }
  if [ "$1" = 16 ]; then
    mkfs.fat --invariant -F 16 -s 2 -D 0x80 -n FREEDOS $f >/dev/null
    bpb=62
  else
    mkfs.fat --invariant -F 32 -D 0x80 -n FREEDOS $f >/dev/null
    bpb=90
  fi
  for s in 0 6; do
    [ "$1" = 32 ] || [ $s = 0 ] || continue
    dd if=/w/fd/freedos-fat$1.bin of=$f bs=1 seek=$((s * 512)) count=3 conv=notrunc status=none
    dd if=/w/fd/freedos-fat$1.bin of=$f bs=1 skip=$bpb seek=$((s * 512 + bpb)) count=$((512 - bpb)) conv=notrunc status=none
  done
  $m/mcopy -m -i $f /w/c/KERNEL.SYS ::/
  for p in /w/c/*; do
    [ "${p##*/}" != KERNEL.SYS ] || continue
    $m/mcopy -s -m -i $f "$p" ::/
  done
  if [ "$3" != 0 ]; then
    printf "\000\000" | dd of=$f bs=1 seek=19 conv=notrunc status=none
    le32 $(($2 * 2048)) | dd of=$f bs=1 seek=32 conv=notrunc status=none
    truncate -s "$2M" $f
  fi
  fsck.fat -n $f >/dev/null
  free=$($m/mdir -i $f :: | grep "bytes free" | tr -dc 0-9)
  [ "$free" -ge 1048576 ] || { echo "mkbootfat.sh: only $free bytes free" >&2; exit 1; }' sh "$bits" "$size" "$grow"
mv "$w/fat.img" "$out"
rm -rf "$w"
echo "$size"
}
main "$@"; exit
