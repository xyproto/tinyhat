#!/bin/sh
main() {
out=/dev/ttyS0
[ -c /dev/ttyAMA0 ] && [ "$(uname -m)" = aarch64 ] && out=/dev/ttyAMA0
exec >"$out" 2>&1

result() {
	printf 'TH-RESULT %s %s %s\n' "$1" "$2" "$(printf '%s' "$3" | tr '\n' ' ' | cut -c1-160)"
}

check() {
	name=$1
	shift
	if o=$(timeout 600 "$@" 2>&1); then
		result ok "$name" "$(printf '%s' "$o" | head -n 2)"
	else
		result FAILED "$name" "$(printf '%s' "$o" | tail -n 3)"
	fi
}

longcheck() {
	name=$1
	shift
	if o=$(timeout 5400 "$@" 2>&1); then
		result ok "$name" "$(printf '%s' "$o" | grep -E '^(Rough|These|:: building)' | head -n 2)"
	else
		result FAILED "$name" "$(printf '%s' "$o" | tail -n 3)"
	fi
}

installer() {
	name=$1
	shift
	run=/run/user/$(id -u tinyhat)
	printf '\n\n' | timeout 2400 su tinyhat -c "XDG_RUNTIME_DIR=$run DBUS_SESSION_BUS_ADDRESS=unix:path=$run/bus WAYLAND_DISPLAY=wayland-0 XDG_CURRENT_DESKTOP=tinyhat $*" >/run/th-installer.log 2>&1
	rc=$?
	su tinyhat -c 'wineserver -k' >/dev/null 2>&1
	result "$([ $rc = 0 ] && echo ok || echo FAILED)" "$name" "$(grep -v '^\s*$' /run/th-installer.log | tail -n 3)"
}

echo TH-INSTALL
arch=$(uname -m)
sse2=no
grep -qw sse2 /proc/cpuinfo && sse2=yes
echo "TH-INFO arch=$arch sse2=$sse2 free=$(df -m --output=avail / | tail -n 1 | tr -d ' ')MiB"

case $arch in
i?86)
	check tipi-repos-archlinux32 sh -c 'grep -qx "\[core\]" /etc/tipi.conf'
	check tipi-update tipi update
	check tipi-unknown-message sh -c 'tipi -y install tinyhat-no-such-program 2>&1 | grep -q "no PKGBUILD found"'
	check archlinux32-install tipi -y install figlet
	check archlinux32-run sh -c 'figlet hi | grep -q .'
	if [ "$sse2" = yes ]; then
		check alpine-install tipi -y install alpine/cowsay
		check alpine-run sh -c 'cowsay hi | grep -q hi'
	else
		longcheck source-build tipi -y build figlet
		check source-build-run sh -c 'figlet hi | grep -q . && grep -qx "IgnorePkg = figlet" /etc/pacman.d/source-built.conf'
		check source-build-no-sse2 sh -c '! readelf -n /usr/bin/figlet | grep -qE "ISA needed: x86-64|XMM"'
	fi
	installer set-up-wine /usr/bin/tinyhat-wine --run
	check wine-version wine --version
	check winetricks-version winetricks --version
	if [ "$sse2" = yes ]; then
		installer firefox /usr/bin/tinyhat-firefox --run win32
		check firefox-windows-installed test -f "/home/tinyhat/.wine/drive_c/Program Files/Mozilla Firefox/firefox.exe"
	else
		check firefox-sse2-message sh -c 'printf "\n" | su tinyhat -c "/usr/bin/tinyhat-firefox --run" 2>&1 | grep -q "needs a CPU with SSE2"'
	fi
	check no-cgoban3-installer sh -c '! test -e /usr/bin/tinyhat-java && ! test -e /usr/share/applications/tinyhat-java.desktop'
	;;
*)
	check tipi-update tipi update
	for p in cowsay mousepad gnuchess python-pillow featherpad sl; do
		check "install-$p" tipi -y install --needed "$p"
	done
	check run-cowsay sh -c 'cowsay hi | grep -q hi'
	check run-mousepad mousepad --version
	check run-gnuchess sh -c 'gnuchess --version | head -n 1'
	check run-pillow python3 -c 'import PIL; print(PIL.__version__)'
	check run-featherpad env QT_QPA_PLATFORM=offscreen featherpad --version
	installer firefox /usr/bin/tinyhat-firefox --run arch
	check run-firefox firefox --version
	installer cgoban3 /usr/bin/tinyhat-java --run
	check cgoban3-jar test -f /usr/share/java/cgoban3/cgoban.jar
	if [ "$arch" = x86_64 ]; then
		installer set-up-wine /usr/bin/tinyhat-wine --run
		check wine-version wine --version
	fi
	;;
esac
echo "TH-INFO free-after=$(df -m --output=avail / | tail -n 1 | tr -d ' ')MiB"
echo TH-INSTALL-END
}
main "$@"; exit
