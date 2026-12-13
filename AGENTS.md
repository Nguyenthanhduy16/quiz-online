# Repository Guidelines

## Project Structure

Quiz Online is an IT4062 project for a Linux C11 client and server that communicate over TCP. M0 (transport) and M1 (accounts and sessions) are implemented. Start with [README.md](README.md) for the document index and [DE_BAI.md](DE_BAI.md) for the 20-point grading rubric. Follow the milestones in [the implementation plan](docs/05-KE_HOACH.md); M2 is next.

The server, CLI, and shared line-buffer code live in `src/server/`, `src/client/`, and `src/common/`, with headers in `include/quiz/`. The wire protocol is plain text, one line per message (see [the protocol spec](docs/03-GIAO_THUC.md)), and the server is a single `poll()` loop with no worker threads. The SQLite schema is the `SCHEMA` string in `src/server/db.c`. Put C unit tests in `tests/unit/`, Python integration tests in `tests/integration/`, and sample questions in `data/questions.sample.txt`.

## Build, Test, and Run

The Makefile builds with GCC and links `-lsqlite3 -lcrypto`. On macOS with Homebrew OpenSSL, pass `CPPFLAGS=-I/opt/homebrew/opt/openssl/include LDFLAGS=-L/opt/homebrew/opt/openssl/lib`.

- `make` builds the server and CLI with GCC.
- `make test` runs the C unit tests.
- `make test-integration` exercises the server over TCP.
- `make test-sanitize` runs sanitizer checks.
- Run `./bin/quiz_server --host 127.0.0.1 --port 5500` and connect with `./bin/quiz_client 127.0.0.1 5500`.

## Coding Style and Naming

Use four spaces for indentation in new C code and `snake_case` module names, such as `commands.c`. Keep the code close to the style of the course's lab exercises: plain structs, `handle_<command>` functions, and no extra layers of indirection. Keep wire operations uppercase, such as `ROOM_START`. Build with `-std=c11 -Wall -Wextra -Wpedantic`. Use compiler warnings as the initial style and correctness check while tooling is established. Update the relevant specifications before implementing changes to a design decision.

## Testing

Name new test files by behavior, such as `test_line_buffer.c`, and reference the applicable case IDs (such as `NET-01`) from the [test and demo plan](docs/06-KIEM_THU_VA_DEMO.md). Cover all rubric requirements, FR-01 through FR-13. For deadline cases, pass `now` into the business function and test it with fixed values and Python's standard library for TCP integration tests with temporary databases and logs.

## Commits and Pull Requests

Follow the existing commit's `docs: add …` pattern with a short, imperative summary. In pull requests, describe the affected milestone or requirement, link related issues when available, and report the checks you ran. Include a short CLI transcript for user-visible changes.
