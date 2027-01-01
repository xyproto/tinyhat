#!/bin/bash
main() {
set -uo pipefail
cd "$(dirname "$0")/.." || exit 1
list=build/autoupdate.tsv
case ${1-} in
build)
	[ $# -eq 2 ] || usage
	build_updates "$2"
	;;
drop) drop_failed ;;
require-clean)
	[ -z "$(git status --porcelain -- packages distro.toml distro.lock)" ] || {
		echo "buildupdates.sh: packages/, distro.toml or distro.lock have uncommitted changes, which could be lost" >&2
		exit 1
	}
	;;
*) usage ;;
esac
}

usage() {
	echo "usage: scripts/buildupdates.sh build x86_64|aarch64 | drop | require-clean" >&2
	exit 2
}

run_ninja() {
	local left=$((end - EPOCHSECONDS))
	[ "$left" -gt 60 ] || return 0
	timeout -s INT -k 120 "$left" scripts/withlock.sh build/.ninja.lock ninja -k 0 -f build/pkgs.ninja "$@"
}

field() {
	sed -n "s/^$1=//p" "$2" 2>/dev/null | tr '\t|`' '   ' | cut -c1-200
}

put_back() {
	git checkout -q HEAD -- "packages/$1" && git clean -fdq -- "packages/$1"
}

build_updates() {
	local arch=$1 name old new t state failed quick=() slow=() blocked=()
	local -A result=()
	local end=$((EPOCHSECONDS + ${UPDATE_MINUTES:-100000} * 60))
	while IFS=$'\t' read -r name old new; do
		t=build/pkg/$arch/$name
		grep -qF "build $t: " build/pkgs.ninja || continue
		if [[ $name == linux-tinyhat* ]] || [ "$(python3 scripts/distro.py heavy "$name")" = 1 ]; then
			slow+=("$t")
		else
			quick+=("$t")
		fi
	done <"$list"
	while :; do
		[ ${#quick[@]} -eq 0 ] || run_ninja "${quick[@]}"
		for t in "${slow[@]}"; do run_ninja "$t"; done
		failed=0 blocked=()
		for t in "${quick[@]}" "${slow[@]}"; do
			name=${t##*/}
			state=build/state/$arch-$name
			if ninja -f build/pkgs.ninja -n "$t" 2>/dev/null | grep -q 'no work to do'; then
				result[$name]=built
			elif [ "$(field state "$state")" = failed ]; then
				result[$name]=$(field reason "$state")
				put_back "$name" || exit 1
				failed=1
			elif [ "$((end - EPOCHSECONDS))" -le 60 ]; then
				result[$name]="not finished within the time limit"
			else
				result[$name]="something it needs did not build"
				blocked+=("$t")
			fi
		done
		[ "$failed" = 1 ] && [ ${#blocked[@]} -gt 0 ] || break
		echo "buildupdates.sh: trying ${#blocked[@]} packages again, without the updates that failed"
		scripts/plan.sh || exit 1
		quick=("${blocked[@]}") slow=()
	done
	for name in "${!result[@]}"; do
		printf '%s\t%s\n' "$name" "${result[$name]:-the build failed}"
	done | sort >"build/updates-$arch.tsv"
	cat "build/updates-$arch.tsv"
}

drop_failed() {
	local name old new arch result built why kept= dropped=
	while IFS=$'\t' read -r name old new; do
		built= why=
		for arch in x86_64 aarch64; do
			if [ ! -f "build/updates-$arch.tsv" ]; then
				why="$why${why:+, }$arch: the build did not finish"
				continue
			fi
			result=$(awk -F'\t' -v n="$name" '$1 == n { print $2 }' "build/updates-$arch.tsv")
			case $result in
			'') ;;
			built) built="$built${built:+, }$arch" ;;
			*) why="$why${why:+, }$arch: $result" ;;
			esac
		done
		[ -n "$built$why" ] || why="only for 32-bit, which is not built here"
		if [ -z "$why" ]; then
			kept="$kept| $name | $old | $new | $built |"$'\n'
		else
			put_back "$name" || exit 1
			dropped="$dropped| $name | $old | $new | $why |"$'\n'
		fi
	done <"$list"
	{
		echo "Automatic package updates. Every updated package below was built for the listed architectures. Nothing was built for 32-bit, and no images were built or started."
		echo
		if [ -n "$kept" ]; then
			printf '## Updated\n\n| Package | Old | New | Built for |\n|---|---|---|---|\n%s\n' "$kept"
		fi
		if [ -n "$dropped" ]; then
			printf '## Left out\n\n| Package | Current | New | Reason |\n|---|---|---|---|\n%s\n' "$dropped"
		fi
		awk '/^## / { show = !/^## Updated to the latest/ } show' build/autoupdate.md
	} | head -c 60000 >build/updates.md
	echo "buildupdates.sh: report written to build/updates.md"
}
main "$@"; exit
