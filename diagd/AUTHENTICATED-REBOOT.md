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
- The reboot helper is a fixed systemd unit. diagd never runs a shell command
  and never receives general root privileges.
- The Windows client requires typing `REBOOT` and reads `diagd.key` beside
  the BAT file. Do not commit that key file.

## Provision a shared key

Generate one random key on a trusted machine:

```sh
umask 077
openssl rand -hex 32 > diagd.key
```

Securely copy the same file to the Windows BAT directory and to Ubuntu. Do
not send it over the unauthenticated TCP protocol or commit it to Git.

On Ubuntu, replace `DIAGD_USER` with the dedicated account that runs diagd:

```sh
DIAGD_USER=your-diagd-account
sudo install -d -m 0750 -o "$DIAGD_USER" -g "$DIAGD_USER" /etc/dcu
sudo install -m 0400 -o "$DIAGD_USER" -g "$DIAGD_USER" diagd.key /etc/dcu/diagd.key
sudo install -m 0644 diagd/deploy/dcu-reboot.service /etc/systemd/system/dcu-reboot.service
sed "s/^DIAGD_USER /$DIAGD_USER /" diagd/deploy/sudoers.dcu-reboot.template > /tmp/dcu-reboot.sudoers
sudo install -m 0440 /tmp/dcu-reboot.sudoers /etc/sudoers.d/dcu-reboot
sudo visudo -cf /etc/sudoers.d/dcu-reboot
sudo systemctl daemon-reload
```

The sudoers rule permits only the exact command
`/usr/bin/systemctl start dcu-reboot.service`. The unit itself is root-owned
and executes only `systemctl reboot --no-wall`. Do not add wildcards or grant
the diagd process unrestricted sudo access.

## Build and run

A dry-run build is the default:

```sh
cmake -S diagd -B diagd/build-test -DDIAGD_ENABLE_REAL_REBOOT=OFF
cmake --build diagd/build-test --parallel 2
./launchd/build/diagd --self-test
```

For a separately reviewed test deployment, the helper path is compiled only
when explicitly requested:

```sh
cmake -S diagd -B diagd/build-real-test -DDIAGD_ENABLE_REAL_REBOOT=ON
cmake --build diagd/build-real-test --parallel 2
```

Even that build remains in dry-run mode unless the runtime environment sets
`DIAGD_DRY_RUN=0`. Configure the runtime environment with
`DIAGD_HMAC_KEY_FILE=/etc/dcu/diagd.key`,
`DIAGD_ALLOWED_CLIENT=<trusted-windows-client-ip>`, and
`DIAGD_BIND_ADDRESS=<ubuntu-lan-address>`. Restrict TCP port 47000 at the
host firewall to the trusted Windows client. Do not expose this service to
the public internet.

The deployment commands above are instructions only. They do not alter an
existing service, install the helper, change sudoers, or reboot the host.
Before switching a live instance out of dry-run mode, verify the key,
allow-list, firewall, service unit, and sudoers rule independently.
