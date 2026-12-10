#!/bin/sh

main() {
DRIVE=${1:-sdN}
EDITION=${2:-i686}
DRIVE=${DRIVE#/dev/}
[ "$DRIVE" != sdcard ] || DRIVE=mmcblk0

fail() {
  echo "REFUSING: $*"
  exit 1
}

if [ -f "$EDITION" ]; then
  IMG=$EDITION
else
  case $EDITION in
    486) EDITION=i486 ;;
    686) EDITION=i686 ;;
    64) EDITION=x86_64 ;;
    64v3) EDITION=x86_64_v3 ;;
    arm64) EDITION=aarch64 ;;
  esac
  case $EDITION in
    i486 | i686 | x86_64 | x86_64_v3 | aarch64 | rpi3 | rpi4 | rpi5) NAME=tinyhat-$EDITION ;;
    *) fail "unknown platform $EDITION (use i486, i686, x86_64, x86_64_v3, aarch64, rpi3, rpi4, rpi5 or the path of an .img or .img.gz file)" ;;
  esac
  IMG=build/$NAME.img
  [ -f "$IMG" ] || IMG=$(ls build/dist/$NAME-[0-9]*.img.gz 2>/dev/null | sort -V | tail -n 1)
  [ -f "$IMG" ] || fail "neither build/$NAME.img nor build/dist/$NAME-VERSION.img.gz was found"
  if [ "$DRIVE" = sdN ] && [ "${EDITION#rpi}" != "$EDITION" ] && [ -b /dev/mmcblk0 ]; then
    DRIVE=mmcblk0
  fi
fi

case $IMG in
  *.gz)
    command -v gzip >/dev/null || fail "gzip is needed for $IMG"
    gzip -t "$IMG" || fail "$IMG is not a valid gzip file"
    read_img() { gzip -dc "$IMG"; }
    SIZE=$(gzip -dc "$IMG" | wc -c)
    ;;
  *)
    read_img() { cat "$IMG"; }
    SIZE=$(stat -c %s "$IMG")
    ;;
esac

[ "$(read_img 2>/dev/null | head -c 444 | od -An -tx1 -j440 -N4 | tr -d ' ')" = 00a71774 ] || fail "$IMG is not a Tiny Hat image"
[ -b "/dev/$DRIVE" ] && [ -d "/sys/block/$DRIVE" ] || fail "/dev/$DRIVE is not a whole drive"
case $DRIVE in
  mmcblk*)
    [ "$(cat "/sys/block/$DRIVE/device/type" 2>/dev/null)" = SD ] || fail "/dev/$DRIVE is not an SD card (built-in eMMC storage is never overwritten)"
    ;;
  *)
    [ "$(lsblk -dno TRAN "/dev/$DRIVE")" = usb ] || [ "$(lsblk -dno RM "/dev/$DRIVE")" = 1 ] || fail "/dev/$DRIVE is not a USB or removable drive"
    ;;
esac
[ "$(lsblk -dbno SIZE "/dev/$DRIVE")" -ge "$SIZE" ] || fail "/dev/$DRIVE is too small"
if lsblk -nlo MOUNTPOINTS "/dev/$DRIVE" | grep -q .; then
  lsblk -o NAME,SIZE,MOUNTPOINTS "/dev/$DRIVE"
  fail "/dev/$DRIVE is in use (mounted or swap), unmount it first"
fi

lsblk -o NAME,SIZE,TRAN,MODEL "/dev/$DRIVE"
echo
echo "OVERWRITING /dev/$DRIVE with $IMG, in 7 seconds! Press ctrl-c to cancel."
for n in 7 6 5 4 3 2 1; do
  echo $n
  sleep 1
done
read_img | sudo dd of="/dev/$DRIVE" bs=4M iflag=fullblock oflag=direct conv=fsync status=progress && sync && echo DONE
}
main "$@"; exit
