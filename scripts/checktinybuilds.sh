#!/bin/bash
set -euo pipefail

main() {
	local top tinyshell dir base arch themeenv out failed=0
	top=$(cd "$(dirname "$0")/.." && pwd)
	tinyshell=$top/build/tinyshell/tinyshell
	[ -x "$tinyshell" ] || "$top/scripts/tinyshell.sh" > /dev/null
	local dirs=("$@")
	[ ${#dirs[@]} -gt 0 ] || dirs=("$top"/packages/*/)
	for dir in "${dirs[@]}"; do
		dir=${dir%/}
		[ -f "$dir/TINYBUILD" ] || continue
		base=${dir##*/}
		themeenv=$(python3 "$top/scripts/distro.py" theme-env "$base")
		for arch in $(sed -n 's/^\tarch = //p' "$dir/.SRCINFO" 2>/dev/null | sort -u); do
			[ "$arch" = any ] && arch=x86_64
			if ! out=$(
				cd "$dir"
				eval "$themeenv"
				TINYSHELL=$tinyshell exec "$tinyshell" "$top/packages/makep/root/usr/bin/makep" -a "$arch" --check 2>&1
			) || [ -n "$out" ]; then
				printf '%s\n' "${out:-tinyshell: $dir: the check failed}" | sed "s|^tinyshell: $top/|$arch: |"
				failed=1
			fi
		done
	done
	return $failed
}

main "$@"; exit
