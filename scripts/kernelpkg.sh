#!/bin/sh
main() {
set -eu
umask 022
top=$(dirname "$(dirname "$(readlink -f "$0")")")
arch=$1
out=$2
pkgfile=$(python3 "$top/scripts/pkg.py" repofile "$top/build/repo" "$arch" "${3:-linux-tinyhat}")
work=$out.work
rm -rf "$work" "$out.dtbs" "$out.modules"
mkdir -p "$work"
bsdtar -xf "$pkgfile" -C "$work" $(bsdtar -tf "$pkgfile" | grep -E '^usr/lib/modules/[^/]+/(vmlinuz|dtbs/.+|modules\.initramfs)$')
for k in "$work"/usr/lib/modules/*/; do
  cp "${k}vmlinuz" "$out.new"
  if [ -d "${k}dtbs" ]; then
    mv "${k}dtbs" "$out.dtbs"
  fi
  if [ -f "${k}modules.initramfs" ]; then
    mkdir "$out.modules"
    cp "${k}modules.initramfs" "$out.modules/order"
    while read -r _ m; do
      bsdtar -xOf "$pkgfile" --include "usr/lib/modules/*/$m.ko" > "$out.modules/$m.ko"
      [ -s "$out.modules/$m.ko" ] || { echo "kernelpkg.sh: $pkgfile has no $m.ko" >&2; exit 1; }
    done < "$out.modules/order"
  fi
done
rm -rf "$work"
mv "$out.new" "$out"
}
main "$@"; exit
