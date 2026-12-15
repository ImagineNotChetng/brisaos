# Security Policy

## Project Status and Supported Versions

BrisaOS is currently **pre-1.0** and under active development (see [`ROADMAP.md`](ROADMAP.md)). Dedicated security hardening, privilege separation, and sandboxing are scheduled for **Phase 13**.

| Branch / Version | Supported |
| :--- | :--- |
| `main` (latest) | Yes (best-effort) |
| Older commits / development branches | No |

Do not use BrisaOS on production machines or store sensitive data on it yet.

## Reporting a Vulnerability

Please **do not** report security vulnerabilities through public GitHub issues or pull requests.

Instead, report them privately using **GitHub Private Vulnerability Reporting**:

- Open a private security advisory at: <https://github.com/brisaos/brisaos/security/advisories/new>

When reporting an issue, please include as much of the following as you can:

- The affected component (for example `init`, `devd`, `netd`, `dhcpc`, `fwctl`, `fetch`, `compositor`, `libui`, or `desktop-shell`).
- A clear description of the vulnerability and its potential impact.
- Minimal reproduction steps (a QEMU command, crafted input, or host unit test).
- Any suggested fix or mitigation, if you have one.

## Response Process

1. A maintainer will acknowledge receipt of your report as soon as possible.
2. We will work with you to validate the issue and prepare a fix.
3. Once a fix is merged to `main`, we will publish the advisory and credit you if you wish.
