#!/bin/sh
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

installer() {
	name=$1
	shift
	o=$(printf '\n\n' | timeout 2400 su tinyhat -c "$*" 2>&1)
	rc=$?
	result "$([ $rc = 0 ] && echo ok || echo FAILED)" "$name" "$(printf '%s' "$o" | grep -v '^\s*$' | tail -n 3)"
}

echo TH-INSTALL
arch=$(uname -m)
sse2=no
grep -qw sse2 /proc/cpuinfo && sse2=yes
echo "TH-INFO arch=$arch sse2=$sse2 free=$(df -m --output=avail / | tail -n 1 | tr -d ' ')MiB"

case $arch in
i?86)
	check pkg-repos-none sh -c '! pacman-conf --repo-list | grep -qvx compat'
	check pkg-unknown-message sh -c 'pkg install --needed tinyhat-no-such-program 2>&1 | grep -q "not available for this Tiny Hat"'
	if [ "$sse2" = yes ]; then
		check alpine-install pkg install cowsay
		check alpine-run sh -c 'cowsay hi | grep -q hi'
	else
		check slackware-install pkg install --noconfirm mutt
		check slackware-run sh -c 'mutt -v | grep -q "^Mutt"'
		check slackware-remove pkg remove mutt
	fi
	installer set-up-wine /usr/bin/tinyhat-wine --run
	check wine-version wine --version
	check winetricks-version winetricks --version
	if [ "$sse2" = yes ]; then
		installer firefox /usr/bin/tinyhat-firefox --run
		check firefox-windows-installed test -f "/home/tinyhat/.wine/drive_c/Program Files/Mozilla Firefox/firefox.exe"
	else
		check firefox-sse2-message sh -c 'printf "\n" | su tinyhat -c "/usr/bin/tinyhat-firefox --run" 2>&1 | grep -q "needs a CPU with SSE2"'
	fi
	check cgoban3-message sh -c 'printf "\n" | su tinyhat -c "/usr/bin/tinyhat-java --run" 2>&1 | grep -q "not available for 32-bit x86"'
	;;
*)
	check pacman-sync pacman -Sy --noconfirm
	for p in cowsay mousepad gnuchess python-pillow featherpad sl; do
		check "install-$p" pacman -S --noconfirm --needed "$p"
	done
	check run-cowsay sh -c 'cowsay hi | grep -q hi'
	check run-mousepad mousepad --version
	check run-gnuchess sh -c 'gnuchess --version | head -n 1'
	check run-pillow python3 -c 'import PIL; print(PIL.__version__)'
	check run-featherpad env QT_QPA_PLATFORM=offscreen featherpad --version
	installer firefox /usr/bin/tinyhat-firefox --run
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
