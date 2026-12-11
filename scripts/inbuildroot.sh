#!/bin/sh
main() {
set -eu
umask 022
root=$1
shift
top=$(dirname "$(dirname "$(readlink -f "$0")")")
epoch=${SOURCE_DATE_EPOCH:?is not set; make, build.sh and scripts/rebuild.sh set it}
personality=
hostenv=
if [ "$(readlink -f "$root")" = "$(readlink -f "$top/build/buildroot")" ]; then
  hostenv=$top/build/buildroot-x86_64
  case $(uname -m) in x86_64 | i?86) personality=i686 ;; esac
fi
exec ${personality:+setarch "$personality"} bwrap \
  --bind "$root" / \
  ${hostenv:+--ro-bind "$hostenv" /host} \
  --dev /dev --proc /proc --tmpfs /tmp \
  --unshare-all --uid 0 --gid 0 --hostname tinyhat-build \
  --clearenv \
  --setenv PATH /usr/bin \
  --setenv HOME /root \
  --setenv LANG C.UTF-8 \
  --setenv SOURCE_DATE_EPOCH "$epoch" \
  "$@"
}
main "$@"; exit
