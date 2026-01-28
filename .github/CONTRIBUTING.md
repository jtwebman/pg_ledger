# Contributing to pg_ledger

## Building

Everything runs in Docker. No local PostgreSQL install needed.

```bash
docker compose up -d db
docker compose exec db make -C /src PG_CONFIG=/usr/lib/postgresql/18/bin/pg_config clean all install
```

## Testing

```bash
docker compose exec db bash /src/scripts/run-tests.sh
```

All regression tests must pass before submitting a patch.

## Code style

- C only. This is a PostgreSQL extension.
- Use `make format` to run pgindent before committing. Do not use clang-format.
- Build must compile clean with `-Wall -Werror` and pass cppcheck and clang-tidy:

```bash
docker compose exec db make -C /src PG_CONFIG=/usr/lib/postgresql/18/bin/pg_config format-check
docker compose exec db make -C /src PG_CONFIG=/usr/lib/postgresql/18/bin/pg_config cppcheck
docker compose exec db make -C /src PG_CONFIG=/usr/lib/postgresql/18/bin/pg_config tidy
```

## Submitting changes

Open a pull request on GitHub. Keep commits focused -- one logical change per commit.
Include test coverage for new functionality when possible.

## License

By contributing you agree that your contributions will be licensed under the
PostgreSQL License. See the LICENSE file for details.
