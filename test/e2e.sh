#!/bin/sh
# End to end: psql -> rayforce-pg -> rayforce.
#   test/e2e.sh RAYFORCE RAYFORCE_PG
set -eu

rayforce=$1
rayforce_pg=$2
dir=$(dirname "$0")
ray_port=$((20000 + $$ % 20000))
pg_port=$((ray_port + 1))
out=$(mktemp)

"$rayforce" --port "127.0.0.1:$ray_port" -u secret "$dir/e2e.rfl" </dev/null >/dev/null 2>&1 &
ray_pid=$!
"$rayforce_pg" -l "$pg_port" "$ray_port" &
pg_pid=$!
trap 'kill $ray_pid $pg_pid 2>/dev/null; rm -f "$out"' EXIT
sleep 1

conn="host=127.0.0.1 port=$pg_port user=test dbname=test"

PGPASSWORD=secret psql "$conn" -X -At -P null=NULL <"$dir/e2e.sql" >"$out" 2>&1 || true
diff -u "$dir/e2e.out" "$out"

if PGPASSWORD=wrong psql "$conn" -X -Atc "SELECT * FROM trades" >"$out" 2>&1; then
  echo "e2e: a wrong password was accepted" >&2
  exit 1
fi
grep -q "password authentication failed" "$out"

echo "e2e: ok"
