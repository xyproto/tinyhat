#!/bin/sh
main() {
set -eu
umask 022
top=$(dirname "$(dirname "$(readlink -f "$0")")")
: "${SOURCE_DATE_EPOCH:?is not set; make, build.sh and scripts/rebuild.sh set it}"
export SOURCE_DATE_EPOCH
ver=$1
shift
out=$top/build/dist
tgz() {
  tar -C "$out/src" --sort=name --owner=0 --group=0 --numeric-owner --mtime="@$SOURCE_DATE_EPOCH" \
    -cf - "$1" | gzip -n -9 > "$out/$1.tar.gz"
  rm -rf "$out/src"
}
mkdir -p "$out"
rm -rf "$out/src"
find "$out" -maxdepth 1 -type f \( -name 'tinyhat-*' -o -name 'SHA256SUMS*' \) -delete
lic=$out/src/tinyhat-licenses-$ver
mkdir -p "$lic"
for p in $(python3 "$top/scripts/distro.py" platforms); do
  [ ! -d "$top/build/licenses-$p" ] || cp -a "$top/build/licenses-$p" "$lic/tinyhat-$p"
done
tgz "tinyhat-licenses-$ver"
files="tinyhat-licenses-$ver.tar.gz"
cd "$out"

for img in "$@"; do
  img=$(cd "$top" && readlink -f "$img")
  file=${img##*/}
  case $file in
    *.img) ;;
    *)
      cp --reflink=auto --sparse=always "$img" "${file%.*}-$ver.${file##*.}"
      files="$files ${file%.*}-$ver.${file##*.}"
      continue
      ;;
  esac
  gz=${file%.img}-$ver.img.gz
  gzip -n -c -9 "$img" > "$out/$gz"
  files="$files $gz"
done

rm -f SHA256SUMS.asc
sha256sum $files > SHA256SUMS
ls -l $files SHA256SUMS
}
main "$@"; exit
