#!/bin/bash
main() {
lock=$1
shift
flock -o -n -E 211 "$lock" "$@"
rc=$?
[ "$rc" = 211 ] || exit "$rc"
echo "withlock.sh: waiting for $lock, held by:" >&2
for pid in $(fuser "$lock" 2> /dev/null); do
	ps -o pid=,etime=,args= -p "$pid" 2> /dev/null | cut -c1-160 | sed 's/^/  /' >&2
done
exec flock -o "$lock" "$@"
}
main "$@"; exit
