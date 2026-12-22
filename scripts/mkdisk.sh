#!/bin/sh
main() {
set -eu
umask 022
top=$(dirname "$(dirname "$(readlink -f "$0")")")
out=$1
root=$2
first=$3
type=$4
first_mib=$5
part=$out.part
content=$(du -sm --apparent-size "$root" | cut -f1)
part_mib=$((content + content / 32 + 8))
if [ -d "$root/tinyhat" ]; then
  { printf 'TINYHAT CRASH 1 NONE\n'; head -c 65515 /dev/zero | tr '\0' ' '; } > "$root/tinyhat/crash.log"
  touch -h -d "@${SOURCE_DATE_EPOCH:?}" "$root/tinyhat/crash.log"
fi
rm -f "$part"
truncate -s "${part_mib}M" "$part"
TEST_DIR=1 TEST_DEV=1 QA_CHECK_FS=xfs "$top/scripts/x86_64-tool.sh" mkfs.xfs -q -f -L TINYHAT \
  -m crc=1,finobt=0,rmapbt=0,reflink=0,bigtime=1,inobtcount=0,metadir=0,uuid=7417a700-0000-4000-8000-000000007417 \
  -i nrext64=0,exchange=0 -n parent=0 -l size=4m \
  -p "$root" "$part"
python3 "$top/scripts/xfsnormalize.py" "$part" "${SOURCE_DATE_EPOCH:?}"

rm -f "$out"
truncate -s "$((part_mib + first_mib + 1))M" "$out"
if [ "${7-}" = last ]; then
  first_lba=$((2048 + part_mib * 2048))
  printf 'label: dos\nlabel-id: 0x7417a700\nstart=%d, size=%d, type=%s\nstart=2048, size=%d, type=83, bootable\n' \
    "$first_lba" "$((first_mib * 2048))" "$type" "$((part_mib * 2048))" | sfdisk -q "$out"
  dd if="$part" of="$out" bs=1M seek=1 conv=notrunc status=none
else
  first_lba=2048
  printf 'label: dos\nlabel-id: 0x7417a700\nstart=2048, size=%d, type=%s\nstart=%d, type=83, bootable\n' \
    "$((first_mib * 2048))" "$type" "$((2048 + first_mib * 2048))" | sfdisk -q "$out"
  dd if="$part" of="$out" bs=1M seek="$((first_mib + 1))" conv=notrunc status=none
fi
dd if="$first" of="$out" bs=512 seek="$first_lba" conv=notrunc status=none
for s in 0 6; do
  [ "$(od -An -tx1 -j $((s * 512 + 510)) -N 2 "$first" | tr -d ' ')" = 55aa ] || continue
  printf "$(printf '\\%03o' $((first_lba & 255)) $((first_lba >> 8 & 255)) $((first_lba >> 16 & 255)) $((first_lba >> 24)))" |
    dd of="$out" bs=1 seek=$(((first_lba + s) * 512 + 28)) conv=notrunc status=none
done
rm -f "$part"
max_mib=${6:-$(python3 "$top/scripts/distro.py" get image max_mib)}
img_mib=$(($(stat -c %s "$out") / 1048576))
if [ "${TINYHAT_FAST_COMPRESSION:-}" = 1 ]; then
  echo "mkdisk.sh: $out is $img_mib MiB with fast lz4 compression; the $max_mib MiB limit applies to LZMA images"
else
  [ "$img_mib" -le "$max_mib" ] || { echo "mkdisk.sh: $out is $img_mib MiB, over the $max_mib MiB limit (max_mib in distro.toml)" >&2; exit 1; }
fi
}
main "$@"; exit
