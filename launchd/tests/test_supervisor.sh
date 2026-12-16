#!/usr/bin/env bash
set -euo pipefail
launchd="${1:?launchd path required}"; fake_child="${2:?fake child path required}"
tmp="$(mktemp -d)"; pid=""
cleanup(){ if [[ -n "$pid" ]]; then kill "$pid" 2>/dev/null || true; wait "$pid" 2>/dev/null || true; fi; rm -rf -- "$tmp"; }
trap cleanup EXIT
cp "$launchd" "$tmp/launchd"; cp "$fake_child" "$tmp/diagd"
"$tmp/launchd" >"$tmp/launchd.log" 2>&1 & pid=$!
count_children(){ local count=0; for proc in /proc/[0-9]*; do [[ -e "$proc/exe" ]] || continue; if [[ "$(readlink "$proc/exe" 2>/dev/null || true)" == "$tmp/diagd" ]]; then ((count+=1)); fi; done; printf '%s' "$count"; }
for _ in $(seq 1 50); do [[ "$(count_children)" == "1" ]] && break; sleep 0.1; done
[[ "$(count_children)" == "1" ]] || { cat "$tmp/launchd.log" >&2; exit 1; }
"$tmp/diagd" & duplicate_pid=$!
wait "$duplicate_pid" || true
for _ in $(seq 1 50); do [[ "$(count_children)" == "1" ]] && break; sleep 0.1; done
[[ "$(count_children)" == "1" ]] || { cat "$tmp/launchd.log" >&2; exit 1; }
grep -q "duplicate diagd instances" "$tmp/launchd.log"
kill -TERM "$pid"; wait "$pid"; pid=""
[[ "$(count_children)" == "0" ]]
echo "launchd supervisor lifecycle passed"
