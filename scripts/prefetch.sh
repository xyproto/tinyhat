#!/bin/bash
main() {
set -uo pipefail
top=$(cd "$(dirname "$0")/.." && pwd)
cd "$top" || exit 1
jobs=${PREFETCH_JOBS:-8}
src=$top/vendor/src
logs=$top/build/log/fetch
mkdir -p "$src" "$logs"
"$top/scripts/plan.sh" > "$logs/plan.log" 2>&1 || { cat "$logs/plan.log" >&2; exit 1; }
exec 8> "$src/.lock"
flock 8
python3 scripts/pkg.py unreferenced "$src" | while IFS= read -r f; do
	case $f in '' | */* | . | ..) continue ;; esac
	rm -rf -- "${src:?}/$f"
done
command rm -f "$logs"/[!p]*.log
export top src logs
mapfile -t dirs < <(grep -o '"dir": "[^"]*"' build/plan.json | cut -d'"' -f4 | sort -u)
python3 scripts/pkg.py fetchgroups "${dirs[@]}" | xargs -d '\n' -P "$jobs" -n 1 bash -c '
	for d in $1; do
		n=${d##*/}
		a=$(sed -n "s/^\tarch = //p" "$top/$d/.SRCINFO" | grep -vx any | head -n 1)
		env -i PATH="$PATH" HOME="$HOME" MAKEP_FETCH="$top/scripts/fetch.sh" MAKEP_CONF="$top/packages/makep/root/etc/makep.conf" \
			"$top/scripts/tinyshell.sh" "$top/packages/makep/root/usr/bin/makep" -C "$top/$d" -s "$src" ${a:+-a "$a"} --fetch > "$logs/$n.log" 2>&1 ||
			echo "$n"
		[ -s "$logs/$n.log" ] || command rm -f "$logs/$n.log"
	done' sh > "$logs/failed"
flock -u 8
if [ -s "$logs/failed" ]; then
	echo "prefetch.sh: could not fetch the sources of: $(tr '\n' ' ' < "$logs/failed")(see build/log/fetch/NAME.log)" >&2
	return 1
fi
command rm -f "$logs/failed"
}
main "$@"; exit
