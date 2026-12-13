#!/usr/bin/env bash
set -euo pipefail
[[ $EUID -eq 0 ]] || { echo "Run with sudo." >&2; exit 1; }
[[ $# -eq 1 ]] || { echo "Usage: install-diagd-security.sh <diagd-service-user> < 32-byte-secret" >&2; exit 2; }
service_user="$1"; getent passwd "$service_user" >/dev/null
root="$(cd -- "$(dirname -- "$0")" && pwd)"; helper="$root/../build/dcu-diagd-reboot-helper"
[[ -x "$helper" ]] || { echo "Build helper first: $helper missing." >&2; exit 4; }
install -d -o root -g root -m 0755 /usr/libexec /etc/dcu
install -d -o root -g root -m 0700 /var/lib/dcu-diagd
install -o root -g root -m 0755 "$helper" /usr/libexec/dcu-diagd-reboot-helper
tmp="$(mktemp /etc/dcu/diagd.key.XXXXXX)"; trap 'rm -f "$tmp"' EXIT; umask 077
dd of="$tmp" bs=32 count=1 iflag=fullblock status=none
[[ "$(stat -c %s "$tmp")" == 32 ]] || { echo "Expected exactly 32 secret bytes on stdin." >&2; exit 5; }
chown root:root "$tmp"; chmod 0600 "$tmp"; mv -f "$tmp" /etc/dcu/diagd.key; trap - EXIT
sudoers="/etc/sudoers.d/dcu-diagd"
printf '%s ALL=(root) NOPASSWD: /usr/libexec/dcu-diagd-reboot-helper ""\n' "$service_user" > "$sudoers"
chown root:root "$sudoers"; chmod 0440 "$sudoers"; visudo -cf "$sudoers" >/dev/null
echo "Installed helper, root-only secret, replay directory and restricted sudo rule."
echo "DRY-RUN remains enforced; no service restart is performed."
