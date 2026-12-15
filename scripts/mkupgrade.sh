#!/bin/bash
id_of() {
  od -An -t u4 -j 1048 -N 4 "$1" | tr -d ' '
}

main() {
set -euo pipefail
umask 022
top=$(dirname "$(dirname "$(readlink -f "$0")")")
if [ $# -lt 2 ] || { [ "$1" != base ] && [ "$1" != layers ]; }; then
  echo "usage: $0 base VERSION PLATFORM...    keep the root file systems of this release as the upgrade base" >&2
  echo "       $0 layers VERSION PLATFORM...  make the upgrade files of this release in build/dist" >&2
  exit 1
fi
local cmd=$1 ver=$2 p
shift 2
local bases=$top/build/upgrade-base dist=$top/build/dist
local home=${DIST_HOME:-https://github.com/xyproto/tinyhat}
if [ "$cmd" = base ]; then
  mkdir -p "$bases"
  for p in "$@"; do
    [ -f "$top/build/root-$p.erofs" ] || continue
    rm -f "$bases/root-$p.sfs"
    cp --reflink=auto -f "$top/build/root-$p.erofs" "$bases/root-$p.erofs"
    echo "$ver" > "$bases/version-$p"
    echo "mkupgrade.sh: root-$p.erofs of $ver is the upgrade base"
  done
  return 0
fi

local tools=$top/build/tipi-tool
rm -rf "$top/build/tipi-tool"
mkdir -p "$tools"
bsdtar -xf "$(python3 "$top/scripts/pkg.py" repofile "$top/build/repo" x86_64 tipi)" -C "$tools" usr/bin/tipi
mkdir -p "$dist"
local base new basever file url txt sha size cap
cap=$(python3 "$top/scripts/distro.py" get image layer_max_mib)
for p in "$@"; do
  base=$bases/root-$p.erofs
  new=$top/build/root-$p.erofs
  txt=$dist/upgrade-$p.txt
  [ -f "$new" ] || continue
  if [ -f "$bases/root-$p.sfs" ]; then
    echo "mkupgrade.sh: the $p upgrade base is a squashfs image, which no EROFS layer can go over: $ver needs a new image, then make upgrade-base"
    printf 'version=%s\nbase=%s\nbase_version=%s\n' "$ver" "$(id_of "$new")" "$ver" > "$txt"
    continue
  fi
  if [ ! -f "$base" ]; then
    echo "mkupgrade.sh: $p has no upgrade base (make upgrade-base after releasing an image), skipped"
    continue
  fi
  basever=$(cat "$bases/version-$p")
  if cmp -s "$base" "$new"; then
    printf 'version=%s\nbase=%s\nbase_version=%s\n' "$ver" "$(id_of "$base")" "$basever" > "$txt"
    echo "mkupgrade.sh: $p is the base itself, $txt has no layer"
    continue
  fi
  file=tinyhat-$p-$ver-layer.erofs
  url=$home/releases/download/v$ver/$file
  "$top/scripts/mklayer.sh" "$base" "$new" "$dist/$file"
  if [ "$(stat -c %s "$dist/$file")" -gt $((cap * 1048576)) ]; then
    echo "mkupgrade.sh: the $p layer is $(($(stat -c %s "$dist/$file") / 1048576)) MiB, over the $cap MiB cap (layer_max_mib in distro.toml): $ver needs a new image, then make upgrade-base"
    rm -f "$dist/$file"
    printf 'version=%s\nbase=%s\nbase_version=%s\n' "$ver" "$(id_of "$new")" "$ver" > "$txt"
    continue
  fi
  (cd "$dist" && "$tools/usr/bin/tipi" zsyncmake "$file" "$url" -o "$file.zsync")
  sha=$(sha256sum "$dist/$file" | cut -d' ' -f1)
  size=$(stat -c %s "$dist/$file")
  {
    echo "version=$ver"
    echo "base=$(id_of "$base")"
    echo "base_version=$basever"
    echo "file=$file"
    echo "size=$size"
    echo "sha256=$sha"
    echo "url=$url"
    echo "zsync=$url.zsync"
  } > "$txt"
  echo "mkupgrade.sh: $txt"
done
rm -rf "$top/build/tipi-tool"
if [ -f "$dist/SHA256SUMS" ]; then
  cd "$dist"
  grep -v -e ' upgrade-' -e '-layer\.erofs' SHA256SUMS > SHA256SUMS.new || true
  sha256sum upgrade-*.txt tinyhat-*-layer.erofs tinyhat-*-layer.erofs.zsync 2>/dev/null >> SHA256SUMS.new || true
  mv -f SHA256SUMS.new SHA256SUMS
fi
}
main "$@"; exit
