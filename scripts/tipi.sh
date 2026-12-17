#!/bin/bash
main() {
    local top bin ver rel sum src sums patches commit ref
    top=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
    bin=$top/build/tipi/tipi
    ver=$(sed -n 's/^pkgver = //p' "$top/packages/tipi/TINYBUILD")
    rel=$(sed -n 's/^pkgrel = //p' "$top/packages/tipi/TINYBUILD")
    sums=$(sed -n 's/^[[:space:]]*sha256sums = //p' "$top/packages/tipi/.SRCINFO" | tr '\n' ' ')
    sum=${sums%% *}
    patches=$(sed -n 's/^[[:space:]]*source = \([^:/]*\.patch\)$/\1/p' "$top/packages/tipi/.SRCINFO")
    commit=$(sed -n 's/^_commit = //p' "$top/packages/tipi/TINYBUILD")
    ref=refs/tags/v$ver
    src=$top/build/tipi/src/tipi-$ver
    if [[ -n $commit ]]; then
        ref=$commit
        src=$top/build/tipi/src/tipi-$commit
    fi
    stale() {
        [[ ! -x $bin ]] || [[ $(cat "$top/build/tipi/version" 2>/dev/null) != "$ver-$rel $sums" ]]
    }
    if [[ $sum == SKIP ]] || [[ -z $sum ]]; then
        if [[ ! -x $bin ]]; then
            echo "tipi.sh: packages/tipi/TINYBUILD has no sha256sum yet (push the v$ver tag of tipi, then run makep --updsums on it)" >&2
            return 1
        fi
        echo "tipi.sh: using the unpinned $bin until packages/tipi/TINYBUILD has a sha256sum" >&2
    elif stale; then
        mkdir -p "$top/build/tipi"
        exec 7> "$top/build/tipi/.lock"
        flock 7
        if stale; then
            fetch || return 1
            local p
            for p in $patches; do
                patch -s -Np1 -d "$src" -i "$top/packages/tipi/$p" || {
                    echo "tipi.sh: $p does not apply to tipi $ver" >&2
                    return 1
                }
            done
            (cd "$src" && CGO_ENABLED=0 GOTOOLCHAIN=local GOFLAGS=-mod=vendor go build -trimpath -buildvcs=false -ldflags '-s -w' -o "$bin.new.$$" .) >&2 || {
                echo "tipi.sh: could not build tipi $ver" >&2
                return 1
            }
            mv -f "$bin.new.$$" "$bin" || return 1
            echo "$ver-$rel $sums" > "$top/build/tipi/version"
        fi
        exec 7>&-
    fi
    [[ $# -eq 0 ]] && return 0
    exec "$bin" "$@"
}
fetch() {
    local tarball=$top/build/tipi/tipi-$ver.tar.gz
    if [[ ! -f $tarball ]] || ! echo "$sum  $tarball" | sha256sum -c --quiet - > /dev/null 2>&1; then
        curl -sfL -o "$tarball.part" "https://github.com/xyproto/tipi/archive/$ref.tar.gz" || {
            echo "tipi.sh: could not download tipi $ver" >&2
            return 1
        }
        mv -f "$tarball.part" "$tarball"
    fi
    echo "$sum  $tarball" | sha256sum -c --quiet - > /dev/null 2>&1 || {
        echo "tipi.sh: tipi-$ver.tar.gz does not match the sha256sum in packages/tipi/TINYBUILD" >&2
        return 1
    }
    (cd "$top" && rm -rf build/tipi/src && mkdir -p build/tipi/src && tar -xzf "$tarball" -C build/tipi/src) || return 1
}
main "$@"; exit
