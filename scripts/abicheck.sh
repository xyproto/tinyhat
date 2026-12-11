#!/bin/bash
main() {
set -u
top=$(cd "$(dirname "$0")/.." && pwd)
arch=${1:-x86_64}
[ $# -eq 0 ] || shift
case $arch in
x86_64 | aarch64) ;;
*)
	echo "usage: scripts/abicheck.sh [x86_64|aarch64] [PKGNAME...]" >&2
	exit 2
	;;
esac
work=$top/build/abicheck/$arch
report=$work/report.txt
mkdir -p "$work"
: > "$report"
rm -f "$work/failed"
bad=0

sonames() {
	local f s
	find "$1/usr/lib" -maxdepth 1 -type f -name 'lib*.so*' 2> /dev/null | sort | while read -r f; do
		s=$(readelf -dW "$f" 2> /dev/null | sed -n 's/.*(SONAME).*\[\(.*\)\]/\1/p') || true
		[ -z "$s" ] || printf '%s %s\n' "$s" "$f"
	done
}

exports() {
	{ readelf --dyn-syms -W "$1" 2> /dev/null || true; } | awk -v needed="${2-}" '
		$7 != "UND" && ($5 == "GLOBAL" || $5 == "WEAK") && $8 != "" {
			sub(/@.*/, "", $8)
			if (needed && $5 == "WEAK" && $8 ~ /^_Z/) next
			print $8
		}' | sort -u
}

allowed() {
	local soname=$1 sym=$2 e
	for e in "${exceptions[@]}"; do
		case $e in
		"$soname") return 0 ;;
		"$soname":*) [[ $sym == ${e#*:} ]] && return 0 ;;
		esac
	done
	return 1
}

python3 "$top/scripts/pkg.py" ourfiles "$arch" | while read -r name ours; do
	[ $# -eq 0 ] || [[ " $* " == *" $name "* ]] || continue
	bsdtar -tf "$ours" | grep -qE '^usr/lib/lib[^/]*\.so' || continue
	theirs=$(python3 "$top/scripts/pkg.py" archfile "$arch" "$name" "$work/arch") || continue
	rm -rf "$work/ours" "$work/theirs"
	mkdir -p "$work/ours" "$work/theirs"
	bsdtar -xf "$ours" -C "$work/ours" --include 'usr/lib/lib*.so*' --include .PKGINFO 2> /dev/null || true
	bsdtar -xf "$theirs" -C "$work/theirs" --include 'usr/lib/lib*.so*' 2> /dev/null || true
	base=$(sed -n 's/^pkgbase = //p' "$work/ours/.PKGINFO")
	base=${base:-$name}
	exceptions=()
	if [ -f "$top/packages/$base/TINYBUILD" ]; then
		read -ra exceptions <<< "$(sed -n 's/^abi_missing = //p' "$top/packages/$base/TINYBUILD" | tr -d "'\"")"
	fi
	sonames "$work/ours" > "$work/ours.sonames"
	sonames "$work/theirs" | while read -r soname lib; do
		mine=$(awk -v s="$soname" '$1 == s { print $2; exit }' "$work/ours.sonames")
		if [ -z "$mine" ]; then
			allowed "$soname" "" && continue
			echo "$name: $soname is missing (Arch's ${theirs##*/} has it)" | tee -a "$report" >&2
			echo 1 > "$work/failed"
			continue
		fi
		exports "$mine" > "$work/mine.syms"
		missing=()
		while read -r sym; do
			[[ $sym == _Z*C1* ]] && grep -qxF "${sym/C1/C2}" "$work/mine.syms" && continue
			[[ $soname != libstdc++* && $sym =~ ^_Z(N|NK|TI|TS|TV)?St ]] && continue
			[[ $sym == _ZGV* ]] && continue
			allowed "$soname" "$sym" || missing+=("$sym")
		done < <(comm -23 <(exports "$lib" needed) "$work/mine.syms")
		[ ${#missing[@]} -gt 0 ] || continue
		printf '%s: %s lacks %d symbols that %s has:' "$name" "$soname" ${#missing[@]} "${theirs##*/}" >> "$report"
		printf ' %s' "${missing[@]}" >> "$report"
		echo >> "$report"
		echo "$name: $soname lacks ${#missing[@]} symbols that Arch's ${theirs##*/} has, like ${missing[0]}" >&2
		echo 1 > "$work/failed"
	done
done
rm -rf "$work/ours" "$work/theirs" "$work/ours.sonames" "$work/mine.syms"
if [ -f "$work/failed" ]; then
	rm -f "$work/failed"
	echo "abicheck: programs from Arch can fail to start with these $arch libraries; build them with the missing parts, or name what is left out on purpose in the TINYBUILD (abi_missing = SONAME or SONAME:SYMBOL-PATTERN ...); details in ${report#"$top"/}" >&2
	bad=1
else
	echo "abicheck: $arch: ok"
fi
exit $bad
}
main "$@"; exit
