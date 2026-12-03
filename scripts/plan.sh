#!/bin/bash
main() {
set -e
cd "$(dirname "$0")/.."
mkdir -p build
python3 scripts/srcinfo.py
python3 scripts/build_planner.py lock-arch x86_64
python3 scripts/build_planner.py lock-arch aarch64
python3 scripts/build_planner.py mk
touch build/pkgs.ninja build/plan.json
}
main "$@"; exit
