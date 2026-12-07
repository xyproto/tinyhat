#!/bin/sh
main() {
set -eu
umask 022
top=$(dirname "$(dirname "$(readlink -f "$0")")")
out=$1
arch=${2:-i486}
repo=$top/build/repo
libs=$repo
ld=usr/lib/ld-linux.so.2
work=$top/build/initramfs
if [ "$arch" = aarch64 ]; then
  libs=$top/build/repo-aarch64
  ld=usr/lib/ld-linux-aarch64.so.1
  work=$top/build/$(basename "$out" .img)
fi
rm -rf "$work"
mkdir -p "$work/bin" "$work/dev" "$work/proc" "$work/sys" "$work/run" "$work/newroot"
# With TINYHAT_OWN=1, only packages that our TINYBUILDs build, in the versions they give, never prebuilt ones
pkgfile() {
  if [ -n "${TINYHAT_OWN-}" ]; then
    python3 "$top/scripts/build_planner.py" pkgfile "$1" "$arch" "$2"
  else
    python3 "$top/scripts/pkg.py" repofile "$1" "$arch" "$2"
  fi
}
x() {
  p=$1
  shift
  f=$(pkgfile "$repo" "$p" 2>/dev/null) || f=$(pkgfile "$libs" "$p")
  bsdtar -xf "$f" -C "$work" "$@"
}
# /init is tinyhat-mountroot; the splash and the guru meditation screen are in /bin
bsdtar -xf "$(pkgfile "$repo" tinyhat-mountroot)" -C "$work" usr/bin/tinyhat-mountroot
mv "$work/usr/bin/tinyhat-mountroot" "$work/init"
chmod 755 "$work/init"
for p in tinyhat-splash tinyhat-guru; do
  bsdtar -xf "$(pkgfile "$repo" "$p")" -C "$work" "usr/bin/$p"
  mv "$work/usr/bin/$p" "$work/bin/$p"
  chmod 755 "$work/bin/$p"
done
rm -rf "$work/usr"
x util-linux usr/bin/sfdisk usr/bin/partx usr/bin/wipefs
x util-linux-libs 'usr/lib/libblkid.so.1*' 'usr/lib/libfdisk.so.1*' 'usr/lib/libsmartcols.so.1*' 'usr/lib/libuuid.so.1*'
x xfsprogs usr/bin/mkfs.xfs
x dosfstools usr/bin/mkfs.fat
x glibc usr/lib/libc.so.6 "$ld"
x liburcu 'usr/lib/liburcu.so.8*' 'usr/lib/liburcu-common.so.8*'
ln -s usr/lib "$work/lib"
missing=$(find "$work" -type f -exec sh -c 'readelf -d "$1" 2>/dev/null' sh {} \; |
  sed -n 's/.*(NEEDED).*\[\(.*\)\]/\1/p' | sort -u | while read -r lib; do
    [ -e "$work/usr/lib/$lib" ] || echo "$lib"
  done)
[ -z "$missing" ] || { echo "mkinitramfs.sh: libraries needed but not in the initramfs:" $missing >&2; exit 1; }
find "$work" -exec touch -h -d "@${SOURCE_DATE_EPOCH:-315532800}" {} +
(cd "$work" && find . -mindepth 1 | LC_ALL=C sort | cpio --quiet --reproducible -o -H newc -R 0:0) | zstd -q -19 -T0 -f -o "$out"
}
main "$@"; exit
