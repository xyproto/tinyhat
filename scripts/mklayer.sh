#!/bin/bash
main() {
set -euo pipefail
umask 022
top=$(dirname "$(dirname "$(readlink -f "$0")")")
if [ $# -ne 3 ]; then
  echo "usage: $0 BASE.erofs NEW.erofs OUT.erofs" >&2
  exit 1
fi
if [ "$(id -u)" != 0 ]; then
  exec "$top/scripts/userns.sh" "$0" "$@"
fi
local base new out w
base=$(readlink -f "$1")
new=$(readlink -f "$2")
out=$(readlink -f "$3")
SOURCE_DATE_EPOCH=$(od -An -t u4 -j 1048 -N 4 "$new" | tr -d ' ')
export SOURCE_DATE_EPOCH
w=$top/build/layerwork
rm -rf "$top/build/layerwork"
mkdir -p "$w"
tool() { "$top/scripts/x86_64-tool.sh" "$@"; }
tool fsck.erofs -d0 --preserve --extract="$w/old" "$base"
tool fsck.erofs -d0 --preserve --extract="$w/new" "$new"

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
awk -F/ 'NF > 1 { NF--; print }' OFS=/ "$w/whiteouts" >> "$w/list"
sort -u -o "$w/list" "$w/list"

mkdir -p "$w/layer"
rsync -a -H --files-from="$w/list" "$w/new/" "$w/layer/"
mkdir -p "$w/layer/usr/lib/tinyhat"
od -An -t u4 -j 1048 -N 4 "$base" | tr -d ' ' > "$w/layer/usr/lib/tinyhat/upgrade-base"
while IFS= read -r path; do
  mknod "$w/layer/$path" c 0 0
done < "$w/whiteouts"
"$top/scripts/mkerofs.sh" "$w/layer" "$out"
echo "mklayer.sh: ${out##*/}: $(wc -l < "$w/list") changed and $(wc -l < "$w/whiteouts") deleted paths, $(($(stat -c %s "$out") / 1024)) KiB"
rm -rf "$top/build/layerwork"
}
main "$@"; exit
