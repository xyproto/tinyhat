#!/bin/bash
main() {
    local top bin ver sum src cargo=(cargo)
    command -v rustup > /dev/null && cargo=(rustup run stable cargo)
    top=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
    bin=$top/build/tinyshell/tinyshell
    ver=$(sed -n 's/^pkgver = //p' "$top/packages/tinyshell/TINYBUILD")
    sum=$(sed -n 's/^sha256sums = //p' "$top/packages/tinyshell/TINYBUILD")
    src=$top/build/tinyshell/src/tinyshell-$ver
    stale() {
        [[ ! -x $bin ]] || [[ $(cat "$top/build/tinyshell/version" 2>/dev/null) != "$ver" ]]
    }
    if stale; then
        mkdir -p "$top/build/tinyshell"
        exec 7> "$top/build/tinyshell/.lock"
        flock 7
        if stale; then
            fetch || return 1
            (cd "$src" && RUSTFLAGS='-C target-feature=+crt-static' CARGO_TARGET_DIR=$top/build/tinyshell "${cargo[@]}" build --release --offline --locked --quiet --target x86_64-unknown-linux-gnu) >&2 || {
                echo "tinyshell.sh: could not build tinyshell $ver" >&2
                return 1
            }
            install -m755 "$top/build/tinyshell/x86_64-unknown-linux-gnu/release/tinyshell" "$bin.new.$$" && mv -f "$bin.new.$$" "$bin" || return 1
            echo "$ver" > "$top/build/tinyshell/version"
        fi
        exec 7>&-
    fi
    if [[ ${1-} == --test ]]; then
        [[ -d $src ]] || fetch || return 1
        cd "$src" && exec "$bin" test.tsh
    fi
    [[ $# -eq 0 ]] && return 0
    exec "$bin" "$@"
}
fetch() {
    local tarball=$top/build/tinyshell/tinyshell-$ver.tar.gz
    if [[ ! -f $tarball ]] || ! echo "$sum  $tarball" | sha256sum -c --quiet - > /dev/null 2>&1; then
        curl -sfL -o "$tarball.part" "https://github.com/xyproto/tinyshell/archive/refs/tags/v$ver.tar.gz" || {
            echo "tinyshell.sh: could not download tinyshell $ver" >&2
            return 1
        }
        mv -f "$tarball.part" "$tarball"
    fi
    echo "$sum  $tarball" | sha256sum -c --quiet - > /dev/null 2>&1 || {
        echo "tinyshell.sh: tinyshell-$ver.tar.gz does not match the sha256sum in packages/tinyshell/TINYBUILD" >&2
        return 1
    }
    (cd "$top" && rm -rf build/tinyshell/src && mkdir -p build/tinyshell/src && tar -xzf "$tarball" -C build/tinyshell/src)
}
main "$@"; exit
