> **LEGACY / SUPERSEDED:** This document describes the obsolete DCU-REBOOT-V1 protocol and its earlier user-owned key/systemd-unit deployment model. It is retained only as historical reference. Do not use its protocol, commands, key handling, service unit, or sudoers instructions. The current source-of-truth is diagd/spec.md section 23, together with the current implementation in diagd/src/main.c and diagd/src/reboot_helper.c.

# Authenticated remote reboot

The reboot client uses a one-use HMAC-SHA256 challenge-response exchange.
The server generates a fresh 256-bit nonce for every TCP connection. The
client computes HMAC-SHA256 over `DCU-REBOOT-V1\n` followed by the ASCII
nonce hex string. The server compares the result in constant time. A nonce
is accepted only on the connection that issued it, so captured responses
cannot be replayed on a later connection.

## Safety defaults

- `DIAGD_DRY_RUN` defaults to `1`.
- The CMake option `DIAGD_ENABLE_REAL_REBOOT` defaults to `OFF`.
- The server requires a 32-byte key represented as exactly 64 hex characters.
- The key file must be a regular file, not a symlink, owned by the diagd
  effective user, and have no group/other permission bits.
- The server checks the IPv4 client allow-list in addition to HMAC.
- The reboot helper is a fixed systemd unit. diagd never runs a shell command.
- The daemon runs as a dedicated unprivileged account. Its sudoers rule permits
  only the fixed reboot-helper unit, not arbitrary commands.
- The Windows client requires typing `REBOOT` and reads `diagd.key` beside
  the BAT file. Do not commit that key file.

## Provision a shared key

Generate one random key on a trusted machine:

```sh
umask 077
openssl rand -hex 32 > diagd.key
```

Securely copy the same file to the Windows BAT directory and to Ubuntu. Do
not send it over the TCP protocol or commit it to Git. On Windows, restrict
the file to the current user:

```powershell
icacls .\diagd.key /inheritance:r
icacls .\diagd.key /grant:r "$($env:USERNAME):(R)"
```

## Isolated Ubuntu test service

The test instance uses a separate system account, executable path, service,
and TCP port (47001). It does not replace the existing launchd/diagd process.

```sh
getent passwd dcu-diagd >/dev/null || sudo useradd --system --no-create-home --shell /usr/sbin/nologin dcu-diagd
sudo install -d -o root -g dcu-diagd -m 0750 /etc/dcu
sudo install -d -o root -g root -m 0755 /usr/local/libexec/dcu
sudo install -m 0400 -o dcu-diagd -g dcu-diagd diagd.key /etc/dcu/diagd.key
sudo install -m 0755 -o root -g root diagd/build-auth-test/bin/diagd /usr/local/libexec/dcu/diagd
sudo install -m 0644 -o root -g root diagd/deploy/dcu-reboot.service /etc/systemd/system/dcu-reboot.service
sudo install -m 0644 -o root -g root diagd/deploy/dcu-diagd-test.service /etc/systemd/system/dcu-diagd-test.service
```

Create the root-owned environment file with the actual LAN addresses. Do not
use wildcard client addresses:

```ini
DIAGD_BIND_ADDRESS=<ubuntu-lan-ip>
DIAGD_PORT=47001
DIAGD_ALLOWED_CLIENT=<trusted-windows-client-ip>
DIAGD_HMAC_KEY_FILE=/etc/dcu/diagd.key
DIAGD_DRY_RUN=1
```

Install it as root-owned and readable by the systemd manager:

```sh
sudo install -o root -g root -m 0644 /path/to/diagd-test.env /etc/dcu/diagd-test.env
sed 's/DIAGD_USER/dcu-diagd/' diagd/deploy/sudoers.dcu-reboot.template > /tmp/dcu-reboot.sudoers
sudo install -o root -g root -m 0440 /tmp/dcu-reboot.sudoers /etc/sudoers.d/dcu-reboot
sudo visudo -cf /etc/sudoers.d/dcu-reboot
sudo systemctl daemon-reload
sudo systemctl start dcu-diagd-test.service
```

Start with `DIAGD_DRY_RUN=1` and verify the BAT receives
`AUTHENTICATED-DRY-RUN`. Only when the target addresses, key permissions,
firewall rule, helper unit, and sudoers rule have been checked should the
environment file be changed to `DIAGD_DRY_RUN=0` and the test service
restarted. The BAT then requires the operator to type `REBOOT` before sending
the authenticated request. The resulting request performs a full Ubuntu
system reboot.

The sudoers rule permits only the exact command
`/usr/bin/systemctl start dcu-reboot.service`. The helper unit is root-owned
and executes only `systemctl reboot --no-wall`. Do not add wildcards or grant
the daemon unrestricted sudo access.

## Build and verification

The default build is dry-run only:

```sh
cmake -S diagd -B diagd/build-test -DDIAGD_ENABLE_REAL_REBOOT=OFF
cmake --build diagd/build-test --parallel 2
```

For the isolated test daemon, compile the helper path explicitly:

```sh
cmake -S diagd -B diagd/build-auth-test \
  -DDIAGD_ENABLE_REAL_REBOOT=ON \
  -DDIAGD_OUTPUT_DIRECTORY="$PWD/diagd/build-auth-test/bin"
cmake --build diagd/build-auth-test --parallel 2
./diagd/build-auth-test/bin/diagd --self-test
python3 diagd/tests/test_protocol.py ./diagd/build-auth-test/bin/diagd
```

Even the helper-enabled binary defaults to dry-run unless the runtime
environment explicitly sets `DIAGD_DRY_RUN=0`. Do not expose TCP port 47001
or 47000 to the public internet. Restrict access to the trusted client at the
host firewall and retain the IPv4 allow-list.

The deployment steps are for the isolated test instance only. They do not
replace, stop, or reconfigure the existing launchd/diagd process. Do not
enable the test service at boot unless that persistence is separately wanted.
