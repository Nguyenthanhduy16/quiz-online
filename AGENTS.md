# Repository Guidelines

## Project Structure

Quiz Online is an IT4062 project for a Linux C11 client and server that communicate over TCP. The repository currently contains the assignment and design specifications. Start with [README.md](README.md) for the document index and [DE_BAI.md](DE_BAI.md) for the 20-point grading rubric. Follow the milestones in [the implementation plan](docs/05-KE_HOACH.md), beginning with M0.

The planned layout puts the server, CLI, and shared protocol code in `src/server/`, `src/client/`, and `src/common/`, with headers in `include/quiz/`. Put C unit tests in `tests/unit/`, Python integration tests in `tests/integration/`, SQLite migrations in `migrations/`, and sample questions in `data/questions.sample.json`.

## Build, Test, and Run

The Makefile and binaries are planned for M0. Use the following commands once their targets are implemented.

- `make` builds the server and CLI with GCC.
- `make test` runs the C unit tests.
- `make test-integration` exercises the server over TCP.
- `make test-sanitize` runs sanitizer checks.
- Run `./bin/quiz_server --host 127.0.0.1 --port 5500` and connect with `./bin/quiz_client 127.0.0.1 5500`.

## Coding Style and Naming

Use four spaces for indentation in new C code and match the planned `snake_case` module names, such as `event_loop.c`. Keep wire operations uppercase, such as `ROOM_START`. Build with the planned flags `-std=c11 -Wall -Wextra -Wpedantic`. Use compiler warnings as the initial style and correctness check while tooling is established. Update the relevant specifications before implementing changes to a design decision.

## Testing

Name new test files by behavior, such as `test_frame.c`, and reference the applicable case IDs (such as `NET-01`) from the [test and demo plan](docs/06-KIEM_THU_VA_DEMO.md). Cover all rubric requirements, FR-01 through FR-13. Use a fake clock for deadline cases and Python's standard library for TCP integration tests with temporary databases and logs.

## Commits and Pull Requests

Follow the existing commit's `docs: add …` pattern with a short, imperative summary. In pull requests, describe the affected milestone or requirement, link related issues when available, and report the checks you ran. Include a short CLI transcript for user-visible changes.
