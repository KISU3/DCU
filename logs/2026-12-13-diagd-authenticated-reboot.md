# 2026-12-13 — Authenticated diagd reboot test

## Work completed

- Created the isolated branch `feature/diagd-authenticated-reboot`.
- Replaced the unauthenticated one-byte reboot command with HMAC-SHA256
  challenge-response using a fresh 256-bit nonce per connection.
- Added constant-time MAC comparison, strict protected key-file checks,
  IPv4 allow-list enforcement, and bounded protocol reads.
- Replaced direct reboot syscall use with a fixed
  `dcu-reboot.service` invocation through a narrowly scoped sudoers rule.
- Added a dedicated unprivileged test daemon account and separate systemd
  test service listening on a non-production test port.
- Updated the Windows BAT to perform HMAC authentication inline with
  PowerShell; no PS1 sidecar is needed.
- Added a local key-file ignore rule. The generated key is not committed.

## Validation

- OpenSSL-linked helper-enabled build completed on Ubuntu.
- HMAC self-test passed.
- Protocol integration tests passed for valid MAC, invalid MAC, and replay.
- A separate helper-disabled build rejected `DIAGD_DRY_RUN=0`.
- systemd unit verification passed.
- sudoers syntax validation passed; the dedicated account is limited to
  starting the fixed reboot helper unit.
- The Windows BAT was run against the isolated service and returned
  `AUTHENTICATED-DRY-RUN`.

## Deployment state

- The isolated test service is running separately from the existing
  launchd/diagd processes.
- The test service is now configured with `DIAGD_DRY_RUN=0` and the
  helper-enabled binary. A full reboot can occur only after a valid
  challenge-response request is sent from the allow-listed client and the
  operator types `REBOOT` in the BAT.
- No reboot has been invoked in this session.
- The existing launchd/diagd listener and its build/run directories were
  preserved; no production process was replaced.
- The host firewall manager was inactive during validation. It was not
  enabled or modified to avoid changing global network policy. The test
  daemon is bound to the intended LAN interface and enforces both the
  configured IPv4 client allow-list and HMAC authentication.

## Follow-up

Run the copied BAT from the Windows test folder, target the isolated test
port, and type `REBOOT` only when ready for the Ubuntu host to restart.
After reboot, verify that the original startup/supervision arrangement
behaves as expected. The isolated test service is not enabled at boot.
