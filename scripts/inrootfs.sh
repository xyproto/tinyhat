#!/bin/sh
main() {
set -eu
umask 022
top=$(dirname "$(dirname "$(readlink -f "$0")")")
root=$1
shift
cross=
[ ! -e "$root/usr/lib/ld-linux-aarch64.so.1" ] || [ "$(uname -m)" != x86_64 ] || cross=1
madeld=
madelib64=
madex86=
cleanup() {
  if [ -n "$cross" ]; then
    umount -l "$root/usr/lib/pkcs11" "$root/usr/bin/bash" 2> /dev/null || true
    [ -z "$madeld" ] || { umount -l "$root/usr/lib/ld-linux-x86-64.so.2" 2> /dev/null || true; rm -f "$root/usr/lib/ld-linux-x86-64.so.2"; }
    [ -z "$madelib64" ] || rm -f "$root/lib64"
    [ -z "$madex86" ] || { umount -lR "$root/x86" 2> /dev/null || true; rmdir "$root/x86"; }
  fi
  umount -lR "$root/dev" "$root/proc" "$root/tmp" "$root/run" 2> /dev/null || true
}
trap cleanup EXIT
mkdir -p "$root/dev" "$root/proc" "$root/sys" "$root/tmp" "$root/run"
mount --rbind /dev "$root/dev"
mount -t proc proc "$root/proc"
mount -t tmpfs tmpfs "$root/tmp"
mount -t tmpfs tmpfs "$root/run"
personality=i686
[ ! -e "$root/usr/lib/ld-linux-aarch64.so.1" ] || personality=
case $(uname -m) in x86_64 | i?86) ;; *) personality= ;; esac
path=/usr/bin
libpath=
if [ -n "$cross" ]; then
  tools=$top/build/buildroot-x86_64
  [ -x "$tools/usr/bin/bash" ] || { echo "inrootfs.sh: $tools is missing; it runs the programs for $root" >&2; exit 1; }
  mandoc=$(python3 "$top/scripts/pkg.py" repofile "$top/build/repo" x86_64 mandoc) ||
    { echo "inrootfs.sh: the x86_64 mandoc package has not been built" >&2; exit 1; }
  [ ! -e "$root/x86" ] || { echo "inrootfs.sh: $root/x86 is in the way" >&2; exit 1; }
  mkdir "$root/x86"
  madex86=1
  mount --rbind "$tools" "$root/x86"
  mount -o remount,bind,ro "$root/x86"
  if [ ! -e "$root/usr/lib/ld-linux-x86-64.so.2" ]; then
    : > "$root/usr/lib/ld-linux-x86-64.so.2"
    madeld=1
    mount --bind "$tools/usr/lib/ld-linux-x86-64.so.2" "$root/usr/lib/ld-linux-x86-64.so.2"
  fi
  if [ ! -e "$root/lib64" ] && [ ! -L "$root/lib64" ]; then
    ln -s usr/lib "$root/lib64"
    madelib64=1
  fi
  mount --bind "$tools/usr/bin/bash" "$root/usr/bin/bash"
  [ ! -d "$root/usr/lib/pkcs11" ] || mount --bind "$tools/usr/lib/pkcs11" "$root/usr/lib/pkcs11"
  mkdir -p "$root/run/x86extra"
  bsdtar -xf "$mandoc" -C "$root/run/x86extra" usr/bin
  mkdir -p "$root/run/x86bin"
  for f in "$root"/usr/bin/*; do
    b=${f##*/}
    if [ -x "$root/run/x86extra/usr/bin/$b" ]; then
      ln -s "/run/x86extra/usr/bin/$b" "$root/run/x86bin/$b"
    elif [ -x "$tools/usr/bin/$b" ]; then
      ln -s "/x86/usr/bin/$b" "$root/run/x86bin/$b"
    fi
  done
  path=/run/x86bin:/usr/bin
  libpath=/x86/usr/lib:/x86/usr/lib/systemd
fi
rc=0
env -i PATH="$path" ${libpath:+LD_LIBRARY_PATH=$libpath} ${cross:+TINYHAT_CROSS=1} HOME=/root LANG=C.UTF-8 \
  ${personality:+setarch "$personality"} chroot "$root" "$@" || rc=$?
exit $rc
}
main "$@"; exit
