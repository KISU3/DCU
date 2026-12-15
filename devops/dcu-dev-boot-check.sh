#!/usr/bin/env bash
set -euo pipefail

readonly ROOT="/opt/dcu-dev"
readonly SOURCE="${ROOT}/source"
readonly BUILD="${ROOT}/build"
readonly BIN="${ROOT}/bin"

[[ -d "${SOURCE}/.git" ]] || {
  echo "DCU development checkout is missing: ${SOURCE}" >&2
  exit 10
}
command -v cmake >/dev/null
command -v ctest >/dev/null
command -v cc >/dev/null

mkdir -p "${BUILD}/diagd" "${BUILD}/launchd" "${BIN}"

source_commit="$(git -C "${SOURCE}" rev-parse --verify HEAD)"
echo "DCU dev boot check: source commit ${source_commit}"

cmake -S "${SOURCE}/diagd" -B "${BUILD}/diagd" \
  -DDIAGD_ENABLE_REAL_REBOOT=OFF \
  -DDIAGD_HELPER_ENABLE_REAL_REBOOT=OFF \
  -DDIAGD_OUTPUT_DIRECTORY="${BIN}" \
  -DBUILD_TESTING=ON

cmake --build "${BUILD}/diagd" --parallel 2

cmake -S "${SOURCE}/launchd" -B "${BUILD}/launchd" \
  -DCMAKE_RUNTIME_OUTPUT_DIRECTORY="${BIN}"

cmake --build "${BUILD}/launchd" --parallel 2

"${BIN}/diagd" --self-test

echo "DCU dev boot check: build and diagd self-test passed"
echo "DCU dev binaries: ${BIN}"
