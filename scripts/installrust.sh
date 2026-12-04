#!/bin/sh
main() {
set -eu
root=$(readlink -f "$1")
shift
tarball= stdtarball= srctarball=
for f in "$@"; do
  case ${f##*/} in
  rust-std-*) stdtarball=$(readlink -f "$f") ;;
  rust-src-*) srctarball=$(readlink -f "$f") ;;
  rust-*) tarball=$(readlink -f "$f") ;;
  esac
done
[ -n "$tarball" ] && [ -n "$stdtarball" ] && [ -n "$srctarball" ] || {
  echo "usage: installrust.sh ROOT rust-VER-i686-*.tar.xz rust-std-VER-i586-*.tar.xz rust-src-VER.tar.xz" >&2
  exit 2
}
top=$(dirname "$(dirname "$(readlink -f "$0")")")
work=$top/build/rust-dist
chmod -R u+w "$work" 2> /dev/null || true
rm -rf "$work"
mkdir -p "$work/rust" "$work/std" "$work/src"
bsdtar -xf "$tarball" -C "$work/rust" --strip-components 1
bsdtar -xf "$stdtarball" -C "$work/std" --strip-components 1
bsdtar -xf "$srctarball" -C "$work/src" --strip-components 1
rm -rf "$root/usr/lib/rustlib/i686-unknown-linux-gnu" "$root/usr/lib/rustlib/i586-unknown-linux-gnu" \
  "$root/usr/lib/rustlib/i486-unknown-linux-gnu" "$root/usr/lib/rustlib/src"
"$work/rust/install.sh" --prefix=/usr --destdir="$root" --disable-ldconfig \
  --components=rustc,cargo,rust-std-i686-unknown-linux-gnu > /dev/null
"$work/std/install.sh" --prefix=/usr --destdir="$root" --disable-ldconfig > /dev/null
"$work/src/install.sh" --prefix=/usr --destdir="$root" --disable-ldconfig > /dev/null
mv -f "$root/usr/bin/cargo" "$root/usr/lib/rustlib/cargo"
install -m755 "$top/scripts/rust32/cargo" "$root/usr/bin/cargo"
t=$root/usr/lib/rustlib/i486-unknown-linux-gnu
install -Dm644 "$top/scripts/rust32/i486-unknown-linux-gnu.json" "$t/i486-unknown-linux-gnu.json"
mkdir -p "$work/stdb/src" "$work/stdb/home" "$t/lib"
printf '[package]\nname = "stdbuild"\nversion = "0.0.0"\nedition = "2021"\n[lib]\npath = "src/lib.rs"\n' > "$work/stdb/Cargo.toml"
echo '#![no_std]' > "$work/stdb/src/lib.rs"
printf '[source.crates-io]\nreplace-with = "vendored"\n[source.vendored]\ndirectory = "/usr/lib/rustlib/src/rust/library/vendor"\n' \
  > "$work/stdb/home/config.toml"
bwrap --bind "$root" / --ro-bind "$top/build/buildroot-x86_64" /host --dev /dev --proc /proc --tmpfs /tmp \
  --bind "$work/stdb" /tmp/stdb --unshare-all --clearenv --setenv PATH /usr/bin --setenv HOME /tmp \
  --setenv CARGO_HOME /tmp/stdb/home --setenv RUSTC /usr/bin/rustc --setenv RUSTC_BOOTSTRAP 1 \
  --setenv RUSTFLAGS -Zunstable-options --setenv RUST_TARGET_PATH /usr/lib/rustlib/i486-unknown-linux-gnu \
  sh -c 'cd /tmp/stdb && /usr/lib/rustlib/cargo build -q --offline --release -Zbuild-std=std,panic_unwind,panic_abort --target i486-unknown-linux-gnu'
for f in "$work"/stdb/target/i486-unknown-linux-gnu/release/deps/*.rlib; do
  case ${f##*/} in libstdbuild-*) continue ;; esac
  install -m644 "$f" "$t/lib/"
done
[ -n "$(ls "$t"/lib/libstd-*.rlib)" ]
rm -rf "$root/usr/lib/rustlib/src" "$work"
}
main "$@"; exit
