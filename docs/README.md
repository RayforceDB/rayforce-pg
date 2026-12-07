# rayforce-pg documentation

rayforce-pg answers PostgreSQL clients in front of a
[RayforceDB](https://github.com/RayforceDB/rayforce) server: it reads their
SQL, translates it to Rayfall and sends back what rayforce answers. The
[README](../README.md) at the root lists what there is; these pages explain
it and show examples. They describe version 0.1.2.

Every example here was run against the service, or is taken from a test of
the repository.

| Page | What it is for |
| --- | --- |
| [Getting started](getting-started.md) | building, running a rayforce server and the service, a first session with `psql`; the command line, passwords, TLS, stopping, and the limits of the process |
| [Clients](clients.md) | each tested client with a snippet that works, the setting it needs and why, and what of it is known not to work |
| [SQL](sql.md) | the statements that are translated, each with an example and the Rayfall it becomes; parameters and prepared statements; what is refused |
| [Types](types.md) | how the types of rayforce and of PostgreSQL map onto each other, in text and in binary, and their ranges |
| [Differences from PostgreSQL](differences.md) | where an answer is not the one PostgreSQL gives, each with both answers |
| [Catalog](catalog.md) | `pg_catalog` and `information_schema`: the tables with rows, those always empty, the session functions, `psql`'s backslash commands, pgjdbc's metadata |
| [Errors](errors.md) | how an error is reported: the SQLSTATEs of the translator, of rayforce's errors, of the protocol, and the errors that end a connection |
| [Library](library.md) | using `lib/` without the service: the four modules, what each links against, and a statement translated in a program |
| [Development](development.md) | the layout, the make targets, the test suites and how to add to them, coverage, fuzzing, CI, and how commits are written |

To try it, begin with [Getting started](getting-started.md). To connect a
driver or a tool, go to [Clients](clients.md). When an answer surprises,
look in [Differences from PostgreSQL](differences.md); when a statement is
refused, in [SQL](sql.md#what-is-refused) and [Errors](errors.md).
