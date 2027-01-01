#!/bin/bash
main() {
cd "$(dirname "$0")/.." || exit 1
here() {
	local pid args
	while read -r pid args; do
		[[ $args =~ $1 ]] && [ "$(readlink "/proc/$pid/cwd")" = "$PWD" ] && echo "$pid"
	done < <(ps -u "$(id -u)" -o pid=,args=)
}
if flock -n build/.ninja.lock true; then
	echo "No build is running"
	exit
fi
waiting=$(here '^(/bin/|/usr/bin/)?bash (\./)?scripts/keepgoing\.sh|^flock -o build/\.ninja\.lock ninja')
running=$(here '^ninja ')
[ -z "$waiting" ] || kill $waiting
[ -z "$running" ] || kill -INT $running
echo "Stopping the build, finished packages are kept"
for _ in $(seq 60); do
	[ -n "$(here '^ninja ')" ] || { echo "Stopped"; exit; }
	sleep 1
done
echo "The build is still stopping" >&2
exit 1
}
main "$@"; exit
