#!/bin/bash
set -o pipefail
cd "$(dirname "$(readlink -f "$0")")" || exit 1

usage() {
	cat <<'EOF'
Build Tiny Hat images, test them and prepare a release.

  ./build.sh [options] [platform...]

Platforms: 32 (tinyhat32, i686 without SSE), 64 (tinyhat64), rpi4, aarch64. Default: all four.

  (no option)  release build: images, ISOs, OVAs and the aarch64 QEMU archive, then build/dist
               with SHA256SUMS, ready for "make sign" (all four platforms, or just 32 and 64)
  --images     only the .img files of the chosen platforms, for testing and ./burn.sh
  --test       after building, boot the images in QEMU and check them (32: KVM and a Pentium II
               without SSE, 64: KVM, rpi4 and aarch64: emulated)
  --install-test  with --test: also install packages and run the menu installers in the x86 images
               (needs the network, and takes much longer)
  --local      build everything on this machine instead of on the build server (packages that the build
               server already built come from its package cache, build/pkgcache)
  --force      start even when the build server seems to be busy with another build
  -h, --help   show this help

The build server is reached with "ssh build" and builds in ~/clones/tinyhat, in tmux window 0:dist.
The output is also written to build/log/build.sh.log.
EOF
}

where=server
mode=release
test=0
installtest=
force=0
platforms=()
for arg in "$@"; do
	case $arg in
	--local) where=local ;;
	--images) mode=images ;;
	--test) test=1 ;;
	--install-test) installtest=--install ;;
	--force) force=1 ;;
	32 | 64 | rpi4 | aarch64) platforms+=("$arg") ;;
	-h | --help)
		usage
		exit 0
		;;
	*)
		echo "build.sh: unknown argument $arg (see ./build.sh --help)" >&2
		exit 2
		;;
	esac
done
[ ${#platforms[@]} -gt 0 ] || platforms=(32 64 rpi4 aarch64)

has() {
	local p
	for p in "${platforms[@]}"; do [ "$p" = "$1" ] && return 0; done
	return 1
}

img_of() {
	case $1 in
	32) echo build/tinyhat32.img ;;
	64) echo build/tinyhat64.img ;;
	rpi4) echo build/tinyhat-rpi4.img ;;
	aarch64) echo build/tinyhat-aarch64.img ;;
	esac
}

dist=
if [ "$mode" = release ]; then
	if has 32 && has 64 && has rpi4 && has aarch64; then
		dist=dist_full_nosign
	elif has 32 && has 64 && ! has rpi4 && ! has aarch64; then
		dist=dist86_nosign
	else
		echo "build.sh: a release needs all four platforms, or just 32 and 64 (use --images for other sets)" >&2
		exit 2
	fi
fi

mkdir -p build/log
exec 9>build/.build.sh.lock
flock -n 9 || { echo "build.sh: another ./build.sh is already running" >&2; exit 1; }
exec > >(tee build/log/build.sh.log) 2>&1

started=$(date +%s)
version=$(sed -n 's/^VERSION := //p' Makefile)
[ -n "$version" ] || { echo "build.sh: no VERSION in the Makefile"; exit 1; }
export SOURCE_DATE_EPOCH TINYHAT_VERSION=$version TINYHAT_FAST_SQUASHFS=
[ "$mode" = images ] && TINYHAT_FAST_SQUASHFS=1
SOURCE_DATE_EPOCH=$(git log -1 --format=%ct)

step() { printf '\n\033[1;36m=== [%s] %s\033[0m\n' "$(date +%H:%M)" "$*"; }
die() {
	printf '\033[1;31mbuild.sh: %s\033[0m\n' "$*"
	exit 1
}

x86_targets=()
arm_variants=()
arm_targets=()
for p in "${platforms[@]}"; do
	case $p in
	32 | 64)
		x86_targets+=("$(img_of "$p")")
		[ "$mode" = release ] && x86_targets+=("$(img_of "$p" | sed 's/\.img$/.iso/')" "$(img_of "$p" | sed 's/\.img$/.ova/')")
		;;
	rpi4)
		arm_variants+=(rpi4)
		arm_targets+=(build/tinyhat-rpi4.img)
		;;
	aarch64)
		arm_variants+=(aarch64)
		arm_targets+=(build/tinyhat-aarch64.img)
		[ "$mode" = release ] && arm_targets+=(build/tinyhat-aarch64.iso build/tinyhat-aarch64.tar.gz)
		;;
	esac
done
base_targets=()
for v in "${arm_variants[@]}"; do
	base_targets+=("build/rootfs-$v.base.stamp" "build/.licenses-$v")
done
[ ${#arm_variants[@]} -gt 0 ] && base_targets+=(build/Image-arm64 build/initramfs-aarch64.img)

step "Tiny Hat $version: $mode build of ${platforms[*]} on the $where${dist:+, then $dist}${test:+}"
[ "$test" = 1 ] && echo "then QEMU tests"
[ -z "$(git status --porcelain)" ] || echo "note: the working tree has uncommitted changes; they are built too"

server_busy() {
	ssh -o ConnectTimeout=20 build 'tmux list-windows -t 0 -F "#W" 2>/dev/null | grep -qx dist && ! tmux capture-pane -p -t 0:dist -S -40 | grep -q DISTDONE'
}

sync_tree() {
	step "copying the source tree to the build server"
	rsync -a --checksum --no-times --delete --exclude=/build --exclude=/vendor --exclude=/.git \
		--exclude=/distro.lock --exclude=__pycache__ --exclude='*.core' ./ build:clones/tinyhat/ || die "rsync to the build server failed"
}

remote_make() {
	step "build server: make $*"
	ssh build "tmux has-session -t 0 2>/dev/null || tmux new-session -d -s 0; tmux kill-window -t 0:dist 2>/dev/null; \
		tmux new-window -d -t 0: -n dist \"cd ~/clones/tinyhat && export PATH=\\\$HOME/bin:\\\$PATH SOURCE_DATE_EPOCH=$SOURCE_DATE_EPOCH \
		TINYHAT_VERSION=$version TINYHAT_FAST_SQUASHFS=$TINYHAT_FAST_SQUASHFS KEEP_SOURCES=1; nice -n 10 scripts/failfast.sh PKG_JOBS=12 PKG_MAKE_JOBS=32 PKG_LOAD=86 \
		PKG_CARGO_JOBS=8 -j12 $*; echo DISTDONE rc=\\\$?; exec bash\"" || die "could not start the build on the server"
	local out last= now
	while :; do
		sleep 60
		out=$(ssh -o ConnectTimeout=20 build 'tmux capture-pane -p -t 0:dist -S -40 2>/dev/null | grep -E "DISTDONE"' 2>/dev/null)
		[ -n "$out" ] && break
		now=$(ssh -o ConnectTimeout=20 build 'cd ~/clones/tinyhat && f=$(ls -t build/log/make-*.log 2>/dev/null | head -1) && grep -aoE "^\\[[0-9]+/[0-9]+\\] [^ (]+" "$f" | tail -1' 2>/dev/null)
		if [ -n "$now" ] && [ "$now" != "$last" ]; then
			printf '  [%s] %s\n' "$(date +%H:%M)" "${now:0:110}"
			last=$now
		fi
	done
	case $out in
	*"rc=0"*) echo "  done" ;;
	*)
		ssh build 'cd ~/clones/tinyhat; m=$(ls -t build/log/make-*.log | head -1); grep -E "^failfast.sh: FAILED" "$m" | tail -1 | cut -c1-240;
			p=$(grep -oE "see build/log/[^ )]+" "$m" | tail -1 | cut -c5-);
			if [ -z "$p" ] || [ ! -f "$p" ]; then echo "--- end of $m:"; grep -avE "^build_planner.py: (image|buildroot)-|^ninja: |^Created symlink" "$m" | tail -14 | cut -c1-240; exit 0; fi;
			echo "--- last errors in $p:"; grep -aE "error|Error [0-9]|No rule|undefined reference|cannot stat|No such file|mismatch|checks failed|has the build path" "$p" |
			grep -avE "Werror|-error|fchownat|_error\.|error_" | tail -8 | cut -c1-240'
		die "make $* failed on the build server (the full logs are in build/log/ there)"
		;;
	esac
}

prune_cache() {
	find build/pkgcache -mindepth 1 -maxdepth 1 \( -mtime +60 -o -name '.new-*' -mtime +1 \) -exec rm -rf {} + 2>/dev/null
	ssh -o ConnectTimeout=20 build "find clones/tinyhat/build/pkgcache -mindepth 1 -maxdepth 1 \\( -mtime +60 -o -name '.new-*' -mtime +1 \\) -exec rm -rf {} + 2>/dev/null"
	return 0
}

push_cache() {
	[ -d build/pkgcache ] || return 0
	step "copying new packages from the package cache here to the build server"
	rsync -a --ignore-existing --exclude='/.new-*' build/pkgcache/ build:clones/tinyhat/build/pkgcache/ ||
		echo "  (could not copy the package cache; the build server builds them itself)"
}

finalize_here() {
	local v=$1
	step "$v: finalizing the root file system on this machine"
	case $v in
	rpi4) scripts/userns.sh sh -c 'chmod -R u+w build/rootfs-rpi4 2>/dev/null; rm -rf build/rootfs-rpi4 build/rootfs-rpi4.etc.list' ;;
	aarch64) scripts/userns.sh sh -c 'chmod -R u+w build/rootfs-aarch64 2>/dev/null; rm -rf build/rootfs-aarch64 build/rootfs-aarch64.etc.list' ;;
	esac
	rsync -a --delete "build:clones/tinyhat/build/rootfs-$v/" "build/rootfs-$v/" || die "$v: copying the root file system failed"
	rsync -a --delete "build:clones/tinyhat/build/licenses-$v/" "build/licenses-$v/" || die "$v: copying the licenses failed"
	rsync -a "build:clones/tinyhat/build/rootfs-$v.lock" build/ || die "$v: copying the lock failed"
	local s=$(date +%s)
	scripts/userns.sh scripts/mkrootfs.sh finalize "build/rootfs-$v" "build/root-$v.sfs" "build/rootfs-$v.lock" "build/licenses-$v" \
		>"build/log/finalize-$v.log" 2>&1 || { tail -20 "build/log/finalize-$v.log"; die "$v: finalize failed (build/log/finalize-$v.log)"; }
	echo "  done in $(($(date +%s) - s)) s"
	rsync -a "build/root-$v.sfs" "build:clones/tinyhat/build/root-$v.sfs.new" &&
		ssh build "cd ~/clones/tinyhat && mv build/root-$v.sfs.new build/root-$v.sfs && touch build/root-$v.sfs" ||
		die "$v: copying root-$v.sfs to the build server failed"
}

fetch_results() {
	step "fetching distro.lock and the images"
	rsync -q build:clones/tinyhat/distro.lock distro.lock || die "fetching distro.lock failed"
	local p
	for p in "${platforms[@]}"; do
		rsync -q --sparse "build:clones/tinyhat/$(img_of "$p")" "$(img_of "$p")" || die "fetching $(img_of "$p") failed"
		echo "  $(img_of "$p")"
	done
	[ -n "$dist" ] || return 0
	step "fetching build/dist"
	ssh build "cd ~/clones/tinyhat/build/dist && test -f SHA256SUMS && awk '{ print \$2 }' SHA256SUMS" >build/.dist-files ||
		die "the build server has no build/dist/SHA256SUMS"
	echo SHA256SUMS >>build/.dist-files
	rm -rf build/dist
	mkdir -p build/dist
	rsync -a --sparse --files-from=build/.dist-files build:clones/tinyhat/build/dist/ build/dist/ || die "fetching build/dist failed"
	(cd build/dist && sha256sum -c --quiet SHA256SUMS) || die "the fetched files do not match SHA256SUMS"
	echo "  $(($(wc -l <build/.dist-files) - 1)) files, checked against SHA256SUMS"
}

startcheck_failures() {
	awk '/TH-START/,/TH-END/' "$1" 2>/dev/null | tr -d '\r' | grep -E '^FAILED' | sed 's/^/  start check: /' | cut -c1-200
}

run_tests() {
	local failed=0 p out serial
	for p in "${platforms[@]}"; do
		case $p in
		32)
			step "test: tinyhat32 (KVM)"
			out=$(timeout 9000 python3 scripts/qemutest.py $installtest build/tinyhat32.img 2>&1) || failed=1
			echo "$out" | grep -E '^qemutest:' | grep -vE 'boot: (└|[0-9.]+m?s )|largest processes'
			startcheck_failures build/qmt/tinyhat32-bios.serial
			step "test: tinyhat32 on a Pentium II without SSE (p2)"
			out=$(QEMU_CPU=pentium2 timeout 12000 python3 scripts/qemutest.py $installtest build/tinyhat32.img 2700 2>&1) || failed=1
			echo "$out" | grep -E '^qemutest:' | grep -vE 'boot: (└|[0-9.]+m?s )|largest processes'
			startcheck_failures build/qmt/tinyhat32-bios.serial
			;;
		64)
			step "test: tinyhat64 (KVM)"
			out=$(timeout 9000 python3 scripts/qemutest.py $installtest build/tinyhat64.img 2>&1) || failed=1
			echo "$out" | grep -E '^qemutest:' | grep -vE 'boot: (└|[0-9.]+m?s )|largest processes'
			startcheck_failures build/qmt/tinyhat64-bios.serial
			;;
		rpi4 | aarch64)
			step "test: $(img_of "$p") (emulated)"
			out=$(timeout 2400 python3 scripts/qemutest.py "$(img_of "$p")" 2>&1) || failed=1
			echo "$out" | grep -E '^qemutest:' | grep -vE 'boot: (└|[0-9.]+m?s )|largest processes'
			;;
		esac
	done
	return $failed
}

if [ "$where" = local ]; then
	if ssh -o ConnectTimeout=20 build true 2>/dev/null; then
		prune_cache
		export TINYHAT_CACHE_REMOTE=build:clones/tinyhat/build/pkgcache
	fi
	step "make ${x86_targets[*]} ${arm_targets[*]} $dist"
	make "${x86_targets[@]}" "${arm_targets[@]}" $dist || die "make failed"
	[ -z "${TINYHAT_CACHE_REMOTE-}" ] || push_cache
else
	ssh -o ConnectTimeout=20 build true || die "cannot reach the build server (ssh build)"
	if [ "$force" = 0 ] && server_busy; then
		die "the build server is busy (tmux window 0:dist has not finished); wait, or use --force to stop that build"
	fi
	prune_cache
	push_cache
	sync_tree
	first=("${x86_targets[@]}" "${base_targets[@]}")
	[ ${#first[@]} -gt 0 ] && remote_make "${first[@]}"
	for v in "${arm_variants[@]}"; do
		finalize_here "$v"
	done
	second=("${arm_targets[@]}")
	[ -n "$dist" ] && second+=("$dist")
	[ ${#second[@]} -gt 0 ] && remote_make "${second[@]}"
	fetch_results
fi

result=0
if [ "$test" = 1 ]; then
	run_tests || result=1
fi

elapsed=$(($(date +%s) - started))
step "finished in $((elapsed / 3600)) h $((elapsed / 60 % 60)) min"
for p in "${platforms[@]}"; do
	stat -c '  %n  %s bytes' "$(img_of "$p")" 2>/dev/null
done
if [ "$test" = 1 ]; then
	[ "$result" = 0 ] && echo "QEMU tests: all passed" || echo "QEMU tests: FAILED (see above)"
fi
[ -n "$dist" ] && echo "build/dist is ready: run \"make sign\" to sign SHA256SUMS (GPG_KEY chooses the key)."
exit $result
