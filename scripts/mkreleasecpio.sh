#!/bin/sh
main() {
set -eu
umask 022
initrd=$1
out=$2
platform=$3
modules=${4-}
work=$(mktemp -d "$out.XXXXXX")
trap 'rm -rf "$work"' EXIT
mkdir "$work/etc"
printf 'NAME="Tiny Hat"\nID=tinyhat\nVERSION_ID=%s\nVARIANT_ID=%s\n' "${TINYHAT_VERSION:-unknown}" "$platform" > "$work/etc/os-release"
[ ! -d "$modules" ] || cp -R "$modules" "$work/modules"
find "$work" -exec touch -h -d "@${SOURCE_DATE_EPOCH:?is not set; make, build.sh and scripts/rebuild.sh set it}" {} +
{
  (cd "$work" && find . -mindepth 1 | LC_ALL=C sort | cpio --quiet --reproducible -o -H newc -R 0:0)
  cat "$initrd"
} > "$out"
}
main "$@"; exit
