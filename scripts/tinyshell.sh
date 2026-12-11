#!/bin/bash
main() {
    local top bin src cargo=(cargo)
    command -v rustup > /dev/null && cargo=(rustup run stable cargo)
    top=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
    bin=$top/build/tinyshell/tinyshell
    src=$top/packages/tinyshell
    stale() {
        [[ ! -x $bin ]] || [[ -n $(find "$src" -newer "$bin" -name '*.rs' -o -newer "$bin" -name 'Cargo.*' | head -n 1) ]]
    }
    if stale; then
        mkdir -p "$top/build/tinyshell"
        exec 7> "$top/build/tinyshell/.lock"
        flock 7
        if stale; then
            (cd "$src" && RUSTFLAGS='-C target-feature=+crt-static' CARGO_TARGET_DIR=$top/build/tinyshell "${cargo[@]}" build --release --offline --locked --quiet --target x86_64-unknown-linux-gnu) >&2 || {
                echo "tinyshell.sh: could not build tinyshell" >&2
                return 1
            }
            install -m755 "$top/build/tinyshell/x86_64-unknown-linux-gnu/release/tinyshell" "$bin.new.$$" && mv -f "$bin.new.$$" "$bin" || return 1
        fi
        exec 7>&-
    fi
    [[ $# -eq 0 ]] && return 0
    exec "$bin" "$@"
}
main "$@"; exit
