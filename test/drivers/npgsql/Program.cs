// Npgsql against rayforce-pg: binary results, parameters, prepared statements, a batch.
using Npgsql;

static void Same<T>(T got, T want)
{
    if (!EqualityComparer<T>.Default.Equals(got, want))
        throw new Exception($"got {got}, want {want}");
}

static async Task Refused(string state, Func<Task> run)
{
    try { await run(); }
    catch (PostgresException e) { Same(e.SqlState, state); return; }
    throw new Exception("it is answered now: test its answer");
}

string Env(string name) => Environment.GetEnvironmentVariable(name)!;
var source = NpgsqlDataSource.Create(
    $"Host={Env("PGHOST")};Port={Env("PGPORT")};Username={Env("PGUSER")};Database={Env("PGDATABASE")};SSL Mode=Disable;Server Compatibility Mode=NoTypeLoading");
await using var conn = await source.OpenConnectionAsync();
Same(conn.PostgreSqlVersion.Major, 17);

// The .NET type each column comes as.
await using (var cmd = new NpgsqlCommand("SELECT id, sym, qty, px, day, ts, ok, note FROM trades ORDER BY id", conn))
await using (var r = await cmd.ExecuteReaderAsync())
{
    Same(await r.ReadAsync(), true);
    Same(r.GetInt64(0), 1L);
    Same(r.GetString(1), "AAPL");
    Same(r.GetInt64(2), 100L);
    Same(r.GetDouble(3), 1.5);
    Same(r.GetFieldValue<DateOnly>(4).Year >= 2000, true);
    Same(r.GetDateTime(5).Millisecond, 123);
    Same(r.GetBoolean(6), true);
    Same(r.GetDataTypeName(1), "text");
    Same(r.GetDataTypeName(5), "timestamp without time zone");
    Same(await r.ReadAsync(), true);
    Same(await r.ReadAsync(), true);
    // NULL of every type.
    foreach (var i in new[] { 1, 2, 3, 4, 5 })
        Same(r.IsDBNull(i), true);
    Same(r.GetString(7), "third row");
}

// Parameters, positional and typed; a scalar.
await using (var cmd = new NpgsqlCommand("SELECT count(*) FROM trades WHERE qty >= $1 AND sym <> $2", conn))
{
    cmd.Parameters.Add(new() { Value = 200L });
    cmd.Parameters.Add(new() { Value = "MSFT" });
    Same((long)(await cmd.ExecuteScalarAsync())!, 1L);
}

// A statement prepared once and run again.
await using (var cmd = new NpgsqlCommand("SELECT count(*) FROM trades WHERE qty >= $1", conn))
{
    var p = new NpgsqlParameter<long>();
    cmd.Parameters.Add(p);
    await cmd.PrepareAsync();
    foreach (var (q, want) in new[] { (100L, 3L), (400L, 1L) })
    {
        p.TypedValue = q;
        Same((long)(await cmd.ExecuteScalarAsync())!, want);
    }
}

// Statements that change something, with their counts.
async Task<int> Run(string sql, params object?[] values)
{
    await using var cmd = new NpgsqlCommand(sql, conn);
    foreach (var v in values)
        cmd.Parameters.Add(new() { Value = v ?? DBNull.Value });
    return await cmd.ExecuteNonQueryAsync();
}
await Run("CREATE TABLE npg (a int, b text, c float8, d date)");
Same(await Run("INSERT INTO npg VALUES ($1, $2, $3, $4), ($5, $6, $7, $8)",
    1, "it's", 0.5, new DateOnly(2026, 1, 1), 2, null, null, null), 2);
Same(await Run("UPDATE npg SET c = $1 WHERE a > $2", 9.0, 1), 1);
Same(await Run("DELETE FROM npg WHERE b IS NULL"), 1);

// A batch: several statements in one round trip, a result for each.
await using (var batch = new NpgsqlBatch(conn)
{
    BatchCommands = { new("SELECT a, b, c, d FROM npg"), new("SELECT count(*) FROM trades") },
})
await using (var r = await batch.ExecuteReaderAsync())
{
    Same(await r.ReadAsync(), true);
    Same((r.GetInt32(0), r.GetString(1), r.GetDouble(2), r.GetFieldValue<DateOnly>(3)),
        (1, "it's", 0.5, new DateOnly(2026, 1, 1)));
    Same(await r.NextResultAsync(), true);
    Same(await r.ReadAsync(), true);
    Same(r.GetInt64(0), 4L);
}
await Run("DROP TABLE npg");

// An error has its SQLSTATE, and the connection goes on.
await Refused("42703", () => Run("SELECT nope FROM trades"));
await using (var cmd = new NpgsqlCommand("SELECT count(*) FROM trades", conn))
    Same((long)(await cmd.ExecuteScalarAsync())!, 4L);

// A transaction: BEGIN goes with the first statement in it. What is written
// is there at once, so a rollback after a write is an error.
await using (var other = await source.OpenConnectionAsync())
{
    await using (var tx = await other.BeginTransactionAsync())
    {
        await using var read = new NpgsqlCommand("SELECT count(*) FROM trades", other, tx);
        Same((long)(await read.ExecuteScalarAsync())!, 4L);
        await using var make = new NpgsqlCommand("CREATE TABLE npgtx (a int)", other, tx);
        await make.ExecuteNonQueryAsync();
        await tx.CommitAsync();
    }
    await Refused("0A000", async () =>
    {
        await using var tx = await other.BeginTransactionAsync();
        await using var write = new NpgsqlCommand("INSERT INTO npgtx VALUES (1)", other, tx);
        Same(await write.ExecuteNonQueryAsync(), 1);
        await tx.RollbackAsync();
    });
    await using var count = new NpgsqlCommand("SELECT count(*) FROM npgtx", other);
    Same((long)(await count.ExecuteScalarAsync())!, 1L);
    await using var drop = new NpgsqlCommand("DROP TABLE npgtx", other);
    await drop.ExecuteNonQueryAsync();
}

// The pool: connections at once.
var counts = await Task.WhenAll(Enumerable.Range(1, 8).Select(async i =>
{
    await using var cmd = source.CreateCommand("SELECT count(*) FROM trades WHERE id <= $1");
    cmd.Parameters.Add(new() { Value = (long)i });
    return (long)(await cmd.ExecuteScalarAsync())!;
}));
Same(string.Join(",", counts), "1,2,3,4,4,4,4,4");
