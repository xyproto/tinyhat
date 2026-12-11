#!/bin/sh
main() {
set -eu
top=$(dirname "$(dirname "$(readlink -f "$0")")")
tag=vendor
mkdir -p "$top/build/qmt"
stage=$(mktemp -d "$top/build/qmt/vendorrelease.XXXXXX")
trap 'rm -rf "$stage"' EXIT
command -v gh >/dev/null || { echo "vendorrelease.sh: gh is not installed" >&2; exit 1; }
python3 "$top/scripts/pkg.py" release-files | while read -r sha path; do
	ln -s "$path" "$stage/$sha"
done
gh release view "$tag" >/dev/null 2>&1 ||
	gh release create "$tag" --target main --title "Vendored packages" --notes "" --latest=false
have=$(gh release view "$tag" --json assets -q '.assets[].name')
set -- "$stage"/*
[ -e "$1" ] || exit 0
missing=
for f do
	case "$have" in
		*"$(basename "$f")"*) ;;
		*) missing="$missing $f" ;;
	esac
done
if [ -n "$missing" ]; then
	gh release upload "$tag" $missing
else
	echo "vendorrelease.sh: every pinned package is already on the $tag release"
fi
}
main "$@"; exit
