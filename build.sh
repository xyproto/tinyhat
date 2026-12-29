#!/bin/bash
main() {
set -o pipefail
cd "$(dirname "$(readlink -f "$0")")" || exit 1

usage() {
	cat <<EOF
Build Tiny Hat images, test them and prepare a release.

  ./build.sh [options] [platform...]

Platforms, from the [platform.*] tables in distro.toml (default: all of them). The images are build/tinyhat-PLATFORM.img.

$(python3 scripts/distro.py platform-help)

  (no option)  release build: the files each platform lists in distro.toml (formats), then build/dist
               with SHA256SUMS, ready for "make sign" (all platforms, or just the x86 ones)
  --images     only the .img files of the chosen platforms, for testing and ./burn.sh
  --test       after building, boot the images in QEMU and check them, as listed above
  --install-test  with --test: also install packages and run the menu installers in the x86 images
               (needs the network, and takes much longer)
  --local      build on this machine (the default)
  --distcc     with --local: compile C and C++ on the build server's cores too (scripts/distcc.sh); only
               the compilers go there, about 1.3 GB in ~/packagetest/distcc
  --server     build on the build server instead, on all of its cores and with at most 10 GB of
               disk there: the build stops, and its files there are removed, when ~/packagetest grows
               beyond that
  --force      with --server: start even when the build server seems to be busy with another build
  -h, --help   show this help

With --server, the build server is reached with "ssh build" and builds in ~/packagetest/tree, in tmux window 0:dist.
The output is also written to build/log/build.sh.log.
EOF
}

where=local
distcc=0
server_limit_gb=10
mode=release
test=0
installtest=
force=0
platforms=()
for arg in "$@"; do
	case $arg in
	--local) where=local ;;
	--server) where=server ;;
	--distcc) distcc=1 ;;
	--images) mode=images ;;
	--test) test=1 ;;
	--install-test) installtest=--install ;;
	--force) force=1 ;;
	-h | --help)
		usage
		exit 0
		;;
	*)
		p=$(python3 scripts/distro.py platform-name "$arg" 2>/dev/null) || {
			echo "build.sh: unknown platform or option $arg (see ./build.sh --help)" >&2
			exit 2
		}
		platforms+=("$p")
		;;
	esac
done
all_platforms=($(python3 scripts/distro.py platforms))
x86_platforms=($(python3 scripts/distro.py platforms x86))
[ ${#platforms[@]} -gt 0 ] || platforms=("${all_platforms[@]}")

img_of() {
	echo "build/tinyhat-$1.img"
}

same_set() {
	[ "$(printf '%s\n' "${platforms[@]}" | sort -u)" = "$(printf '%s\n' "$@" | sort -u)" ]
}

dist=
if [ "$mode" = release ]; then
	if same_set "${all_platforms[@]}"; then
		dist=dist_full_nosign
	elif same_set "${x86_platforms[@]}"; then
		dist=dist86_nosign
	else
		echo "build.sh: a release needs all platforms, or just the x86 ones (${x86_platforms[*]}); use --images for other sets" >&2
		exit 2
	fi
fi

mkdir -p build/log
if [ -z "${TINYHAT_BUILD_LOCKED-}" ]; then
	TINYHAT_BUILD_LOCKED=1 flock -o -n -E 211 build/.build.sh.lock "$0" "$@"
	rc=$?
	[ "$rc" = 211 ] || exit "$rc"
	echo "build.sh: another ./build.sh is already running (build/.build.sh.lock is held by: $(fuser build/.build.sh.lock 2>/dev/null))" >&2
	exit 1
fi
exec > >(tee build/log/build.sh.log) 2>&1

started=$(date +%s)
version=$(sed -n '/^\[/q; s/^version = "\(.*\)"$/\1/p' distro.toml)
[ -n "$version" ] || { echo "build.sh: no version in distro.toml"; exit 1; }
export SOURCE_DATE_EPOCH TINYHAT_VERSION=$version TINYHAT_FAST_COMPRESSION=
[ "$mode" = images ] && TINYHAT_FAST_COMPRESSION=1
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
	files=("build/tinyhat-$p.img")
	if [ "$mode" = release ]; then
		for f in $(python3 scripts/distro.py platform "$p" formats); do
			[ "$f" = img ] || files+=("build/tinyhat-$p.$f")
		done
	fi
	if [ "$(python3 scripts/distro.py platform "$p" arch)" = aarch64 ]; then
		arm_variants+=("$p")
		arm_targets+=("${files[@]}")
	else
		x86_targets+=("${files[@]}")
	fi
done
base_targets=()
for v in "${arm_variants[@]}"; do
	base_targets+=("build/rootfs-$v.base.stamp" "build/.licenses-$v" "build/Image-$v")
done
[ ${#arm_variants[@]} -gt 0 ] && base_targets+=(build/initramfs-aarch64.img)

step "Tiny Hat $version: $mode build of ${platforms[*]} on the $where${dist:+, then $dist}${test:+}"
[ "$test" = 1 ] && echo "then QEMU tests"
[ -z "$(git status --porcelain)" ] || echo "note: the working tree has uncommitted changes; they are built too"

server_busy() {
	ssh -o ConnectTimeout=20 build 'tmux list-windows -t 0 -F "#W" 2>/dev/null | grep -qx dist && ! tmux capture-pane -p -t 0:dist -S -40 | grep -q DISTDONE'
}

sync_tree() {
	step "copying the source tree to the build server"
	ssh -o ConnectTimeout=20 build 'mkdir -p packagetest/tree' || die "cannot reach the build server (ssh build)"
	rsync -a --checksum --no-times --delete --exclude=/build --exclude=/vendor --exclude=/work --exclude=/.git \
		--exclude=/distro.lock --exclude=__pycache__ --exclude='*.core' ./ build:packagetest/tree/ || die "rsync to the build server failed"
}

remote_make() {
	step "build server: make $*"
	local cpus
	cpus=$(ssh -o ConnectTimeout=20 build nproc) || die "cannot reach the build server (ssh build)"
	ssh build "tmux has-session -t 0 2>/dev/null || tmux new-session -d -s 0; tmux kill-window -t 0:dist 2>/dev/null; \
		tmux new-window -d -t 0: -n dist \"cd ~/packagetest/tree && export PATH=\\\$HOME/bin:\\\$PATH SOURCE_DATE_EPOCH=$SOURCE_DATE_EPOCH \
		TINYHAT_VERSION=$version TINYHAT_FAST_COMPRESSION=$TINYHAT_FAST_COMPRESSION; nice -n 10 scripts/keepgoing.sh PKG_JOBS=4 PKG_MAKE_JOBS=$cpus PKG_LOAD=$cpus \
		PKG_CARGO_JOBS=8 -j4 $*; echo DISTDONE rc=\\\$?; exec bash\"" || die "could not start the build on the server"
	local out last= now
	while :; do
		sleep 60
		out=$(ssh -o ConnectTimeout=20 build 'tmux capture-pane -p -t 0:dist -S -40 2>/dev/null | grep -E "DISTDONE"' 2>/dev/null)
		[ -n "$out" ] && break
		gb=$(server_gb)
		if [ -n "$gb" ] && [ "$gb" -gt "$server_limit_gb" ]; then
			server_stop
			die "the build used ${gb} GB on the build server, more than ${server_limit_gb} GB: stopped, and its files there were removed"
		fi
		now=$(ssh -o ConnectTimeout=20 build 'cd ~/packagetest/tree && f=$(ls -t build/log/make-*.log 2>/dev/null | head -1) && grep -aoE "^\\[[0-9]+/[0-9]+\\] [^ (]+" "$f" | tail -1' 2>/dev/null)
		if [ -n "$now" ] && [ "$now" != "$last" ]; then
			printf '  [%s] %s\n' "$(date +%H:%M)" "${now:0:110}"
			last=$now
		fi
	done
	case $out in
	*"rc=0"*) echo "  done" ;;
	*)
		ssh build 'cd ~/packagetest/tree; m=$(ls -t build/log/make-*.log | head -1); grep -E "^keepgoing.sh: FAILED" "$m" | cut -c1-240;
			p=$(grep -oE "see build/log/[^ )]+" "$m" | tail -1 | cut -c5-);
			if [ -z "$p" ] || [ ! -f "$p" ]; then echo "--- end of $m:"; grep -avE "^build_planner.py: (image|buildroot)-|^ninja: |^Created symlink" "$m" | tail -14 | cut -c1-240; exit 0; fi;
			echo "--- last errors in $p:"; grep -aE "error|Error [0-9]|No rule|undefined reference|cannot stat|No such file|mismatch|checks failed|has the build path" "$p" |
			grep -avE "Werror|-error|fchownat|_error\.|error_" | tail -8 | cut -c1-240'
		die "make $* failed on the build server (the full logs are in build/log/ there)"
		;;
	esac
}

server_gb() {
	ssh -o ConnectTimeout=20 build 'du -s --block-size=1G packagetest 2>/dev/null | cut -f1' 2>/dev/null
}

server_stop() {
	ssh -o ConnectTimeout=20 build 'for p in $(pgrep -u "$(id -u)" -f "scripts/keepgoing.sh|ninja -f build/pkgs.ninja"); do
			g=$(ps -o pgid= -p "$p" | tr -d " "); [ -n "$g" ] && [ "$g" -gt 1 ] && kill -TERM -- "-$g"; done
		tmux kill-window -t 0:dist 2>/dev/null; sleep 5
		[ ! -d packagetest/tree ] || { cd packagetest/tree && { [ ! -d build ] || scripts/userns.sh rm -rf "$HOME/packagetest/tree/build"; }; cd && rm -rf "$HOME/packagetest/tree"; }'
}

prune_cache() {
	find build/pkgcache -mindepth 1 -maxdepth 1 \( -mtime +60 -o -name '.new-*' -mtime +1 \) -exec rm -rf {} + 2>/dev/null
	[ "$where" = server ] || return 0
	ssh -o ConnectTimeout=20 build "find packagetest/tree/build/pkgcache -mindepth 1 -maxdepth 1 \\( -mtime +60 -o -name '.new-*' -mtime +1 \\) -exec rm -rf {} + 2>/dev/null"
	return 0
}

push_cache() {
	[ -d build/pkgcache ] || return 0
	step "copying new packages from the package cache here to the build server"
	rsync -a --ignore-existing --exclude='/.new-*' build/pkgcache/ build:packagetest/tree/build/pkgcache/ ||
		echo "  (could not copy the package cache; the build server builds them itself)"
}

finalize_here() {
	local v=$1
	step "$v: finalizing the root file system on this machine"
	scripts/userns.sh sh -c 'chmod -R u+w "build/rootfs-$1" 2>/dev/null; rm -rf "build/rootfs-$1"' sh "$v"
	rsync -a --delete "build:packagetest/tree/build/rootfs-$v/" "build/rootfs-$v/" || die "$v: copying the root file system failed"
	rsync -a --delete "build:packagetest/tree/build/licenses-$v/" "build/licenses-$v/" || die "$v: copying the licenses failed"
	rsync -a "build:packagetest/tree/build/rootfs-$v.lock" build/ || die "$v: copying the lock failed"
	local s=$(date +%s)
	scripts/userns.sh scripts/mkrootfs.sh finalize "build/rootfs-$v" "build/root-$v.sfs" "build/rootfs-$v.lock" "build/licenses-$v" \
		>"build/log/finalize-$v.log" 2>&1 || { tail -20 "build/log/finalize-$v.log"; die "$v: finalize failed (build/log/finalize-$v.log)"; }
	echo "  done in $(($(date +%s) - s)) s"
	rsync -a "build/root-$v.sfs" "build:packagetest/tree/build/root-$v.sfs.new" &&
		ssh build "cd ~/packagetest/tree && mv build/root-$v.sfs.new build/root-$v.sfs && touch build/root-$v.sfs" ||
		die "$v: copying root-$v.sfs to the build server failed"
}

fetch_results() {
	step "fetching distro.lock and the images"
	rsync -q build:packagetest/tree/distro.lock distro.lock || die "fetching distro.lock failed"
	local p
	for p in "${platforms[@]}"; do
		rsync -q --sparse "build:packagetest/tree/$(img_of "$p")" "$(img_of "$p")" || die "fetching $(img_of "$p") failed"
		echo "  $(img_of "$p")"
	done
	[ -n "$dist" ] || return 0
	step "fetching build/dist"
	ssh build "cd ~/packagetest/tree/build/dist && test -f SHA256SUMS && awk '{ print \$2 }' SHA256SUMS" >build/.dist-files ||
		die "the build server has no build/dist/SHA256SUMS"
	echo SHA256SUMS >>build/.dist-files
	rm -rf build/dist
	mkdir -p build/dist
	rsync -a --sparse --files-from=build/.dist-files build:packagetest/tree/build/dist/ build/dist/ || die "fetching build/dist failed"
	(cd build/dist && sha256sum -c --quiet SHA256SUMS) || die "the fetched files do not match SHA256SUMS"
	echo "  $(($(wc -l <build/.dist-files) - 1)) files, checked against SHA256SUMS"
}

startcheck_failures() {
	awk '/TH-START/,/TH-END/' "$1" 2>/dev/null | tr -d '\r' | grep -E '^FAILED' | sed 's/^/  start check: /' | cut -c1-200
}

run_test() {
	local p=$1 t=$2 img out rc=0 name
	img=$(img_of "$p")
	name="tinyhat-$p"
	case $t in
	kvm)
		name+=" (KVM)"
		out=$(nice -n 10 timeout 9000 python3 scripts/qemutest.py $installtest "$img" 2>&1) || rc=1
		;;
	486)
		name+=" on an emulated 486"
		out=$(QEMU_CPU=486 timeout 14400 python3 scripts/qemutest.py $installtest "$img" 2700 2>&1) || rc=1
		;;
	emulated)
		name+=" (emulated)"
		out=$(timeout 2400 python3 scripts/qemutest.py "$img" 2>&1) || rc=1
		;;
	iso)
		name+=.iso
		out=$(nice -n 10 timeout 300 python3 scripts/isotest.py "${img%.img}.iso" 2>&1) || rc=1
		;;
	esac
	{
		step "test: $name: $([ "$rc" = 0 ] && echo passed || echo FAILED)"
		if [ "$rc" = 0 ] || grep -q '^qemutest:' <<<"$out"; then
			grep -E '^qemutest:' <<<"$out" | grep -vE 'boot: (└|[0-9.]+m?s )|largest processes'
		else
			tail -n 20 <<<"$out"
		fi
		[ "$t" != kvm ] || startcheck_failures "build/test/tinyhat-$p-bios/serial.log"
	} >"build/test/results/$p-$t.out"
	cat "build/test/results/$p-$t.out"
	[ "$rc" = 0 ] && touch "build/test/results/$p-$t.ok"
}

run_tests() {
	local p t test tests=() late=() slots=4 used need pid failed=0
	local -A running=()
	for p in "${platforms[@]}"; do
		for t in $(python3 scripts/distro.py platform "$p" tests); do
			[ "$t" != kvm ] && tests+=("$p $t") || late+=("$p $t")
		done
		[ ! -e "build/tinyhat-$p.iso" ] || late+=("$p iso")
	done
	tests+=("${late[@]}")
	rm -rf build/test/results
	mkdir -p build/test/results
	step "running ${#tests[@]} tests, a few at a time"
	for test in "${tests[@]}"; do
		need=1
		[ "${test#* }" != iso ] || need=2
		while :; do
			used=0
			for pid in "${!running[@]}"; do
				if kill -0 "$pid" 2>/dev/null; then used=$((used + running[$pid])); else unset "running[$pid]"; fi
			done
			[ $((used + need)) -gt "$slots" ] || break
			sleep 1
		done
		run_test ${test% *} "${test#* }" &
		running[$!]=$need
	done
	[ ${#running[@]} -eq 0 ] || wait "${!running[@]}"
	for test in "${tests[@]}"; do
		[ -e "build/test/results/${test% *}-${test#* }.ok" ] || failed=1
	done
	return $failed
}

step "checking the TINYBUILDs and their checksums"
scripts/checktinybuilds.sh || die "fix the TINYBUILD problems above first"
scripts/sumcheck.sh > build/log/sumcheck.log 2>&1 || { tail -n 20 build/log/sumcheck.log; die "checksums do not match (see build/log/sumcheck.log)"; }

relock_aarch64() {
	[ ${#arm_variants[@]} -gt 0 ] || return 0
	local try
	if [ -e FREEZE ]; then
		step "FREEZE exists: fetching the locked aarch64 build environment"
		make -s lock-aarch64 &&
			python3 scripts/distro.py lockfile buildroot-aarch64 build/buildroot-aarch64.lock &&
			python3 scripts/pkg.py fetch build/buildroot-aarch64.lock vendor/pkg-aarch64 aarch64 && return 0
		echo "build.sh: the Arch Linux ARM mirrors no longer have the locked versions, so the aarch64 build environment is relocked despite FREEZE" >&2
	fi
	step "locking the aarch64 build environment to what the Arch Linux ARM mirrors have now"
	for try in 1 2; do
		REFRESH=1 make -s lock-aarch64 &&
			python3 scripts/distro.py lockfile buildroot-aarch64 build/buildroot-aarch64.lock &&
			python3 scripts/pkg.py fetch build/buildroot-aarch64.lock vendor/pkg-aarch64 aarch64 && return 0
	done
	die "the aarch64 build environment could not be locked and fetched"
}

if [ "$where" = local ]; then
	relock_aarch64
	prune_cache
	step "fetching and verifying the sources of all packages"
	scripts/prefetch.sh || echo "build.sh: some sources could not be fetched; those packages fail, the rest builds"
	if [ "$distcc" = 1 ]; then
		step "compile on the build server too"
		if scripts/distcc.sh start; then
			export TINYHAT_DISTCC=1
			trap 'scripts/distcc.sh stop' EXIT
		else
			echo "build.sh: distcc could not start, compiling here only"
		fi
		compilers=compilers
		[ ${#x86_targets[@]} -gt 0 ] || [ -n "$dist" ] || compilers=compilers_arm
		step "make $compilers"
		make "$compilers" || die "make $compilers failed"
		if [ "${TINYHAT_DISTCC-}" = 1 ] && ! scripts/distcc.sh start; then
			echo "build.sh: distcc could not restart with the new compilers, compiling here only"
			unset TINYHAT_DISTCC
		fi
	fi
	step "make ${x86_targets[*]} ${arm_targets[*]} $dist"
	scripts/keepgoing.sh "${x86_targets[@]}" "${arm_targets[@]}" $dist || die "make failed (the failed package builds are listed above)"
else
	ssh -o ConnectTimeout=20 build true || die "cannot reach the build server (ssh build)"
	if [ "$force" = 0 ] && server_busy; then
		die "the build server is busy (tmux window 0:dist has not finished); wait, or use --force to stop that build"
	fi
	prune_cache
	push_cache
	sync_tree
	if [ ${#arm_variants[@]} -gt 0 ]; then
		step "locking the aarch64 build environment on the build server"
		ssh build 'cd ~/packagetest/tree && REFRESH=1 make -s lock-aarch64' || die "locking the aarch64 build environment failed"
	fi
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
}
main "$@"; exit
