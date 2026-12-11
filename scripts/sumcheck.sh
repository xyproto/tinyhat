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
	while IFS='|' read -r kind name sha256 sha512 b2; do
		case $kind in
		vcs) continue ;;
		remote)
			[ $stale = 1 ] || continue
			file=$top/vendor/src/$name
			;;
		*) file=$d/$name ;;
		esac
		[ -f "$file" ] || continue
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
	done < <(python3 "$top/scripts/pkg.py" sums "$d/.SRCINFO")
	[ $stale = 0 ] || [ $dirty = 0 ] || realpath --relative-to="$top" "$d"
done
exit $bad
}
main "$@"; exit
