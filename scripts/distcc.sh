#!/bin/bash
main() {
set -euo pipefail
top=$(cd "$(dirname "$0")/.." && pwd)
d=$top/build/distcc
server=${TINYHAT_DISTCC_SERVER:-build}
rdir=packagetest/distcc
envs="x86_64 i486 aarch64"
ver=3.4
sum=2b99edda9dad9dbf283933a02eace6de7423fe5650daa4a728c950e5cd37bd7d

cpu() {
	local p=${TINYHAT_DISTCC_CPU-}
	[ -n "$p" ] || p=$(cat "$d/cpu" 2> /dev/null) || p=50
	case $p in '' | *[!0-9]*) p=50 ;; esac
	[ "$p" -ge 1 ] && [ "$p" -le 80 ] || p=50
	echo "$p"
}

port() {
	case $1 in x86_64) echo 3632 ;; i486) echo 3633 ;; aarch64) echo 3634 ;; esac
}

binaries() {
	mkdir -p "$d/src" "$d/bin"
	if [ ! -x "$d/bin/distcc" ] || [ ! -x "$d/bin/distccd" ]; then
		local t=$d/src/distcc-$ver.tar.gz
		[ -f "$t" ] || curl -sSLo "$t" "https://github.com/distcc/distcc/releases/download/v$ver/distcc-$ver.tar.gz"
		echo "$sum  $t" | sha256sum -c --quiet
		rm -rf "$d/src/distcc-$ver"
		tar -xf "$t" -C "$d/src"
		(
			cd "$d/src/distcc-$ver"
			./configure --with-included-popt --without-libiberty --disable-pump-mode --without-gtk --without-avahi \
				--disable-Werror CFLAGS="-O2 -std=gnu17 -fcommon -Wno-error" LDFLAGS=-static > ../configure.log 2>&1
			make -j"$(nproc)" distcc distccd > ../make.log 2>&1
			install -m755 -s distcc distccd "$d/bin/"
		)
	fi
	if [ ! -x "$d/bin/distcc-relay" ] || [ "$top/scripts/distcc-relay.c" -nt "$d/bin/distcc-relay" ]; then
		cc -O2 -static -s -o "$d/bin/distcc-relay" "$top/scripts/distcc-relay.c"
	fi
}

canon() {
	local root=$1 p=${2#/} l t
	for l in lib lib64 bin sbin usr/lib64 usr/sbin; do
		[[ $p == "$l"/* && -L $root/$l ]] || continue
		t=$(readlink "$root/$l")
		if [[ $t == /* ]]; then t=${t#/}; else t=$(dirname "$l")/$t; fi
		p=$t/${p#"$l"/}
	done
	realpath -ms --relative-to=/ "/$p"
}

collect() {
	local tree=$1 root=$2 fb= e r p t f lib dir found
	shift 2
	if [ "$1" != -- ]; then
		fb=$1
		shift
	fi
	shift
	local -a q=()
	for p; do q+=("$root|$(canon "$root" "$p")"); done
	while ((${#q[@]})); do
		e=${q[0]}
		q=("${q[@]:1}")
		r=${e%%|*} p=${e#*|}
		if [[ -e $tree/$p || -L $tree/$p ]]; then continue; fi
		f=$r/$p
		if [ -L "$f" ]; then
			mkdir -p "$tree/$(dirname "$p")"
			cp -P "$f" "$tree/$p"
			t=$(readlink "$f")
			if [[ $t == /host/* ]]; then continue; fi
			if [[ $t == /* ]]; then t=$(canon "$r" "$t"); else t=$(canon "$r" "$(dirname "$p")/$t"); fi
			q+=("$r|$t")
		elif [ -d "$f" ]; then
			mkdir -p "$tree/$(dirname "$p")"
			cp -a "$f" "$tree/$p"
		elif [ -f "$f" ]; then
			mkdir -p "$tree/$(dirname "$p")"
			cp -p "$f" "$tree/$p"
			if [ "$(head -c4 "$f")" != $'\x7fELF' ]; then continue; fi
			t=$(readelf -l "$f" 2> /dev/null | sed -n 's/.*program interpreter: \(.*\)]/\1/p')
			if [ -n "$t" ]; then q+=("$r|$(canon "$r" "$t")"); fi
			for lib in $(readelf -d "$f" 2> /dev/null | sed -n 's/.*(NEEDED).*\[\(.*\)\]/\1/p'); do
				found=
				for dir in usr/lib usr/lib32; do
					for t in "$r" $fb; do
						if [[ -e $t/$dir/$lib || -L $t/$dir/$lib ]]; then
							q+=("$t|$dir/$lib")
							found=1
							break 2
						fi
					done
				done
				if [ -z "$found" ]; then echo "distcc.sh: $p needs $lib, not found" >&2; fi
			done
		elif [ -n "$fb" ] && [[ -e $fb/$p || -L $fb/$p ]]; then
			q+=("$fb|$p")
		else
			echo "distcc.sh: $r has no $p" >&2
		fi
	done
}

links() {
	local l
	for l in bin lib lib64 sbin; do
		[ ! -L "$1/$l" ] || cp -P "$1/$l" "$2/$l"
	done
}

compilers() {
	(
		cd "$1"
		find usr/bin -maxdepth 1 -regextype egrep \
			-regex '.*/([a-z0-9_]+-[a-z0-9_]+-[a-z0-9_-]+-)?(gcc|g\+\+|c\+\+|cc|as|clang|clang\+\+|clang-[0-9]+|gcc-[0-9.]+)'
		find usr/lib/gcc usr/libexec/gcc -mindepth 3 -maxdepth 3 \( -name cc1 -o -name cc1plus -o -name '*.specs' \) 2> /dev/null
		find usr -mindepth 2 -maxdepth 2 -type d -name bin ! -path 'usr/lib*' ! -path usr/local/bin ! -path usr/share/bin
	) | sort
}

tree_x86_64() {
	local t=$d/x86_64 c=$d/cross p
	links "$top/build/buildroot-x86_64" "$t"
	collect "$t" "$top/build/buildroot-x86_64" -- $(compilers "$top/build/buildroot-x86_64")
	rm -rf "$c"
	mkdir -p "$c"
	for p in i486-cross aarch64-cross; do
		p=$(ls "$top/build/repo/$p"-[0-9]*-x86_64.pkg.tar.zst 2> /dev/null | sort -V | tail -1)
		[ -z "$p" ] || bsdtar -xf "$p" -C "$c" --exclude '*/sysroot/*' --exclude '*/sysroot' --exclude '.*'
	done
	collect "$t" "$c" "$top/build/buildroot-x86_64" -- $(compilers "$c")
	rm -rf "$c"
}

tree_i486() {
	local t=$d/i486
	links "$top/build/buildroot" "$t"
	collect "$t" "$top/build/buildroot" -- $(compilers "$top/build/buildroot") etc/ld.so.cache \
		$(cd "$top/build/buildroot" && ls usr/bin/*.cfg usr/lib/gcc/*/*/crtbegin.o 2> /dev/null) 2> >(grep -Ev 'needs lib(LLVM|clang-cpp)|has no host/' >&2)
	mkdir -p "$t/host"
	links "$top/build/buildroot-x86_64" "$t/host"
	collect "$t/host" "$top/build/buildroot-x86_64" -- usr/lib/ld-linux-x86-64.so.2 $(find "$t" -path "$t/host" -prune -o -type f -print |
		while read -r f; do
			[ "$(head -c4 "$f")" = $'\x7fELF' ] && readelf -h "$f" 2> /dev/null | grep -q 'X86-64' &&
				readelf -d "$f" 2> /dev/null | sed -n 's/.*(NEEDED).*\[\(.*\)\]/usr\/lib\/\1/p'
		done | sort -u)
}

tree_aarch64() {
	local t=$d/aarch64
	mkdir -p "$t/host"
	links / "$t"
	links / "$t/host"
	collect "$t" / -- usr/bin/bash usr/bin/sh
	collect "$t/host" / -- usr/bin/aarch64-linux-gnu-gcc usr/bin/aarch64-linux-gnu-g++ usr/bin/aarch64-linux-gnu-c++ \
		usr/bin/aarch64-linux-gnu-cpp usr/bin/aarch64-linux-gnu-as usr/aarch64-linux-gnu/bin \
		$(cd / && find usr/lib/gcc/aarch64-linux-gnu -mindepth 2 -maxdepth 2 \( -name cc1 -o -name cc1plus \))
	mkdir -p "$t/opt/tinyhat-cc" "$t/usr/lib/gcc/aarch64-unknown-linux-gnu/0"
	cp -a "$top/scripts/cross-cc" "$t/opt/tinyhat-cc/bin"
}

setup() {
	binaries
	local e
	for e in $envs; do
		rm -rf "${d:?}/$e"
		mkdir -p "$d/$e"/{tmp,dev,proc}
		"tree_$e"
		install -Dm755 "$d/bin/distccd" "$d/$e/usr/bin/distccd"
	done
	du -sh "$d/x86_64" "$d/i486" "$d/aarch64"
}

serve_script() {
	cat << 'EOF'
#!/bin/sh
cd "$(dirname "$0")"
pct=${1:-50}
case $pct in '' | *[!0-9]*) pct=50 ;; esac
[ "$pct" -ge 1 ] && [ "$pct" -le 80 ] || pct=50
low=10
[ "$low" -le "$pct" ] || low=$pct
unit=packagetest-distcc.scope
mem=$(awk '/^MemTotal:/ { print $2 }' /proc/meminfo)
limit() {
	systemctl --user set-property --runtime "$unit" CPUQuota=$(($(nproc --all) * $1))% \
		MemoryHigh=$((mem * $1 * 9 / 1000))K MemoryMax=$((mem * $1 / 100))K
}
if [ -z "${TINYHAT_SCOPED-}" ] && command -v systemd-run > /dev/null; then
	systemctl --user stop "$unit" 2> /dev/null
	TINYHAT_SCOPED=1 exec systemd-run --user --scope --quiet --unit="$unit" -p CPUQuota=$(($(nproc --all) * pct))% \
		-p CPUWeight=1 -p IOWeight=1 -p MemoryHigh=$((mem * pct * 9 / 1000))K -p MemoryMax=$((mem * pct / 100))K \
		"$PWD/serve.sh" "$pct"
fi
n=$(($(nproc --all) * pct / 100))
cg=/sys/fs/cgroup$(sed -n 's/^0:://p' /proc/self/cgroup)
govern() {
	cur=$pct quiet=0 prev= all=$(nproc --all)
	while sleep 30; do
		now=$(awk '/^cpu / { print ($2 + $3 + $4 + $7 + $8 + $9) * 10000 }' /proc/stat)
		ours=$(awk '/^usage_usec/ { print $2 }' "$cg/cpu.stat" 2> /dev/null) || break
		if [ -n "$prev" ]; then
			others=$(awk -v a="$now" -v b="$ours" -v p="$prev" 'BEGIN { split(p, q, " "); print int((a - q[1] - (b - q[2])) / 30000000) }')
			if [ $((others * 100)) -gt $((all * 10)) ]; then
				quiet=0
				if [ "$cur" != "$low" ]; then
					cur=$low
					limit "$cur"
					echo "$(date '+%F %T') others use $others cores, down to $cur%"
				fi
			elif [ $((others * 100)) -lt $((all * 7)) ] && [ "$cur" != "$pct" ]; then
				quiet=$((quiet + 1))
				if [ "$quiet" -ge 10 ]; then
					cur=$pct
					limit "$cur"
					echo "$(date '+%F %T') others idle for 5 minutes, up to $cur%"
				fi
			else
				quiet=0
			fi
		fi
		prev="$now $ours"
	done >> log-governor 2>&1
}
[ -z "${TINYHAT_SCOPED-}" ] || govern &
for e in x86_64 i486 aarch64; do
	case $e in x86_64) p=3632 ;; i486) p=3633 ;; aarch64) p=3634 ;; esac
	host=
	[ "$e" != i486 ] || host="--ro-bind $PWD/x86_64 /host"
	nice -n 19 bwrap --ro-bind "$PWD/$e" / $host --dev /dev --proc /proc --tmpfs /tmp \
		--unshare-all --share-net --die-with-parent --clearenv --setenv PATH /usr/bin --setenv TMPDIR /tmp \
		/usr/bin/distccd --daemon --no-detach --log-stderr --log-level warning --listen 127.0.0.1 --port "$p" \
		--allow 127.0.0.1 --enable-tcp-insecure --jobs "$n" 2>> "log-$e" &
done
cat > /dev/null
kill $(jobs -p) 2> /dev/null
wait
EOF
}

start() {
	stop
	setup
	local s=$d/serve.sh e gb fwd=()
	serve_script > "$s"
	chmod +x "$s"
	ssh -o ConnectTimeout=20 "$server" "mkdir -p $rdir && rm -rf tinyhat-distcc"
	rsync -a --delete "$d/x86_64" "$d/i486" "$d/aarch64" "$s" "$server:$rdir/"
	gb=$(ssh "$server" "du -s --block-size=1G $rdir | cut -f1")
	if [ "$gb" -gt "${TINYHAT_DISTCC_MAX_GB:-8}" ]; then
		echo "distcc.sh: $gb GB on $server, over the limit" >&2
		remove
		return 1
	fi
	mkdir -p "$d/sock"
	echo "$(date '+%F %T') tunnel to $server" >> "$d/tunnel.log"
	for e in $envs; do
		rm -f "$d/sock/$e.sock"
		fwd+=(-L "$d/sock/$e.sock:127.0.0.1:$(port "$e")")
	done
	setsid bash -c 'for f in /proc/$$/fd/*; do f=${f##*/}; [ "$f" -le 2 ] || eval "exec $f>&-"; done
		sleep infinity | exec ssh -o ExitOnForwardFailure=yes -o ServerAliveInterval=30 -o ServerAliveCountMax=4 "$@"' \
		sh "${fwd[@]}" "$server" "exec $rdir/serve.sh $(cpu)" >> "$d/tunnel.log" 2>&1 < /dev/null &
	echo $! > "$d/tunnel.pid"
	for _ in $(seq 50); do
		[ ! -S "$d/sock/aarch64.sock" ] || break
		sleep 0.2
	done
	if [ ! -S "$d/sock/aarch64.sock" ]; then
		echo "distcc.sh: no tunnel to $server" >&2
		tail -n 20 "$d/tunnel.log" >&2
		stop
		return 1
	fi
	echo "distcc.sh: compiling on $server ($(ssh "$server" nproc) cores at most $(cpu)%, $gb GB there)"
}

stop() {
	if [ -f "$d/tunnel.pid" ]; then
		kill -TERM -- "-$(cat "$d/tunnel.pid")" 2> /dev/null || true
		rm -f "$d/tunnel.pid"
	fi
	local e
	for e in $envs; do rm -f "$d/sock/$e.sock"; done
}

remove() {
	stop
	ssh -o ConnectTimeout=20 "$server" "rm -rf $rdir; rmdir packagetest 2>/dev/null; true"
}

case ${1-} in
	setup) setup ;;
	start) start ;;
	stop) stop ;;
	remove) remove ;;
	gb) ssh -o ConnectTimeout=20 "$server" "du -s --block-size=1G $rdir 2>/dev/null | cut -f1" ;;
	*)
		echo "usage: $0 setup | start | stop | remove | gb" >&2
		exit 2
		;;
esac
}
main "$@"; exit
