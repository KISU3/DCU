#!/usr/bin/env python3
"""Exercise the privileged helper's real HMAC challenge/response boundary."""
import hashlib
import hmac
import os
from pathlib import Path
import re
import stat
import subprocess
import sys

if os.geteuid() != 0:
    print("SKIP: HMAC/replay helper integration requires root", file=sys.stderr)
    raise SystemExit(77)

helper = Path(sys.argv[1]).resolve()
test_root = Path(sys.argv[2]).absolute()
secret_file = test_root / "diagd.key"
replay_dir = test_root / "replay"
reset_dir = test_root / "resetreason"
def ensure_private_dir(path):
    path.mkdir(mode=0o700, parents=True, exist_ok=True)
    metadata = path.lstat()
    if not stat.S_ISDIR(metadata.st_mode):
        raise AssertionError(f"test path is not a real directory: {path.name}")
    os.chown(path, 0, 0)
    os.chmod(path, 0o700)


ensure_private_dir(test_root)
ensure_private_dir(replay_dir)
ensure_private_dir(reset_dir)
secret = bytes(range(32))
try:
    secret_file.unlink()
except FileNotFoundError:
    pass
secret_fd = os.open(
    secret_file,
    os.O_WRONLY | os.O_CREAT | os.O_EXCL | os.O_NOFOLLOW,
    0o600,
)
try:
    os.fchown(secret_fd, 0, 0)
    os.fchmod(secret_fd, 0o600)
    os.write(secret_fd, secret)
finally:
    os.close(secret_fd)


def clear_replay():
    for path in replay_dir.iterdir():
        if path.is_file() or path.is_symlink():
            path.unlink()
        elif path.is_dir():
            raise AssertionError("unexpected directory in replay test state")


def exchange(action, tamper=False, seed_replay=False):
    clear_replay()
    proc = subprocess.Popen(
        [str(helper), action],
        stdin=subprocess.PIPE,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
        bufsize=1,
    )
    try:
        challenge = proc.stdout.readline().rstrip("\n")
        match = re.fullmatch(r"DCU1 CHALLENGE ([0-9]+) ([0-9a-f]{64})", challenge)
        if not match:
            raise AssertionError(f"invalid helper challenge frame: {challenge!r}")
        issued = int(match.group(1))
        nonce = match.group(2)
        payload = f"DCU1\nwindows-admin\n{issued}\n{nonce}\n{action}\n".encode()
        mac = hmac.new(secret, payload, hashlib.sha256).hexdigest()
        if tamper:
            mac = ("0" if mac[0] != "0" else "1") + mac[1:]
        if seed_replay:
            replay_file = replay_dir / "nonces"
            replay_file.write_text(f"{issued} {nonce}\n", encoding="ascii")
            os.chown(replay_file, 0, 0)
            os.chmod(replay_file, 0o600)
        proc.stdin.write(f"DCU1 AUTH windows-admin {mac}\n")
        proc.stdin.flush()
        proc.stdin.close()
        stdout = proc.stdout.read()
        stderr = proc.stderr.read()
        code = proc.wait(timeout=5)
        return code, stdout.strip(), stderr
    finally:
        if proc.poll() is None:
            proc.kill()
            proc.wait()


def expect(label, action, expected_code, expected_frame, **kwargs):
    code, frame, _ = exchange(action, **kwargs)
    if (code, frame) != (expected_code, expected_frame):
        raise AssertionError(
            f"{label}: expected ({expected_code}, {expected_frame!r}), "
            f"got ({code}, {frame!r})"
        )
    print(f"PASS: {label}")


expect("valid HMAC accepted", "get_reset_reason", 0, "AUTH-OK")
expect("invalid MAC rejected", "get_reset_reason", 2, "AUTH-FAILED", tamper=True)
expect("replayed nonce rejected", "get_reset_reason", 2, "AUTH-FAILED", seed_replay=True)
expect("reboot action remains dry-run", "reboot", 0, "DRY-RUN")
print("HMAC and replay integration passed")
