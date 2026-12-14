> **LEGACY / SUPERSEDED:** This document describes the obsolete DCU-REBOOT-V1 protocol and its earlier user-owned key/systemd-unit deployment model. It is retained only as historical reference. Do not use its protocol, commands, key handling, service unit, or sudoers instructions. The current source-of-truth is diagd/spec.md section 23, together with the current implementation in diagd/src/main.c and diagd/src/reboot_helper.c.

# diagd authenticated reboot architecture

## Goal

Allow a trusted Windows client to request a full Ubuntu reboot through
`diagd`, while keeping the daemon unprivileged and preserving the existing
launchd/diagd runtime during development and testing.

## Request protocol

1. Client opens TCP to the configured diagd listener.
2. Server checks the IPv4 client allow-list.
3. Server generates a fresh 256-bit nonce using OpenSSL's secure RNG and
   returns `CHALLENGE <nonce-hex>`.
4. Client calculates HMAC-SHA256 over
   `DCU-REBOOT-V1\n<nonce-hex>` using the shared 32-byte secret.
5. Client sends `REBOOT <mac-hex>`.
6. Server validates the response using constant-time comparison.
7. The nonce is scoped to that connection and consumed once; a response
   captured from an earlier connection is invalid for a later challenge.

The protocol uses HMAC authentication, not encryption. Keep it on a trusted
LAN/VPN and do not expose the TCP listener to the public internet.

## Secret handling

- Secret is 32 random bytes represented as 64 hexadecimal characters.
- Server key file must be regular, non-symlink, owned by the daemon's
  effective user, and inaccessible to group/other users.
- Windows BAT reads a sibling `diagd.key`; Windows ACLs must restrict it
  to the intended user.
- Never commit the key file or print its contents in logs.
- The repository ignores `diagd/tools/diagd.key`.

## Privilege boundary

- `diagd` runs as a dedicated unprivileged system account.
- `diagd` never invokes a shell and never calls the reboot syscall directly.
- The only permitted sudo command is the exact invocation
  `/usr/bin/systemctl start dcu-reboot.service`.
- The root-owned `dcu-reboot.service` executes only
  `/usr/bin/systemctl reboot --no-wall`.
- Do not add wildcards to the sudoers rule or grant the daemon general
  administrator rights.

## Fail-closed controls

- CMake option `DIAGD_ENABLE_REAL_REBOOT` defaults to `OFF`.
- Runtime `DIAGD_DRY_RUN` defaults to `1`.
- A helper-enabled build still remains in dry-run mode unless
  `DIAGD_DRY_RUN=0` is explicitly configured.
- The test service uses its own executable path, service unit, key path,
  environment file, and TCP port. It must not replace the existing
  launchd-supervised instance.
- Do not enable the isolated test service at boot unless separately requested.

## Windows client

- Keep the client as one BAT file with inline PowerShell; do not add a PS1
  sidecar.
- Prompt for host and port.
- Require the operator to type `REBOOT`.
- Verify the server challenge, calculate HMAC-SHA256, and send the response.
- Distinguish dry-run, rejected authentication, helper failure, and accepted
  reboot responses.

## Validation checklist

- Build helper-enabled and helper-disabled variants separately.
- Run HMAC self-test.
- Test valid MAC, invalid MAC, and replay rejection.
- Confirm helper-disabled builds reject `DIAGD_DRY_RUN=0`.
- Verify systemd unit and sudoers syntax before installation.
- Test the actual Windows BAT against the isolated dry-run service first.
- Only arm the isolated service for real reboot after checking the key,
  client address, bind address, service unit, sudoers rule, and network
  restrictions.
- The reboot itself is an explicit operator action from the BAT. Record
  whether it was actually observed after reconnecting.

## Current validation status (2026-12-13)

- HMAC build and self-test: passed.
- Valid/invalid/replay integration tests: passed.
- Helper-disabled fail-closed check: passed.
- systemd and sudoers syntax checks: passed.
- Windows BAT dry-run exchange: passed.
- Isolated helper-enabled test daemon: installed and running separately.
- Isolated runtime is armed with `DIAGD_DRY_RUN=0`; no reboot has yet been
  invoked. The operator must initiate it from the Windows BAT.
- Existing launchd/diagd process and listener were not replaced.
