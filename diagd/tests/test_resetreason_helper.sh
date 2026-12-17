#!/usr/bin/env bash
set -euo pipefail
helper="${1:?helper path required}"
test_dir="${2:?test directory required}"
if [[ $EUID -ne 0 ]]; then echo "SKIP: resetreason helper integration requires root" >&2; exit 77; fi
cleanup() { rm -rf -- "$test_dir"; }
trap cleanup EXIT
rm -rf -- "$test_dir"
install -d -o root -g root -m 0755 "$test_dir"
run_expect() { local expected="$1"; local actual; actual="$("$helper" consume_reset_reason)"; [[ "$actual" == "$expected" ]] || { echo "expected $expected, got $actual" >&2; exit 1; }; }
run_expect "RESET_REASON 0"
printf "1\n" > "$test_dir/resetreason"
chown root:root "$test_dir/resetreason"
chmod 0644 "$test_dir/resetreason"
run_expect "RESET_REASON 1"
[[ ! -e "$test_dir/resetreason" ]]
run_expect "RESET_REASON 0"
printf "0\n" > "$test_dir/resetreason"
chown root:root "$test_dir/resetreason"
chmod 0644 "$test_dir/resetreason"
run_expect "RESET_REASON 0"
[[ ! -e "$test_dir/resetreason" ]]
expect_invalid_marker() {
    local output
    if output="$("$helper" consume_reset_reason 2>/dev/null)"; then
        echo "invalid resetreason marker unexpectedly accepted" >&2
        exit 1
    fi
    [[ -z "$output" ]] || {
        echo "invalid resetreason marker emitted a success frame: $output" >&2
        exit 1
    }
    [[ -f "$test_dir/resetreason" ]] || {
        echo "invalid resetreason marker was not preserved" >&2
        exit 1
    }
}
printf "x\n" > "$test_dir/resetreason"
chown root:root "$test_dir/resetreason"
chmod 0644 "$test_dir/resetreason"
expect_invalid_marker
printf "1\nextra" > "$test_dir/resetreason"
chown root:root "$test_dir/resetreason"
chmod 0644 "$test_dir/resetreason"
expect_invalid_marker
rm -f "$test_dir/resetreason"
ln -s /etc/passwd "$test_dir/resetreason"
if "$helper" consume_reset_reason >/dev/null 2>&1; then echo "symlink marker unexpectedly accepted" >&2; exit 1; fi
[[ -L "$test_dir/resetreason" ]]
rm -f "$test_dir/resetreason"
printf "1\n" > "$test_dir/resetreason"
chown root:root "$test_dir/resetreason"
chmod 0644 "$test_dir/resetreason"
chmod 0775 "$test_dir"
if "$helper" consume_reset_reason >/dev/null 2>&1; then echo "group-writable directory unexpectedly accepted" >&2; exit 1; fi
[[ -f "$test_dir/resetreason" ]]
echo "resetreason helper integration passed"
