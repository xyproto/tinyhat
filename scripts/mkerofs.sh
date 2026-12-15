#!/bin/sh
main() {
set -eu
if [ $# -lt 2 ]; then
  echo "usage: $0 DIR OUT [mkfs.erofs options]" >&2
  exit 1
fi
top=$(dirname "$(dirname "$(readlink -f "$0")")")
dir=$1
out=$2
shift 2
python3 "$top/scripts/distro.py" setcaps "$dir"
if [ "${TINYHAT_FAST_COMPRESSION:-}" = 1 ]; then
  comp=-zlz4
else
  comp="-zlzma,level=9,dictsize=262144 -C262144 -Eztailpacking"
fi
rm -f "$out"
"$top/scripts/x86_64-tool.sh" mkfs.erofs --quiet -T "${SOURCE_DATE_EPOCH:?}" -Uclear $comp "$@" "$out" "$dir"
}
main "$@"; exit
