# 0007: DHCP client implementation

- **Status:** Accepted
- **Date:** 2026-11-27
- **Roadmap task:** 6.2

## Context

Phase 6 (`6.2`, `6.3`, `6.6`) requires obtaining an IPv4 lease from QEMU's user-mode network (`10.0.2.0/24`), configuring the interface address and default route, writing DNS servers to `/etc/resolv.conf`, and renewing leases while running as a supervised service. Consistent with [ADR 0003](0003-c-library.md) (`musl` static binaries) and [ADR 0004](0004-core-utilities.md) (own minimal C programs), we must decide between writing a minimal DHCPv4 client or adopting an existing external client.

## Options considered

1. **Write our own minimal DHCPv4 client in C (static `musl`)**: implements RFC 2131 (`DHCPDISCOVER`, `DHCPOFFER`, `DHCPREQUEST`, `DHCPACK`, `DHCPRELEASE`, and T1/T2 renewal) using raw/UDP sockets, configures IP/netmask/gateway via `NETLINK_ROUTE`, and writes `/etc/resolv.conf` directly. Zero external dependencies, small binary, covered by `make check` (`-fanalyzer`) and our own unit tests. Downside: IPv4-only initially and limited to essential DHCP options (subnet mask, router, DNS, lease time).
2. **Ship an existing external DHCP client (`busybox udhcpc`, `dhcpcd`, or `dhclient`)**: battle-tested protocol coverage, but adds a new external build/runtime dependency (and GPL/ISC licensing or build-system integration) that conflicts with our zero-external-userland-dependency model in ADR 0004.

## Decision

Write our own minimal DHCPv4 client in C, compiled statically with `musl-gcc`, using `NETLINK_ROUTE` for interface/route configuration and writing `/etc/resolv.conf`.

## Consequences

- Zero new external dependencies or packages are needed for DHCP (`6.2`) or DNS resolver configuration (`6.3`).
- Lease handling and packet parsing/building can be unit-tested on the host (`make unit-test`) and verified against QEMU's SLIRP DHCP server in `make test`.
- Future extensions (DHCPv6, captive portal detection, extra options) can be added incrementally or integrated directly with the network manager service (`6.6`).
