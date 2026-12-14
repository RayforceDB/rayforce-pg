// pgjdbc against rayforce-pg: parameters, prepared statements, metadata of
// a result, row counts.
import java.sql.Connection;
import java.sql.DatabaseMetaData;
import java.sql.Date;
import java.sql.DriverManager;
import java.sql.PreparedStatement;
import java.sql.ResultSet;
import java.sql.ResultSetMetaData;
import java.sql.SQLException;
import java.sql.Statement;
import java.sql.Timestamp;
import java.sql.Types;
import java.util.ArrayList;
import java.util.List;
import java.util.Properties;

public class JdbcTest {
  static void same(Object got, Object want) {
    if (!String.valueOf(got).equals(String.valueOf(want)))
      throw new AssertionError("got " + got + ", want " + want);
  }

  static List<String> rows(PreparedStatement ps) throws SQLException {
    List<String> out = new ArrayList<>();
    try (ResultSet rs = ps.executeQuery()) {
      int n = rs.getMetaData().getColumnCount();
      while (rs.next()) {
        StringBuilder row = new StringBuilder();
        for (int i = 1; i <= n; i++)
          row.append(i > 1 ? "|" : "").append(rs.getObject(i));
        out.add(row.toString());
      }
    }
    return out;
  }

  static void run(Connection c) throws SQLException {
    String cols = "SELECT id, sym, qty, px, day, ts, ok, note FROM trades";

    try (Statement st = c.createStatement(); ResultSet rs = st.executeQuery(cols + " ORDER BY id")) {
      ResultSetMetaData md = rs.getMetaData();
      int[] types = {Types.INTEGER, Types.VARCHAR, Types.BIGINT, Types.DOUBLE,
                     Types.DATE, Types.TIMESTAMP, Types.BIT, Types.VARCHAR};
      for (int i = 0; i < types.length; i++)
        same(md.getColumnType(i + 1), types[i]);
      same(md.getColumnName(2), "Sym");
      rs.next();
      same(rs.getInt(1), 1);
      same(rs.getString(2), "AAPL");
      same(rs.getLong(3), 100L);
      same(rs.getDouble(4), 1.5);
      same(rs.getDate(5), Date.valueOf("2026-07-10"));
      same(rs.getTimestamp(6), Timestamp.valueOf("2026-07-10 09:30:00.123456"));
      same(rs.getBoolean(7), true);
      rs.next();
      rs.next();
      rs.getLong(3);
      same(rs.wasNull(), true);
      same(rs.getString(2), null);
    }

    // The same statement run often enough for the driver to prepare it on
    // the server and ask for binary results.
    try (PreparedStatement ps = c.prepareStatement(
             "SELECT id, qty, px, day, ts FROM trades WHERE qty >= ? AND sym = ? ORDER BY id")) {
      for (int i = 0; i < 8; i++) {
        ps.setLong(1, 100);
        ps.setString(2, "AAPL");
        same(rows(ps), List.of("1|100|1.5|2026-07-10|2026-07-10 09:30:00.123456"));
        ps.setInt(1, 500);
        same(rows(ps), List.of());
      }
    }

    try (PreparedStatement ps = c.prepareStatement(
             "SELECT id FROM trades WHERE day = ? AND ts > ? AND ok = ? AND px < ? LIMIT ?")) {
      ps.setDate(1, Date.valueOf("2026-07-11"));
      ps.setTimestamp(2, Timestamp.valueOf("2026-07-10 00:00:00"));
      ps.setBoolean(3, false);
      ps.setDouble(4, 3.5);
      ps.setInt(5, 10);
      same(rows(ps), List.of("2"));
    }

    try (Statement st = c.createStatement()) {
      st.execute("CREATE TABLE jdbc (a int, b text, c float8, d date)");
      try (PreparedStatement ps = c.prepareStatement("INSERT INTO jdbc VALUES (?, ?, ?, ?)")) {
        for (int i = 1; i <= 3; i++) {
          ps.setInt(1, i);
          ps.setString(2, "it's " + i);
          if (i == 2) ps.setNull(3, Types.DOUBLE); else ps.setDouble(3, i / 2.0);
          if (i == 2) ps.setNull(4, Types.DATE); else ps.setDate(4, Date.valueOf("2026-01-0" + i));
          same(ps.executeUpdate(), 1);
        }
      }
      same(st.executeUpdate("UPDATE jdbc SET c = 9 WHERE a > 1"), 2);
      try (PreparedStatement ps = c.prepareStatement("SELECT a, b, c, d FROM jdbc ORDER BY a")) {
        same(rows(ps), List.of("1|it's 1|0.5|2026-01-01", "2|it's 2|9.0|null", "3|it's 3|9.0|2026-01-03"));
      }
      same(st.executeUpdate("DELETE FROM jdbc WHERE b = 'it''s 2'"), 1);
      st.execute("DROP TABLE jdbc");
    }

    // The tables, as the driver's metadata lists them.
    try (ResultSet rs = c.getMetaData().getTables(null, null, "Trades", new String[] {"TABLE"})) {
      rs.next();
      same(rs.getString("TABLE_SCHEM") + "." + rs.getString("TABLE_NAME") + " "
          + rs.getString("TABLE_TYPE"), "public.Trades TABLE");
      same(rs.next(), false);
    }
    try (ResultSet rs = c.getMetaData().getCatalogs()) {
      rs.next();
      same(rs.getString(1), "rayforce");
    }

    DatabaseMetaData md = c.getMetaData();
    same(md.getDatabaseProductName(), "PostgreSQL");
    same(md.getDatabaseMajorVersion(), 17);
    try (ResultSet rs = md.getSchemas()) {
      List<String> got = new ArrayList<>();
      while (rs.next()) {
        got.add(rs.getString("TABLE_SCHEM"));
      }
      same(got, List.of("information_schema", "pg_catalog", "public"));
    }
    try (ResultSet rs = md.getTables(null, "public", "%", null)) {
      List<String> got = new ArrayList<>();
      while (rs.next()) {
        got.add(rs.getString("TABLE_NAME"));
      }
      same(got, List.of("Odd", "Trades"));
    }
    try (ResultSet rs = md.getTables(null, null, "nope%", new String[] {"TABLE", "VIEW"})) {
      same(rs.next(), false);
    }
    try (ResultSet rs = md.getTableTypes()) {
      same(rs.next(), true);
    }
    // rayforce has no keys and no indexes: each list is empty, not an error.
    try (ResultSet rs = md.getPrimaryKeys(null, null, "Trades")) {
      same(rs.next(), false);
    }
    try (ResultSet rs = md.getIndexInfo(null, null, "Trades", false, false)) {
      same(rs.next(), false);
    }
    try (ResultSet rs = md.getImportedKeys(null, null, "Trades")) {
      same(rs.next(), false);
    }
    try (ResultSet rs = md.getExportedKeys(null, null, "Trades")) {
      same(rs.next(), false);
    }
    // The columns of a table, in their order, with the types JDBC maps them to.
    try (ResultSet rs = md.getColumns(null, null, "Trades", null)) {
      StringBuilder got = new StringBuilder();
      while (rs.next()) {
        got.append(rs.getString("COLUMN_NAME")).append(' ').append(rs.getString("TYPE_NAME"))
            .append(' ').append(rs.getInt("DATA_TYPE")).append(' ')
            .append(rs.getInt("ORDINAL_POSITION")).append(' ').append(rs.getString("IS_NULLABLE"))
            .append(", ");
        same(rs.getString("TABLE_SCHEM"), "public");
      }
      same(got.toString(),
          "Sym text 12 1 YES, Qty int8 -5 2 YES, Px float8 8 3 YES, Day date 91 4 YES, "
              + "Ts timestamp 93 5 YES, Ok bool -7 6 YES, Note text 12 7 YES, Id int4 4 8 YES, ");
    }
    try (ResultSet rs = md.getColumns(null, "public", "%", "Q%")) {
      same(rs.next(), true);
      same(rs.getString("COLUMN_NAME"), "Qty");
      same(rs.next(), false);
    }
    // The types there are.
    try (ResultSet rs = md.getTypeInfo()) {
      java.util.Set<String> names = new java.util.TreeSet<>();
      while (rs.next()) {
        names.add(rs.getString("TYPE_NAME"));
      }
      same(names.containsAll(java.util.List.of("bool", "int2", "int4", "int8", "float4",
          "float8", "text", "date", "time", "timestamp", "uuid")), true);
    }

    // An error is an SQLException with its SQLSTATE, and the connection goes on.
    try (Statement st = c.createStatement()) {
      st.executeQuery("SELECT nope FROM trades");
      throw new AssertionError("no error");
    } catch (SQLException e) {
      same(e.getSQLState(), "42703");
    }
    try (PreparedStatement ps = c.prepareStatement("SELECT count(*) FROM trades")) {
      same(rows(ps), List.of("4"));
    }
  }

  public static void main(String[] args) throws Exception {
    String url = "jdbc:postgresql://" + System.getenv("PGHOST") + ":" + System.getenv("PGPORT") + "/"
        + System.getenv("PGDATABASE");
    // Once with the driver's defaults, once preparing and asking for binary
    // from the first execution.
    for (String threshold : new String[] {"5", "-1"}) {
      Properties p = new Properties();
      p.setProperty("user", System.getenv("PGUSER"));
      p.setProperty("prepareThreshold", threshold);
      try (Connection c = DriverManager.getConnection(url, p)) {
        run(c);
        transaction(c);
      }
    }
  }

  // Without autocommit the driver begins a transaction with the first
  // statement. What is written is there at once, so a rollback after a
  // write is an error.
  static void transaction(Connection c) throws SQLException {
    c.setAutoCommit(false);
    try (Statement st = c.createStatement()) {
      try (PreparedStatement ps = c.prepareStatement("SELECT count(*) FROM trades")) {
        same(rows(ps), List.of("4"));
      }
      c.commit();
      st.executeUpdate("CREATE TABLE jdbctx (a int)");
      same(st.executeUpdate("INSERT INTO jdbctx VALUES (1)"), 1);
      c.commit();
      try (PreparedStatement ps = c.prepareStatement("SELECT a FROM jdbctx")) {
        same(rows(ps), List.of("1"));
      }
      c.rollback();
      same(st.executeUpdate("INSERT INTO jdbctx VALUES (2)"), 1);
      try {
        c.rollback();
        throw new AssertionError("no error");
      } catch (SQLException e) {
        same(e.getSQLState(), "0A000");
      }
      try (PreparedStatement ps = c.prepareStatement("SELECT count(*) FROM jdbctx")) {
        same(rows(ps), List.of("2"));
      }
      st.executeUpdate("DROP TABLE jdbctx");
      c.commit();
    }
    c.setAutoCommit(true);
  }
}
