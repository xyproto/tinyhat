#!/bin/sh
main() {
set -eu
umask 022
mode=$1
top=$(dirname "$(dirname "$(readlink -f "$0")")")
root=${2:?}
sfs=${3:?}
lock=$(readlink -f "$4")
licdir=$(readlink -f "$5")
repo=$top/build/repo
strip=strip
bcj=x86
epoch=2026-10-05T00:00:00Z
platform=${root##*/rootfs-}
arch=$(python3 "$top/scripts/distro.py" platform "$platform" arch) || {
  echo "mkrootfs.sh: $platform is not a [platform.*] table in distro.toml" >&2
  exit 1
}
section=$(python3 "$top/scripts/distro.py" platform "$platform" packages)
pacarch=$(python3 "$top/scripts/distro.py" platform "$platform" pacman_arch)
[ "$(python3 "$top/scripts/distro.py" platform "$platform" build_env)" = i486 ] || repo=$top/build/repo-$arch
if [ "$arch" = aarch64 ]; then
  strip=llvm-strip
  bcj=arm64
fi
like=$arch
[ "$arch" != x86_64_v3 ] || like=x86_64
cd "$top"

inlock() { awk -v p="$1" '$2 == p && $1 == "tinyhat" { found = 1 } END { exit !found }' "$lock"; }
localpkgs=
for p in $(python3 scripts/build_planner.py query tinyhat-pkgs); do
  if inlock "$p"; then
    localpkgs="$localpkgs $p"
  fi
done

case $mode in
  base)
    [ ! -e "$root" ] || chmod -R u+w "$root"
    rm -rf "$root"
    rm -f "$root.etc.list"
    mkdir -p "$root"
    python3 scripts/pkg.py extract "$lock" "$repo" "$root" "$section"
    python3 scripts/pkg.py keep "$lock" "$repo" "$root" "$section"
    python3 scripts/mklocaldb.py "$lock" "$repo" "$root" "$section"

    boost=$(find "$root/usr/bin" "$root/usr/lib" -path "$root/usr/lib/modules" -prune -o -path "$root/usr/lib/firmware" -prune -o \
      -type f ! -name 'libboost_*' \( -perm -u+x -o -name '*.so*' \) -print0 \
      | xargs -0 readelf -d 2> /dev/null | sed -n 's/.*(NEEDED).*\[\(libboost_[^].]*\).*/\1/p' | sort -u)
    while :; do
      more=$(for b in $boost; do readelf -d "$root/usr/lib/$b".so.* 2> /dev/null; done \
        | sed -n 's/.*(NEEDED).*\[\(libboost_[^].]*\).*/\1/p' | sort -u)
      all=$(printf '%s\n' $boost $more | sort -u)
      [ "$all" = "$boost" ] && break
      boost=$all
    done
    for f in "$root"/usr/lib/libboost_*; do
      [ -e "$f" ] || [ -L "$f" ] || continue
      b=${f##*/}
      b=${b%%.*}
      case " $(echo $boost) " in *" $b "*) ;; *) rm -f "$f" ;; esac
    done
    for p in $(python3 scripts/distro.py packages image strip_unneeded); do
      for f in "$root"/$p; do
        [ ! -e "$f" ] || scripts/x86_64-tool.sh "$strip" --strip-unneeded "$f"
      done
    done

    for f in "$root"/usr/share/fontconfig/conf.default/*.conf; do
      case ${f##*/} in 10-sub-pixel-rgb.conf) continue ;; esac
      ln -sf "/usr/share/fontconfig/conf.default/${f##*/}" "$root/etc/fonts/conf.d/${f##*/}"
    done
    rm -f "$root/etc/fonts/conf.d/70-no-bitmaps-except-emoji.conf"

    scripts/fwprune.sh "$root"
    find "$root/usr/lib" -name '*.opt-[12].pyc' -type f -delete
    for lib in "$root"/usr/lib/python3.*; do
      [ -d "$lib" ] || continue
      v=${lib##*/python}
      if [ "$(python3 -c 'import sys; print("%d.%d" % sys.version_info[:2])')" != "$v" ]; then
        echo "mkrootfs.sh: the host has no Python $v, so the image gets no compiled Python modules" >&2
        continue
      fi
      python3 -m compileall -q -b -j 0 -d "/usr/lib/python$v" -x '/site-packages/' --invalidation-mode unchecked-hash "$lib" > /dev/null || true
      find "$lib" -path "$lib/site-packages" -prune -o -name '*.py' -type f -exec sh -c 'for f; do [ ! -f "${f}c" ] || rm -f "$f"; done' sh {} +
      find "$lib" -path '*/__pycache__/*.pyc' -not -path "$lib/site-packages/*" -type f -delete
      find "$lib" -depth -type d -name __pycache__ -empty -not -path "$lib/site-packages/*" -delete
    done

    case $arch in
      i486 | i686)
        grep -q '^Server' "$root/etc/pacman.d/mirrorlist"
        : >"$root/etc/pacman.d/source-built.conf"
        sed -i 's|^HoldPkg .*|&\nInclude = /etc/pacman.d/source-built.conf|' "$root/etc/tipi.conf"
        grep -q '^Include = /etc/pacman.d/source-built.conf$' "$root/etc/tipi.conf"
        ;;
      x86_64 | x86_64_v3)
        sed -i -E 's@^#(Server = https://(geo\.mirror\.pkgbuild\.com|mirrors\.kernel\.org/archlinux)/)@\1@' "$root/etc/pacman.d/mirrorlist"
        grep -q '^Server' "$root/etc/pacman.d/mirrorlist"
        ;;
      *) grep -q '^Server' "$root/etc/pacman.d/mirrorlist" ;;
    esac
    sed -i 's|^HoldPkg .*|&\nNoExtract = usr/share/man/[a-z][a-z]/* usr/share/man/[a-z][a-z]_*/* usr/share/doc/* usr/share/info/* usr/share/locale/* usr/share/gtk-doc/* usr/share/help/*|' "$root/etc/tipi.conf"
    grep -q '^NoExtract' "$root/etc/tipi.conf"
    sed -i 's|^SigLevel *= *Required DatabaseOptional$|& TrustAll|' "$root/etc/tipi.conf"
    grep -q '^SigLevel *= *Required DatabaseOptional TrustAll$' "$root/etc/tipi.conf"
    ignore=$(python3 scripts/build_planner.py query built-pkgnames)
    ignorepkgs=
    upgradable=" $(python3 scripts/distro.py unignored | tr '\n' ' ') "
    for p in $(printf '%s\n' $localpkgs $ignore | sort -u); do
      case $upgradable in *" $p "*) continue ;; esac
      inlock "$p" && ignorepkgs="$ignorepkgs $p"
    done
    [ -n "$ignorepkgs" ] || { echo "mkrootfs.sh: no packages for IgnorePkg" >&2; exit 1; }
    replaced=$(for p in $ignorepkgs; do
      awk '/^%/ { on = ($0 == "%REPLACES%"); next } on && NF' "$root"/var/lib/pacman/local/"$p"-[0-9]*/desc 2> /dev/null || true
    done | sed 's/[<>=].*//')
    printf '%s\n' $ignorepkgs $replaced | awk '!seen[$0]++' | xargs -n 16 | sed 's/^/IgnorePkg = /' >"$root/etc/tipi.conf.ignore"
    sed -i -e "/^#IgnorePkg *=/{r $root/etc/tipi.conf.ignore" -e 'd}' "$root/etc/tipi.conf"
    rm -f "$root/etc/tipi.conf.ignore"
    sed -i 's|^#Color$|Color|' "$root/etc/tipi.conf"
    grep -qx Color "$root/etc/tipi.conf"
    grep -q '^IgnorePkg = ' "$root/etc/tipi.conf"
    sed -i "s|^Architecture = auto$|Architecture = $pacarch|" "$root/etc/tipi.conf"
    grep -q "^Architecture = $pacarch$" "$root/etc/tipi.conf"
    if [ -x "$root/usr/bin/pacman" ]; then
      sed 's|^CheckSpace$|&\nILoveCandy|' "$root/etc/tipi.conf" | awk '/^\[.*\]$/ { skip = ($0 == "[main]") } !skip' > "$root/etc/pacman.conf"
      grep -qx ILoveCandy "$root/etc/pacman.conf"
      ! grep -q '^Server = git+' "$root/etc/pacman.conf"
    fi
    ;;
  finalize)
    manifest=$root.etc.list
    (cd config/etc && find . -mindepth 1 ! -type d | LC_ALL=C sort) > "$manifest.new"
    if [ -f "$manifest" ]; then
      comm -23 "$manifest" "$manifest.new" | while IFS= read -r p; do
        rm -rf "$root/etc/$p"
      done
    fi
    mv "$manifest.new" "$manifest"
    cp -a config/etc/. "$root/etc/"
    if [ -n "${TINYHAT_VERSION-}" ]; then
      sed -i "/^ID_LIKE=/a VERSION=\"$TINYHAT_VERSION\"\nVERSION_ID=$TINYHAT_VERSION" "$root/etc/os-release"
    fi
    if label=$(python3 "$top/scripts/distro.py" platform "$platform" label 2> /dev/null); then
      sed -i "/^ID_LIKE=/a VARIANT=\"$label\"\nVARIANT_ID=$platform" "$root/etc/os-release"
    fi
    rm -f "$root/usr/share/tinyhat/arch-incompatible"
    if [ -f "$top/build/arch-incompatible-$platform.txt" ]; then
      install -Dm644 "$top/build/arch-incompatible-$platform.txt" "$root/usr/share/tinyhat/arch-incompatible"
    fi
    # Modes from the checkout depend on the umask of whoever cloned it (cp -a copies config/etc's own mode to /etc too)
    (cd config/etc && find .) | while IFS= read -r p; do
      if [ -d "config/etc/$p" ]; then
        chmod 755 "$root/etc/$p"
      else
        chmod 644 "$root/etc/$p"
      fi
    done
    mkdir -p "$root/usr/share/licenses/tinyhat"
    cp -a "$licdir/." "$root/usr/share/licenses/tinyhat/"

    if [ "${SOURCE_DATE_EPOCH:-0}" -lt "$(date -u -d "$epoch" +%s)" ]; then
      echo "mkrootfs.sh: SOURCE_DATE_EPOCH ($SOURCE_DATE_EPOCH) is before $epoch; mksquashfs stamps /usr/lib/clock-epoch with it, and systemd would then reset a correct clock to it" >&2
      exit 1
    fi
    touch -d "$epoch" "$root/usr/lib/clock-epoch"
    [ ! -x "$root/usr/bin/fish" ] || grep -qx /usr/bin/fish "$root/etc/shells" || printf '/bin/fish\n/usr/bin/fish\n' >> "$root/etc/shells"
    term=$(sed -n 's/^term=//p' "$root/etc/xdg/foot/foot.ini")
    [ -f "$root/usr/share/terminfo/${term%"${term#?}"}/$term" ]

    scripts/inrootfs.sh "$root" /bin/sh -eu -c '
if [ -z "${TINYHAT_CROSS-}" ]; then
  ldconfig
else
  rm -f /etc/ld.so.cache
fi
for d in /usr/lib/modules/*/; do
  [ ! -d "$d" ] || [ -f "${d}modules.dep" ] || depmod "$(basename "$d")"
done
systemd-sysusers >/dev/null
systemd-hwdb update --usr
for d in /usr/share/fonts /usr/local/share/fonts; do
  [ ! -d "$d" ] || find "$d" -type d -exec sh -c '"'"'for d; do touch -m -d "@$(stat -c %Y "$d")" "$d"; done'"'"' sh {} +
done
fc-cache -s -f
update-ca-trust
if command -v glib-compile-schemas >/dev/null; then glib-compile-schemas /usr/share/glib-2.0/schemas; fi
if command -v gdk-pixbuf-query-loaders >/dev/null && [ -d /usr/lib/gdk-pixbuf-2.0/2.10.0 ]; then
  [ -z "${TINYHAT_CROSS-}" ] || { echo "mkrootfs.sh: the gdk-pixbuf loaders of another architecture can not be listed" >&2; exit 1; }
  gdk-pixbuf-query-loaders --update-cache
fi
if [ -n "${TINYHAT_CROSS-}" ]; then
  rm -f /usr/lib/gio/modules/giomodule.cache
elif command -v gio-querymodules >/dev/null; then
  gio-querymodules /usr/lib/gio/modules
fi
makewhatis /usr/share/man
if command -v update-mime-database >/dev/null; then update-mime-database /usr/share/mime; fi
if command -v update-desktop-database >/dev/null; then update-desktop-database -q /usr/share/applications; fi
for t in /usr/share/icons/*/; do
  [ -f "$t/index.theme" ] && gtk-update-icon-cache -q -f "$t" 2>/dev/null || true
done
rm -rf /home/tinyhat
if ! grep -q '^tinyhat:' /etc/passwd; then
  shell=/usr/bin/bash
  [ ! -x /usr/bin/fish ] || shell=/usr/bin/fish
  useradd -m -u 1000 -U -G wheel,audio,video,input,games,lp,storage,optical,uucp -s "$shell" tinyhat
fi
mkdir -p /home/tinyhat/downloads
cp -a /etc/skel/. /home/tinyhat/
chown -R tinyhat:tinyhat /home/tinyhat
chown tinyhat:tinyhat /home/tinyhat/downloads
if [ -z "${TINYHAT_CROSS-}" ]; then
  echo tinyhat:tinyhat | chpasswd
  passwd -l root >/dev/null
else
  usermod -p "$(openssl passwd -6 tinyhat)" tinyhat
  usermod -L root
fi
systemctl preset-all >/dev/null 2>&1
systemctl --global preset-all >/dev/null 2>&1
ln -sf /usr/lib/systemd/system/bluetooth.service /etc/systemd/system/dbus-org.bluez.service
ln -sf ../run/systemd/resolve/stub-resolv.conf /etc/resolv.conf
systemctl mask systemd-vconsole-setup.service systemd-nsresourced.socket systemd-nsresourced.service systemd-boot-update.service systemd-pcrmachine.service systemd-pcrphase.service systemd-pcrphase-sysinit.service ldconfig.service 2>/dev/null || true
systemctl --global mask gcr-ssh-agent.socket gcr-ssh-agent.service p11-kit-server.socket p11-kit-server.service 2>/dev/null || true
systemctl set-default multi-user.target
'

    : > "$root/etc/machine-id"
    find "$root/var/cache" "$root/var/log" -mindepth 1 -maxdepth 1 ! -path "$root/var/cache/fontconfig" -exec rm -rf {} +
    mkdir -p "$root/media" "$root/persist" "$root/etc/dropbear" "$root/var/lib/tinyhat"

    python3 scripts/forbidcheck.py "$root"
    python3 scripts/libcheck.py "$root" "$lock" "$like"
    scripts/symcheck.sh "$root"

    find "$root/usr/share/man" -type l -name "*.gz" | while IFS= read -r l; do
      t=$(readlink "$l")
      ln -sfn "${t%.gz}" "${l%.gz}"
      rm -f "$l"
    done
    find "$root/usr/share/man" -name "*.gz" -type f -exec gunzip -f {} +

    python3 scripts/elfshrink.py "$root"
    rm -f "$sfs"
    python3 scripts/distro.py caps "$root" > "$sfs.caps"
    if [ "${TINYHAT_FAST_COMPRESSION:-}" = 1 ]; then
      comp="-comp zstd -Xcompression-level 3"
    else
      comp="-comp xz -Xbcj $bcj"
    fi
    scripts/x86_64-tool.sh mksquashfs "$root" "$sfs" $comp -b 256K -noappend -quiet -no-progress \
      -xattrs-include '^security\.capability$' -pf "$sfs.caps" \
      -wildcards -e 'dev/*' 'proc/*' 'sys/*' 'run/*' 'tmp/*'
    rm -f "$sfs.caps"
    ;;
  *)
    echo "usage: $0 base|finalize root sfs lock licdir" >&2
    exit 2
    ;;
esac
}
main "$@"; exit
