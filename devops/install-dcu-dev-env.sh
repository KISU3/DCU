#!/usr/bin/env bash
set -euo pipefail

[[ "${EUID}" -eq 0 ]] || {
  echo "Run with sudo: install-dcu-dev-env.sh <linux-user> [git-ref]" >&2
  exit 1
}
[[ $# -ge 1 && $# -le 2 ]] || {
  echo "Usage: install-dcu-dev-env.sh <linux-user> [git-ref]" >&2
  exit 2
}

readonly DEV_USER="$1"
readonly GIT_REF="${2:-main}"
git check-ref-format --branch "${GIT_REF}" >/dev/null || {
  echo "Invalid Git ref." >&2
  exit 2
}
[[ "${DEV_USER}" =~ ^[a-z_][a-z0-9_-]*[$]?$ ]] || {
  echo "Invalid Linux user name." >&2
  exit 2
}
getent passwd "${DEV_USER}" >/dev/null || {
  echo "Linux user does not exist: ${DEV_USER}" >&2
  exit 3
}
[[ "$(id -u "${DEV_USER}")" -ne 0 ]] || {
  echo "The development workspace must not run as root." >&2
  exit 3
}
readonly DEV_GROUP="$(id -gn "${DEV_USER}")"
[[ "${DEV_GROUP}" =~ ^[a-z_][a-z0-9_-]*[$]?$ ]] || {
  echo "Invalid primary group name." >&2
  exit 3
}

readonly ROOT="/opt/dcu-dev"
readonly SOURCE="${ROOT}/source"
readonly BUILD="${ROOT}/build"
readonly BIN="${ROOT}/bin"
readonly UNIT_SOURCE="${SOURCE}/systemd/dcu-dev-boot-check.service.in"
readonly UNIT_TARGET="/etc/systemd/system/dcu-dev-boot-check.service"

install -d -o root -g root -m 0755 "${ROOT}"
install -d -o "${DEV_USER}" -g "${DEV_GROUP}" -m 0750 "${BUILD}" "${BIN}"
install -d -o root -g "${DEV_GROUP}" -m 0770 /var/lib/dcu-test /var/log/dcu-test

if [[ ! -e "${SOURCE}" ]]; then
  install -d -o "${DEV_USER}" -g "${DEV_GROUP}" -m 0750 "${SOURCE}"
  if ! runuser -u "${DEV_USER}" -- git clone --single-branch --branch "${GIT_REF}" \
      https://github.com/KISU3/DCU.git "${SOURCE}"; then
    rmdir "${SOURCE}" 2>/dev/null || true
    exit 6
  fi
elif [[ ! -d "${SOURCE}/.git" ]]; then
  echo "Refusing to overwrite non-Git path: ${SOURCE}" >&2
  exit 4
elif ! runuser -u "${DEV_USER}" -- test -w "${SOURCE}/.git"; then
  echo "Existing checkout is not writable by ${DEV_USER}; refusing recursive ownership changes." >&2
  exit 4
else
  echo "Existing checkout preserved; no fetch, reset, or overwrite performed."
fi

chmod 0750 "${SOURCE}"
[[ -f "${UNIT_SOURCE}" ]] || {
  echo "Missing systemd unit template: ${UNIT_SOURCE}" >&2
  exit 5
}

tmp_unit="$(mktemp /etc/systemd/system/.dcu-dev-boot-check.XXXXXX)"
trap 'rm -f "${tmp_unit}"' EXIT
sed -e "s/@DCU_DEV_USER@/${DEV_USER}/g" \
    -e "s/@DCU_DEV_GROUP@/${DEV_GROUP}/g" \
    "${UNIT_SOURCE}" > "${tmp_unit}"
install -o root -g root -m 0644 "${tmp_unit}" "${UNIT_TARGET}"
rm -f "${tmp_unit}"
trap - EXIT

systemctl daemon-reload
systemctl enable --now dcu-dev-boot-check.service
systemctl --no-pager --full status dcu-dev-boot-check.service

echo "DCU persistent dev workspace installed at ${ROOT}"
echo "Boot service: dcu-dev-boot-check.service"
echo "This oneshot service builds launchd/diagd and runs diagd --self-test."
echo "It does not start a network daemon or enable any reboot operation."
