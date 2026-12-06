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

#include "rpg_sql.h"
#include "rpg_types.h"
#include "rpg_wire.h"

#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#define MAX_CLIENTS 256 /* the core serves at most 256 IPC connections */

enum { ST_STARTUP, ST_PASSWORD, ST_READY };

typedef struct {
  int fd; /* -1: free slot */
  int state;
  char *user;
  int64_t ipc; /* connection to rayforce, -1 before login */
  rpg_buf_t in;
  rpg_buf_t out;
  size_t sent;  /* bytes of `out` already written */
  bool closing; /* close once `out` is written */
} client_t;

static client_t clients[MAX_CLIENTS];
static char ray_host[256];
static uint16_t ray_port;

/* ---- Schema ---- */

/* Every global table of the server, as (name, the table cut to no rows). */
static const char SCHEMA_QUERY[] =
    "((fn [e] ((fn [ks] (map (fn [k] (list k (take (at e k) 0))) "
    "(filter ks (map (fn [k] (== (type (at e k)) 'TABLE)) ks)))) (key e))) "
    "(env 0))";

static char *sym_dup(int64_t id) {
  ray_t *s = ray_sym_str(id);
  return s ? strndup(ray_str_ptr(s), ray_str_len(s)) : NULL;
}

static void schema_free(rpg_schema_t *s) {
  for (int i = 0; i < s->ntables; i++) {
    const rpg_table_t *t = &s->tables[i];
    for (int c = 0; c < t->ncols; c++)
      free((char *)t->cols[c].name);
    free((rpg_column_t *)t->cols);
    free((char *)t->name);
  }
  free((rpg_table_t *)s->tables);
  memset(s, 0, sizeof *s);
}

/* Ask rayforce for its tables. An owned error, or NULL with `out` filled. */
static ray_t *schema_fetch(int64_t ipc, rpg_schema_t *out) {
  memset(out, 0, sizeof *out);
  ray_t *q = ray_str(SCHEMA_QUERY, sizeof SCHEMA_QUERY - 1);
  ray_t *r = ray_ipc_send(ipc, q);
  ray_release(q);
  if (RAY_IS_ERR(r))
    return r;
  if (r->type != RAY_LIST) { /* no tables: an empty vector */
    ray_release(r);
    return NULL;
  }

  int n = (int)ray_len(r);
  rpg_table_t *tables = calloc((size_t)n + 1, sizeof *tables);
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
  return NULL;
}

/* ---- Clients ---- */

static void client_close(client_t *c) {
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
  snprintf(msg, sizeof msg, "%s%s%s", ray_err_code(err), text ? ": " : "",
           text ? text : "");
  rpg_put_error(&c->out, "ERROR", "XX000", msg);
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
  rpg_put_param_status(&c->out, "standard_conforming_strings", "on");
  rpg_put_backend_key(&c->out, (int32_t)(c - clients), 0);
  rpg_put_ready(&c->out, 'I');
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
  case RPG_GSSENC_REQUEST:
    rpg_put_u8(&c->out, 'N');
    return;
  case RPG_CANCEL_REQUEST:
    c->closing = true;
    return;
  case RPG_STARTUP:
    break;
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

/* One result table as RowDescription, DataRows and CommandComplete. */
static void put_table(client_t *c, const rpg_sql_t *stmt, ray_t *tbl) {
  int ncols = stmt->ncols;
  if (tbl->type != RAY_TABLE || ray_table_ncols(tbl) != ncols || ncols > INT16_MAX) {
    rpg_put_error(&c->out, "ERROR", "XX000", "the result is not the table expected");
    return;
  }
  for (int i = 0; i < ncols; i++) {
    ray_t *col = ray_table_col_idx(tbl, i);
    if (col == NULL || RAY_IS_ERR(col) || rpg_type_oid(col->type) == 0) {
      char msg[256];
      snprintf(msg, sizeof msg, "column \"%s\" has a type with no PostgreSQL type",
               stmt->names[i]);
      rpg_put_error(&c->out, "ERROR", "0A000", msg);
      if (RAY_IS_ERR(col))
        ray_error_free(col);
      return;
    }
  }

  size_t at = rpg_row_desc_begin(&c->out, (int16_t)ncols);
  for (int i = 0; i < ncols; i++) {
    uint32_t oid = rpg_type_oid(ray_table_col_idx(tbl, i)->type);
    rpg_row_desc_field(&c->out, stmt->names[i], oid, rpg_type_len(oid), -1, 0);
  }
  rpg_msg_end(&c->out, at);

  int64_t nrows = ray_table_nrows(tbl);
  for (int64_t r = 0; r < nrows; r++) {
    at = rpg_data_row_begin(&c->out, (int16_t)ncols);
    for (int i = 0; i < ncols; i++)
      rpg_put_text(&c->out, ray_table_col_idx(tbl, i), r);
    rpg_msg_end(&c->out, at);
  }

  char tag[64];
  snprintf(tag, sizeof tag, "%s %" PRId64, stmt->tag, nrows);
  rpg_put_command_complete(&c->out, tag);
}

/* Evaluate one translated statement and answer it. false: it failed, and
 * the client has been told. */
static bool run(client_t *c, const rpg_sql_t *stmt) {
  ray_t *src = ray_str(stmt->rayfall, strlen(stmt->rayfall));
  ray_t *res = ray_ipc_send(c->ipc, src);
  ray_release(src);
  if (RAY_IS_ERR(res)) {
    put_ray_error(c, res);
    return false;
  }
  if (stmt->kind == RPG_ROWS) {
    put_table(c, stmt, res);
  } else if (stmt->kind == RPG_COUNT) {
    char tag[64];
    snprintf(tag, sizeof tag, "%s %" PRId64, stmt->tag,
             res->type == -RAY_I64 ? res->i64 : 0);
    rpg_put_command_complete(&c->out, tag);
  } else {
    rpg_put_command_complete(&c->out, stmt->tag);
  }
  ray_release(res);
  return true;
}

/* Run the statements of one Query message in turn; the first failure ends
 * it, as in PostgreSQL. */
static void on_query(client_t *c, const char *sql) {
  rpg_schema_t schema = {0};
  bool stale = true, any = false;
  for (;;) {
    if (stale) {
      schema_free(&schema);
      ray_t *err = schema_fetch(c->ipc, &schema);
      if (err != NULL) {
        put_ray_error(c, err);
        break;
      }
    }
    rpg_sql_t stmt;
    bool ok = rpg_sql_translate(sql, &schema, &stmt);
    if (!ok)
      rpg_put_error(&c->out, "ERROR", stmt.sqlstate, stmt.error);
    else if (stmt.rayfall == NULL && !any)
      rpg_put_empty_query(&c->out);
    else if (stmt.rayfall != NULL)
      ok = run(c, &stmt);
    size_t next = stmt.next;
    stale = stmt.ddl;
    any = true;
    rpg_sql_free(&stmt);
    if (!ok || next == 0)
      break;
    sql += next;
  }
  schema_free(&schema);
  rpg_put_ready(&c->out, 'I');
}

static void on_msg(client_t *c, const rpg_msg_t *m) {
  const char *text = rpg_msg_cstr(m);
  if (m->type == 'X') {
    c->closing = true;
  } else if (c->state == ST_PASSWORD && m->type == 'p' && text != NULL) {
    int64_t h = login(c, text);
    if (h < 0)
      login_failed(c, h);
  } else if (c->state == ST_READY && m->type == 'Q' && text != NULL) {
    on_query(c, text);
  } else {
    char msg[64];
    snprintf(msg, sizeof msg, "message '%c' is not supported", m->type);
    fatal(c, "0A000", msg);
  }
}

/* Handle every whole message in the input buffer. */
static void client_process(client_t *c) {
  size_t off = 0;
  while (!c->closing) {
    size_t used = 0;
    int rc;
    if (c->state == ST_STARTUP) {
      rpg_startup_t s;
      rc = rpg_read_startup(c->in.data + off, c->in.len - off, &s, &used);
      if (rc == RPG_OK)
        on_startup(c, &s);
    } else {
      rpg_msg_t m;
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

/* false: the connection is gone. */
static bool client_read(client_t *c) {
  uint8_t chunk[65536];
  ssize_t n = recv(c->fd, chunk, sizeof chunk, 0);
  if (n == 0 || (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR))
    return false;
  if (n > 0) {
    rpg_put_bytes(&c->in, chunk, (size_t)n);
    client_process(c);
  }
  return !c->in.oom && !c->out.oom;
}

/* false: the connection is gone, or done. */
static bool client_write(client_t *c) {
  while (c->sent < c->out.len) {
    ssize_t n = send(c->fd, c->out.data + c->sent, c->out.len - c->sent, 0);
    if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
      return true;
    if (n < 0 && errno != EINTR)
      return false;
    if (n > 0)
      c->sent += (size_t)n;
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
  client_t *c = NULL;
  for (int i = 0; i < MAX_CLIENTS && c == NULL; i++)
    if (clients[i].fd < 0)
      c = &clients[i];
  int on = 1;
  if (c == NULL || fcntl(fd, F_SETFL, O_NONBLOCK) != 0) {
    close(fd);
    return;
  }
  setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &on, sizeof on);
  memset(c, 0, sizeof *c);
  c->fd = fd;
  c->ipc = -1;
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

int main(int argc, char **argv) {
  const char *listen_arg = "127.0.0.1:5432";
  int opt;
  while ((opt = getopt(argc, argv, "l:")) != -1) {
    if (opt != 'l')
      argc = 0;
    else
      listen_arg = optarg;
  }
  char listen_host[256];
  const char *listen_port, *port;
  if (argc - optind != 1 ||
      !split_addr(listen_arg, "127.0.0.1", listen_host, sizeof listen_host,
                  &listen_port) ||
      !split_addr(argv[optind], "127.0.0.1", ray_host, sizeof ray_host, &port)) {
    fprintf(stderr,
            "usage: rayforce-pg [-l [HOST:]PORT] [HOST:]PORT\n"
            "  -l [HOST:]PORT  listen for PostgreSQL clients (default 127.0.0.1:5432)\n"
            "  [HOST:]PORT     the rayforce server (default host 127.0.0.1)\n");
    return 2;
  }
  ray_port = (uint16_t)atoi(port);

  signal(SIGPIPE, SIG_IGN);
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

  for (;;) {
    struct pollfd fds[MAX_CLIENTS + 1] = {{.fd = lfd, .events = POLLIN}};
    for (int i = 0; i < MAX_CLIENTS; i++) {
      fds[i + 1].fd = clients[i].fd; /* a negative fd is skipped */
      fds[i + 1].events =
          (short)(POLLIN | (clients[i].sent < clients[i].out.len ? POLLOUT : 0));
    }
    if (poll(fds, MAX_CLIENTS + 1, -1) < 0) {
      if (errno == EINTR)
        continue;
      perror("rayforce-pg: poll");
      return 1;
    }
    for (int i = 0; i < MAX_CLIENTS; i++) {
      client_t *c = &clients[i];
      if (c->fd < 0 || fds[i + 1].revents == 0)
        continue;
      bool alive = true;
      if (fds[i + 1].revents & POLLIN)
        alive = client_read(c);
      else if (fds[i + 1].revents & (POLLERR | POLLHUP))
        alive = false;
      if (alive)
        alive = client_write(c);
      if (!alive)
        client_close(c);
    }
    if (fds[0].revents & POLLIN)
      accept_client(lfd);
  }
}
