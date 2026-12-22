#!/bin/sh
main() {
set -eu
root=$(readlink -f "$1")
lock=$2
pkgdir=$3

# HOSTENV: the x86_64 build environment, at /host (the i686 build environment runs its shell from there,
# scripts/mkbuildroot.sh)
inroot() {
  bwrap --bind "$root" / ${HOSTENV:+--ro-bind "$HOSTENV" /host} --dev /dev --proc /proc --tmpfs /tmp --unshare-all --clearenv --chdir / \
    --setenv PATH /usr/bin --setenv LANG C.UTF-8 --setenv HOME /tmp "$@"
}

[ -f "$root/etc/ld.so.cache" ] || inroot /usr/bin/ldconfig
mkdir -p "$root/var/lib/tinyhat-install"
while read -r _ name ver file _; do
  bsdtar -xOf "$pkgdir/$file" .INSTALL > "$root/var/lib/tinyhat-install/$name" 2> /dev/null || {
    rm -f "$root/var/lib/tinyhat-install/$name"
    continue
  }
  inroot /bin/sh -c 'setcap() { :; }; . "$1"; if command -v post_install >/dev/null; then post_install "$2"; fi' \
    sh "/var/lib/tinyhat-install/$name" "$ver" < /dev/null > /dev/null 2>&1 || echo "postinstall.sh: $name post_install failed" >&2
done < "$lock"
rm -rf "$root/var/lib/tinyhat-install"

[ ! -x "$root/usr/bin/update-ca-trust" ] || inroot /usr/bin/update-ca-trust
[ ! -x "$root/usr/bin/gdk-pixbuf-query-loaders" ] || [ ! -d "$root/usr/lib/gdk-pixbuf-2.0/2.10.0" ] || inroot /usr/bin/gdk-pixbuf-query-loaders --update-cache
[ ! -x "$root/usr/bin/glib-compile-schemas" ] || inroot /usr/bin/glib-compile-schemas /usr/share/glib-2.0/schemas
[ ! -x "$root/usr/bin/gio-querymodules" ] || inroot /usr/bin/gio-querymodules /usr/lib/gio/modules
[ ! -x "$root/usr/bin/update-mime-database" ] || inroot /usr/bin/update-mime-database /usr/share/mime
[ ! -x "$root/usr/bin/fc-cache" ] || inroot /usr/bin/fc-cache -s
[ ! -x "$root/usr/bin/gtk-query-immodules-3.0" ] || inroot /usr/bin/gtk-query-immodules-3.0 --update-cache
}
main "$@"; exit
