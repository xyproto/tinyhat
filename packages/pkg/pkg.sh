#!/bin/sh
pm=/usr/lib/pacman/pacman
al=/usr/bin/tinyhat-alpine
tb=/usr/lib/tinyhat/pacman-tinybuild
ps=/usr/lib/tinyhat/pkg-source
tp=/usr/bin/tipi

tipi_sync() {
	[ -x "$tp" ] || return 125
	case $1 in
	-S | -U) tsub=install ;;
	-Su) tsub=upgrade ;;
	*) return 125 ;;
	esac
	shift
	tflags=
	targets=
	for a in "$@"; do
		case $a in
		--noconfirm) tflags="$tflags -y" ;;
		--needed | --asdeps) tflags="$tflags $a" ;;
		-*) return 125 ;;
		*) targets="$targets $a" ;;
		esac
	done
	if [ "$tsub" = upgrade ]; then
		tflags="$tflags --packages"
	elif [ -z "$targets" ]; then
		return 125
	fi
	"$tp" $tsub $tflags $targets
}

install_now() {
	if [ -x "$tp" ]; then
		"$tp" install "$@"
	else
		$pm -S --ask 5 "$@"
	fi
}

alpine() {
	[ -x "$al" ] && [ -d /usr/lib/alpine/etc/apk ] || return 1
	case $(uname -m) in
	i?86) grep -qw sse2 /proc/cpuinfo ;;
	esac
}

no_alpine() {
	case $(uname -m) in
	i?86) grep -qw sse2 /proc/cpuinfo || { echo "$1: Alpine Linux packages for 32-bit x86 need a CPU with SSE2, and this CPU has none" >&2; exit 1; } ;;
	esac
	echo "$1: the Alpine Linux root in /usr/lib/alpine is missing" >&2
	exit 1
}

alpine_index() {
	ls /usr/lib/alpine/var/cache/apk/APKINDEX.* >/dev/null 2>&1 || "$al" --apk update >/dev/null
}

alpine_has() {
	alpine || return 1
	"$al" apk search --exact "$1" 2>/dev/null | grep -q .
}

alpine_installed() {
	alpine || return 1
	"$al" apk info -e "$1" >/dev/null 2>&1 && ! $pm -Q "$1" >/dev/null 2>&1
}

alpine_world() {
	grep -v -e '^!' -e '^$' /usr/lib/alpine/etc/apk/world | sed 's/[<>=~].*//' | while read -r a; do
		case $a in alpine-baselayout | alpine-keys | alpine-release | apk-tools | ca-certificates-bundle | tinyhat-provides) continue ;; esac
		echo "$a"
	done
}

i686() {
	case $(uname -m) in i?86) [ -x "$ps" ] ;; *) return 1 ;; esac
}

tinybuild() {
	[ -d "/var/lib/tinyhat/tinybuilds/$1" ] || [ -d "/usr/share/tinyhat/tinybuilds/$1" ]
}

ours() {
	$pm -Q "$1" >/dev/null 2>&1 && return 0
	case " $(pacman-conf IgnorePkg 2>/dev/null | tr '\n' ' ') " in *" $1 "*) return 0 ;; esac
	return 1
}

wifi_hint() {
	if [ -n "$(ls /sys/class/ieee80211 2>/dev/null)" ]; then
		echo "  Click the Wi-Fi icon in the top bar (or press Ctrl+Alt+W) to connect, or plug in a network cable." >&2
	else
		echo "  Plug in a network cable, or connect to a network." >&2
	fi
}

mirror_hosts() {
	sed -n 's|^Server *= *[a-z]*://\([^/:]*\).*|\1|p' /etc/pacman.d/mirrorlist 2>/dev/null | head -n 3
}

online() {
	ip -4 route show default 2>/dev/null | grep -q . || ip -6 route show default 2>/dev/null | grep -q . || return 1
	hosts=$(mirror_hosts)
	[ -n "$hosts" ] || return 0
	for h in $hosts; do
		getent hosts "$h" >/dev/null 2>&1 && return 0
	done
	return 1
}

need_online() {
	online && return 0
	echo "${withalpine:+pkg}${withalpine:-pacman}: there is no network connection, so packages can not be downloaded." >&2
	wifi_hint
	exit 1
}

mirror_candidates() {
	file=$1
	tz=$(readlink /etc/localtime 2>/dev/null | sed 's|.*/zoneinfo/||')
	code=
	[ -z "$tz" ] || code=$(awk -F '\t' -v tz="$tz" '$1 !~ /^#/ && $3 == tz { print $1; exit }' /usr/share/zoneinfo/zone.tab 2>/dev/null)
	country=
	[ -z "$code" ] || country=$(awk -F '\t' -v c="$code" '$1 == c { print $2; exit }' /usr/share/zoneinfo/iso3166.tab 2>/dev/null)
	total=$(grep -c '^#* *Server *=' "$file")
	awk -v country="$country" -v all="$([ "$total" -le 30 ] && echo 1)" '
	/^#+ *[^ #S]/ {
		h = $0
		match(h, /^#+/)
		level = RLENGTH
		name = h
		sub(/^#+ */, "", name)
		if (inside && level == clevel) inside = 0
		if (name == country || name == "Worldwide") { inside = 1; clevel = level }
		next
	}
	/^Server *=/ { sub(/^Server *= */, ""); print; next }
	/^# *Server *=/ && (inside || all) { sub(/^# *Server *= */, ""); print }
	' "$file" | grep -v -E '^[a-z]+://[^/]*\.ru(/|:|$)' | awk '!seen[$0]++' | awk '
	{ u[NR] = $0; h = $0; sub(/^[a-z]+:\/\//, "", h); sub(/\/.*/, "", h); if ($0 ~ /^https:/) secure[h] = 1; host[NR] = h }
	END { for (i = 1; i <= NR; i++) if (u[i] !~ /^http:/ || !secure[host[i]]) print u[i] }'
}

pkg_mirrors() {
	[ "$(id -u)" = 0 ] || exec doas /usr/bin/pkg mirrors "$@"
	need_online
	list=/etc/pacman.d/mirrorlist
	orig=/etc/pacman.d/mirrorlist.orig
	[ -f "$orig" ] || cp -p "$list" "$orig" || exit 1
	arch=$(pacman-conf Architecture 2>/dev/null | head -n 1)
	[ -n "$arch" ] && [ "$arch" != auto ] || arch=$(uname -m)
	echo ":: Timing the package mirrors..."
	ranked=$(mirror_candidates "$orig" | while read -r url; do
		printf '%s\n' "$url"
	done | xargs -r -d '\n' -P 8 -I {} sh -c '
		u=$(printf "%s" "$1" | sed -e "s|\$repo|core|g" -e "s|\$arch|$2|g")
		set -- "$1" $(curl -s -o /dev/null --connect-timeout 3 --max-time 6 -w "%{http_code} %{speed_download}" "$u/core.db" 2>/dev/null)
		[ "$2" = 200 ] && printf "%s %s\n" "${3%.*}" "$1"
	' sh {} "$arch" | sort -rn | head -n 5 | cut -d' ' -f2-)
	if [ -z "$ranked" ]; then
		echo "pkg mirrors: no mirror answered; the mirror list is unchanged" >&2
		return 1
	fi
	{
		echo "# The fastest mirrors from here, found by \"pkg mirrors\" on $(date -u +%Y-%m-%d)"
		printf '%s\n' "$ranked" | sed 's/^/Server = /'
		echo
		cat "$orig"
	} > "$list.new" && mv -f "$list.new" "$list" || return 1
	printf '%s\n' "$ranked" | sed 's/^/   /'
	mkdir -p /var/lib/tinyhat && touch /var/lib/tinyhat/mirrors-ranked
}

mirrors_ranked_recently() {
	[ -n "$(find /var/lib/tinyhat/mirrors-ranked -mtime -7 2>/dev/null)" ]
}

wait_lock() {
	waited=0
	while [ -e /var/lib/pacman/db.lck ] && [ "$waited" -lt 600 ]; do
		[ "$waited" = 0 ] && echo ":: Waiting for another package operation to finish..." >&2
		sleep 1
		waited=$((waited + 1))
	done
}

asroot() {
	if [ "$(id -u)" = 0 ]; then
		"$@"
	else
		doas "$@"
	fi
}

usage() {
	cat <<'EOF'
pkg install PACKAGE...   install packages, or package files
                         (alpine/PACKAGE installs from Alpine Linux, arch/PACKAGE from Arch Linux)
pkg remove PACKAGE...    remove packages and the dependencies nothing else needs
pkg update               download the latest package lists
pkg mirrors              choose the fastest package mirrors (done once a week by itself)
pkg online               tell if the package servers can be reached
pkg arch-compat          replace every Tiny Hat package that some Arch Linux programs can not use
                         with Arch Linux's build (pkg does this by itself for programs that need it;
                         pkg arch-compat --list shows them)
pkg upgrade              upgrade the installed packages
pkg sourceupgrade        rebuild the installed TINYBUILD packages that have a newer version
pkg build PACKAGE...     build packages from source (Arch Linux PKGBUILDs) and install them
pkg search WORD...       search all packages: TINYBUILDs, Tiny Hat, Arch Linux and Alpine Linux
pkg info PACKAGE         show information about a package
pkg list PACKAGE         list the files in an installed package
pkg listinstalled        list the installed packages

Packages come from Tiny Hat first, then from the Arch Linux repositories (archlinux32 on i686),
and from Alpine Linux (in /usr/lib/alpine) only when there is no installable Arch Linux package.
On 32-bit x86, packages come from archlinux32. A package that archlinux32 does not have, or that needs
SSE2 on a CPU without it (like a Pentium II), can be built from source from its Arch Linux PKGBUILD,
or from the AUR when Arch Linux has none: pkg shows how long that takes and how much disk space it
needs, and can build on a USB stick or drive.
Packages with a TINYBUILD or PKGBUILD in /usr/share/tinyhat/tinybuilds are built from source and
then installed. Alpine programs run directly, or with tinyhat-alpine.

apk is pkg too: "apk add", "apk del" and the other apk commands work on the same packages.
pacman installs only Tiny Hat, Arch Linux and TINYBUILD packages, never Alpine packages.
See pacman -h and apk --help.
EOF
}

pkg_install() {
	files=
	names=
	for a in "$@"; do
		if [ -f "$a" ]; then
			files="$files $(realpath -- "$a")"
		else
			names="$names $a"
		fi
	done
	if [ -n "$files" ]; then
		asroot /usr/bin/pacman -U --noconfirm --needed $files || exit 1
	fi
	[ -n "$names" ] || exit 0
	asroot /usr/bin/pkg sync-with-alpine -S --noconfirm --needed $names
	exit
}

pkg_remove() {
	[ "$(id -u)" = 0 ] || exec doas /usr/bin/pkg remove "$@"
	apk=
	rest=
	for a in "$@"; do
		case $a in
		alpine/*) apk="$apk ${a#alpine/}" ;;
		arch/*) rest="$rest ${a#arch/}" ;;
		*)
			if alpine_installed "$a"; then
				apk="$apk $a"
			else
				rest="$rest $a"
			fi
			;;
		esac
	done
	rc=0
	if [ -n "$rest" ]; then
		if [ -x "$tp" ]; then
			"$tp" remove -s $rest || rc=1
		else
			/usr/bin/pacman -Rs $rest || rc=1
		fi
	fi
	[ -z "$apk" ] || "$al" --apk del $apk || rc=1
	exit $rc
}

matching() {
	awk -F '\t' -v words="$*" '
	BEGIN { n = split(tolower(words), w, " ") }
	{
		s = tolower($2 " " $4)
		for (i = 1; i <= n; i++)
			if (!index(s, w[i]))
				next
		print
	}'
}

show() {
	awk -F '\t' -v words="$*" '
	BEGIN { n = split(tolower(words), w, " ") }
	!seen[$1 "/" $2]++ {
		name = tolower($2)
		r = 2
		if (n == 1 && name == w[1])
			r = 0
		else {
			r = 1
			for (i = 1; i <= n; i++)
				if (!index(name, w[i]))
					r = 2
		}
		out[r] = out[r] sprintf("%s/%s %s%s\n", $1, $2, $3, ($5 == "" ? "" : " [" $5 "]"))
		if ($4 != "")
			out[r] = out[r] sprintf("    %s\n", $4)
	}
	END { printf "%s%s%s", out[0], out[1], out[2] }'
}

field() {
	sed -n -e "s/^set $1 //p" -e "s/^$1=//p" "$2" | head -n 1 | sed -e "s/^['\"]//" -e "s/['\"]\$//"
}

search_tinybuilds() {
	for d in /var/lib/tinyhat/tinybuilds/*/ /usr/share/tinyhat/tinybuilds/*/; do
		f=${d}TINYBUILD
		[ -f "$f" ] || f=${d}PKGBUILD
		[ -f "$f" ] || continue
		name=${d%/}
		name=${name##*/}
		have=$($pm -Q "$name" 2>/dev/null | cut -d' ' -f2)
		printf 'tinybuild\t%s\t%s-%s\t%s\t%s\n' "$name" "$(field pkgver "$f")" "$(field pkgrel "$f")" \
			"$(field pkgdesc "$f")" "${have:+installed: $have}"
	done | awk -F '\t' '!seen[$2]++' | matching "$@"
}

search_tinyhat() {
	{
		$pm -Slq 2>/dev/null
		for d in /var/lib/tinyhat/tinybuilds/*/ /usr/share/tinyhat/tinybuilds/*/; do
			d=${d%/}
			echo "${d##*/}"
		done
		echo
		$pm -Qi 2>/dev/null
	} | awk '
	!local && $0 == "" { local = 1; next }
	!local { skip[$0] = 1; next }
	/^Name +:/ { name = $3; next }
	/^Version +:/ { ver = $3; next }
	/^Description +:/ { sub(/^Description +: /, ""); desc = $0; next }
	/^$/ { if (name != "" && !skip[name]) printf "tinyhat\t%s\t%s\t%s\tinstalled\n", name, ver, desc; name = "" }
	' | matching "$@"
}

search_arch() {
	$pm -Ss "$@" 2>/dev/null | awk '
	/^[^ ]/ {
		if (line != "") print line "\t" desc "\t" mark
		split($1, rn, "/")
		mark = ""
		if (match($0, /\[installed[^]]*\]/))
			mark = substr($0, RSTART + 1, RLENGTH - 2)
		line = rn[1] "\t" rn[2] "\t" $2
		desc = ""
		next
	}
	{ sub(/^ +/, ""); desc = $0 }
	END { if (line != "") print line "\t" desc "\t" mark }
	'
}

search_alpine() {
	alpine || return 0
	if ! ls /usr/lib/alpine/var/cache/apk/APKINDEX.* >/dev/null 2>&1; then
		echo "pkg: the Alpine package list is missing, run pkg update" >&2
		return 0
	fi
	{
		"$al" apk info -v 2>/dev/null
		echo
		"$al" apk search -v --description "$1" 2>/dev/null
	} | awk -v first="$1" '
	!list && $0 == "" { list = 1; next }
	!list { inst[$0] = 1; next }
	{
		i = index($0, " - ")
		nv = i ? substr($0, 1, i - 1) : $0
		desc = i ? substr($0, i + 3) : ""
		if (!match(nv, /-[0-9][^-]*-r[0-9]+$/))
			next
		name = substr(nv, 1, RSTART - 1)
		if (name != first && name ~ /-(doc|dbg|lang|openrc|bash-completion|zsh-completion|fish-completion)$/)
			next
		printf "alpine\t%s\t%s\t%s\t%s\n", name, substr(nv, RSTART + 1), desc, inst[nv] ? "installed" : ""
	}
	' | matching "$@"
}

pkg_search() {
	[ $# -gt 0 ] || { echo "usage: pkg search WORD..." >&2; exit 1; }
	{
		search_tinybuilds "$@"
		search_tinyhat "$@"
		search_arch "$@"
		search_alpine "$@"
	} | show "$@"
	exit 0
}

pkg_info() {
	[ $# -gt 0 ] || exec $pm -Qi
	for a in "$@"; do
		case $a in
		alpine/*)
			"$al" apk info -a "${a#alpine/}"
			continue
			;;
		arch/*)
			$pm -Si "${a#arch/}"
			continue
			;;
		esac
		if $pm -Q "$a" >/dev/null 2>&1; then
			$pm -Qi "$a"
		elif alpine_installed "$a"; then
			"$al" apk info -a "$a"
		elif $pm -Si "$a" >/dev/null 2>&1; then
			$pm -Si "$a"
		elif alpine_has "$a"; then
			"$al" apk info -a "$a"
		else
			echo "error: package '$a' was not found" >&2
		fi
	done
	exit 0
}

pkg_list() {
	[ $# -gt 0 ] || exec $pm -Ql
	for a in "$@"; do
		if alpine_installed "$a"; then
			"$al" apk info -L "$a"
		else
			$pm -Ql "$a"
		fi
	done
	exit
}

pkg_listinstalled() {
	$pm -Q "$@"
	if alpine && [ $# = 0 ]; then
		for a in $(alpine_world); do
			"$al" apk info -e -v "$a" 2>/dev/null | sed 's|^|alpine/|'
		done
	fi
	exit 0
}

pkg_main() {
	cmd=$1
	[ $# = 0 ] || shift
	case $cmd in
	install) pkg_install "$@" ;;
	remove) pkg_remove "$@" ;;
	update)
		rc=0
		asroot /usr/bin/pkg sync-with-alpine -Sy "$@" || rc=1
		exit $rc
		;;
	sync-with-alpine) withalpine=1 ;;
	mirrors) pkg_mirrors "$@"; exit ;;
	arch-compat)
		list=$(incompatible | cut -f2 | sort -u)
		[ $# -eq 0 ] || [ "$1" != --list ] || { incompatible | awk -F '\t' '{ print $1 " -> " $2 ": " $3 ($4 == "" ? " missing" : " lacks " split($4, w, " ") " symbols") }'; exit 0; }
		if [ -z "$list" ]; then
			echo "pkg: every installed Tiny Hat package works with Arch Linux programs"
			exit 0
		fi
		need_online
		if [ -x "$tp" ]; then
			asroot "$tp" install "$@" $list
		else
			asroot /usr/lib/pacman/pacman -S --ask 5 "$@" $list
		fi
		exit
		;;
	online)
		online && exit 0
		echo "pkg: there is no network connection" >&2
		wifi_hint
		exit 1
		;;
	upgrade)
		asroot /usr/bin/pacman -Syu --noconfirm "$@" || exit 1
		alpine && { asroot "$al" --apk upgrade --update-cache || exit 1; }
		exit 0
		;;
	sourceupgrade) asroot "$tb" --upgrade "$@"; exit ;;
	build)
		asroot "$ps" build "$@"
		exit
		;;
	search) pkg_search "$@" ;;
	info) pkg_info "$@" ;;
	list) pkg_list "$@" ;;
	listinstalled) pkg_listinstalled "$@" ;;
	"" | help | -h | --help) usage; exit 0 ;;
	-*) exec /usr/bin/pacman "$cmd" "$@" ;;
	*) echo "pkg: unknown command: $cmd (see pkg help)" >&2; exit 1 ;;
	esac
}

apk_cli() {
	cmd=$1
	[ $# = 0 ] || shift
	names=
	refresh=
	for a in "$@"; do
		case $a in
		-U | --update-cache) refresh=1 ;;
		-*) ;;
		*) names="$names $a" ;;
		esac
	done
	case $cmd in
	add)
		[ -z "$refresh" ] || asroot /usr/bin/pkg sync-with-alpine -Sy || exit 1
		pkg_install $names
		;;
	del) pkg_remove $names ;;
	update) pkg update ;;
	upgrade) pkg upgrade ;;
	search) pkg_search $names ;;
	info)
		case " $* " in
		*" -L "* | *" --contents "*) pkg_list $names ;;
		*" -e "* | *" --installed "*)
			for a in $names; do
				$pm -Q "$a" >/dev/null 2>&1 || alpine_installed "$a" || exit 1
			done
			exit 0
			;;
		esac
		[ -n "$names" ] || pkg_listinstalled
		pkg_info $names
		;;
	"" | help | -h | --help)
		cat <<'EOF'
apk add PACKAGE...    install packages (pkg install)
apk del PACKAGE...    remove packages (pkg remove)
apk update            download the latest package lists (pkg update)
apk upgrade           upgrade the installed packages (pkg upgrade)
apk search WORD       search for packages (pkg search)
apk info [PACKAGE]    show information about a package, or list the installed packages
apk info -L PACKAGE   list the files in an installed package

These work on all packages: Tiny Hat, Arch Linux and Alpine Linux. Other apk commands go to the
apk of the Alpine Linux in /usr/lib/alpine. See pkg help.
EOF
		exit 0
		;;
	*)
		alpine || no_alpine apk
		if [ "$(id -u)" = 0 ]; then
			exec "$al" --apk "$cmd" "$@"
		fi
		exec "$al" apk "$cmd" "$@"
		;;
	esac
}

withalpine=
case ${0##*/} in
apk) apk_cli "$@" ;;
pacman) ;;
*)
	pkg_main "$@"
	shift
	;;
esac

case $1 in
install | remove | update | upgrade | sourceupgrade | search | info | list | listinstalled)
	echo "pacman: \"pacman $1\" is \"pkg $1\"" >&2
	exit 1
	;;
esac
if [ -x /usr/lib/tinyhat/pacman-first-use ] && [ "$(id -u)" = 0 ]; then
	/usr/lib/tinyhat/pacman-first-use "$@"
fi
norepos=
[ -n "$(pacman-conf --repo-list 2>/dev/null | grep -vx compat)" ] || norepos=1

unavailable() {
	for a in "$@"; do
		echo "${withalpine:+pkg}${withalpine:-pacman}: $a is not available for this Tiny Hat: 32-bit x86 has no package repositories" >&2
	done
	echo "  Programs come from Tiny Hat's own TINYBUILDs (\"pkg search NAME\" lists them)." >&2
	if [ -z "$withalpine" ]; then
		alpine && echo "  \"pkg install NAME\" also looks in Alpine Linux." >&2
	elif ! alpine; then
		case $(uname -m) in i?86) grep -qw sse2 /proc/cpuinfo || echo "  Alpine Linux packages need a CPU with SSE2, and this CPU has none." >&2 ;; esac
	else
		echo "  Alpine Linux has no package with that name either." >&2
	fi
	echo "  Windows programs (32-bit) run with Wine." >&2
	exit 1
}
pm_prepare() {
	ask=1
	n=0
	while :; do
		out=$(LANG=C $pm "$@" --noconfirm --ask 1 --print --print-format '%n' </dev/null 2>&1)
		planned=$(printf '%s\n' "$out" | grep -v -e '^:: ' -e '^error:' -e '^warning:' -e ' ')
		replaceable=$($pm -Qgq tinyhat-replaceable 2>/dev/null)
		if [ -n "$planned" ] && [ -n "$replaceable" ]; then
			theirs=$({
				LANG=C $pm -Qi $replaceable 2>/dev/null | sed -n 's/^Conflicts With *: *//p' | tr ' ' '\n' | sed 's/[<>=].*//'
			} | grep -v -e '^None$' -e '^$')
			ours=$(LANG=C $pm -Si $planned 2>/dev/null | sed -n 's/^Conflicts With *: *//p' | tr ' ' '\n' | sed 's/[<>=].*//' | grep -v -e '^None$' -e '^$')
			if printf '%s\n' "$theirs" | grep -qxF "$planned" || printf '%s\n' "$ours" | grep -qxF "$replaceable"; then
				ask=5
			fi
		fi
		deps=$(printf '%s\n' "$out" | sed -n "s/^:: unable to satisfy dependency '\(.*\)' required by .*/\1/p" | sort -u)
		[ -n "$deps" ] && [ $n -lt 4 ] || return 0
		/usr/lib/tinyhat/pacman-compat $deps || return 0
		n=$((n + 1))
	done
}

incompatible() {
	list=/usr/share/tinyhat/arch-incompatible
	[ -s $list ] || return 0
	LANG=C $pm -Qi $(cut -f1 $list | sort -u) 2>/dev/null |
		awk '/^Name / { n = $3 } /^Packager / && /Tiny Hat/ { print n }' |
		awk -F '\t' 'NR == FNR { ours[$1] = 1; next } ours[$1]' - $list |
		while IFS= read -r row; do
			case $row in
			*"$(printf '\t')")
				so=$(printf '%s\n' "$row" | cut -f3)
				[ -e "/usr/lib/$so" ] && continue
				ls "/usr/lib/${so%%.so*}".so.* >/dev/null 2>&1 && continue
				;;
			esac
			printf '%s\n' "$row"
		done
}

compat_needed() {
	rows=$(incompatible)
	[ -n "$rows" ] && [ $# -gt 0 ] || return 0
	$pm -Qlq "$@" 2>/dev/null | grep -E '^/(usr|opt)/.*[^/]$' | sort -u | tr '\n' '\0' |
		xargs -0 -r readelf -dW /dev/null 2>/dev/null |
		PKG_ROWS="$rows" awk -F '\t' '
			BEGIN { n = split(ENVIRON["PKG_ROWS"], r, "\n"); for (i = 1; i <= n; i++) { split(r[i], c, "\t"); hit[c[3]] = 1 } }
			/^File: / { f = substr($0, 7); next }
			/\(NEEDED\)/ { s = $0; sub(/.*\[/, "", s); sub(/\].*/, "", s); if (hit[s]) print f "\t" s }' |
		while IFS="$(printf '\t')" read -r file soname; do
			printf '%s\n' "$rows" | awk -F '\t' -v s="$soname" -v f="$file" '$3 == s { print $2 "\t" $1 "\t" s "\t" f "\t" $4 }' |
				while IFS="$(printf '\t')" read -r theirs ours so f syms; do
					if [ -z "$syms" ]; then
						printf '%s\t%s\t%s\t%s\n' "$theirs" "$ours" "$so" "$f"
					elif readelf --dyn-syms -W "$f" 2>/dev/null | awk -v syms="$syms" '
						BEGIN { n = split(syms, w, " "); for (i = 1; i <= n; i++) want[w[i]] = 1 }
						$7 == "UND" { s = $8; sub(/@.*/, "", s); if (want[s]) { found = 1; exit } }
						END { exit !found }'; then
						printf '%s\t%s\t%s\t%s\n' "$theirs" "$ours" "$so" "$f"
					fi
				done
		done | sort -u -t "$(printf '\t')" -k1,1
}

compat_fix() {
	changed=$*
	round=0
	while [ $round -lt 4 ] && [ -n "$changed" ]; do
		need=$(compat_needed $changed)
		[ -n "$need" ] || return 0
		echo "pkg: these new programs need parts that Tiny Hat's builds leave out:" >&2
		printf '%s\n' "$need" | awk -F '\t' '{ printf "  %s uses %s: Arch Linux'"'"'s %s replaces Tiny Hat'"'"'s %s\n", $4, $3, $1, $2 }' >&2
		echo "  Arch Linux's builds can bring X11 libraries and other packages along." >&2
		if [ -z "$noconfirm" ] && [ -t 0 ]; then
			printf 'Replace them? [Y/n] ' >&2
			read -r reply || reply=n
			case $reply in
			[nN]*)
				echo "pkg: keeping Tiny Hat's builds; these programs may not start (pkg arch-compat replaces them later)" >&2
				return 0
				;;
			esac
		fi
		was=$($pm -Q 2>/dev/null)
		install_now --noconfirm $(printf '%s\n' "$need" | cut -f1 | sort -u) || return 1
		changed=$($pm -Q 2>/dev/null | grep -vxF "$was" | cut -d' ' -f1)
		round=$((round + 1))
	done
	return 0
}

python_minor() {
	sed -n 's/^\([0-9]*:\)\{0,1\}\([0-9]*\.[0-9]*\).*/\2/p' | head -n 1
}

python_swap() {
	[ $# -gt 0 ] || return 0
	have=$($pm -Q python 2>/dev/null | cut -d' ' -f2 | python_minor)
	want=$(LANG=C $pm -Si python 2>/dev/null | sed -n 's/^Version *: *//p' | python_minor)
	[ -n "$have" ] && [ -n "$want" ] && [ "$have" != "$want" ] || return 0
	users=$($pm -Sp --print-format '%n' "$@" 2>/dev/null | grep -vx python) || return 0
	[ -n "$users" ] || return 0
	needs=$(LANG=C $pm -Si $users 2>/dev/null | awk '
		/^Name/ { n = $3; d = 0; next }
		/^Depends On/ { d = 1 }
		/^[A-Z]/ && !/^Depends On/ { d = 0 }
		n != "" && (n ~ /^python-/ || d && $0 ~ /(^|[ :])python3?([<>=][^ ]*)?( |$)/) { print n; n = "" }' | sort -u | tr '\n' ' ')
	[ -n "$needs" ] || return 0
	extra=
	for o in $($pm -Qoq "/usr/lib/python$have/site-packages" 2>/dev/null | sort -u); do
		case $o in
		python) ;;
		python-*) $pm -Si "$o" >/dev/null 2>&1 && extra="$extra $o" ;;
		esac
	done
	echo ":: ${needs% } need Python $want, and Python $have is installed."
	[ -z "$extra" ] || echo ":: These Python packages will be replaced too:$extra"
	if [ -z "$noconfirm" ] && [ -t 0 ]; then
		printf ':: Replace Python %s with Python %s? [Y/n] ' "$have" "$want"
		read -r a
		case $a in [nN]*) return 0 ;; esac
	fi
	install_now --noconfirm python $extra || return
	for f in /usr/lib/python$have/site-packages/tinyhat-*.pth; do
		[ -f "$f" ] && [ -d "/usr/lib/python$want/site-packages" ] && cp -f "$f" "/usr/lib/python$want/site-packages/"
	done
	return 0
}

case $1 in
-S* | -U* | --sync | --upgrade) ;;
*) exec $pm "$@" ;;
esac
if [ "$(id -u)" != 0 ] || [ ! -x /usr/lib/tinyhat/pacman-compat ]; then
	exec $pm "$@"
fi
tinybuilds=
apks=
missing=
noconfirm=
needed=
asdeps=
case $1 in
-S | -Sy | -Syy | -Su | -Syu | -Suy | --sync)
	op=$1
	shift
	keep=
	rest=
	optarg=
	refresh=
	case $op in
	-*yy*) refresh=-Syy ;;
	-[!-]*y*) refresh=-Sy ;;
	*) [ -n "$norepos" ] || ls "$(pacman-conf DBPath 2>/dev/null || echo /var/lib/pacman/)sync"/*.db >/dev/null 2>&1 || refresh=-Sy ;;
	esac
	if [ -n "$refresh" ]; then
		if [ -z "$norepos" ]; then
			need_online
			mirrors_ranked_recently || pkg_mirrors || :
			wait_lock
			$pm $refresh || exit 1
		fi
		[ -n "$withalpine" ] && alpine && "$al" --apk update >/dev/null
		op=$(echo "$op" | tr -d y)
		[ "$op" = - ] && op=-S
	fi
	for a in "$@"; do
		if [ -n "$optarg" ]; then
			keep="$keep $a"
			optarg=
			continue
		fi
		case $a in
		--noconfirm) noconfirm=$a; keep="$keep $a" ;;
		--needed) needed=$a; keep="$keep $a" ;;
		--asdeps) asdeps=$a; keep="$keep $a" ;;
		--ask | --assume-installed | --arch | --cachedir | --color | --config | --dbpath | --gpgdir | --hookdir | \
			--ignore | --ignoregroup | --logfile | --overwrite | --print-format | --root | --sysroot | -b | -r)
			keep="$keep $a"
			optarg=1
			;;
		-*) keep="$keep $a" ;;
		alpine/*)
			if [ -z "$withalpine" ]; then
				echo "pacman: $a is an Alpine package, install it with \"pkg install $a\"" >&2
				exit 1
			fi
			alpine || no_alpine pkg
			apks="$apks ${a#alpine/}"
			;;
		arch/*)
			if [ -n "$norepos" ]; then
				missing="$missing $a"
			else
				rest="$rest ${a#arch/}"
			fi
			;;
		*)
			if [ -x "$tb" ] && tinybuild "$a"; then
				tinybuilds="$tinybuilds $a"
			elif [ -n "$norepos" ]; then
				if [ -n "$needed" ] && $pm -Q "$a" >/dev/null 2>&1; then
					:
				elif [ -n "$withalpine" ] && alpine && alpine_index && alpine_has "$a"; then
					apks="$apks $a"
				else
					missing="$missing $a"
				fi
			elif [ -z "$withalpine" ] || ours "$a" || ! alpine; then
				rest="$rest $a"
			elif $pm -Si "$a" >/dev/null 2>&1; then
				if $pm -Sp "$a" >/dev/null 2>&1; then
					rest="$rest $a"
				else
					alpine_index
					if alpine_has "$a"; then apks="$apks $a"; else rest="$rest $a"; fi
				fi
			else
				alpine_index
				if alpine_has "$a"; then apks="$apks $a"; else rest="$rest $a"; fi
			fi
			;;
		esac
	done
	[ -z "$missing" ] || unavailable $missing
	set -- $op $keep $rest
	[ -z "$rest$tinybuilds$apks" ] && [ "$op" = -S ] && [ -n "$refresh" ] && exit 0
	[ -z "$rest$tinybuilds$apks" ] && [ -n "$norepos" ] && exit 0
	if [ -z "$rest" ] && [ "$op" = -S ] && { [ -n "$tinybuilds" ] || [ -n "$apks" ]; }; then
		rc=0
		[ -z "$tinybuilds" ] || "$tb" $noconfirm $needed $tinybuilds || rc=1
		[ -z "$apks" ] || "$al" --apk add $apks || rc=1
		exit $rc
	fi
	;;
esac
[ -z "$rest" ] || [ -n "$norepos" ] || need_online
wait_lock
pm_prepare "$@"
[ "$op" = -S ] && [ -n "$rest" ] && { python_swap $rest || exit 1; }
export PKG_ASK=$ask
before=$($pm -Qq 2>/dev/null)
beforev=$($pm -Q 2>/dev/null)
if [ "$op" = -S ] && [ -n "$rest" ] && i686; then
	"$ps" install $noconfirm $needed $asdeps $rest
	rc=$?
else
	tipi_sync "$@"
	rc=$?
	if [ $rc -eq 125 ]; then
		$pm --ask "$ask" "$@"
		rc=$?
	fi
fi
new=$($pm -Qq 2>/dev/null | grep -vxF "$before")
[ -n "$new" ] && /usr/lib/tinyhat/pacman-compat --scan $new
if [ $rc -eq 0 ] && [ -z "$norepos" ]; then
	compat_fix $($pm -Q 2>/dev/null | grep -vxF "$beforev" | cut -d' ' -f1) || rc=1
fi
if [ $rc -eq 0 ]; then
	[ -z "$tinybuilds" ] || "$tb" $noconfirm $needed $tinybuilds || rc=1
	[ -z "$apks" ] || "$al" --apk add $apks || rc=1
fi
exit $rc
