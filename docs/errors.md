# Errors

An error reaches a client as PostgreSQL's ErrorResponse, with three
things in it: a severity, `ERROR` or `FATAL`; a SQLSTATE of five
characters; and a message. There is no detail, hint or position.

```
$ psql -v VERBOSITY=verbose ... -c "SELECT nope FROM trades"
ERROR:  42703: column "nope" does not exist
```

An `ERROR` ends the statement and leaves the connection as it was; a
`FATAL` ends the connection. An error comes from one of three places: the
translator, which refuses a statement before anything is run; rayforce,
which fails while it runs one; and the service, for what is wrong with
the protocol or the connection.

## After an error

Outside a transaction an error leaves nothing behind: the next statement
is run as if the failed one had not been sent. Inside one, after `BEGIN`,
an error fails the transaction: the service reports it as failed, and
every statement is refused with `25P02` until `COMMIT` or `ROLLBACK` ends
it. See [Differences](differences.md#a-transaction-cannot-be-undone).

- In a query of several statements the first error ends the query. The
  statements behind it are not run; those before it stay done.
- In the extended protocol the messages behind a failed one are passed
  over until Sync, as in PostgreSQL.

## Errors of the translator

The translator reads a statement against the tables as they are and
refuses what it cannot translate. Nothing has been run when it does.

| SQLSTATE | Meaning | Example of a message |
| --- | --- | --- |
| `0A000` | the construct is not supported | `a window function is not supported` |
| `42601` | syntax error, in PostgreSQL's parser's own words | `syntax error at or near "SELEC"` |
| `42P01` | no such table | `relation "nope" does not exist` |
| `42703` | no such column | `column "nope" does not exist` |
| `42702` | a name that fits more than one column or table | `column reference "ab" is ambiguous` |
| `42803` | an aggregate where none may be, or a column that is not grouped | `aggregate functions are not allowed here` |
| `42P10` | a place in `ORDER BY` or `GROUP BY` that the select list has not | `ORDER BY position 4 is not in select list` |
| `42804` | the sides of a `UNION ALL` differ in type | `UNION types of column 1 cannot be matched: a cast on one side makes them one` |
| `42P07` | `CREATE TABLE` of a table that is there | `relation "t2" already exists` |
| `42701` | a column named twice in `INSERT` | `column "sym" specified more than once` |
| `3F000` | `CREATE TABLE` in a schema that is not there | `schema "foo" does not exist` |
| `42501` | a change to the catalog | `permission denied for table pg_class` |
| `42P02` | a parameter with no value | `there is no parameter $1` |
| `42704` | a setting that is not known | `unrecognized configuration parameter "nope"` |
| `22P02` | a constant that is not of its type | `invalid input syntax for type integer: "abc"` |
| `22007` | a constant that is no date, time or timestamp | `invalid input syntax for type date: "2024-02-31"` |
| `22003` | a constant out of its type's range | `value "32768" is out of range for type smallint` |
| `54001` | a statement too deep or too long | `an expression nested more than 400 deep is not supported` |
| `54011` | a result or a table too wide | `target lists can have at most 1600 entries` |
| `53200` | out of memory while translating | `out of memory` |

`0A000` is the one to expect most. Its message names what was refused,
in one of these shapes:

```
FOR UPDATE is not supported
function length with these arguments is not supported
operator ~* is not supported
the regular expression "[A-Z]+" is not supported
a constraint or default on column "a" is not supported
timezone cannot be set to anything but UTC
column "Ok" cannot hold a NULL
CopyStmt is not supported
```

The last is the shape for a whole statement that is not translated: it
is named as PostgreSQL's parser names it. [SQL](sql.md#what-is-refused)
lists what is refused.

## Errors of rayforce

When rayforce fails as it runs a statement, its error has a short code
and a message. The message is passed on with the code before it, and the
SQLSTATE is the one nearest the code:

```
=> SELECT abs("Sym") FROM "Trades";
ERROR:  42804: type: abs: expects a numeric argument, got sym
```

| rayforce code | SQLSTATE | PostgreSQL's name for it |
| --- | --- | --- |
| `oom`, `memory`, `reserve` | `53200` | out_of_memory |
| `limit` | `54000` | program_limit_exceeded |
| `type`, `schema` | `42804` | datatype_mismatch |
| `domain`, `value`, `length`, `rank` | `22023` | invalid_parameter_value |
| `range`, `index` | `22003` | numeric_value_out_of_range |
| `arity` | `42883` | undefined_function |
| `name` | `42704` | undefined_object |
| `parse` | `42601` | syntax_error |
| `nyi` | `0A000` | feature_not_supported |
| `cancel` | `57014` | query_canceled |
| `access`, `restricted` | `42501` | insufficient_privilege |
| `io` | `58030` | io_error |
| `corrupt` | `XX001` | data_corrupted |
| any other | `XX000` | internal_error |

The mapping is `rpg_error_sqlstate` in `lib/rpg_types.c`.

The translator checks what it can beforehand, so few statements get as
far as an error of rayforce. One check can only be made there, when the
statement runs: `CREATE TABLE` under a name rayforce holds for something
that is no table. The translated statement raises it itself, and it is
told as PostgreSQL's error and not as rayforce's:

```
=> CREATE TABLE count (a int);
ERROR:  42710: "count" is already a name in rayforce, and not of a table
```

## Errors of the result

After rayforce has answered, the service may still find that the answer
cannot be given to the client:

| SQLSTATE | Message | When |
| --- | --- | --- |
| `0A000` | `column "b" has a type with no PostgreSQL type` | a selected column is of a type PostgreSQL has none for |
| `XX000` | `column "x" is not of the type described` | a value does not fit the type the client was told when the statement was described |
| `XX000` | `the result is not the table expected` | rayforce answered with something else than the table the statement promised |

## Errors of a transaction

| SQLSTATE | Message | When |
| --- | --- | --- |
| `25P02` | `current transaction is aborted, commands ignored until end of transaction block` | a statement other than `COMMIT` or `ROLLBACK`, after an error inside a transaction |
| `25006` | `cannot execute INSERT in a read-only transaction` | a write after `BEGIN READ ONLY` |
| `0A000` | `the transaction is ended, but what it changed is not undone: a statement takes effect when it is run` | `ROLLBACK` after a write, or `COMMIT` of a transaction that failed after one |

## Errors of the extended protocol

| SQLSTATE | Message | When |
| --- | --- | --- |
| `26000` | `prepared statement "s1" does not exist` | Bind, Describe or `DEALLOCATE` of a statement that is not there |
| `42P05` | `prepared statement "s1" already exists` | Parse under a name in use; the unnamed statement is replaced without ado |
| `34000` | `portal "p" does not exist` | Describe or Execute of a portal that is not there, or that a Sync has ended |
| `42601` | `cannot insert multiple commands into a prepared statement` | Parse of more than one statement |
| `42P18` | `could not determine the data type of column "?column?"` | Describe of a statement with a column whose type its text does not tell |
| `08P01` | `bind message supplies 1 parameters, but the prepared statement requires 2` | Bind with the wrong number of values |
| `22P03` | `incorrect binary data format in bind parameter 1` | a binary value that is not of its type |

Close of a statement or a portal that is not there is no error.

A statement is translated when it is bound, so an error of the
translator may come with Bind and not with Parse: a value that is not of
its type (`22P02`), or a table that was dropped after the statement was
prepared (`42P01`).

## Errors that end the connection

Each is sent with the severity `FATAL`, and the connection is closed
behind it.

| SQLSTATE | Message | When |
| --- | --- | --- |
| `28000` | `no user name in the startup packet` | the client named no user |
| `28P01` | `password authentication failed` | rayforce refused the user or the password |
| `08006` | `cannot connect to the rayforce server` | at login, rayforce could not be reached |
| `08006` | `io: ...`, rayforce's own words | in a session, the client's connection to rayforce is gone |
| `53300` | `sorry, too many clients already` | 256 clients are connected, all of them logged in |
| `28000` | `this server takes connections over TLS alone` | the service was started with `-r`, and the client did not ask for TLS |
| `57014` | `canceling statement due to statement timeout; the connection is closed` | rayforce did not answer within the time `-s` gives a statement |
| `57P05` | `terminating connection due to idle-session timeout` | the client sent and took nothing for the time `-i` gives it |
| `54000` | `a message of 300000000 bytes is more than the 268435456 allowed` | a message larger than `-m` allows |
| `53400` | `more than 4096 prepared statements are not kept` | Parse of one more named statement; an `ERROR`, the connection stays |
| `08P01` | `invalid message`, `invalid Parse message` and the like | bytes that are no message of the protocol |
| `08P01` | `a password was expected` | another message came where the password was due |
| `08P01` | `invalid length of a message before login` | a message of more than 10000 bytes from a client that has not logged in |
| `0A000` | `message 'd' is not supported` | a message of a kind that is not served, as those of `COPY` and of a function call |

### 08006: rayforce is gone

Each client has its own connection to rayforce. When a statement fails
with an error of input and output, the service tries that connection
once more. If it is dead, no statement of this client can be answered
again, so the client is told and let go:

```
=> SELECT count(*) FROM trades;
FATAL:  08006: io: connection closed
server closed the connection unexpectedly
```

A client that connects while rayforce is down gets `08006` at login. The
service itself stays up through both, and serves clients again as soon as
rayforce is back; a client need only connect anew. `08006` is
connection_failure, which drivers and pools take as a reason to
reconnect.

### 53300: too many clients

The 257th client is told before it has sent anything, and disconnected.
Room returns as soon as one of the 256 leaves. Where some of the 256 have
yet to log in, the one of them that has waited longest is disconnected
instead, and the newcomer taken.

### Without a message

Some connections are closed with nothing said:

- A client that has not logged in within the time `-t` gives it, 60
  seconds by default; and the one that has waited longest to log in, when
  a 65th such client connects.
- A CancelRequest: it is read and closed, and the statement it names
  runs on.
- Bytes sent in the clear behind a request for TLS, before the
  handshake: they could have been put there by another.
- A TLS handshake that fails, among them one with a client that will
  have TLS 1.1 at most.
