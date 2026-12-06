#!/bin/sh
# Real drivers: each test/drivers/* program -> rayforce-pg -> rayforce.
#   test/drivers.sh RAYFORCE RAYFORCE_PG
# A driver that is not installed is skipped, unless DRIVERS names it:
# DRIVERS="psycopg" fails when psycopg is missing.
set -eu

rayforce=$1
rayforce_pg=$2
dir=$(dirname "$0")
ray_port=$((20000 + $$ % 20000))
pg_port=$((ray_port + 1))

"$rayforce" --port "127.0.0.1:$ray_port" "$dir/e2e.rfl" </dev/null >/dev/null 2>&1 &
ray_pid=$!
"$rayforce_pg" -l "$pg_port" "$ray_port" &
pg_pid=$!
trap 'kill $ray_pid $pg_pid 2>/dev/null' EXIT
sleep 1

export PGHOST=127.0.0.1 PGPORT=$pg_port PGUSER=test PGDATABASE=test
python=${PYTHON:-python3}

if "$python" -c "import psycopg" 2>/dev/null; then
  "$python" "$dir/drivers/psycopg_test.py"
  echo "drivers: psycopg ok"
else
  case " ${DRIVERS:-} " in *" psycopg "*) echo "drivers: psycopg is not installed" >&2; exit 1 ;; esac
  echo "drivers: psycopg skipped"
fi
