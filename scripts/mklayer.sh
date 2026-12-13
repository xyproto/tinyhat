#!/bin/bash
main() {
set -euo pipefail
umask 022
top=$(dirname "$(dirname "$(readlink -f "$0")")")
if [ $# -ne 4 ]; then
  echo "usage: $0 ARCH BASE.sfs NEW.sfs OUT.sfs" >&2
  exit 1
fi
if [ "$(id -u)" != 0 ]; then
  exec "$top/scripts/userns.sh" "$0" "$@"
fi
local arch=$1 base new out bcj w
base=$(readlink -f "$2")
new=$(readlink -f "$3")
out=$(readlink -f "$4")
case $arch in
  aarch64 | rpi*) bcj=arm64 ;;
  *) bcj=x86 ;;
esac
SOURCE_DATE_EPOCH=$(od -An -t u4 -j 8 -N 4 "$new" | tr -d ' ')
export SOURCE_DATE_EPOCH
w=$top/build/layerwork
rm -rf "$top/build/layerwork"
mkdir -p "$w"
tool() { "$top/scripts/x86_64-tool.sh" "$@"; }
tool unsquashfs -q -n -no-xattrs -d "$w/old" "$base" > /dev/null
tool unsquashfs -q -n -no-xattrs -d "$w/new" "$new" > /dev/null

rsync -n -c -H -rlpgoD --delete --out-format='%i %n' "$w/new/" "$w/old/" > "$w/changes"
if grep -q '\\#' "$w/changes"; then
  echo "mklayer.sh: file names with unusual characters are not supported:" >&2
  grep '\\#' "$w/changes" >&2
  exit 1
fi
local flags path
: > "$w/list"
: > "$w/deleted"
while IFS= read -r line; do
  flags=${line:0:11}
  path=${line:12}
  path=${path%/}
  case $flags in
    '*deleting  ') printf '%s\n' "$path" >> "$w/deleted" ;;
    *) [ "$path" = . ] || printf '%s\n' "$path" >> "$w/list" ;;
  esac
done < "$w/changes"

awk 'NR == FNR { del[$0] = 1; next }
  $0 == "usr/lib/modules" || index($0, "usr/lib/modules/") == 1 { next }
  { n = split($0, a, "/"); s = ""; keep = 1
    for (i = 1; i < n; i++) { s = i == 1 ? a[1] : s "/" a[i]; if (s in del) keep = 0 }
    if (keep) print }' "$w/deleted" "$w/deleted" > "$w/whiteouts"
if grep -q '"' "$w/whiteouts"; then
  echo "mklayer.sh: deleted file names with double quotes are not supported" >&2
  exit 1
fi
awk -F/ 'NF > 1 { NF--; print }' OFS=/ "$w/whiteouts" >> "$w/list"
sort -u -o "$w/list" "$w/list"

mkdir -p "$w/layer"
rsync -a -H --files-from="$w/list" "$w/new/" "$w/layer/"
mkdir -p "$w/layer/usr/lib/tinyhat"
od -An -t u4 -j 8 -N 4 "$base" | tr -d ' ' > "$w/layer/usr/lib/tinyhat/upgrade-base"
awk '{ printf "\"%s\" c 000 0 0 0 0\n", $0 }' "$w/whiteouts" > "$w/whiteouts.pf"
python3 "$top/scripts/distro.py" caps "$w/layer" > "$w/caps.pf"
local comp
if [ "${TINYHAT_FAST_SQUASHFS:-}" = 1 ]; then
  comp="-comp zstd -Xcompression-level 3"
else
  comp="-comp xz -Xbcj $bcj"
fi
rm -f "$out"
tool mksquashfs "$w/layer" "$out" $comp -b 256K -noappend -quiet -no-progress -pf "$w/caps.pf" -pf "$w/whiteouts.pf"
echo "mklayer.sh: ${out##*/}: $(wc -l < "$w/list") changed and $(wc -l < "$w/whiteouts") deleted paths, $(($(stat -c %s "$out") / 1024)) KiB"
rm -rf "$top/build/layerwork"
}
main "$@"; exit
