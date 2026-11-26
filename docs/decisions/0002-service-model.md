# 0002: Service definition model for PID 1 supervisor

- **Status:** Accepted
- **Date:** 2026-11-26
- **Roadmap task:** 2.7

## Context

Phase 2 replaces the single hardcoded `/bin/sh` loop in `init/init.c` with a service supervisor (`2.8`) that also drives multiple interactive consoles (`2.9`) and future system daemons (device manager, networking, compositor, audio). Because PID 1 is a static C binary with minimal memory footprint and no external dependencies, the service format must be simple to parse in C, easy to unit-test (`2.10`), and straightforward for humans and agents to maintain.

## Options considered

1. **Flat `key=value` unit files in `/etc/services.d/*.conf`**: one small text file per service with keys `exec`, `tty`, `restart` (`always` | `on-failure` | `never`), `after` (space-separated dependency names), and `#` comments. Zero third-party dependencies, tiny C parser, directly testable without PID 1.
2. **Executable shell scripts (SysVinit / runit style)**: flexible startup logic, but depends on a script-capable `/bin/sh` and external core utilities (not available until Phase 3) and hides dependency/restart metadata inside imperative code.
3. **Structured formats (JSON / TOML / INI sections)**: expressive, but adds parser complexity or external libraries in PID 1 without clear benefit for simple service definitions.

## Decision

Use flat `key=value` text unit files under `/etc/services.d/*.conf`, with optional `name` (defaulting to the filename stem), `exec` (required command and arguments), `tty` (optional terminal device path attached as stdin/stdout/stderr in a new session), `restart` (`always`, `on-failure`, or `never`, defaulting to `always`), and `after` (space-separated service names started beforehand), paired with exponential restart backoff.

## Consequences

- `init` stays dependency-free and small, with service parsing and backoff logic isolated in a standalone module (`init/service.c`) for unit testing (`2.10`).
- Adding new consoles or daemons in later phases only requires placing a `.conf` file in `/etc/services.d/` and ensuring it is packaged into the root filesystem.
- Complex conditional startup logic is intentionally excluded from unit files; services that need setup logic can handle it in their own binary or wrapper once Phase 3 utilities exist.
