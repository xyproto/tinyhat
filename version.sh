#!/bin/sh
main() {
set -eu
cd "$(dirname "$0")"

current=$(sed -n '/^\[/q; s/^version = "\(.*\)"$/\1/p' distro.toml)
[ -n "$current" ] || { echo "version.sh: no version in distro.toml" >&2; exit 1; }

check() {
  bad=0
  [ "$(sed -n '/^\[/q; s/^version = "\(.*\)"$/\1/p' distro.toml)" = "$1" ] || { echo "  distro.toml does not have version $1" >&2; bad=1; }
  grep -qxF "* Version: $1" README.md || { echo "  README.md does not have version $1" >&2; bad=1; }
  return $bad
}

edit() {
  sed "$2" "$1" > "$1.tmp"
  cat "$1.tmp" > "$1"
  rm -f "$1.tmp"
}

if [ $# -eq 0 ]; then
  echo "Tiny Hat $current"
  check "$current" || { echo "Not every file has version $current, run: $0 $current" >&2; exit 1; }
  echo "Pass a new version, like $0 X.Y.Z, to change it."
  exit 0
fi

new=$1
echo "$new" | grep -qxE '[0-9]+\.[0-9]+\.[0-9]+' || { echo "version.sh: $new is not a version like 1.2.3" >&2; exit 1; }
if [ "$new" = "$current" ]; then
  echo "Setting every file to version $new"
elif [ "$(printf '%s\n' "$current" "$new" | sort -V | tail -n 1)" = "$new" ]; then
  echo "Changing the version from $current to $new"
else
  echo "version.sh: $new is older than the current version $current" >&2
  exit 1
fi

edit distro.toml "1,/^\\[/s/^version = \".*\"\$/version = \"$new\"/"
edit README.md "s/^\\* Version: .*/* Version: $new/"
check "$new" || { echo "version.sh: some files were not updated, see above" >&2; exit 1; }
git diff --stat -- distro.toml README.md 2>/dev/null || true
}
main "$@"; exit
