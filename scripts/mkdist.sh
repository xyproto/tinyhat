#!/bin/sh
main() {
set -eu
umask 022
top=$(dirname "$(dirname "$(readlink -f "$0")")")
: "${SOURCE_DATE_EPOCH:=$(git -C "$top" log -1 --format=%ct 2> /dev/null || echo 315532800)}"
export SOURCE_DATE_EPOCH
ver=$1
shift
home=${DIST_HOME:-https://github.com/xyproto/tinyhat}
base=${DIST_URL:-$home/releases/download}
out=$top/build/dist
system=$top/build/system
tgz() {
  tar -C "$out/src" --sort=name --owner=0 --group=0 --numeric-owner --mtime="@$SOURCE_DATE_EPOCH" \
    -cf - "$1" | gzip -n -9 > "$out/$1.tar.gz"
  rm -rf "$out/src"
}
mkdir -p "$out" "$system"
rm -rf "$out/src"
find "$out" -maxdepth 1 -type f \( -name 'tinyhat-*' -o -name 'SHA256SUMS*' -o -name 'img.gz' \) -delete
stage=$out/src/tinyhat-write-macos-$ver
mkdir -p "$stage"
cp "$top/programs/tinyhat-write.c" "$top/programs/tinyhat-write-core.h" "$top/programs/tinyhat-write-mac.m" "$stage/"
tgz "tinyhat-write-macos-$ver"
sha=$(sha256sum "$out/tinyhat-write-macos-$ver.tar.gz" | awk '{ print $1 }')
files="tinyhat-write-macos-$ver.tar.gz"
lic=$out/src/tinyhat-licenses-$ver
mkdir -p "$lic"
for p in $(python3 "$top/scripts/distro.py" platforms); do
  [ ! -d "$top/build/licenses-$p" ] || cp -a "$top/build/licenses-$p" "$lic/tinyhat-$p"
done
tgz "tinyhat-licenses-$ver"
files="$files tinyhat-licenses-$ver.tar.gz"
cd "$out"

for img in "$@"; do
  img=$(cd "$top" && readlink -f "$img")
  file=${img##*/}
  case $file in
    *.img) ;;
    *)
      cp --reflink=auto --sparse=always "$img" "${file%.*}-$ver.${file##*.}"
      files="$files ${file%.*}-$ver.${file##*.}"
      continue
      ;;
  esac
  name=${file%.img}
  label=$(python3 "$top/scripts/distro.py" platform "${name#tinyhat-}" label)
  prog=$name
  formula=$name-writer
  class=$(printf '%s\n' "$name" | awk -F'[-_]' '{ for (i = 1; i <= NF; i++) printf "%s%s", toupper(substr($i, 1, 1)), substr($i, 2) } END { print "Writer" }')
  app="Tiny Hat $label Writer"
  gz=$name-$ver.img.gz
  cmd=$prog-write
  gzip -n -c -9 "$img" > "$out/$gz"
  ln -f "$out/$gz" "$out/img.gz"
  "$top/scripts/inbuildroot.sh" "$top/build/buildroot-x86_64" --bind "$out" /out --ro-bind "$top/programs" /src \
    --chdir /out /bin/sh -c 'exec cc -Os -s -static-libgcc -DEMBED_IMG -DTW_VERSION="\"$1\"" -o "$2" \
    /src/tinyhat-write.c $(pkg-config --cflags --libs gtk4)' sh "$ver" "/out/$prog-$ver-linux-x86_64"
  rm -f "$out/img.gz"
  imgsha=$(sha256sum "$gz" | awk '{ print $1 }')
  cat > "$system/$formula.rb" << EOF
class $class < Formula
  desc "Write Tiny Hat images to USB sticks"
  homepage "$home"
  url "$base/v$ver/tinyhat-write-macos-$ver.tar.gz"
  sha256 "$sha"

  depends_on :macos

  resource "image" do
    url "$base/v$ver/$gz", using: :nounzip
    sha256 "$imgsha"
  end

  def install
    app = prefix/"$app.app/Contents"
    system ENV.cc, "-O2", "-fobjc-arc", "-DTW_VERSION=\\"$ver\\"", "tinyhat-write-mac.m", "-o", "tinyhat-write",
           "-framework", "Cocoa", "-framework", "IOKit", "-framework", "DiskArbitration"
    (app/"MacOS").install "tinyhat-write"
    resource("image").stage do
      (app/"Resources").install "$gz" => "tinyhat.img.gz"
    end
    (app/"Info.plist").write <<~PLIST
      <?xml version="1.0" encoding="UTF-8"?>
      <!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
      <plist version="1.0">
      <dict>
        <key>CFBundleExecutable</key><string>tinyhat-write</string>
        <key>CFBundleIdentifier</key><string>io.github.xyproto.$formula</string>
        <key>CFBundleName</key><string>$app</string>
        <key>CFBundlePackageType</key><string>APPL</string>
        <key>CFBundleShortVersionString</key><string>$ver</string>
        <key>CFBundleVersion</key><string>$ver</string>
        <key>LSMinimumSystemVersion</key><string>10.13</string>
        <key>NSHighResolutionCapable</key><true/>
      </dict>
      </plist>
    PLIST
    bin.install_symlink app/"MacOS/tinyhat-write" => "$cmd"
  end

  def caveats
    <<~TEXT
      Start it with: $cmd
      To get it in Launchpad and Finder:
        ln -sf "#{opt_prefix}/$app.app" /Applications/
    TEXT
  end

  test do
    assert_match "tinyhat-write", shell_output("#{bin}/$cmd --version")
  end
end
EOF
  files="$files $gz $prog-$ver-linux-x86_64"
done

rm -f SHA256SUMS.asc
sha256sum $files > SHA256SUMS
ls -l $files SHA256SUMS
}
main "$@"; exit
