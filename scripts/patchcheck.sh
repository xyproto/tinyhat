#!/bin/sh
main() {
set -eu
umask 022
top=$(dirname "$(dirname "$(readlink -f "$0")")")
mkdir -p "$top/build/log"
if [ $# -eq 0 ]; then
  for dir in "$top"/packages/*/; do
    set -- "$dir"*.patch
    if [ -e "$1" ]; then basename "$dir"; fi
  done > "$top/build/log/patchcheck.list"
else
  printf '%s\n' "$@" > "$top/build/log/patchcheck.list"
fi
check() {
  base=$1
  dir=$top/packages/$base
  [ -f "$dir/TINYBUILD" ] || { echo "$base: no packages/$base/TINYBUILD"; return 1; }
  arches=$(sed -n 's/^\tarch = //p' "$dir/.SRCINFO" 2> /dev/null)
  arch=i686
  case " $(echo $arches) " in
    *" x86_64 "* | *" any "*) arch=x86_64 ;;
    *" aarch64 "*) arch=aarch64 ;;
    *" i686 "*) arch=i686 ;;
    *" i486 "*) arch=i486 ;;
  esac
  log=$top/build/log/patchcheck-$base.log
  if [ "$arch" = aarch64 ] && [ "$(uname -m)" != aarch64 ] && ! grep -qx enabled /proc/sys/fs/binfmt_misc/qemu-aarch64 2> /dev/null; then
    echo "$base: skipped (aarch64 only, and aarch64 programs can not run here)"
    return 0
  fi
  if "$top/scripts/buildpackage.sh" --nobuild --arch "$arch" "$dir" > "$log" 2>&1; then
    echo "$base: ok ($arch)"
  else
    echo "$base: prepare() failed ($arch), see build/log/patchcheck-$base.log"
    grep -aiE "hunk|reversed|rej|error|failed" "$log" | grep -v "^makep: prepare failed" | head -n 3 | sed 's/^/  /'
    return 1
  fi
}
while IFS= read -r base; do
  case " $(sed -n 's/^\tarch = //p' "$top/packages/$base/.SRCINFO" 2> /dev/null | tr '\n' ' ') " in
    *" x86_64 "* | *" any "* | *" aarch64 "*) ;;
    *)
      (cd "$top" && { [ -n "${NINJA:-}" ] || make -s build/pkgs.ninja; } && ${NINJA:-ninja -f build/pkgs.ninja} build/.buildroot)
      break
      ;;
  esac
done < "$top/build/log/patchcheck.list"
jobs=$(( $(nproc) / 2 ))
[ "$jobs" -ge 1 ] || jobs=1
rc=0
while IFS= read -r base; do
  check "$base" > "$top/build/log/patchcheck-$base.result" 2>&1 &
  while [ "$(jobs -p | wc -l)" -ge "$jobs" ]; do
    sleep 0.2
  done
done < "$top/build/log/patchcheck.list"
wait
while IFS= read -r base; do
  cat "$top/build/log/patchcheck-$base.result"
  grep -q -e ": ok (" -e ": skipped (" "$top/build/log/patchcheck-$base.result" || rc=1
  rm -f "$top/build/log/patchcheck-$base.result"
done < "$top/build/log/patchcheck.list"
exit $rc
}
main "$@"; exit
