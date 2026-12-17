#!/usr/bin/env bash
set -euo pipefail

[[ $EUID -eq 0 ]] || { echo "Run with sudo." >&2; exit 1; }
[[ $# -eq 1 ]] || { echo "Usage: install-diagd-security.sh <diagd-service-user>" >&2; exit 2; }

service_user="$1"
[[ "$service_user" =~ ^[a-z_][a-z0-9_-]*$ ]] || {
  echo "Invalid service account name." >&2
  exit 3
}
getent passwd "$service_user" >/dev/null || {
  echo "Service account does not exist." >&2
  exit 3
}
[[ "$(id -u "$service_user")" -ne 0 ]] || {
  echo "The diagd service account must not be root." >&2
  exit 3
}

root="$(cd -- "$(dirname -- "$0")" && pwd)"
helper="$root/../build/dcu-diagd-reboot-helper"
setter="$root/dcu-diagd-set-secret"
[[ -x "$helper" && -f "$setter" ]] || {
  echo "Build helper and keep dcu-diagd-set-secret beside this script." >&2
  exit 4
}

install -d -o root -g root -m 0755 /usr/libexec /usr/local/sbin /etc/dcu
install -d -o root -g root -m 0700 /var/lib/dcu-diagd
install -d -o root -g root -m 0755 /var/lib/dcu-resetreason
install -o root -g root -m 0755 "$helper" /usr/libexec/dcu-diagd-reboot-helper
install -o root -g root -m 0750 "$setter" /usr/local/sbin/dcu-diagd-set-secret

sudoers="/etc/sudoers.d/dcu-diagd"
tmp_sudoers="$(mktemp /etc/sudoers.d/.dcu-diagd.XXXXXX)"
trap 'rm -f "$tmp_sudoers"' EXIT
printf '%s ALL=(root) NOPASSWD: /usr/libexec/dcu-diagd-reboot-helper reboot, /usr/libexec/dcu-diagd-reboot-helper get_reset_reason, /usr/libexec/dcu-diagd-reboot-helper consume_reset_reason\n' "$service_user" > "$tmp_sudoers"
chown root:root "$tmp_sudoers"
chmod 0440 "$tmp_sudoers"
visudo -cf "$tmp_sudoers" >/dev/null

if [[ -e "$sudoers" ]]; then
  if ! cmp -s "$tmp_sudoers" "$sudoers"; then
    echo "Existing $sudoers differs; refusing to overwrite it." >&2
    exit 5
  fi
  rm -f "$tmp_sudoers"
else
  mv "$tmp_sudoers" "$sudoers"
fi
trap - EXIT

echo "Installed helper and validated helper-only sudo rule."
echo "Next, run as an administrator: sudo /usr/local/sbin/dcu-diagd-set-secret < 32-byte-secret"
echo "The secret setter is not permitted to the diagd service account."
echo "DRY-RUN remains enforced; no service restart is performed."
