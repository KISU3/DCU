#!/usr/bin/env python3
"""LEGACY DCU-REBOOT-V1 integration probe; not compatible with current DCU1."""

import hashlib
import hmac
import os
import socket
import subprocess
import sys
import tempfile
import time
from pathlib import Path


def exchange(port: int, key: bytes, forced_mac: str | None = None) -> tuple[str, str]:
    with socket.create_connection(("127.0.0.1", port), timeout=3) as client:
        client.settimeout(3)
        stream = client.makefile("rwb", buffering=0)
        challenge = stream.readline().decode("ascii").strip()
        prefix, nonce = challenge.split(" ", 1)
        if prefix != "CHALLENGE" or len(nonce) != 64:
            raise AssertionError(f"unexpected challenge: {challenge!r}")
        expected = hmac.new(
            key, b"DCU-REBOOT-V1\n" + nonce.encode("ascii"), hashlib.sha256
        ).hexdigest()
        mac = forced_mac if forced_mac is not None else expected
        stream.write(f"REBOOT {mac}\n".encode("ascii"))
        response = stream.readline().decode("ascii").strip()
        stream.close()
        return response, expected


def main() -> int:
    if len(sys.argv) != 2:
        print(f"usage: {sys.argv[0]} /path/to/diagd", file=sys.stderr)
        return 2

    binary = str(Path(sys.argv[1]).resolve())
    key = os.urandom(32)
    with tempfile.TemporaryDirectory(prefix="dcu-diagd-test-") as temp:
        key_path = Path(temp) / "diagd.key"
        key_path.write_text(key.hex() + "\n", encoding="ascii")
        key_path.chmod(0o400)

        with socket.socket() as reservation:
            reservation.bind(("127.0.0.1", 0))
            port = reservation.getsockname()[1]

        env = os.environ.copy()
        env.update(
            DIAGD_BIND_ADDRESS="127.0.0.1",
            DIAGD_ALLOWED_CLIENT="127.0.0.1",
            DIAGD_PORT=str(port),
            DIAGD_DRY_RUN="1",
            DIAGD_HMAC_KEY_FILE=str(key_path),
        )
        server = subprocess.Popen(
            [binary], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE
        )
        try:
            deadline = time.monotonic() + 5
            while time.monotonic() < deadline:
                if server.poll() is not None:
                    raise AssertionError(f"diagd exited early: {server.stderr.read().decode()}")
                try:
                    with socket.create_connection(("127.0.0.1", port), timeout=0.2):
                        # This readiness probe is intentionally not used as a protocol request.
                        break
                except OSError:
                    time.sleep(0.05)
            else:
                raise AssertionError("diagd did not begin listening")

            valid, previous_mac = exchange(port, key)
            assert valid == "AUTHENTICATED-DRY-RUN", valid

            invalid, _ = exchange(port, key, "0" * 64)
            assert invalid == "REJECTED", invalid

            replay, _ = exchange(port, key, previous_mac)
            assert replay == "REJECTED", replay

            print("diagd protocol integration tests passed: valid HMAC, invalid HMAC, replay")
            return 0
        finally:
            server.terminate()
            try:
                server.wait(timeout=3)
            except subprocess.TimeoutExpired:
                server.kill()
                server.wait(timeout=3)


if __name__ == "__main__":
    raise SystemExit(main())
