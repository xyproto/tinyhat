#!/bin/bash
main() {
	cd "$(dirname "$0")/.." || exit 1
	local rc=0 t n f icon names theme=packages/tinyhat-desktop packs
	for t in packages/*/TINYBUILD; do
		n=${t#packages/} n=${n%/*}
		case $n in python-turtle | tinyhat-onscreen) continue ;; esac
		grep -qE "\"$n\"" distro.toml || continue
		compgen -G "packages/$n/*.desktop" >/dev/null ||
			{ grep -q '^url = https://github.com/xyproto/' "$t" && grep -qE '^depends = .*(gtk4|sdl3)' "$t"; } || continue
		awk -v s="[$n]" '$0 == s { on = 1; next } /^\[/ { on = 0 } on && /^source = "sources"/ { ok = 1 } END { exit !ok }' distro.toml ||
			{ echo "$n: the images leave out its menu entry, unless distro.toml has source = \"sources\" under [$n]" >&2; rc=1; }
	done
	packs=(vendor/src/pixelitos-icon-theme-*.tar.gz)
	if [ ! -f "${packs[-1]}" ]; then
		echo "menu icons: skipped, no vendor/src/pixelitos-icon-theme-*.tar.gz (make sources)"
		exit "$rc"
	fi
	names=$({
		bsdtar -tf "${packs[-1]}" | grep -E '/16/(apps|categories|devices|places|actions|status|distributor-logo)/[^/]+\.(png|svg)$'
		find $theme/root/usr/share/icons/tinyhat packages/*/root/usr/share/pixmaps -type f 2>/dev/null
		sed -n 's/^    _link [^ ]* //p' $theme/TINYBUILD | tr ' ' '\n'
	} | sed -E 's|.*/||; s/\.(png|svg)$//' | sort -u)
	for f in packages/*/*.desktop packages/*/root/usr/share/applications/*.desktop; do
		icon=$(sed -n 's/^Icon=//p' "$f" | head -n 1)
		[ -n "$icon" ] || continue
		grep -qxF -e "$icon" <<<"$names" || grep -qsE "(pixmaps|icons)/.*${icon//./\\.}\.(png|svg)" "$(cut -d/ -f1,2 <<<"$f")"/{TINYBUILD,Makefile} ||
			{ echo "$f: no icon named $icon" >&2; rc=1; }
	done
	[ "$rc" = 0 ] && echo "menu entries: ok"
	exit "$rc"
}
main "$@"; exit
