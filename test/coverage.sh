#!/bin/sh
# What of lib/ and server/ the tests ran, from the profiles they left in
# build/cov; fails when it is less than MIN percent of the lines.
#   test/coverage.sh MIN
# LLVM_BIN names the directory of llvm-profdata and llvm-cov when they are
# not on PATH; on macOS Xcode's are found.
set -eu

min=$1
tool() {
  if [ -n "${LLVM_BIN:-}" ]; then
    echo "$LLVM_BIN/$1"
  elif command -v "$1" >/dev/null 2>&1; then
    echo "$1"
  else
    xcrun -f "$1"
  fi
}

"$(tool llvm-profdata)" merge -o build/cov/all.profdata build/cov/*.profraw
objects=build/rayforce-pg
for b in build/wire_test build/types_test build/sql_test build/catalog_test; do
  objects="$objects -object $b"
done
# shellcheck disable=SC2086
"$(tool llvm-cov)" report $objects -instr-profile=build/cov/all.profdata lib server |
  tee build/cov/report.txt
lines=$(awk '$1 == "TOTAL" { sub("%", "", $10); print $10 }' build/cov/report.txt)
echo "coverage: $lines% of the lines, at least $min% wanted"
awk -v got="$lines" -v min="$min" 'BEGIN { exit !(got + 0 >= min + 0) }'
