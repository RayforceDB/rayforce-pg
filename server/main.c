/*
 * Copyright (c) 2026 RayforceDB Team
 * All rights reserved.
 *
 * Permission is hereby granted, free of charge, to any person obtaining a
 * copy of this software and associated documentation files (the "Software"), to
 * deal in the Software without restriction, including without limitation the
 * rights to use, copy, modify, merge, publish, distribute, sublicense, and/or
 * sell copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
 * FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS
 * IN THE SOFTWARE.
 */


/*
 * rayforce-pg — serves the PostgreSQL protocol in front of a rayforce
 * server. Each client gets its own IPC connection to rayforce, opened with
 * the client's own credentials; statements are translated to Rayfall and
 * evaluated there.
 *
 * One process, one thread: a statement being evaluated holds every client.
 */

#define _GNU_SOURCE
#define _DARWIN_C_SOURCE

#include "rpg_catalog.h"
#include "rpg_sql.h"
#include "rpg_types.h"
#include "rpg_wire.h"

#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <openssl/err.h>
#include <openssl/ssl.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define RPG_VERSION "0.2.0"
#define MAX_CLIENTS 256 /* the core serves at most 256 IPC connections */
/* Of them, as many may be yet to log in: one more, and the one that has
 * waited longest is let go. Those logged in are not theirs to crowd out. */
#define MAX_WAITING 64
#define MAX_STMTS 4096 /* prepared statements a client may hold */

enum { ST_STARTUP, ST_PASSWORD, ST_READY };

/* A statement given by Parse. */
typedef struct {
  char *name; /* "": the unnamed one */
  char *sql;
  uint32_t *poids; /* the type of each parameter */
  int nparams;
  rpg_sql_t desc;  /* what the statement is, its parameters without values */
  bool described;  /* the client was told the result's types from desc */
  unsigned id;     /* which Parse of this process made it */
} prepared_t;

/* A statement with its parameters bound, ready to run or run in part. */
typedef struct {
  char *name;
  rpg_sql_t stmt;   /* rayfall NULL: the empty query */
  uint32_t *oids;   /* the columns' types as the client knows them; NULL:
                       the result's own */
  int16_t *formats; /* of the result's columns: none, one for all, or each */
  int nformats;
  unsigned of; /* the id of the statement it was bound from */
  bool ran;
  ray_t *res; /* the result, once run */
  int64_t pos; /* rows of it sent */
} portal_t;

typedef struct {
  int fd; /* -1: free slot */
  time_t since; /* when it connected */
  time_t active; /* when a byte last came from it, or went to it */
  SSL *ssl;   /* NULL: the connection is not encrypted */
  short want; /* what TLS waits for, POLLIN or POLLOUT, to go on; 0: nothing */
  int state;
  char *user;
  int64_t ipc; /* connection to rayforce, -1 before login */
  rpg_buf_t in;
  rpg_buf_t out;
  size_t sent;  /* bytes of `out` already written */
  bool closing; /* close once `out` is written */
  prepared_t *stmts;
  int nstmts;
  portal_t *portals;
  int nportals;
  bool skip; /* an extended-protocol message failed: wait for Sync */
  char tx; /* as ReadyForQuery tells it: 'I' in no transaction, 'T' in one,
              'E' in one that failed and waits to be ended */
  bool tx_ro;    /* the transaction is READ ONLY */
  bool tx_wrote; /* a statement of the transaction changed something */
} client_t;

static client_t clients[MAX_CLIENTS];
static char ray_host[256];
static uint16_t ray_port;
static long statement_seconds; /* how long rayforce has to answer; 0: for ever */
static long idle_seconds;      /* how long a client may say and take nothing; 0: for ever */
static long max_msg = RPG_MAX_MSG; /* bytes of the largest message taken after login */
static bool require_tls;

/* Send to rayforce and wait for the answer, no longer than a statement may
 * take. When the time is up rayforce is told to stop, and closes the
 * connection: the error says "timed out". */
static ray_t *ask(int64_t ipc, ray_t *q) {
  return ray_ipc_send_timeout(ipc, q, statement_seconds * 1000);
}

/* ---- Schema ---- */

/* Every global table of the server, as (name, the table cut to no rows). */
static const char SCHEMA_QUERY[] =
    "((fn [e] ((fn [ks] (map (fn [k] (list k (take (at e k) 0))) ks)) "
    "(filter (key e) (== (map type (value e)) 'TABLE)))) (env 0))";

static char *sym_dup(int64_t id) {
  ray_t *s = ray_sym_str(id);
  return s ? strndup(ray_str_ptr(s), ray_str_len(s)) : NULL;
}

static void schema_free(rpg_schema_t *s) {
  for (int i = 0; i < s->ntables; i++) {
    const rpg_table_t *t = &s->tables[i];
    if (t->schema != NULL)
      continue; /* the catalog's own */
    for (int c = 0; c < t->ncols; c++)
      free((char *)t->cols[c].name);
    free((rpg_column_t *)t->cols);
    free((char *)t->name);
  }
  free((rpg_table_t *)s->tables);
  memset(s, 0, sizeof *s);
}

/* Ask rayforce for its tables. An owned error, or NULL with `out` filled:
 * rayforce's tables and then the catalog's. */
static ray_t *schema_fetch(int64_t ipc, rpg_schema_t *out) {
  memset(out, 0, sizeof *out);
  ray_t *q = ray_str(SCHEMA_QUERY, sizeof SCHEMA_QUERY - 1);
  ray_t *r = ask(ipc, q);
  ray_release(q);
  if (RAY_IS_ERR(r))
    return r;
  int n = r->type == RAY_LIST ? (int)ray_len(r) : 0; /* no tables: an empty vector */
  rpg_table_t *tables = calloc((size_t)(n + rpg_catalog_ntables), sizeof *tables);
  bool ok = tables != NULL;
  out->tables = tables;
  for (int i = 0; ok && i < n; i++) {
    ray_t *pair = ray_list_get(r, i);
    ray_t *name = ray_list_get(pair, 0), *tbl = ray_list_get(pair, 1);
    int ncols = (int)ray_table_ncols(tbl);
    rpg_column_t *cols = calloc((size_t)ncols + 1, sizeof *cols);
    tables[i].cols = cols;
    tables[i].name = name ? sym_dup(name->i64) : NULL;
    out->ntables = i + 1;
    ok = cols != NULL && tables[i].name != NULL;
    for (int c = 0; ok && c < ncols; c++) {
      ray_t *col = ray_table_get_col_idx(tbl, c);
      cols[c].name = sym_dup(ray_table_col_name(tbl, c));
      cols[c].type = col ? col->type : 0;
      tables[i].ncols = c + 1;
      ok = cols[c].name != NULL;
    }
  }
  ray_release(r);
  if (!ok) {
    schema_free(out);
    return ray_error("oom", "out of memory reading the schema");
  }
  memcpy(tables + n, rpg_catalog_tables,
         (size_t)rpg_catalog_ntables * sizeof *tables);
  out->ntables = n + rpg_catalog_ntables;
  return NULL;
}

/* Before a statement over the catalog is evaluated: set the catalog's
 * tables, in this process, to describe rayforce's. An owned error, or
 * NULL. */
static ray_t *catalog_set(const rpg_schema_t *schema) {
  rpg_buf_t def = {0};
  rpg_put_bytes(&def, "(do ", 4);
  rpg_catalog_define(schema, &def);
  rpg_put_bytes(&def, "0)", 3);
  ray_t *set = def.oom ? ray_error("oom", "out of memory reading the schema")
                       : ray_eval_str((char *)def.data);
  rpg_buf_free(&def);
  if (RAY_IS_ERR(set))
    return set;
  ray_release(set);
  return NULL;
}

/* Evaluate a translated statement where its tables are: the catalog's
 * here, rayforce's there. */
static void on_alarm(int sig) {
  (void)sig;
  ray_request_interrupt();
}

static ray_t *evaluate(client_t *c, const rpg_sql_t *stmt) {
  if (stmt->catalog) {
    /* run here, where nothing else is while it does: it has as long as
     * rayforce has to answer */
    ray_clear_interrupt();
    alarm((unsigned)statement_seconds);
    ray_t *res = ray_eval_str(stmt->rayfall);
    alarm(0);
    bool late = ray_interrupted();
    ray_clear_interrupt();
    if (late && RAY_IS_ERR(res)) {
      ray_error_free(res);
      return ray_error("limit", "[57014] canceling statement due to statement timeout");
    }
    return res;
  }
  ray_t *src = ray_str(stmt->rayfall, strlen(stmt->rayfall));
  ray_t *res = ask(c->ipc, src);
  ray_release(src);
  return res;
}

/* ---- Clients ---- */

static void stmt_free(prepared_t *st) {
  free(st->name);
  free(st->sql);
  free(st->poids);
  rpg_sql_free(&st->desc);
}

static void portal_free(portal_t *p) {
  free(p->name);
  free(p->oids);
  free(p->formats);
  rpg_sql_free(&p->stmt);
  if (p->res != NULL)
    ray_release(p->res);
}

static void drop_stmt(client_t *c, int i) {
  stmt_free(&c->stmts[i]);
  c->stmts[i] = c->stmts[--c->nstmts];
}

static void drop_portal(client_t *c, int i) {
  portal_free(&c->portals[i]);
  c->portals[i] = c->portals[--c->nportals];
}

static void drop_portals(client_t *c) {
  while (c->nportals > 0)
    drop_portal(c, 0);
}

static SSL_CTX *tls; /* NULL: TLS is not offered */
static long login_seconds = 60; /* a client has this long to log in, as PostgreSQL */

static void client_close(client_t *c) {
  if (c->ssl != NULL) {
    SSL_shutdown(c->ssl); /* says goodbye if it can; the answer is not awaited */
    SSL_free(c->ssl);
  }
  drop_portals(c);
  while (c->nstmts > 0)
    drop_stmt(c, 0);
  free(c->stmts);
  free(c->portals);
  if (c->ipc >= 0)
    ray_ipc_close(c->ipc);
  close(c->fd);
  free(c->user);
  rpg_buf_free(&c->in);
  rpg_buf_free(&c->out);
  c->fd = -1;
}

static void fatal(client_t *c, const char *sqlstate, const char *msg) {
  rpg_put_error(&c->out, "FATAL", sqlstate, msg);
  c->closing = true;
}

/* A rayforce error as an ErrorResponse; frees the error. */
static void put_ray_error(client_t *c, ray_t *err) {
  char msg[512];
  const char *text = ray_err_msg(err);
  /* An error the translation itself raises names its SQLSTATE first, in
   * brackets: it is PostgreSQL's error, and told as one. */
  if (text != NULL && text[0] == '[' && strlen(text) > 8 && text[6] == ']' && text[7] == ' ') {
    char state[6];
    memcpy(state, text + 1, 5);
    state[5] = '\0';
    rpg_put_error(&c->out, "ERROR", state, text + 8);
    ray_error_free(err);
    return;
  }
  if (statement_seconds > 0 && text != NULL && strstr(text, "timed out") != NULL) {
    /* rayforce has closed the connection, and with it this client's
     * session: there is no password here to open another with */
    c->ipc = -1;
    fatal(c, "57014", "canceling statement due to statement timeout; the connection is closed");
    ray_error_free(err);
    return;
  }
  snprintf(msg, sizeof msg, "%s%s%s", ray_err_code(err), text ? ": " : "",
           text ? text : "");
  /* An error of input and output may be the connection to rayforce gone:
   * then no statement of this client can be answered again, and it is let
   * go, to connect anew. */
  bool gone = false;
  if (strcmp(ray_err_code(err), "io") == 0 && c->ipc >= 0) {
    ray_t *q = ray_str("0", 1);
    ray_t *r = ask(c->ipc, q);
    gone = RAY_IS_ERR(r);
    ray_release(q);
    if (gone)
      ray_error_free(r);
    else
      ray_release(r);
  }
  if (gone)
    fatal(c, "08006", msg);
  else
    rpg_put_error(&c->out, "ERROR", rpg_error_sqlstate(ray_err_code(err)), msg);
  ray_error_free(err);
}

/* Open the client's connection to rayforce. Answers what ray_ipc_connect
 * does; on success the client is logged in and told so. */
static int64_t login(client_t *c, const char *password) {
  int64_t h = ray_ipc_connect(ray_host, ray_port, c->user, password, 0);
  if (h < 0)
    return h;
  c->ipc = h;
  c->state = ST_READY;
  rpg_put_auth_ok(&c->out);
  rpg_put_param_status(&c->out, "server_version", "17.0");
  rpg_put_param_status(&c->out, "server_encoding", "UTF8");
  rpg_put_param_status(&c->out, "client_encoding", "UTF8");
  rpg_put_param_status(&c->out, "DateStyle", "ISO, MDY");
  rpg_put_param_status(&c->out, "integer_datetimes", "on");
  rpg_put_param_status(&c->out, "TimeZone", "UTC");
  rpg_put_param_status(&c->out, "standard_conforming_strings", "on");
  rpg_put_backend_key(&c->out, (int32_t)(c - clients), 0);
  c->tx = 'I';
  rpg_put_ready(&c->out, c->tx);
  return h;
}

static void login_failed(client_t *c, int64_t code) {
  if (code == RAY_IPC_ERR_AUTH_FAILED || code == RAY_IPC_ERR_AUTH_NEEDED ||
      code == RAY_IPC_ERR_CREDENTIALS)
    fatal(c, "28P01", "password authentication failed");
  else
    fatal(c, "08006", "cannot connect to the rayforce server");
}

static void on_startup(client_t *c, const rpg_startup_t *s) {
  switch (s->kind) {
  case RPG_SSL_REQUEST:
    if (tls != NULL && c->ssl == NULL) {
      /* The one byte of the answer goes out before the handshake, in the
       * clear; a socket this new takes it at once. */
      if (send(c->fd, "S", 1, 0) != 1 || (c->ssl = SSL_new(tls)) == NULL ||
          SSL_set_fd(c->ssl, c->fd) != 1) {
        c->closing = true;
        return;
      }
      SSL_set_accept_state(c->ssl);
      return;
    }
    /* fall through */
  case RPG_GSSENC_REQUEST:
    rpg_put_u8(&c->out, 'N');
    return;
  case RPG_CANCEL_REQUEST:
    c->closing = true;
    return;
  case RPG_STARTUP:
    break;
  }
  if (require_tls && c->ssl == NULL) {
    fatal(c, "28000", "this server takes connections over TLS alone");
    return;
  }
  const char *user = rpg_startup_param(s, "user");
  if (user == NULL || (c->user = strdup(user)) == NULL) {
    fatal(c, "28000", "no user name in the startup packet");
    return;
  }
  int64_t h = login(c, NULL);
  if (h == RAY_IPC_ERR_AUTH_NEEDED) {
    rpg_put_auth_cleartext(&c->out);
    c->state = ST_PASSWORD;
  } else if (h < 0) {
    login_failed(c, h);
  }
}

static int16_t format_of(const int16_t *formats, int n, int col) {
  return n == 0 ? 0 : n == 1 ? formats[0] : col < n ? formats[col] : 0;
}

/* The PostgreSQL type of column i of a result, 0 for none. Of no rows
 * rayforce has nothing to tell the type of some expressions by, and gives
 * a list of nothing: the type is then the one the statement was found to
 * have. */
static uint32_t col_oid(const rpg_sql_t *stmt, ray_t *tbl, int i) {
  ray_t *col = ray_table_col_idx(tbl, i);
  uint32_t oid = col == NULL || RAY_IS_ERR(col) ? 0 : rpg_type_oid(col->type);
  if (oid == 0 && col != NULL && !RAY_IS_ERR(col) && ray_table_nrows(tbl) == 0)
    oid = rpg_type_oid(stmt->types[i]);
  return oid;
}

/* Whether `tbl` is the result `stmt` promised, of types PostgreSQL has;
 * the client is told when it is not. */
static bool check_table(client_t *c, const rpg_sql_t *stmt, ray_t *tbl) {
  int ncols = stmt->ncols;
  if (tbl->type != RAY_TABLE || ray_table_ncols(tbl) != ncols || ncols > INT16_MAX) {
    rpg_put_error(&c->out, "ERROR", "XX000", "the result is not the table expected");
    return false;
  }
  for (int i = 0; i < ncols; i++) {
    ray_t *col = ray_table_col_idx(tbl, i);
    if (col_oid(stmt, tbl, i) == 0) {
      char msg[256];
      snprintf(msg, sizeof msg, "column \"%s\" has a type with no PostgreSQL type",
               stmt->names[i]);
      rpg_put_error(&c->out, "ERROR", "0A000", msg);
      if (RAY_IS_ERR(col))
        ray_error_free(col);
      return false;
    }
  }
  return true;
}

static void put_row_desc(client_t *c, const rpg_sql_t *stmt, const uint32_t *oids,
                         const int16_t *formats, int nformats) {
  size_t at = rpg_row_desc_begin(&c->out, (int16_t)stmt->ncols);
  for (int i = 0; i < stmt->ncols; i++)
    rpg_row_desc_field(&c->out, stmt->names[i], oids[i], rpg_type_len(oids[i]), -1,
                       format_of(formats, nformats, i));
  rpg_msg_end(&c->out, at);
}

/* The tag of a statement that gave rows: with their number, but SHOW's. */
static void row_tag(char *tag, size_t cap, const char *of, int64_t nrows) {
  if (strcmp(of, "SHOW") == 0)
    snprintf(tag, cap, "%s", of);
  else
    snprintf(tag, cap, "%s %" PRId64, of, nrows);
}

/* Rows from..to-1 of a checked table as DataRows, each column as the type
 * in `oids` (NULL: its own). false, the client told, when a column cannot
 * be given as the type the client was told. */
static bool put_rows(client_t *c, const rpg_sql_t *stmt, ray_t *tbl,
                     const uint32_t *oids, const int16_t *formats, int nformats,
                     int64_t from, int64_t to) {
  int ncols = stmt->ncols;
  for (int64_t r = from; r < to; r++) {
    size_t start = c->out.len;
    size_t at = rpg_data_row_begin(&c->out, (int16_t)ncols);
    for (int i = 0; i < ncols; i++) {
      ray_t *col = ray_table_col_idx(tbl, i);
      uint32_t oid = oids ? oids[i] : rpg_type_oid(col->type);
      if (rpg_put_value(&c->out, col, r, oid, format_of(formats, nformats, i)))
        continue;
      char msg[256];
      snprintf(msg, sizeof msg, "column \"%s\" is not of the type described",
               stmt->names[i]);
      c->out.len = start;
      rpg_put_error(&c->out, "ERROR", "XX000", msg);
      return false;
    }
    rpg_msg_end(&c->out, at);
  }
  return true;
}

/* One result table as RowDescription, DataRows and CommandComplete.
 * false: it cannot be given, and the client has been told. */
static bool put_table(client_t *c, const rpg_sql_t *stmt, ray_t *tbl) {
  if (!check_table(c, stmt, tbl))
    return false;
  uint32_t *oids = malloc(((size_t)stmt->ncols + 1) * sizeof *oids);
  if (oids == NULL) {
    c->out.oom = true;
    return false;
  }
  for (int i = 0; i < stmt->ncols; i++)
    oids[i] = col_oid(stmt, tbl, i);
  put_row_desc(c, stmt, oids, NULL, 0);
  free(oids);
  int64_t nrows = ray_table_nrows(tbl);
  if (!put_rows(c, stmt, tbl, NULL, NULL, 0, 0, nrows))
    return false;
  char tag[64];
  row_tag(tag, sizeof tag, stmt->tag, nrows);
  rpg_put_command_complete(&c->out, tag);
  return true;
}

/* DEALLOCATE: forget the prepared statement named, or all. false, the
 * client told, when there is none of the name. */
static bool deallocate(client_t *c, const rpg_sql_t *stmt) {
  if (stmt->ncols == 0) {
    while (c->nstmts > 0)
      drop_stmt(c, 0);
    return true;
  }
  for (int i = 0; i < c->nstmts; i++) {
    if (strcmp(c->stmts[i].name, stmt->names[0]) != 0)
      continue;
    drop_stmt(c, i);
    return true;
  }
  char msg[256];
  snprintf(msg, sizeof msg, "prepared statement \"%s\" does not exist",
           stmt->names[0]);
  rpg_put_error(&c->out, "ERROR", "26000", msg);
  return false;
}

/* ---- Transactions ----
 *
 * rayforce has none: a statement takes effect when it is run, and nothing
 * undoes it. What is kept here is what the client is told of its
 * transaction, so that one who begins and commits is answered as by
 * PostgreSQL. Reading is the same inside one as outside: as at READ
 * COMMITTED, each statement sees what is there when it runs. Writing is
 * done at once, and so the one promise that cannot be kept is refused
 * aloud: a ROLLBACK after something was changed is an error. */

static bool tx_ends(const rpg_sql_t *stmt) {
  return stmt->kind == RPG_COMMIT || stmt->kind == RPG_ROLLBACK;
}

/* Whether a statement changes what rayforce holds. */
static bool writes(const rpg_sql_t *stmt) {
  return stmt->ddl || strncmp(stmt->tag, "INSERT", 6) == 0 ||
         strncmp(stmt->tag, "UPDATE", 6) == 0 || strncmp(stmt->tag, "DELETE", 6) == 0;
}

/* Why a statement may not be run as the client's transaction stands: the
 * SQLSTATE, with `msg` written; NULL when it may. `stmt` is NULL for a
 * text that could not be translated. */
static const char *tx_refuses(const client_t *c, const rpg_sql_t *stmt, char *msg,
                              size_t cap) {
  if (c->tx == 'E' && (stmt == NULL || (stmt->rayfall != NULL && !tx_ends(stmt)))) {
    snprintf(msg, cap,
             "current transaction is aborted, commands ignored until end of "
             "transaction block");
    return "25P02";
  }
  if (c->tx == 'T' && c->tx_ro && stmt != NULL && stmt->rayfall != NULL && writes(stmt)) {
    snprintf(msg, cap, "cannot execute %.*s in a read-only transaction",
             stmt->ddl ? (int)strlen(stmt->tag) : 6, stmt->tag);
    return "25006";
  }
  return NULL;
}

/* BEGIN, COMMIT or ROLLBACK, with the tag to answer in `tag`. NULL, or the
 * SQLSTATE with `msg` written: the transaction is ended then as well. */
static const char *tx_run(client_t *c, const rpg_sql_t *stmt, char *tag, size_t cap,
                          char *msg, size_t msgcap) {
  snprintf(tag, cap, "%s", stmt->tag);
  if (stmt->kind == RPG_BEGIN) {
    if (c->tx == 'I') { /* one begun inside another goes on as it was */
      c->tx = 'T';
      c->tx_ro = stmt->read_only;
      c->tx_wrote = false;
    }
    return NULL;
  }
  /* A transaction that failed is given up, whichever way it is ended. */
  bool back = stmt->kind == RPG_ROLLBACK || c->tx == 'E';
  bool lost = back && c->tx != 'I' && c->tx_wrote;
  if (back)
    snprintf(tag, cap, "ROLLBACK");
  c->tx = 'I';
  c->tx_wrote = false;
  if (!lost)
    return NULL;
  snprintf(msg, msgcap,
           "the transaction is ended, but what it changed is not undone: "
           "a statement takes effect when it is run");
  return "0A000";
}

/* Evaluate one translated statement and answer it. false: it failed, and
 * the client has been told. */
static bool run(client_t *c, const rpg_sql_t *stmt) {
  if (stmt->kind == RPG_DEALLOCATE) {
    if (!deallocate(c, stmt))
      return false;
    rpg_put_command_complete(&c->out, stmt->tag);
    return true;
  }
  if (stmt->kind == RPG_BEGIN || tx_ends(stmt)) {
    char tag[32], msg[128];
    const char *state = tx_run(c, stmt, tag, sizeof tag, msg, sizeof msg);
    if (state != NULL)
      rpg_put_error(&c->out, "ERROR", state, msg);
    else
      rpg_put_command_complete(&c->out, tag);
    return state == NULL;
  }
  ray_t *res = evaluate(c, stmt);
  if (RAY_IS_ERR(res)) {
    put_ray_error(c, res);
    return false;
  }
  c->tx_wrote = c->tx_wrote || (c->tx == 'T' && writes(stmt));
  bool ok = true;
  if (stmt->kind == RPG_ROWS) {
    ok = put_table(c, stmt, res);
  } else if (stmt->kind == RPG_COUNT) {
    char tag[64];
    snprintf(tag, sizeof tag, "%s %" PRId64, stmt->tag,
             res->type == -RAY_I64 ? res->i64 : 0);
    rpg_put_command_complete(&c->out, tag);
  } else {
    rpg_put_command_complete(&c->out, stmt->tag);
  }
  ray_release(res);
  return ok;
}

/* Run the statements of one Query message in turn; the first failure ends
 * it, as in PostgreSQL. */
static void on_query(client_t *c, const char *sql) {
  rpg_schema_t schema = {0};
  rpg_sql_t stmt;
  rpg_parsed_t *parsed = rpg_sql_parse(sql, &stmt);
  if (parsed == NULL) {
    rpg_put_error(&c->out, "ERROR", stmt.sqlstate, stmt.error);
    rpg_sql_free(&stmt);
  }
  int n = parsed != NULL ? rpg_sql_count(parsed) : 0;
  bool stale = true, failed = parsed == NULL;
  for (int i = 0; parsed != NULL && i < (n > 0 ? n : 1); i++) {
    if (stale) {
      schema_free(&schema);
      ray_t *err = schema_fetch(c->ipc, &schema);
      if (err != NULL) {
        put_ray_error(c, err);
        failed = true;
        break;
      }
    }
    bool ok = rpg_sql_translate_at(parsed, i, &schema, &stmt);
    char why[128];
    const char *state = tx_refuses(c, ok ? &stmt : NULL, why, sizeof why);
    if (state != NULL) {
      rpg_put_error(&c->out, "ERROR", state, why);
      ok = false;
    } else if (!ok)
      rpg_put_error(&c->out, "ERROR", stmt.sqlstate, stmt.error);
    else if (stmt.rayfall == NULL)
      rpg_put_empty_query(&c->out);
    else {
      ray_t *err = stmt.catalog ? catalog_set(&schema) : NULL;
      if (err != NULL)
        put_ray_error(c, err);
      ok = err == NULL && run(c, &stmt);
    }
    stale = stmt.ddl;
    rpg_sql_free(&stmt);
    failed = !ok;
    if (!ok)
      break;
  }
  rpg_sql_parsed_free(parsed);
  schema_free(&schema);
  if (failed && c->tx == 'T')
    c->tx = 'E'; /* until the client ends it */
  if (!c->closing) /* after FATAL nothing follows */
    rpg_put_ready(&c->out, c->tx);
}

/* ---- Extended protocol ---- */

/* An error in an extended-protocol message: the rest are passed over until
 * Sync. */
static void ext_error(client_t *c, const char *sqlstate, const char *fmt, ...) {
  char msg[512];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(msg, sizeof msg, fmt, ap);
  va_end(ap);
  rpg_put_error(&c->out, "ERROR", sqlstate, msg);
  c->skip = true;
}

static int find_stmt(const client_t *c, const char *name) {
  for (int i = 0; i < c->nstmts; i++)
    if (strcmp(c->stmts[i].name, name) == 0)
      return i;
  return -1;
}

static int find_portal(const client_t *c, const char *name) {
  for (int i = 0; i < c->nportals; i++)
    if (strcmp(c->portals[i].name, name) == 0)
      return i;
  return -1;
}

/* Read the schema for an extended-protocol message; false, the client
 * told, when rayforce does not answer. */
static bool ext_schema(client_t *c, rpg_schema_t *schema) {
  ray_t *err = schema_fetch(c->ipc, schema);
  if (err == NULL)
    return true;
  put_ray_error(c, err);
  c->skip = true;
  return false;
}

static void on_parse(client_t *c, const rpg_msg_t *m) {
  rpg_parse_t p;
  rpg_schema_t schema;
  if (!rpg_read_parse(m, &p)) {
    fatal(c, "08P01", "invalid Parse message");
    return;
  }
  int old = find_stmt(c, p.name);
  if (old >= 0 && p.name[0] != '\0') {
    ext_error(c, "42P05", "prepared statement \"%s\" already exists", p.name);
    return;
  }
  if (old >= 0)
    drop_stmt(c, old);
  if (c->nstmts >= MAX_STMTS) {
    ext_error(c, "53400", "more than %d prepared statements are not kept", MAX_STMTS);
    return;
  }
  if (!ext_schema(c, &schema))
    return;

  prepared_t st = {0};
  bool ok = rpg_sql_describe(p.sql, &schema, &st.desc);
  schema_free(&schema);
  char why[128];
  const char *state = c->tx == 'E' ? tx_refuses(c, ok ? &st.desc : NULL, why, sizeof why)
                                   : NULL;
  if (state != NULL)
    ext_error(c, state, "%s", why);
  else if (!ok)
    ext_error(c, st.desc.sqlstate, "%s", st.desc.error);
  else if (st.desc.next != 0)
    ext_error(c, "42601",
              "cannot insert multiple commands into a prepared statement");
  st.nparams = st.desc.nparams > p.nparams ? st.desc.nparams : p.nparams;
  st.name = strdup(p.name);
  st.sql = strdup(p.sql);
  st.poids = calloc((size_t)st.nparams + 1, sizeof *st.poids);
  prepared_t *all = realloc(c->stmts, ((size_t)c->nstmts + 1) * sizeof *all);
  if (all != NULL)
    c->stmts = all;
  if (c->skip || !st.name || !st.sql || !st.poids || !all) {
    if (!c->skip)
      c->out.oom = true;
    stmt_free(&st);
    return;
  }
  for (int i = 0; i < st.nparams; i++) {
    uint32_t given = rpg_parse_oid(&p, i);
    uint32_t told = i < st.desc.nparams ? rpg_type_oid(st.desc.ptypes[i]) : 0;
    st.poids[i] = given ? given : told ? told : RPG_OID_TEXT;
  }
  static unsigned parses;
  st.id = ++parses;
  c->stmts[c->nstmts++] = st;
  rpg_put_parse_complete(&c->out);
}

static void on_bind(client_t *c, const rpg_msg_t *m) {
  rpg_bind_t b;
  if (!rpg_read_bind(m, &b)) {
    fatal(c, "08P01", "invalid Bind message");
    return;
  }
  int si = find_stmt(c, b.stmt);
  if (si < 0) {
    ext_error(c, "26000", "prepared statement \"%s\" does not exist", b.stmt);
    return;
  }
  const prepared_t *st = &c->stmts[si];
  char why[128];
  const char *state = c->tx == 'E' ? tx_refuses(c, &st->desc, why, sizeof why) : NULL;
  if (state != NULL) {
    ext_error(c, state, "%s", why);
    return;
  }
  if (b.nparams != st->nparams) {
    ext_error(c, "08P01",
              "bind message supplies %d parameters, but the prepared statement "
              "requires %d",
              b.nparams, st->nparams);
    return;
  }

  /* The parameters as text, one after another in `texts`. */
  rpg_buf_t texts = {0};
  rpg_param_t *params = calloc((size_t)b.nparams + 1, sizeof *params);
  size_t *at = calloc((size_t)b.nparams + 1, sizeof *at);
  bool ok = params != NULL && at != NULL;
  for (int i = 0; ok && i < b.nparams; i++) {
    const uint8_t *data;
    size_t len;
    int16_t format = rpg_bind_param(&b, i, &data, &len);
    params[i].type = rpg_oid_type(st->poids[i]);
    at[i] = SIZE_MAX;
    if (data == NULL)
      continue;
    at[i] = texts.len;
    if (format == 0) {
      rpg_put_bytes(&texts, data, len);
    } else if (!rpg_binary_text(st->poids[i], data, len, &texts)) {
      ext_error(c, "22P03", "incorrect binary data format in bind parameter %d",
                i + 1);
      ok = false;
    }
    rpg_put_u8(&texts, 0);
  }
  for (int i = 0; ok && i < b.nparams; i++)
    params[i].text = at[i] == SIZE_MAX ? NULL : (const char *)texts.data + at[i];

  portal_t po = {0};
  rpg_schema_t schema = {0};
  char *sql = NULL;
  if (ok && !texts.oom) {
    sql = rpg_sql_bind(st->sql, params, b.nparams, &po.stmt);
    if (sql == NULL)
      ext_error(c, po.stmt.sqlstate, "%s", po.stmt.error);
    else if (ext_schema(c, &schema)) {
      rpg_sql_free(&po.stmt);
      ray_t *err = NULL;
      if (!rpg_sql_translate(sql, &schema, &po.stmt))
        ext_error(c, po.stmt.sqlstate, "%s", po.stmt.error);
      else if (po.stmt.catalog && (err = catalog_set(&schema)) != NULL) {
        put_ray_error(c, err);
        c->skip = true;
      }
      schema_free(&schema);
    }
  }
  free(sql);
  free(params);
  free(at);
  bool oom = texts.oom || params == NULL || at == NULL;
  rpg_buf_free(&texts);

  int ncols = po.stmt.ncols;
  po.name = strdup(b.portal);
  po.of = st->id;
  po.nformats = b.nresults;
  po.formats = calloc((size_t)b.nresults + 1, sizeof *po.formats);
  if (st->described && !c->skip)
    po.oids = calloc((size_t)ncols + 1, sizeof *po.oids);
  int old = find_portal(c, b.portal);
  if (old >= 0)
    drop_portal(c, old);
  portal_t *all = realloc(c->portals, ((size_t)c->nportals + 1) * sizeof *all);
  if (all != NULL)
    c->portals = all;
  oom = oom || !po.name || !po.formats || !all || (st->described && !c->skip && !po.oids);
  if (c->skip || oom) {
    if (oom && !c->skip)
      c->out.oom = true;
    portal_free(&po);
    return;
  }
  for (int i = 0; i < b.nresults; i++)
    po.formats[i] = rpg_bind_result_format(&b, i);
  for (int i = 0; po.oids != NULL && i < ncols; i++)
    po.oids[i] = st->desc.kind == RPG_ROWS && i < st->desc.ncols
                     ? rpg_type_oid(st->desc.types[i])
                     : 0;
  c->portals[c->nportals++] = po;
  rpg_put_bind_complete(&c->out);
}

/* Run a portal's statement, once. false: it failed, and the client has
 * been told. */
static bool portal_run(client_t *c, portal_t *p) {
  if (p->ran)
    return true;
  if (p->stmt.kind == RPG_DEALLOCATE) {
    /* dropping a statement leaves the portals as they are */
    p->ran = deallocate(c, &p->stmt);
    c->skip = !p->ran;
    return p->ran;
  }
  char why[128];
  const char *state = tx_refuses(c, &p->stmt, why, sizeof why);
  if (state == NULL && (p->stmt.kind == RPG_BEGIN || tx_ends(&p->stmt))) {
    /* the tag is the portal's to answer with: COMMIT of a transaction that
     * failed is answered ROLLBACK */
    char tag[sizeof p->stmt.tag];
    state = tx_run(c, &p->stmt, tag, sizeof tag, why, sizeof why);
    memcpy(p->stmt.tag, tag, sizeof tag);
    p->ran = state == NULL;
  }
  if (state != NULL) {
    ext_error(c, state, "%s", why);
    return false;
  }
  if (p->ran)
    return true;
  ray_t *res = evaluate(c, &p->stmt);
  if (RAY_IS_ERR(res)) {
    put_ray_error(c, res);
    c->skip = true;
    return false;
  }
  c->tx_wrote = c->tx_wrote || (c->tx == 'T' && writes(&p->stmt));
  if (p->stmt.kind == RPG_ROWS && !check_table(c, &p->stmt, res)) {
    ray_release(res);
    c->skip = true;
    return false;
  }
  p->res = res;
  p->ran = true;
  return true;
}

static void on_describe(client_t *c, const rpg_msg_t *m) {
  rpg_target_t t;
  if (!rpg_read_target(m, &t)) {
    fatal(c, "08P01", "invalid Describe message");
    return;
  }
  if (t.kind == 'S') {
    int i = find_stmt(c, t.name);
    if (i < 0) {
      ext_error(c, "26000", "prepared statement \"%s\" does not exist", t.name);
      return;
    }
    prepared_t *st = &c->stmts[i];
    const rpg_sql_t *d = &st->desc;
    bool rows = d->rayfall != NULL && d->kind == RPG_ROWS;
    uint32_t *oids = calloc((size_t)d->ncols + 1, sizeof *oids);
    if (oids == NULL) {
      c->out.oom = true;
      return;
    }
    for (int k = 0; rows && k < d->ncols; k++) {
      oids[k] = rpg_type_oid(d->types[k]);
      if (oids[k] == 0) {
        ext_error(c, "42P18", "could not determine the data type of column \"%s\"",
                  d->names[k]);
        free(oids);
        return;
      }
    }
    rpg_put_param_desc(&c->out, st->poids, st->nparams);
    if (rows)
      put_row_desc(c, d, oids, NULL, 0);
    else
      rpg_put_no_data(&c->out);
    st->described = true;
    /* A portal bound before this, and not yet begun, gives its rows as
     * the types told now. */
    for (int k = 0; rows && k < c->nportals; k++) {
      portal_t *p = &c->portals[k];
      if (p->of != st->id || p->oids != NULL || p->pos != 0)
        continue;
      p->oids = calloc((size_t)d->ncols + 1, sizeof *p->oids);
      if (p->oids == NULL)
        c->out.oom = true;
      else
        memcpy(p->oids, oids, (size_t)d->ncols * sizeof *oids);
    }
    free(oids);
    return;
  }

  int i = find_portal(c, t.name);
  if (i < 0) {
    ext_error(c, "34000", "portal \"%s\" does not exist", t.name);
    return;
  }
  portal_t *p = &c->portals[i];
  if (p->stmt.rayfall == NULL || p->stmt.kind != RPG_ROWS) {
    rpg_put_no_data(&c->out);
    return;
  }
  /* A statement that only reads is run now, and the client told the
   * result's own types, whatever the statement was described as. One that
   * writes waits for Execute, and is described as it was translated. */
  bool writes = strchr("IUD", p->stmt.tag[0]) != NULL;
  if (!writes && !portal_run(c, p))
    return;
  uint32_t *oids = realloc(p->oids, ((size_t)p->stmt.ncols + 1) * sizeof *oids);
  if (oids == NULL) {
    c->out.oom = true;
    return;
  }
  p->oids = oids;
  for (int k = 0; k < p->stmt.ncols; k++) {
    oids[k] = p->ran ? col_oid(&p->stmt, p->res, k) : rpg_type_oid(p->stmt.types[k]);
    if (oids[k] == 0) {
      ext_error(c, "42P18", "could not determine the data type of column \"%s\"",
                p->stmt.names[k]);
      return;
    }
  }
  oids[p->stmt.ncols] = 0;
  put_row_desc(c, &p->stmt, oids, p->formats, p->nformats);
}

static void on_execute(client_t *c, const rpg_msg_t *m) {
  rpg_execute_t e;
  if (!rpg_read_execute(m, &e)) {
    fatal(c, "08P01", "invalid Execute message");
    return;
  }
  int i = find_portal(c, e.portal);
  if (i < 0) {
    ext_error(c, "34000", "portal \"%s\" does not exist", e.portal);
    return;
  }
  portal_t *p = &c->portals[i];
  if (p->stmt.rayfall == NULL) {
    rpg_put_empty_query(&c->out);
    return;
  }
  if (!portal_run(c, p))
    return;

  char tag[64];
  if (p->stmt.kind == RPG_ROWS) {
    int64_t nrows = ray_table_nrows(p->res);
    int64_t to = e.max_rows > 0 && nrows - p->pos > e.max_rows ? p->pos + e.max_rows
                                                               : nrows;
    if (!put_rows(c, &p->stmt, p->res, p->oids, p->formats, p->nformats, p->pos, to)) {
      c->skip = true;
      return;
    }
    int64_t sent = to - p->pos;
    p->pos = to;
    if (to < nrows) {
      rpg_put_portal_suspended(&c->out);
      return;
    }
    row_tag(tag, sizeof tag, p->stmt.tag, sent); /* as PostgreSQL */
  } else if (p->stmt.kind == RPG_COUNT && p->res != NULL) {
    snprintf(tag, sizeof tag, "%s %" PRId64, p->stmt.tag,
             p->res->type == -RAY_I64 ? p->res->i64 : 0);
  } else {
    snprintf(tag, sizeof tag, "%s", p->stmt.tag);
  }
  rpg_put_command_complete(&c->out, tag);
}

static void on_close(client_t *c, const rpg_msg_t *m) {
  rpg_target_t t;
  if (!rpg_read_target(m, &t)) {
    fatal(c, "08P01", "invalid Close message");
    return;
  }
  int i = t.kind == 'S' ? find_stmt(c, t.name) : find_portal(c, t.name);
  if (i >= 0 && t.kind == 'S')
    drop_stmt(c, i);
  else if (i >= 0)
    drop_portal(c, i);
  rpg_put_close_complete(&c->out);
}

/* Each Sync ends the portals, in a transaction as outside one: a portal
 * is not kept from one Sync to the next. An error since the last Sync
 * fails the transaction it was in. */
static void on_sync(client_t *c) {
  if (c->skip && c->tx == 'T')
    c->tx = 'E';
  c->skip = false;
  drop_portals(c);
  if (!c->closing)
    rpg_put_ready(&c->out, c->tx);
}

static void on_msg(client_t *c, const rpg_msg_t *m) {
  const char *text = rpg_msg_cstr(m);
  if (m->type == 'X') {
    c->closing = true;
  } else if (c->state == ST_READY && m->type == 'S') {
    on_sync(c);
  } else if (c->state == ST_READY && m->type != '\0' &&
             strchr("PBDECH", m->type) != NULL) {
    if (c->skip || m->type == 'H')
      return;
    if (m->type == 'P')
      on_parse(c, m);
    else if (m->type == 'B')
      on_bind(c, m);
    else if (m->type == 'D')
      on_describe(c, m);
    else if (m->type == 'E')
      on_execute(c, m);
    else
      on_close(c, m);
  } else if (c->state == ST_PASSWORD && m->type == 'p' && text != NULL) {
    int64_t h = login(c, text);
    if (h < 0)
      login_failed(c, h);
  } else if (c->state == ST_READY && m->type == 'Q' && text != NULL) {
    if (c->skip)
      return; /* as any other message is, until Sync */
    drop_portals(c);
    on_query(c, text);
  } else if (c->state == ST_PASSWORD) {
    fatal(c, "08P01", "a password was expected");
  } else {
    char msg[64];
    snprintf(msg, sizeof msg, "message '%c' is not supported", m->type);
    fatal(c, "0A000", msg);
  }
}

/* Handle every whole message in the input buffer. */
/* A client with this much unsent is read no further until it has taken
 * it: one that asks and does not listen would have the answers kept for
 * it without end. */
#define HELD_BYTES ((size_t)1 << 20)

static bool held(const client_t *c) {
  return c->out.len - c->sent > HELD_BYTES;
}

static void client_process(client_t *c) {
  size_t off = 0;
  while (!c->closing && !held(c)) {
    size_t used = 0;
    int rc;
    if (c->state == ST_STARTUP) {
      rpg_startup_t s;
      rc = rpg_read_startup(c->in.data + off, c->in.len - off, &s, &used);
      if (rc == RPG_OK) {
        bool plain = c->ssl == NULL;
        on_startup(c, &s);
        /* Bytes sent in the clear behind the request for TLS are not the
         * client's: someone in between put them there. */
        if (plain && c->ssl != NULL && off + used != c->in.len)
          c->closing = true;
      }
    } else {
      rpg_msg_t m;
      /* Until it has logged in a client has a password to send, no more. */
      const uint8_t *at = c->in.data + off;
      uint32_t size = c->in.len - off >= 5 ? ((uint32_t)at[1] << 24) | ((uint32_t)at[2] << 16) |
                                                 ((uint32_t)at[3] << 8) | at[4]
                                           : 0;
      if (c->state != ST_READY && size > RPG_MAX_STARTUP) {
        fatal(c, "08P01", "invalid length of a message before login");
        break;
      }
      /* refused by what it says its length is, before the rest of it comes */
      if (size > (uint32_t)max_msg) {
        char text[96];
        snprintf(text, sizeof text, "a message of %" PRIu32 " bytes is more than the %ld allowed",
                 size, max_msg);
        fatal(c, "54000", text);
        break;
      }
      rc = rpg_read_msg(c->in.data + off, c->in.len - off, &m, &used);
      if (rc == RPG_OK)
        on_msg(c, &m);
    }
    if (rc == RPG_INVALID)
      fatal(c, "08P01", "invalid message");
    if (rc != RPG_OK)
      break;
    off += used;
  }
  memmove(c->in.data, c->in.data + off, c->in.len - off);
  c->in.len -= off;
}

/* recv and send, through TLS when the connection has it. TLS that must
 * wait says so in c->want and fails with EAGAIN. */
static ssize_t tls_result(client_t *c, int n) {
  if (n > 0)
    return n;
  switch (SSL_get_error(c->ssl, n)) {
  case SSL_ERROR_WANT_READ:
    c->want = POLLIN;
    errno = EAGAIN;
    return -1;
  case SSL_ERROR_WANT_WRITE:
    c->want = POLLOUT;
    errno = EAGAIN;
    return -1;
  case SSL_ERROR_ZERO_RETURN:
    return 0;
  default:
    ERR_clear_error();
    errno = ECONNRESET;
    return -1;
  }
}

static ssize_t client_recv(client_t *c, uint8_t *buf, size_t cap) {
  if (c->ssl == NULL)
    return recv(c->fd, buf, cap, 0);
  return tls_result(c, SSL_read(c->ssl, buf, (int)cap));
}

static ssize_t client_send(client_t *c, const uint8_t *buf, size_t len) {
  if (c->ssl == NULL)
    return send(c->fd, buf, len, 0);
  return tls_result(c, SSL_write(c->ssl, buf, len > INT32_MAX ? INT32_MAX : (int)len));
}

/* false: the connection is gone. */
static bool client_read(client_t *c) {
  uint8_t chunk[65536];
  ssize_t n;
  int turns = 0;
  c->want = 0;
  /* TLS holds what it has decrypted where poll cannot see it: take it, but
   * no more in one turn than leaves the others theirs; the loop comes back
   * for what is left. */
  do {
    n = client_recv(c, chunk, sizeof chunk);
    if (n == 0 ||
        (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR))
      return false;
    if (n > 0) {
      c->active = time(NULL);
      rpg_put_bytes(&c->in, chunk, (size_t)n);
      client_process(c);
    }
  } while (n > 0 && c->ssl != NULL && !c->closing && !held(c) && ++turns < 16);
  return !c->in.oom && !c->out.oom;
}

/* false: the connection is gone, or done. */
static bool client_write(client_t *c) {
  while (c->sent < c->out.len) {
    ssize_t n = client_send(c, c->out.data + c->sent, c->out.len - c->sent);
    if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
      /* what it has taken is kept no longer */
      if (c->sent >= HELD_BYTES) {
        memmove(c->out.data, c->out.data + c->sent, c->out.len - c->sent);
        c->out.len -= c->sent;
        c->sent = 0;
      }
      return true;
    }
    if (n < 0 && errno != EINTR)
      return false;
    if (n > 0) {
      c->sent += (size_t)n;
      c->active = time(NULL);
    }
  }
  c->out.len = c->sent = 0;
  return !c->closing;
}

/* ---- Listener ---- */

static int listen_at(const char *host, const char *port) {
  struct addrinfo hints = {.ai_socktype = SOCK_STREAM, .ai_flags = AI_PASSIVE};
  struct addrinfo *res = NULL;
  if (getaddrinfo(host, port, &hints, &res) != 0)
    return -1;
  int fd = -1;
  for (struct addrinfo *a = res; a != NULL && fd < 0; a = a->ai_next) {
    fd = socket(a->ai_family, a->ai_socktype, a->ai_protocol);
    if (fd < 0)
      continue;
    int on = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);
    if (bind(fd, a->ai_addr, a->ai_addrlen) != 0 || listen(fd, 64) != 0 ||
        fcntl(fd, F_SETFL, O_NONBLOCK) != 0) {
      close(fd);
      fd = -1;
    }
  }
  freeaddrinfo(res);
  return fd;
}

static void accept_client(int lfd) {
  int fd = accept(lfd, NULL, NULL);
  if (fd < 0)
    return;
  client_t *c = NULL, *waited = NULL;
  int waiting = 0;
  for (int i = 0; i < MAX_CLIENTS; i++) {
    if (clients[i].fd < 0) {
      c = c ? c : &clients[i];
    } else if (clients[i].state != ST_READY) {
      waiting++;
      if (waited == NULL || clients[i].since < waited->since)
        waited = &clients[i];
    }
  }
  /* Too many are yet to log in, or there is no room: the one of them that
   * has waited longest gives its place up. */
  if (waited != NULL && (c == NULL || waiting >= MAX_WAITING)) {
    client_close(waited);
    c = c ? c : waited;
  }
  int on = 1;
  if (c == NULL || fcntl(fd, F_SETFL, O_NONBLOCK) != 0) {
    rpg_buf_t b = {0};
    if (c == NULL)
      rpg_put_error(&b, "FATAL", "53300", "sorry, too many clients already");
    if (b.len > 0 && !b.oom)
      (void)send(fd, b.data, b.len, 0); /* told, if it can be */
    rpg_buf_free(&b);
    close(fd);
    return;
  }
  setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &on, sizeof on);
  setsockopt(fd, SOL_SOCKET, SO_KEEPALIVE, &on, sizeof on); /* a client that is gone is found out */
  memset(c, 0, sizeof *c);
  c->fd = fd;
  c->ipc = -1;
  c->since = c->active = time(NULL);
}

/* "HOST:PORT" or "PORT" into host (default given) and port. */
static bool split_addr(const char *arg, const char *default_host, char *host,
                       size_t cap, const char **port) {
  const char *colon = strrchr(arg, ':');
  size_t n = colon ? (size_t)(colon - arg) : strlen(default_host);
  if (n == 0 || n >= cap)
    return false;
  memcpy(host, colon ? arg : default_host, n);
  host[n] = '\0';
  *port = colon ? colon + 1 : arg;
  char *end;
  long v = strtol(*port, &end, 10);
  return **port != '\0' && *end == '\0' && v >= 1 && v <= 65535;
}

static volatile sig_atomic_t stopping; /* asked to end: SIGTERM, SIGINT */

static void on_stop(int sig) {
  (void)sig;
  stopping = 1;
}

int main(int argc, char **argv) {
  const char *listen_arg = "127.0.0.1:5432";
  const char *cert = NULL, *key = NULL;
  char *end;
  int opt;
  long megabytes;
  while ((opt = getopt(argc, argv, "l:c:k:t:s:i:m:rV")) != -1) {
    if (opt == 'V') {
      puts("rayforce-pg " RPG_VERSION);
      return 0;
    } else if (opt == 'l')
      listen_arg = optarg;
    else if (opt == 'c')
      cert = optarg;
    else if (opt == 'k')
      key = optarg;
    else if (opt == 't' && (login_seconds = strtol(optarg, &end, 10)) > 0 && *end == '\0')
      ;
    else if (opt == 's' && (statement_seconds = strtol(optarg, &end, 10)) >= 0 &&
             statement_seconds <= 2000000 && *optarg != '\0' && *end == '\0')
      ;
    else if (opt == 'i' && (idle_seconds = strtol(optarg, &end, 10)) >= 0 && *optarg != '\0' &&
             *end == '\0')
      ;
    else if (opt == 'm' && (megabytes = strtol(optarg, &end, 10)) >= 1 && megabytes <= 256 &&
             *end == '\0')
      max_msg = megabytes * 1024 * 1024;
    else if (opt == 'r')
      require_tls = true;
    else
      argc = 0;
  }
  char listen_host[256];
  const char *listen_port, *port;
  if (argc - optind != 1 || (cert == NULL) != (key == NULL) || (require_tls && cert == NULL) ||
      !split_addr(listen_arg, "127.0.0.1", listen_host, sizeof listen_host,
                  &listen_port) ||
      !split_addr(argv[optind], "127.0.0.1", ray_host, sizeof ray_host, &port)) {
    fprintf(stderr,
            "usage: rayforce-pg [-l [HOST:]PORT] [-c CERT -k KEY [-r]] [-t SECONDS] [-s SECONDS]\n"
            "                   [-i SECONDS] [-m MEGABYTES] [HOST:]PORT\n"
            "       rayforce-pg -V\n"
            "  -l [HOST:]PORT  listen for PostgreSQL clients (default 127.0.0.1:5432)\n"
            "  -c CERT -k KEY  offer TLS with this certificate chain and key (PEM)\n"
            "  -r              refuse a client that does not use TLS\n"
            "  -t SECONDS      how long a client has to log in (default 60)\n"
            "  -s SECONDS      how long a statement may take (default 0: any time)\n"
            "  -i SECONDS      how long a client may be idle (default 0: any time)\n"
            "  -m MEGABYTES    the largest message taken from a client (default 256, the most)\n"
            "  [HOST:]PORT     the rayforce server (default host 127.0.0.1)\n"
            "  -V              tell the version\n");
    return 2;
  }
  ray_port = (uint16_t)atoi(port);

  if (cert != NULL) {
    tls = SSL_CTX_new(TLS_server_method());
    if (tls == NULL || SSL_CTX_set_min_proto_version(tls, TLS1_2_VERSION) != 1 ||
        SSL_CTX_use_certificate_chain_file(tls, cert) != 1 ||
        SSL_CTX_use_PrivateKey_file(tls, key, SSL_FILETYPE_PEM) != 1 ||
        SSL_CTX_check_private_key(tls) != 1) {
      fprintf(stderr, "rayforce-pg: cannot use the certificate %s with the key %s\n",
              cert, key);
      return 1;
    }
    /* `out` may grow, and so move, between two tries at one write. */
    SSL_CTX_set_mode(tls, SSL_MODE_ENABLE_PARTIAL_WRITE |
                              SSL_MODE_ACCEPT_MOVING_WRITE_BUFFER);
  }

  signal(SIGPIPE, SIG_IGN);
  signal(SIGTERM, on_stop);
  signal(SIGINT, on_stop);
  signal(SIGALRM, on_alarm);
  char *rt_argv[] = {argv[0], "-c", "1", NULL};
  ray_runtime_t *rt = ray_runtime_create(3, rt_argv);
  ray_poll_t *rpoll = ray_poll_create();
  if (rt == NULL || rpoll == NULL) {
    fprintf(stderr, "rayforce-pg: cannot start the rayforce runtime\n");
    return 1;
  }
  ray_runtime_set_poll(rpoll);

  int lfd = listen_at(listen_host, listen_port);
  if (lfd < 0) {
    fprintf(stderr, "rayforce-pg: cannot listen on %s\n", listen_arg);
    return 1;
  }
  for (int i = 0; i < MAX_CLIENTS; i++)
    clients[i].fd = -1;

  while (!stopping) {
    struct pollfd fds[MAX_CLIENTS + 1] = {{.fd = lfd, .events = POLLIN}};
    for (int i = 0; i < MAX_CLIENTS; i++) {
      fds[i + 1].fd = clients[i].fd; /* a negative fd is skipped */
      fds[i + 1].events =
          clients[i].want != 0
              ? clients[i].want
              : (short)((clients[i].closing || held(&clients[i]) ? 0 : POLLIN) |
                        (clients[i].sent < clients[i].out.len ? POLLOUT : 0));
    }
    /* While a client has yet to log in, or may be idle only so long, wake
     * to see whether its time is up. */
    bool waiting = false;
    for (int i = 0; i < MAX_CLIENTS && !waiting; i++)
      waiting = clients[i].fd >= 0 && (clients[i].state != ST_READY || idle_seconds > 0);
    /* What TLS has decrypted and a turn left unread is not seen by poll. */
    bool unread[MAX_CLIENTS], any_unread = false;
    for (int i = 0; i < MAX_CLIENTS; i++) {
      const client_t *c = &clients[i];
      unread[i] = c->fd >= 0 && c->ssl != NULL && c->state != ST_STARTUP && !c->closing &&
                  !held(c) && SSL_pending(c->ssl) > 0;
      any_unread = any_unread || unread[i];
    }
    if (poll(fds, MAX_CLIENTS + 1, any_unread ? 0 : waiting ? 1000 : -1) < 0) {
      if (errno == EINTR)
        continue;
      perror("rayforce-pg: poll");
      return 1;
    }
    for (int i = 0; i < MAX_CLIENTS; i++)
      if (unread[i])
        fds[i + 1].revents |= POLLIN;
    /* Who has waited too long is judged by the time before the others are
     * served: what a client sent while one of them was is yet to be read. */
    time_t now = time(NULL);
    for (int i = 0; i < MAX_CLIENTS; i++) {
      client_t *c = &clients[i];
      if (c->fd < 0 || fds[i + 1].revents == 0)
        continue;
      bool alive = true, was_held = held(c);
      /* under TLS a read may be what waited for the socket to take bytes */
      if (!was_held && !c->closing &&
          (fds[i + 1].revents & (POLLIN | (c->ssl != NULL ? POLLOUT : 0))))
        alive = client_read(c);
      else if (fds[i + 1].revents & (POLLERR | POLLHUP))
        alive = false;
      if (alive)
        alive = client_write(c);
      /* It has taken what was held: on with what it sent meanwhile, which
       * is here or, under TLS, where poll does not see it. */
      for (int turns = 0; alive && !c->closing && !held(c); turns++) {
        size_t before = c->in.len;
        if (before > 0)
          client_process(c);
        bool more = c->in.len != before;
        if (turns < 4 && c->ssl != NULL && c->state != ST_STARTUP && SSL_pending(c->ssl) > 0) {
          alive = client_read(c);
          more = true;
        }
        if (!more)
          break;
        alive = alive && client_write(c);
      }
      if (!alive)
        client_close(c);
    }
    for (int i = 0; i < MAX_CLIENTS; i++)
      if (clients[i].fd >= 0 && clients[i].state != ST_READY &&
          now - clients[i].since > login_seconds)
        client_close(&clients[i]);
    for (int i = 0; idle_seconds > 0 && i < MAX_CLIENTS; i++) {
      client_t *c = &clients[i];
      if (c->fd < 0 || c->state != ST_READY || now - c->active <= idle_seconds)
        continue;
      /* told, if it will take it: one that reads nothing is why it is here */
      fatal(c, "57P05", "terminating connection due to idle-session timeout");
      (void)client_write(c);
      client_close(c);
    }
    if (fds[0].revents & POLLIN)
      accept_client(lfd);
  }
  for (int i = 0; i < MAX_CLIENTS; i++)
    if (clients[i].fd >= 0)
      client_close(&clients[i]);
  close(lfd);
  return 0;
}
