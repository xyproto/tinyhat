#!/bin/bash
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
    [ -f "$top/build/root-$p.sfs" ] || continue
    cp --reflink=auto -f "$top/build/root-$p.sfs" "$bases/root-$p.sfs"
    echo "$ver" > "$bases/version-$p"
    echo "mkupgrade.sh: root-$p.sfs of $ver is the upgrade base"
  done
  return 0
fi

local tools=$top/build/tipi-tool
rm -rf "$top/build/tipi-tool"
mkdir -p "$tools"
bsdtar -xf "$(python3 "$top/scripts/pkg.py" repofile "$top/build/repo" x86_64 tipi)" -C "$tools" usr/bin/tipi
mkdir -p "$dist"
local base new arch basever file url txt sha size cap
cap=$(python3 "$top/scripts/distro.py" get image layer_max_mib)
for p in "$@"; do
  base=$bases/root-$p.sfs
  new=$top/build/root-$p.sfs
  txt=$dist/upgrade-$p.txt
  [ -f "$new" ] || continue
  if [ ! -f "$base" ]; then
    echo "mkupgrade.sh: $p has no upgrade base (make upgrade-base after releasing an image), skipped"
    continue
  fi
  basever=$(cat "$bases/version-$p")
  if cmp -s "$base" "$new"; then
    printf 'version=%s\nbase=%s\nbase_version=%s\n' "$ver" "$(od -An -t u4 -j 8 -N 4 "$base" | tr -d ' ')" "$basever" > "$txt"
    echo "mkupgrade.sh: $p is the base itself, $txt has no layer"
    continue
  fi
  arch=$(python3 "$top/scripts/distro.py" platform "$p" arch)
  file=tinyhat-$p-$ver-layer.sfs
  url=$home/releases/download/v$ver/$file
  "$top/scripts/mklayer.sh" "$arch" "$base" "$new" "$dist/$file"
  if [ "$(stat -c %s "$dist/$file")" -gt $((cap * 1048576)) ]; then
    echo "mkupgrade.sh: the $p layer is $(($(stat -c %s "$dist/$file") / 1048576)) MiB, over the $cap MiB cap (layer_max_mib in distro.toml): $ver needs a new image, then make upgrade-base"
    rm -f "$dist/$file"
    printf 'version=%s\nbase=%s\nbase_version=%s\n' "$ver" "$(od -An -t u4 -j 8 -N 4 "$new" | tr -d ' ')" "$ver" > "$txt"
    continue
  fi
  (cd "$dist" && "$tools/usr/bin/tipi" zsyncmake "$file" "$url" -o "$file.zsync")
  sha=$(sha256sum "$dist/$file" | cut -d' ' -f1)
  size=$(stat -c %s "$dist/$file")
  {
    echo "version=$ver"
    echo "base=$(od -An -t u4 -j 8 -N 4 "$base" | tr -d ' ')"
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
  grep -v -e ' upgrade-' -e '-layer\.sfs' SHA256SUMS > SHA256SUMS.new || true
  sha256sum upgrade-*.txt tinyhat-*-layer.sfs tinyhat-*-layer.sfs.zsync 2>/dev/null >> SHA256SUMS.new || true
  mv -f SHA256SUMS.new SHA256SUMS
fi
}
main "$@"; exit
