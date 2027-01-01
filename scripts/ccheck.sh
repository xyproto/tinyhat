#!/bin/bash
main() {
	cd "$(dirname "$0")/.." || exit 1
	local rc=0 f d t libs missing l flags
	for f in packages/{tiny,xdg-}*/*.c packages/png2xpm/*.c; do
		d=${f%/*} t=${f%/*}/TINYBUILD
		case $f in */tinywin16/native.c | */tinywin16/emulated.c) continue ;; esac
		case $d in */tiny386 | */tinyhat-guru | */tinyhat-samples | */tinyhat-achievement | */tinyhat-wine | */tinyhat-watcom) continue ;; esac
		[ -z "$1" ] || [ "$1" = "${d##*/}" ] || continue
		libs=$(grep -oE 'pkg-config --cflags( --libs)?( [a-z][A-Za-z0-9.+-]+)+' "$t" | sed -E 's/^pkg-config --cflags( --libs)?//' | tr ' ' '\n' | sort -u)
		grep -q -e '-lSDL3_image' "$t" && libs="$libs sdl3 sdl3-image"
		missing=
		for l in $libs; do pkg-config --exists "$l" || missing="$missing $l"; done
		if [ -n "$missing" ]; then
			echo "$f: skipped, not installed here:$missing"
			continue
		fi
		flags=
		[ -z "$libs" ] || flags=$(pkg-config --cflags $libs)
		clang -std=gnu23 -D_GNU_SOURCE -Wall -Wno-macro-redefined -Werror -fsyntax-only $flags "$f" || { echo "$f: does not compile" >&2; rc=1; }
	done
	[ "$rc" = 0 ] && echo "C programs: ok"
	exit "$rc"
}
main "$@"; exit
