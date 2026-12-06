#!/bin/bash
main() {
top=$(cd "$(dirname "$0")/.." && pwd)
stale=0
if [ "${1-}" = --stale ]; then
	stale=1
	shift
fi
if [ $# -gt 0 ]; then
	dirs=("$@")
else
	dirs=("$top"/packages/*/)
fi
bad=0
for d in "${dirs[@]}"; do
	d=${d%/}
	[ -f "$d/.SRCINFO" ] || continue
	dirty=0
	while IFS='|' read -r src sha256 sha512 b2; do
		case $src in
		git+* | *::git+*) continue ;;
		*://*)
			[ $stale = 1 ] || continue
			name=${src%%::*}
			[ "$name" != "$src" ] || name=${src##*/}
			file=$top/vendor/src/$name
			[ -f "$file" ] || continue
			;;
		*)
			file=$d/$src
			[ -f "$file" ] || continue
			;;
		esac
		if [ -n "$sha256" ] && [ "$sha256" != SKIP ]; then
			want=$sha256 got=$(sha256sum "$file")
		elif [ -n "$sha512" ] && [ "$sha512" != SKIP ]; then
			want=$sha512 got=$(sha512sum "$file")
		elif [ -n "$b2" ] && [ "$b2" != SKIP ]; then
			want=$b2 got=$(b2sum "$file")
		else
			continue
		fi
		if [ "${got%% *}" != "$want" ]; then
			dirty=1
			[ $stale = 0 ] || continue
			echo "sumcheck: $(realpath --relative-to="$top" "$file") does not match its checksum in $(realpath --relative-to="$top" "$d/TINYBUILD")" >&2
			bad=1
		fi
	done < <(awk '
		/^\t(source|sha256sums|sha512sums|b2sums)(_(i486|i686|x32|x86_64|aarch64))? = / {
			key = substr($0, 2, index($0, " = ") - 2)
			val = substr($0, index($0, " = ") + 3)
			base = key; suf = ""
			if (match(key, /_(i486|i686|x32|x86_64|aarch64)$/)) { base = substr(key, 1, RSTART - 1); suf = substr(key, RSTART) }
			n[base suf]++; v[base suf, n[base suf]] = val; sufs[suf] = 1
		}
		END {
			for (s in sufs)
				for (i = 1; i <= n["source" s]; i++)
					printf "%s|%s|%s|%s\n", v["source" s, i], v["sha256sums" s, i], v["sha512sums" s, i], v["b2sums" s, i]
		}' "$d/.SRCINFO")
	[ $stale = 0 ] || [ $dirty = 0 ] || realpath --relative-to="$top" "$d"
done
exit $bad
}
main "$@"; exit
