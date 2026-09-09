#!/usr/bin/env bash
# Builds libas_reference_c_api.{dylib,so} from the actual C++
# mm::as_reservation_price / mm::as_optimal_half_spread (not a
# reimplementation) -- mirrors options-pricer's own julia/csrc/build.sh.
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")"

ROOT=../..
OUT=libas_reference_c_api.dylib
if [[ "$(uname)" != "Darwin" ]]; then
    OUT=libas_reference_c_api.so
fi

c++ -std=c++17 -O2 -shared -fPIC \
    -I"$ROOT/include" \
    as_reference_c_api.cpp "$ROOT/src/quoter.cpp" \
    -o "$OUT"

echo "built mm/julia/csrc/$OUT"
