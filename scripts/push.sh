#!/bin/bash
main() {
set -euo pipefail
cd "$(dirname "$0")/.."
usage() {
	echo "usage: scripts/push.sh [--src DIR] [USER@]HOST NAME..., builds packages for the Tiny Hat system on HOST and installs them there over ssh. --src builds the first tar.gz source of NAME from the working tree in DIR" >&2
	exit 2
}
src=
if [ "${1-}" = --src ]; then
	[ $# -eq 4 ] || usage
	src=$(readlink -f "$2")
	shift 2
fi
[ $# -ge 2 ] || usage
host=$1
shift
[[ $host == *@* ]] || host=tinyhat@$host
for name in "$@"; do
	[ -f "packages/$name/TINYBUILD" ] || { echo "push.sh: no packages/$name/TINYBUILD" >&2; exit 1; }
done
mkdir -p build/push
ctl=$PWD/build/push/ssh-$$
ssh=(${PUSH_SSH:-ssh} -o ControlMaster=auto -o "ControlPath=$ctl" -o ControlPersist=60 -o ConnectTimeout=10)
trap '"${ssh[@]}" -O exit "$host" 2> /dev/null || true' EXIT
platform=$("${ssh[@]}" "$host" sed -n s/^VARIANT_ID=//p /etc/os-release) || { echo "push.sh: cannot reach $host, is the SSH server on?" >&2; exit 1; }
hostarch=$(python3 scripts/distro.py platform "$platform" arch)
echo "push.sh: $host runs the $platform edition ($hostarch)"
exec 5<> build/.build.sh.lock
flock -n 5 || { echo "push.sh: ./build.sh is running, wait for it to finish" >&2; exit 1; }

for name in "$@"; do
	started=$EPOCHSECONDS
	arch=$hostarch
	! grep -qx "arch = any" "packages/$name/TINYBUILD" || arch=x86_64
	cache=build/repo/.cache/$arch-$name
	if [ -n "$src" ]; then
		frombuild "$name" "$src" "$arch"
	else
		scripts/rebuild.sh "$arch" "$name" > "build/push/$name.log" 2>&1 || { tail -qn 20 "build/push/$name.log" "build/log/$arch-$name.log" >&2; exit 1; }
		files=($(tail -n +2 "$cache"))
		dir=build/repo
	fi
	echo "push.sh: built ${files[*]} in $((EPOCHSECONDS - started)) s"
	remote=()
	for f in "${files[@]}"; do
		"${ssh[@]}" "$host" "cat > /tmp/$f" < "$dir/$f"
		remote+=("/tmp/$f")
	done
	"${ssh[@]}" "$host" "sh -c 'doas tipi -y install ${remote[*]}; rc=\$?; rm -f ${remote[*]}; exit \$rc'"
	echo "push.sh: $name is on $host after $((EPOCHSECONDS - started)) s"
done
}

frombuild() {
	local name=$1 src=$2 arch=$3 top tar old rc=0 work=$PWD/build/push/$1
	rm -rf "build/push/$name" "build/push/$name.pkg"
	mkdir -p "build/push/$name.pkg"
	cp -rL "packages/$name" "$work"
	rm -f "$work"/*.tar.gz
	old=$(sed -nE 's/^\s*source(_[a-z0-9_]+)? = ([^:]*\.tar\.gz)::.*/\2/p' "$work/.SRCINFO" | head -n 1)
	[ -n "$old" ] || { echo "push.sh: $name has no tar.gz source to replace" >&2; exit 1; }
	[ -f "vendor/src/$old" ] || { echo "push.sh: vendor/src/$old is missing, build $name once first" >&2; exit 1; }
	top=$(bsdtar -tf "vendor/src/$old" | sed -n '1s|/.*||p')
	tar=$name-push-$EPOCHSECONDS.tar.gz
	git -C "$src" ls-files -co --exclude-standard | while IFS= read -r f; do [ ! -e "$src/$f" ] || printf '%s\n' "$f"; done |
		bsdtar -czf "$work/$tar" -C "$src" -s "|^|$top/|" -T -
	sed -i -E "0,/\"?[^\" ]*\.tar\.gz::[^\" ]*\"?/s||$tar|; s/^pkgrel = ([0-9]+).*/pkgrel = \1.$EPOCHSECONDS/" "$work/TINYBUILD"
	grep -qF "$tar" "$work/TINYBUILD" || { echo "push.sh: could not replace the source of $name" >&2; exit 1; }
	MAKEP_CONF=$PWD/packages/makep/root/etc/makep.conf scripts/tinyshell.sh packages/makep/root/usr/bin/makep -C "$work" -s "$work" --updsums > "build/push/$name.log" 2>&1 ||
		{ tail -n 20 "build/push/$name.log" >&2; exit 1; }
	cp -f "$cache" "build/push/$name.cache" 2> /dev/null || true
	cp -f "$cache.inputs" "build/push/$name.inputs" 2> /dev/null || true
	scripts/rebuild.sh "$arch" "$name" "$work" > "build/push/$name.log" 2>&1 || rc=1
	files=()
	if [ "$rc" = 0 ]; then
		files=($(tail -n +2 "$cache"))
		for f in "${files[@]}"; do mv -f "build/repo/$f" "build/push/$name.pkg/$f"; done
	fi
	if [ -f "build/push/$name.cache" ]; then mv -f "build/push/$name.cache" "$cache"; else rm -f "$cache"; fi
	if [ -f "build/push/$name.inputs" ]; then mv -f "build/push/$name.inputs" "$cache.inputs"; else rm -f "$cache.inputs"; fi
	[ "$rc" = 0 ] || { tail -qn 20 "build/push/$name.log" "build/log/$arch-$name-push.log" >&2; exit 1; }
	dir=build/push/$name.pkg
}
main "$@"; exit
