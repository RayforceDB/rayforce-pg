// node-postgres against rayforce-pg: text results, parameters, prepared statements, a pool.
import assert from "node:assert/strict";
import pg from "pg";

// int8 comes as a string by default, for it may not fit a number: read as one here.
pg.types.setTypeParser(20, (v) => Number(v));

const client = new pg.Client();
await client.connect();
const rows = async (text, values, extra = {}) => (await client.query({ text, values, ...extra })).rows;

// A column is named as the table has it, whatever the case it was asked in;
// an alias is the name to count on.
let r = await rows("SELECT id, sym FROM trades ORDER BY id LIMIT 1");
assert.deepEqual(r, [{ Id: 1, Sym: "AAPL" }]);

// The types the driver maps the columns to.
r = await rows("SELECT id AS id, sym AS sym, qty AS qty, px AS px, day AS day, ts AS ts, ok AS ok " +
  "FROM trades ORDER BY id LIMIT 1");
assert.deepEqual(Object.keys(r[0]), ["id", "sym", "qty", "px", "day", "ts", "ok"]);
assert.equal(r[0].id, 1);
assert.equal(r[0].sym, "AAPL");
assert.equal(r[0].qty, 100);
assert.equal(r[0].px, 1.5);
assert.ok(r[0].day instanceof Date && r[0].ts instanceof Date);
assert.equal(r[0].ts.getMilliseconds(), 123);
assert.equal(r[0].ok, true);

// NULL of every type.
r = await rows("SELECT sym, qty, px, day, ts, note FROM trades WHERE id = 3");
assert.deepEqual(r, [{ Sym: null, Qty: null, Px: null, Day: null, Ts: null, Note: "third row" }]);

// Parameters, which go through the extended protocol; an array of rows.
r = await rows("SELECT id FROM trades WHERE qty >= $1 AND sym <> $2 ORDER BY id", [200, "MSFT"], { rowMode: "array" });
assert.deepEqual(r, [[2]]);
r = await rows("SELECT id FROM trades WHERE day = $1 OR ok = $2 ORDER BY id", ["2000-01-01", true]);
assert.deepEqual(r.map((x) => x.Id), [1, 3, 4]);

// A named statement is prepared once and bound again.
for (const [q, want] of [[100, 3], [400, 1]]) {
  r = await rows("SELECT count(*) AS n FROM trades WHERE qty >= $1", [q], { name: "at-least" });
  assert.equal(r[0].n, want);
}

// Statements that change something, with their counts.
await client.query("CREATE TABLE node (a int, b text, c float8, d date)");
let res = await client.query("INSERT INTO node VALUES ($1, $2, $3, $4), ($5, $6, $7, $8)",
  [1, "it's", 0.5, "2026-01-01", 2, null, null, null]);
assert.equal(res.rowCount, 2);
res = await client.query("UPDATE node SET c = $1 WHERE a > $2", [9, 1]);
assert.equal(res.rowCount, 1);
r = await rows("SELECT a, b, c FROM node ORDER BY a");
assert.deepEqual(r, [{ a: 1, b: "it's", c: 0.5 }, { a: 2, b: null, c: 9 }]);
res = await client.query("DELETE FROM node WHERE b IS NULL");
assert.equal(res.rowCount, 1);

// Several statements in one query: a result for each.
res = await client.query("SELECT 1 AS x; SELECT count(*) AS n FROM node");
assert.deepEqual(res.map((x) => x.rows), [[{ x: 1 }], [{ n: 1 }]]);
await client.query("DROP TABLE node");

// An error has its SQLSTATE, and the connection goes on.
await assert.rejects(client.query("SELECT nope FROM trades"), (e) => e.code === "42703");
await assert.rejects(client.query("SELECT id FROM trades WHERE qty = $1", ["abc"]), (e) => e.code === "22P02");

// A transaction: what it writes is there at once, so a ROLLBACK after a
// write is an error, and after an error only its end is answered.
await client.query("CREATE TABLE nodetx (a int)");
assert.equal((await client.query("BEGIN")).command, "BEGIN");
await client.query("INSERT INTO nodetx VALUES ($1)", [1]);
assert.equal((await client.query("COMMIT")).command, "COMMIT");
await client.query("BEGIN");
assert.equal((await rows("SELECT count(*) AS n FROM nodetx"))[0].n, 1);
assert.equal((await client.query("ROLLBACK")).command, "ROLLBACK");
await client.query("BEGIN");
await client.query("INSERT INTO nodetx VALUES (2)");
await assert.rejects(client.query("ROLLBACK"), (e) => e.code === "0A000");
assert.equal((await rows("SELECT count(*) AS n FROM nodetx"))[0].n, 2);
await client.query("BEGIN");
await assert.rejects(client.query("SELECT nope FROM nodetx"), (e) => e.code === "42703");
await assert.rejects(client.query("SELECT 1"), (e) => e.code === "25P02");
assert.equal((await client.query("COMMIT")).command, "ROLLBACK");
await client.query("DROP TABLE nodetx");
assert.equal((await rows("SELECT count(*) AS n FROM trades"))[0].n, 4);
await client.end();

// A pool: clients at once, each with its own connection.
const pool = new pg.Pool({ max: 4 });
const counts = await Promise.all([1, 2, 3, 4, 5, 6, 7, 8].map((i) =>
  pool.query("SELECT count(*) AS n FROM trades WHERE id <= $1", [i]).then((x) => x.rows[0].n)));
assert.deepEqual(counts, [1, 2, 3, 4, 4, 4, 4, 4]);
await pool.end();
