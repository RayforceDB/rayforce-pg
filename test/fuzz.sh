#!/bin/sh
# Fuzz the message reader and the translator, each for SECONDS, from what the
# other tests send: the statements of the differential test, and messages
# made of them.
#   test/fuzz.sh SECONDS
set -eu

seconds=$1
dir=$(dirname "$0")
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
mkdir "$tmp/sql" "$tmp/wire"

n=0
grep -hv '^#' "$dir/diff/queries.sql" "$dir/diff/divergent.sql" "$dir/e2e.sql" |
  while IFS= read -r sql; do
    [ -n "$sql" ] || continue
    n=$((n + 1))
    printf '%s' "$sql" >"$tmp/sql/$n"
  done
python3 - "$tmp/wire" <<'PY'
import struct, sys
def msg(kind, body):
    return kind + struct.pack("!I", len(body) + 4) + body
start = struct.pack("!I", 196608) + b"user\0test\0database\0test\0\0"
start = struct.pack("!I", len(start) + 4) + start
parse = msg(b"P", b"s\0SELECT $1::int4, $2\0" + struct.pack("!HII", 2, 23, 25))
bind = msg(b"B", b"p\0s\0" + struct.pack("!HHH", 2, 1, 0) + struct.pack("!Hi", 2, 4)
           + struct.pack("!i", 7) + struct.pack("!i", -1) + struct.pack("!HH", 1, 1))
seeds = [start, struct.pack("!II", 8, 80877103), struct.pack("!IIII", 16, 80877102, 1, 2),
         start + msg(b"p", b"secret\0") + msg(b"Q", b"SELECT 1\0"),
         parse + bind + msg(b"D", b"Pp\0") + msg(b"E", b"p\0" + struct.pack("!i", 5))
         + msg(b"C", b"Ss\0") + msg(b"H", b"") + msg(b"S", b"") + msg(b"X", b"")]
for width, oid in ((1, 16), (2, 21), (4, 23), (8, 20), (4, 700), (8, 701), (4, 1082),
                   (8, 1083), (8, 1114), (16, 2950), (16, 1186)):
    seeds.append(msg(b"B", b"\0\0" + struct.pack("!HHH", 1, 1, 1)
                     + struct.pack("!i", width) + bytes(range(width)) + struct.pack("!H", 0)))
for i, seed in enumerate(seeds):
    open("%s/%d" % (sys.argv[1], i), "wb").write(seed)
PY

for target in wire sql; do
  "$dir/../build/${target}_fuzz" -max_total_time="$seconds" -max_len=4096 -timeout=20 \
    -print_final_stats=0 -verbosity=0 -artifact_prefix="$dir/../build/${target}_" \
    "$tmp/$target" 2>"$tmp/log" || {
    cat "$tmp/log" >&2
    echo "fuzz: $target failed; what it failed on is in build/" >&2
    exit 1
  }
  echo "fuzz: $target ok ($(ls "$tmp/$target" | wc -l | tr -d ' ') inputs)"
done
