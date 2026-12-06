# rayforce-pg

PostgreSQL wire protocol for [RayforceDB](https://github.com/RayforceDB/rayforce).

Work in progress.

## Run

```sh
make rayforce-pg
rayforce --port 127.0.0.1:7701 -u secret        # the rayforce server
build/rayforce-pg -l 5432 7701                  # PostgreSQL clients on 127.0.0.1:5432
psql "host=127.0.0.1 user=me password=secret"
```

Each client gets its own IPC connection to rayforce, opened with the
client's password. SQL is parsed by PostgreSQL's own parser and translated
to Rayfall; what rayforce cannot run is refused with SQLSTATE `0A000`.

## Build

```sh
make test   # unit tests
make e2e    # psql against the service; needs psql
```

Fetches and builds the pinned dependencies into `deps/`: rayforce `v3.5.0` and
libpg_query `17-6.2.5`. Needs a C17 compiler, `make` and `git`. Linux and macOS.

## License

MIT
