#!/usr/bin/env bash
set -euo pipefail
[[ $EUID -eq 0 ]] || { echo "Run with sudo." >&2; exit 1; }
[[ $# -eq 1 ]] || { echo "Usage: install-diagd-security.sh <diagd-service-user>" >&2; exit 2; }
service_user="$1"; getent passwd "$service_user" >/dev/null
root="$(cd -- "$(dirname -- "$0")" && pwd)"
helper="$root/../build/dcu-diagd-reboot-helper"
setter="$root/dcu-diagd-set-secret"
[[ -x "$helper" && -f "$setter" ]] || { echo "Build helper and keep dcu-diagd-set-secret beside this script." >&2; exit 4; }
install -d -o root -g root -m 0755 /usr/libexec /usr/local/sbin /etc/dcu
install -d -o root -g root -m 0700 /var/lib/dcu-diagd
install -o root -g root -m 0755 "$helper" /usr/libexec/dcu-diagd-reboot-helper
install -o root -g root -m 0750 "$setter" /usr/local/sbin/dcu-diagd-set-secret
sudoers="/etc/sudoers.d/dcu-diagd"
printf '%s ALL=(root) NOPASSWD: /usr/libexec/dcu-diagd-reboot-helper ""\n' "$service_user" > "$sudoers"
chown root:root "$sudoers"; chmod 0440 "$sudoers"; visudo -cf "$sudoers" >/dev/null
echo "Installed helper and restricted helper-only sudo rule."
echo "Next, run as an administrator: sudo /usr/local/sbin/dcu-diagd-set-secret < 32-byte-secret"
echo "The secret setter is not permitted to the diagd service account."
echo "DRY-RUN remains enforced; no service restart is performed."
