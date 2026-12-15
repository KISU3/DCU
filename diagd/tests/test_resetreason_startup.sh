#!/usr/bin/env bash
set -euo pipefail
daemon="${1:?diagd test binary required}"
test_dir="${2:?test directory required}"
if [[ $EUID -ne 0 ]]; then echo "SKIP: startup integration requires root" >&2; exit 77; fi
log="$(mktemp)"
pid=""
cleanup() { if [[ -n "$pid" ]]; then kill "$pid" 2>/dev/null || true; wait "$pid" 2>/dev/null || true; fi; rm -f "$log"; rm -rf -- "$test_dir"; }
trap cleanup EXIT
rm -rf -- "$test_dir"
install -d -o root -g root -m 0755 "$test_dir"
printf "1\n" > "$test_dir/resetreason"
chown root:root "$test_dir/resetreason"
chmod 0644 "$test_dir/resetreason"
# An unavailable local address makes bind() fail. The one-shot marker
# must remain untouched because the listener never became ready.
if DIAGD_BIND_ADDRESS=192.0.2.1 DIAGD_ALLOWED_CLIENT=127.0.0.1 DIAGD_PORT=47993 \
    "$daemon" >"$log" 2>&1; then
    echo "daemon unexpectedly bound an unavailable test address" >&2
    exit 1
fi
[[ -f "$test_dir/resetreason" ]] || { echo "marker was consumed before listener readiness" >&2; exit 1; }
if grep -q "resetreason loaded:" "$log"; then
    cat "$log" >&2
    echo "resetreason helper ran before listener readiness" >&2
    exit 1
fi

: >"$log"
DIAGD_BIND_ADDRESS=127.0.0.1 DIAGD_ALLOWED_CLIENT=127.0.0.1 DIAGD_PORT=47993 "$daemon" >"$log" 2>&1 &
pid=$!
for _ in $(seq 1 50); do if grep -q "resetreason loaded: 1" "$log"; then break; fi; if ! kill -0 "$pid" 2>/dev/null; then cat "$log" >&2; exit 1; fi; sleep 0.1; done
grep -q "resetreason loaded: 1" "$log" || { cat "$log" >&2; echo "startup did not load resetreason 1" >&2; exit 1; }
[[ ! -e "$test_dir/resetreason" ]] || { echo "marker was not consumed" >&2; exit 1; }
kill -0 "$pid"
echo "diagd startup helper integration passed"
