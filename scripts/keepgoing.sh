#!/bin/bash
main() {
set -uo pipefail

top=$(cd "$(dirname "$0")/.." && pwd)
state=$top/build/state
started=$EPOCHSECONDS

goals=()
for a in "$@"; do
    case $a in -* | *=*) ;; *) goals+=("$a") ;; esac
done
[ ${#goals[@]} -gt 0 ] || goals=(all)
name=$(IFS=-; echo "${goals[*]}")
name=${name//\//_}
mkdir -p "$top/build/log"
log=$top/build/log/make-${name:0:100}.log
exec 4>"$log"

out() {
    printf '%s\n' "$1"
    printf '%s\n' "$1" >&4
}

failed_builds() {
    local f k v st en reason flog n=0
    for f in "$state"/*; do
        [ -f "$f" ] && [[ $f != *.tmp ]] || continue
        st= en=0 reason= flog=
        while IFS== read -r k v; do
            case $k in
            state) st=$v ;;
            end) en=$v ;;
            reason) reason=$v ;;
            log) flog=$v ;;
            esac
        done <"$f"
        if [ "$st" = failed ] && [ "${en%%.*}" -ge "$started" ]; then
            out "keepgoing.sh: FAILED ${f##*/}: $reason  (see $flog)"
            n=$((n + 1))
        fi
    done
    [ "$n" -eq 0 ] || out "keepgoing.sh: $n package builds failed; everything that did not depend on them was built"
}

make -k "NINJA_FLAGS=-k 0" "$@" 2>&1 | while IFS= read -r line || [ -n "$line" ]; do out "$line"; done
rc=${PIPESTATUS[0]}
[ "$rc" = 0 ] || failed_builds
exit "$rc"
}
main "$@"; exit
