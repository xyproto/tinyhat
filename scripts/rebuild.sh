#!/bin/bash
main() {
set -euo pipefail
cd "$(dirname "$0")/.."
[ $# -eq 2 ] || [ $# -eq 3 ] || { echo "usage: scripts/rebuild.sh ARCH NAME [DIR] (as in build/pkg/ARCH/NAME), runs that one build of build/pkgs.ninja now, or the same build of another package directory" >&2; exit 2; }
out=build/pkg/$1/$2
scripts/plan.sh > /dev/null
rule=$(awk -v t="build $out:" 'index($0, t) == 1 { print $3; exit }' build/pkgs.ninja)
if [ "$rule" = fromcross ] && [ $# -eq 2 ]; then
	from=$(awk -v t="build $out:" 'index($0, t) == 1 { print $4; exit }' build/pkgs.ninja)
	from=${from#build/pkg/}
	"$0" "${from%%/*}" "${from#*/}"
	cp -f "build/pkg/$from" "$out"
	exit
fi
block=$(awk -v t="build $out:" 'index($0, t) == 1 { on = 1; next } on && /^  / { print; next } on { exit }' build/pkgs.ninja)
[ -n "$block" ] || { echo "rebuild.sh: build/pkgs.ninja has no build $out" >&2; exit 1; }
name=$(printf '%s\n' "$block" | sed -n 's/^  name = //p')
args=$(printf '%s\n' "$block" | sed -n 's/^  args = //p')
cpus=$(nproc)
export SOURCE_DATE_EPOCH=${SOURCE_DATE_EPOCH:-$(git log -1 --format=%ct)}
export TINYHAT_VERSION=$(sed -n '/^\[/q; s/^version = "\(.*\)"$/\1/p' distro.toml)
export PKG_JOBS=${PKG_JOBS:-$(awk '/^MemTotal:/ { n = int($2 / 1048576 / 8 + 0.25); print (n < 1 ? 1 : n) }' /proc/meminfo)}
export PKG_MAKE_JOBS=${PKG_MAKE_JOBS:-$cpus} PKG_LOAD=${PKG_LOAD:-$cpus}
export PKG_CARGO_JOBS=${PKG_CARGO_JOBS:-$(( cpus / PKG_JOBS > 0 ? cpus / PKG_JOBS : 1 ))}
export CCACHE_MAXSIZE=${CCACHE_MAXSIZE:-30G}
if [ -z "${TINYHAT_DISTCC+x}" ] && compgen -G "build/distcc/sock/*.sock" > /dev/null; then
	export TINYHAT_DISTCC=1
fi
if [ $# -eq 3 ]; then
	dir=$3 base=$2
	eval "set -- $args"
	for a in "$@"; do
		shift
		[ "$a" = "packages/$base" ] && a=$dir
		set -- "$@" "$a"
	done
	exec scripts/buildpackage.sh --name "$name-push" "$@"
fi
eval "set -- $args"
exec scripts/buildpackage.sh --stamp "$out" --name "$name" "$@"
}
main "$@"; exit
