#!/bin/sh
main() {
set -eu
top=$(dirname "$(dirname "$(readlink -f "$0")")")
cd "$top"
makep="scripts/tinyshell.sh packages/makep/root/usr/bin/makep"

if [ -n "${PKG-}" ]; then
	dirs=
	for p in $PKG; do
		[ -f "packages/$p/TINYBUILD" ] || { echo "up.sh: no packages/$p/TINYBUILD" >&2; exit 1; }
		dirs="$dirs packages/$p"
	done
elif [ -n "${ALL-}" ]; then
	dirs=$(for t in packages/*/TINYBUILD; do dirname "$t"; done)
else
	since=$(cat build/.up-commit 2>/dev/null || git describe --tags --abbrev=0 --match 'v[0-9]*' 2>/dev/null || true)
	git cat-file -e "$since^{commit}" 2>/dev/null || since=
	dirs=$({
		git status --porcelain --untracked-files=all -- packages | cut -c4- | sed 's|^.* -> ||'
		[ -z "$since" ] || git diff --name-only "$since" HEAD -- packages
		python3 scripts/srcinfo.py packages/*/ 2>&1 | sed -n 's|^srcinfo.py: \(packages/[^:]*\): failed.*|\1/x|p'
		scripts/sumcheck.sh --stale | sed 's|$|/x|'
	} | cut -d/ -f1-2 | sort -u | while read -r d; do [ ! -f "$d/TINYBUILD" ] || echo "$d"; done)
fi

field() {
	sed -nE "s/^$1 = //p" | tr -d "\"'" | head -n 1
}

bumped=
for d in $dirs; do
	t=$d/TINYBUILD
	echo "up.sh: $d"
	new=$(field pkgver < "$t")
	old=$(git show "HEAD:$t" 2>/dev/null | field pkgver || true)
	rel=$(field pkgrel < "$t")
	oldrel=$(git show "HEAD:$t" 2>/dev/null | field pkgrel || true)
	if [ -n "$old" ] && [ "$new" = "$old" ] && [ "$rel" = "$oldrel" ] && [ -n "$(git status --porcelain -- "$d" ":!$d/.SRCINFO")" ] &&
		[ "$rel" -eq "$rel" ] 2>/dev/null; then
		sed -i "s/^pkgrel = .*/pkgrel = $((rel + 1))/" "$t"
		echo "up.sh: $d: changed, pkgrel $rel -> $((rel + 1))"
	fi
	if [ -n "$old" ] && [ "$new" != "$old" ]; then
		[ "$(field pkgrel < "$t")" = 1 ] || sed -i 's/^pkgrel = .*/pkgrel = 1/' "$t"
		echo "up.sh: $d: $old -> $new, pkgrel 1"
		bumped="$bumped ${d#packages/}"
		if grep -q '^_commit = ' "$t"; then
			url=$(grep -o 'git+https://[^#?"]*' "$t" | head -n 1 | sed 's/^git+//')
			prefix=$(sed -n 's/^nvchecker = .*prefix=\([^ ]*\).*/\1/p' "$t" | tr -d "'\"")
			commit=
			for tag in "$prefix$new" "v$new" "$new"; do
				commit=$(git ls-remote "$url" "refs/tags/$tag^{}" "refs/tags/$tag" | sort -k2 | tail -n 1 | cut -f1)
				[ -z "$commit" ] || break
			done
			if [ -n "$commit" ]; then
				sed -i "s/^_commit = .*/_commit = $commit/" "$t"
				echo "up.sh: $d: _commit $commit ($tag)"
			else
				echo "up.sh: $d: no tag for $new at $url, _commit is unchanged" >&2
			fi
		fi
	fi
	mkdir -p vendor/src
	$makep -C "$d" -s "$top/vendor/src" --updsums
	python3 scripts/srcinfo.py "$d" > /dev/null
done

if [ -n "$bumped" ]; then
	if [ -e build/.buildroot ]; then
		SOURCE_DATE_EPOCH=${SOURCE_DATE_EPOCH:-$(git log -1 --format=%ct)} scripts/patchcheck.sh $bumped || echo "up.sh: prepare() fails for the packages above" >&2
	else
		echo "up.sh: no build environment (build/.buildroot), so prepare() of$bumped is not checked" >&2
	fi
fi

if [ -e FREEZE ]; then
	echo "up.sh: FREEZE exists, so the prebuilt package locks are kept at their versions" >&2
	${MAKE:-make} lock lock-x86_64 lock-aarch64
else
	REFRESH=1 ${MAKE:-make} lock lock-x86_64 lock-aarch64
fi
scripts/sumcheck.sh
if [ -n "$bumped" ] && [ "${UPBUILD:-1}" != 0 ]; then
	failed=
	for b in $bumped; do
		grep -q "^build build/pkg/x86_64/$b: " build/pkgs.ninja 2>/dev/null || { scripts/plan.sh > /dev/null && grep -q "^build build/pkg/x86_64/$b: " build/pkgs.ninja; } || continue
		echo "up.sh: building $b for x86_64 (UPBUILD=0 skips this)"
		scripts/rebuild.sh x86_64 "$b" > /dev/null 2>&1 || failed="$failed $b"
	done
	[ -z "$failed" ] || echo "up.sh: these bumped packages do not build for x86_64:$failed (see build/log/x86_64-NAME.log)" >&2
fi
mkdir -p build
git rev-parse HEAD > build/.up-commit
git status --short -- packages distro.lock
}
main "$@"; exit
