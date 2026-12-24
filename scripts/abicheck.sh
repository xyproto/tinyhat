#!/bin/bash
main() {
set -u
top=$(cd "$(dirname "$0")/.." && pwd)
arch=${1:-x86_64}
[ $# -eq 0 ] || shift
list=
lock=
while [ $# -ge 2 ]; do
	case $1 in
	--list) list=$2 ;;
	--lock) lock=$2 ;;
	*) break ;;
	esac
	shift 2
done
case $arch in
x86_64 | aarch64) source=$arch ;;
x86_64_v3) source=x86_64 ;;
*)
	echo "usage: scripts/abicheck.sh [x86_64|x86_64_v3|aarch64] [--list FILE] [--lock ROOTFS-LOCK] [PKGNAME...]" >&2
	exit 2
	;;
esac
work=$top/build/abicheck/$arch
mkdir -p "$work/results"
rm -f "$work/failed"
exec 9> "$work/.lock"
flock 9
export TINYHAT_ARCH_DBS=$work/db
mkdir -p "$TINYHAT_ARCH_DBS"
find "$TINYHAT_ARCH_DBS" -name '*.db' -mmin +720 -delete
report=$work/report.txt
[ -z "$lock" ] || report=$work/report-$(basename "$lock" .lock).txt
: > "$report"
found=$work/found
: > "$found"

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

counterpart() {
	local name=$1 ours=$2 c
	for c in "$name" $(bsdtar -xOf "$ours" .PKGINFO | sed -n -e 's/^provides = //p' -e 's/^conflict = //p' -e 's/^replaces = //p' | sed 's/[<>=].*//' | grep -v '\.so$' | grep -vx "$name"); do
		python3 "$top/scripts/pkg.py" archfile "$source" "$c" "$work/arch"
		case $? in
		0) return 0 ;;
		3) ;;
		*) echo "abicheck: could not get $c from Arch Linux" >&2; return 2 ;;
		esac
	done
	return 1
}

compare() {
	local name=$1 ours=$2 theirs=$3 soname lib mine sym missing
	rm -rf "$work/ours" "$work/theirs"
	mkdir -p "$work/ours" "$work/theirs"
	bsdtar -xf "$ours" -C "$work/ours" --include 'usr/lib/lib*.so*' 2> /dev/null || true
	bsdtar -xf "$theirs" -C "$work/theirs" --include 'usr/lib/lib*.so*' 2> /dev/null || true
	sonames "$work/ours" > "$work/ours.sonames"
	sonames "$work/theirs" | while read -r soname lib; do
		mine=$(awk -v s="$soname" '$1 == s { print $2; exit }' "$work/ours.sonames")
		if [ -z "$mine" ]; then
			echo "$soname is missing"
			continue
		fi
		exports "$mine" > "$work/mine.syms"
		missing=()
		while read -r sym; do
			[[ $sym == _Z*C1* ]] && grep -qxF "${sym/C1/C2}" "$work/mine.syms" && continue
			[[ $soname != libstdc++* && $sym =~ ^_Z(N|NK|TI|TS|TV)?St ]] && continue
			[[ $sym == _ZGV* ]] && continue
			missing+=("$sym")
		done < <(comm -23 <(exports "$lib" needed) "$work/mine.syms")
		[ ${#missing[@]} -gt 0 ] || continue
		printf '%s lacks %d symbols:' "$soname" ${#missing[@]}
		printf ' %s' "${missing[@]}"
		echo
	done
}

ours() {
	if [ -n "$lock" ]; then
		awk -v repo="$top/build/repo" '$1 == "tinyhat" { print $2, repo "/" $4 }' "$lock"
	else
		python3 "$top/scripts/pkg.py" ourfiles "$arch"
	fi
}

ours | while read -r name ours; do
	[ $# -eq 0 ] || [[ " $* " == *" $name "* ]] || continue
	bsdtar -tf "$ours" | grep -qE '^usr/lib/lib[^/]*\.so' || continue
	theirs=$(counterpart "$name" "$ours")
	case $? in
	0) ;;
	1) continue ;;
	*) echo 1 > "$work/failed"; break ;;
	esac
	result=$work/results/${ours##*/}--${theirs##*/}
	[ -f "$result" ] || { compare "$name" "$ours" "$theirs" > "$result.new" && mv -f "$result.new" "$result"; }
	[ -s "$result" ] || continue
	their=$(bsdtar -xOf "$theirs" .PKGINFO | sed -n 's/^pkgname = //p')
	sed "s|^|$name: |" "$result" >> "$report"
	awk -v ours="$name" -v theirs="$their" '{
		syms = ""
		for (i = 5; i <= NF; i++) syms = syms (i > 5 ? " " : "") $i
		printf "%s\t%s\t%s\t%s\n", ours, theirs, $1, syms
	}' "$result" >> "$found"
	[ -n "$list" ] || echo "$name: $(awk '{ printf "%s%s", (NR > 1 ? ", " : ""), $1 " " ($2 == "is" ? "missing" : $3 " symbols missing") }' "$result") (Arch's ${theirs##*/})" >&2
done
rm -rf "$work/ours" "$work/theirs" "$work/ours.sonames" "$work/mine.syms"
if [ -f "$work/failed" ]; then
	rm -f "$work/failed"
	exit 1
fi
if [ -n "$list" ]; then
	mkdir -p "$(dirname "$list")"
	sort "$found" > "$list"
	echo "abicheck: $arch: $(cut -f1 "$list" | sort -u | wc -l) packages need Arch Linux's version for some Arch programs (${list#"$top"/})"
	exit 0
fi
if [ -s "$found" ]; then
	echo "abicheck: programs from Arch can fail to start with these $arch packages, and pkg replaces them with Arch's when such a program is installed; details in ${report#"$top"/}" >&2
	exit 1
fi
echo "abicheck: $arch: ok"
exit 0
}
main "$@"; exit
