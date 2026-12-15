#!/usr/bin/env bash
set -euo pipefail

daemon="${1:?diagd test binary required}"
test_dir="${2:?test directory required}"
if [[ $EUID -ne 0 ]]; then
    echo "SKIP: startup integration requires root" >&2
    exit 77
fi

log="$(mktemp)"
pid=""
cleanup() {
    if [[ -n "$pid" ]]; then
        kill "$pid" 2>/dev/null || true
        wait "$pid" 2>/dev/null || true
    fi
    rm -f "$log"
    rm -rf -- "$test_dir"
}
trap cleanup EXIT

rm -rf -- "$test_dir"
install -d -o root -g root -m 0755 "$test_dir"
printf "1\\n" > "$test_dir/resetreason"
chown root:root "$test_dir/resetreason"
chmod 0644 "$test_dir/resetreason"

# The marker is consumed before socket creation, even if bind subsequently fails.
if DIAGD_BIND_ADDRESS=192.0.2.1 DIAGD_ALLOWED_CLIENT=127.0.0.1 DIAGD_PORT=47993 \\
    "$daemon" >"$log" 2>&1; then
    echo "daemon unexpectedly bound an unavailable test address" >&2
    exit 1
fi
grep -q "resetreason loaded: 1" "$log" || {
    cat "$log" >&2
    echo "resetreason was not loaded before listener setup" >&2
    exit 1
}
grep -q "bind/listen:" "$log" || {
    cat "$log" >&2
    echo "expected listener setup failure was not observed" >&2
    exit 1
}
[[ ! -e "$test_dir/resetreason" ]] || {
    echo "marker was not consumed before listener setup" >&2
    exit 1
}

# A helper failure must leave the daemon available with the safe default value.
printf "1\\n" > "$test_dir/resetreason"
chown root:root "$test_dir/resetreason"
chmod 0644 "$test_dir/resetreason"
chmod 0775 "$test_dir"

: >"$log"
DIAGD_BIND_ADDRESS=127.0.0.1 DIAGD_ALLOWED_CLIENT=127.0.0.1 DIAGD_PORT=47993 \\
    "$daemon" >"$log" 2>&1 &
pid=$!

for _ in $(seq 1 50); do
    if grep -q "authenticated listener" "$log"; then break; fi
    if ! kill -0 "$pid" 2>/dev/null; then cat "$log" >&2; exit 1; fi
    sleep 0.1
done

grep -q "resetreason unavailable; continuing with default 0" "$log" || {
    cat "$log" >&2
    echo "helper failure did not select the default resetreason" >&2
    exit 1
}
grep -q "authenticated listener" "$log" || {
    cat "$log" >&2
    echo "diagd did not continue after resetreason helper failure" >&2
    exit 1
}
[[ -f "$test_dir/resetreason" ]] || {
    echo "unsafe marker was unexpectedly consumed" >&2
    exit 1
}
kill -0 "$pid"

echo "diagd startup resetreason ordering and fallback passed"
