// pgx against rayforce-pg: every statement is described before it is bound,
// and parameters and results travel in binary.
package main

import (
	"context"
	"errors"
	"fmt"
	"os"
	"reflect"
	"time"

	"github.com/jackc/pgx/v5"
	"github.com/jackc/pgx/v5/pgconn"
)

func same(got, want any) {
	if !reflect.DeepEqual(got, want) {
		panic(fmt.Sprintf("got %#v, want %#v", got, want))
	}
}

func check(err error) {
	if err != nil {
		panic(err)
	}
}

func main() {
	ctx := context.Background()
	conn, err := pgx.Connect(ctx, "")
	check(err)
	defer conn.Close(ctx)

	var (
		id   int32
		sym  string
		qty  int64
		px   float64
		day  time.Time
		ts   time.Time
		ok   bool
		note *string
	)
	err = conn.QueryRow(ctx,
		"SELECT id, sym, qty, px, day, ts, ok, note FROM trades WHERE id = $1 AND qty >= $2 AND px < $3 AND ok = $4",
		int32(1), int64(100), 2.0, true).Scan(&id, &sym, &qty, &px, &day, &ts, &ok, &note)
	check(err)
	same(id, int32(1))
	same(sym, "AAPL")
	same(qty, int64(100))
	same(px, 1.5)
	same(day, time.Date(2026, 7, 10, 0, 0, 0, 0, time.UTC))
	same(ts, time.Date(2026, 7, 10, 9, 30, 0, 123456000, time.UTC))
	same(ok, true)
	same(*note, "first")

	// NULLs, a date and a timestamp as parameters, LIMIT.
	var nqty *int64
	var nsym *string
	check(conn.QueryRow(ctx, "SELECT qty, sym FROM trades WHERE id = $1", int32(3)).Scan(&nqty, &nsym))
	same(nqty == nil && nsym == nil, true)

	rows, err := conn.Query(ctx,
		"SELECT id FROM trades WHERE day >= $1 AND ts > $2 AND sym LIKE $3 ORDER BY id LIMIT $4",
		time.Date(2026, 7, 10, 0, 0, 0, 0, time.UTC),
		time.Date(2026, 7, 10, 0, 0, 0, 0, time.UTC), "%O%", int64(5))
	check(err)
	ids, err := pgx.CollectRows(rows, pgx.RowTo[int32])
	check(err)
	same(ids, []int32{2})

	// An aggregate, grouped: the types come from the statement's text.
	rows, err = conn.Query(ctx,
		"SELECT ok, count(*), sum(qty), avg(px), max(day) FROM trades WHERE id <> $1 GROUP BY ok ORDER BY ok", int32(3))
	check(err)
	type agg struct {
		Ok  bool
		N   int64
		Sum int64
		Avg float64
		Day time.Time
	}
	got, err := pgx.CollectRows(rows, pgx.RowToStructByPos[agg])
	check(err)
	same(got, []agg{
		{false, 2, 600, 3.125, time.Date(2026, 7, 11, 0, 0, 0, 0, time.UTC)},
		{true, 1, 100, 1.5, time.Date(2026, 7, 10, 0, 0, 0, 0, time.UTC)},
	})

	// Statements that change data.
	_, err = conn.Exec(ctx, "CREATE TABLE pgx (a int, b text, c float8, d date, e timestamp, f bool)")
	check(err)
	tag, err := conn.Exec(ctx, "INSERT INTO pgx VALUES ($1, $2, $3, $4, $5, $6)",
		int32(1), "it's", 0.5, time.Date(2026, 1, 2, 0, 0, 0, 0, time.UTC),
		time.Date(2026, 1, 2, 3, 4, 5, 6000, time.UTC), true)
	check(err)
	same(tag.RowsAffected(), int64(1))
	tag, err = conn.Exec(ctx, "INSERT INTO pgx (a, b, f) VALUES ($1, $2, $3)", int32(2), nil, false)
	check(err)
	same(tag.RowsAffected(), int64(1))
	tag, err = conn.Exec(ctx, "UPDATE pgx SET c = $1 WHERE a >= $2", 7.5, int32(1))
	check(err)
	same(tag.RowsAffected(), int64(2))
	var b *string
	var c float64
	var e *time.Time
	check(conn.QueryRow(ctx, "SELECT b, c, e FROM pgx WHERE a = $1", int32(2)).Scan(&b, &c, &e))
	same(b == nil && e == nil && c == 7.5, true)
	tag, err = conn.Exec(ctx, "DELETE FROM pgx WHERE b = $1", "it's")
	check(err)
	same(tag.RowsAffected(), int64(1))
	_, err = conn.Exec(ctx, "DROP TABLE pgx")
	check(err)

	// An error carries its SQLSTATE, and the connection goes on.
	var pgErr *pgconn.PgError
	_, err = conn.Exec(ctx, "SELECT nope FROM trades")
	same(errors.As(err, &pgErr) && pgErr.Code == "42703", true)
	var n int64
	check(conn.QueryRow(ctx, "SELECT count(*) FROM trades").Scan(&n))
	same(n, int64(4))
	check(conn.Ping(ctx))

	// A transaction. What is written is there at once, so a rollback after
	// a write is an error: pgx then closes the connection, and another
	// finds the row.
	tx, err := conn.Begin(ctx)
	check(err)
	check(tx.QueryRow(ctx, "SELECT count(*) FROM trades").Scan(&n))
	same(n, int64(4))
	_, err = tx.Exec(ctx, "CREATE TABLE pgxtx (a int)")
	check(err)
	check(tx.Commit(ctx))
	tx, err = conn.Begin(ctx)
	check(err)
	_, err = tx.Exec(ctx, "INSERT INTO pgxtx VALUES ($1)", int32(1))
	check(err)
	err = tx.Rollback(ctx)
	same(errors.As(err, &pgErr) && pgErr.Code == "0A000", true)
	same(conn.IsClosed(), true)
	again, err := pgx.Connect(ctx, "")
	check(err)
	defer again.Close(ctx)
	check(again.QueryRow(ctx, "SELECT count(*) FROM pgxtx").Scan(&n))
	same(n, int64(1))
	_, err = again.Exec(ctx, "DROP TABLE pgxtx")
	check(err)

	fmt.Fprintln(os.Stderr, "pgx: done")
}
