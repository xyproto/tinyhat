#!/bin/sh
main() {
set -eu
top=$(dirname "$(dirname "$(readlink -f "$0")")")
root=
for p in $(python3 "$top/scripts/distro.py" platforms x86); do
  if [ -x "$top/build/rootfs-$p/usr/bin/fuzzel" ]; then
    root=$top/build/rootfs-$p
    break
  fi
done
if [ -z "$root" ]; then
  echo "fuzzel: skipped (build an image first to check the config)"
  exit 0
fi
conf=$top/build/test/fuzzelcheck
rm -rf "$conf"
mkdir -p "$conf/fuzzel"
cp "$top/packages/fuzzel/fuzzel.ini" "$conf/fuzzel/fuzzel.ini"
personality=
case $root in *-i?86) case $(uname -m) in x86_64 | i?86) personality=i686 ;; esac ;; esac
out=$(${personality:+setarch "$personality"} bwrap --ro-bind "$root" / --tmpfs /tmp --ro-bind "$conf" /tmp/fuzzelcheck --dev /dev --proc /proc \
  --unshare-all --uid 0 --gid 0 --clearenv \
  --setenv PATH /usr/bin --setenv HOME /root --setenv LANG C.UTF-8 --setenv XDG_CONFIG_HOME /tmp/fuzzelcheck \
  /usr/bin/fuzzel --dmenu < /dev/null 2>&1) || true
rm -rf "$conf"
case $out in
  *"failed to connect to wayland"*) ;;
  *)
    echo "fuzzel: does not start with the shipped config:" >&2
    printf '%s\n' "$out" >&2
    exit 1
    ;;
esac
if printf '%s\n' "$out" | grep "err:" | grep -vq "failed to connect to wayland"; then
  echo "fuzzel: rejects the shipped config:" >&2
  printf '%s\n' "$out" >&2
  exit 1
fi
echo "fuzzel: ok (the shipped config loads, ${root##*/})"
}
main "$@"; exit
