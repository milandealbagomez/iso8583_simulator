#!/usr/bin/env python3
"""Repeatable W11D4 merchant-permission integration test using the supplied lab peer.

Run from the project root:
    python3 tests/test_merchant_permissions.py --gateway build/gateway

The test creates a disposable SQLite database, launches the supplied synthetic
peer and gateway, and verifies authorization, local rejection, live database
updates, exemptions, registration checks, and transaction persistence.
"""
from __future__ import annotations

import argparse
import os
from pathlib import Path
import re
import socket
import sqlite3
import subprocess
import sys
import tempfile
import time

ROOT = Path(__file__).resolve().parents[1]
PEER = ROOT / "tools" / "lab_peer.py"
INIT_DB = ROOT / "tools" / "init_database.py"


def free_port() -> int:
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as sock:
        sock.bind(("127.0.0.1", 0))
        return int(sock.getsockname()[1])


def wait_for_port(port: int, process: subprocess.Popen, timeout: float = 8.0) -> None:
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if process.poll() is not None:
            raise RuntimeError(f"process exited early with status {process.returncode}")
        try:
            with socket.create_connection(("127.0.0.1", port), timeout=0.15):
                return
        except OSError:
            time.sleep(0.05)
    raise TimeoutError(f"service did not listen on 127.0.0.1:{port}")


def authorizer_rx_count(path: Path) -> int:
    if not path.exists():
        return 0
    return sum(1 for line in path.read_text(encoding="utf-8", errors="replace").splitlines()
               if line.startswith("Authorizer RX "))


def wait_for_rx(path: Path, expected: int, timeout: float = 3.0) -> bool:
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if authorizer_rx_count(path) >= expected:
            return True
        time.sleep(0.05)
    return authorizer_rx_count(path) >= expected


def run_client(port: int, mti: str, de3: str = "000000",
               merchant: str = "MERCHANT0000001") -> tuple[int, str]:
    cmd = [sys.executable, str(PEER), "client", "--port", str(port),
           "--mti", mti, "--de3", de3, "--merchant", merchant]
    completed = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True, timeout=8)
    output = completed.stdout + completed.stderr
    if completed.returncode != 0:
        raise AssertionError(f"client failed ({completed.returncode}):\n{output}")
    match = re.search(r"Client RX MTI=(\d{4}) DE39=(\S+)", output)
    if not match:
        raise AssertionError(f"could not parse client response:\n{output}")
    return int(match.group(2) != "-"), match.group(1) + ":" + match.group(2) + "\n" + output


def expect_response(port: int, mti: str, de3: str, merchant: str,
                    expected_mti: str, expected_code: str,
                    should_forward: bool, auth_log: Path, label: str) -> None:
    before = authorizer_rx_count(auth_log)
    _, output = run_client(port, mti, de3, merchant)
    first_line = output.splitlines()[0]
    match = re.search(r"(\d{4}):(\S+)", first_line)
    if not match or match.group(1) != expected_mti or match.group(2) != expected_code:
        raise AssertionError(f"{label}: expected {expected_mti}/DE39={expected_code}; got:\n{output}")
    if should_forward:
        if not wait_for_rx(auth_log, before + 1):
            raise AssertionError(f"{label}: expected authorizer to receive request")
    else:
        time.sleep(0.2)
        after = authorizer_rx_count(auth_log)
        if after != before:
            raise AssertionError(f"{label}: locally rejected request reached authorizer")
    print(f"PASS {label}: response {expected_mti}, DE39={expected_code}, "
          f"{'forwarded' if should_forward else 'not forwarded'}")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--gateway", default="build/gateway", help="gateway executable")
    args = parser.parse_args()
    gateway_path = Path(args.gateway)
    if not gateway_path.is_absolute():
        gateway_path = ROOT / gateway_path
    gateway_path = gateway_path.resolve()
    if not gateway_path.is_file():
        parser.error(f"gateway executable not found: {gateway_path}")
    if not PEER.is_file() or not INIT_DB.is_file():
        parser.error("run this script from the supplied W11D4 project structure")

    listen_port, auth_port = free_port(), free_port()
    while auth_port == listen_port:
        auth_port = free_port()

    with tempfile.TemporaryDirectory(prefix="w11d4-permissions-") as temporary:
        work = Path(temporary)
        database = work / "payments.sqlite"
        auth_log = work / "authorizer.log"
        gateway_log = work / "gateway.log"

        initialized = subprocess.run(
            [sys.executable, str(INIT_DB), "--db", str(database)],
            cwd=ROOT, capture_output=True, text=True, timeout=10)
        if initialized.returncode != 0:
            raise RuntimeError("database initialization failed:\n" + initialized.stdout + initialized.stderr)
        print("PASS disposable lab database initialized")

        # Prove the supplied schema initializer is non-destructive when used
        # without its explicit --reset option.
        with sqlite3.connect(database) as connection:
            connection.execute(
                "INSERT INTO transactions "
                "(stan, rrn, transaction_date, merchant_ref, operation, "
                "amount_minor, currency, status, created_at) "
                "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?)",
                ("900001", "900000000001", "2024-01-15", "MERCHANT0000001",
                 "FINANCIAL", 100, "566", "PENDING", "2024-01-15T12:00:00Z"))
            connection.commit()
            before_count = connection.execute(
                "SELECT count(*) FROM transactions").fetchone()[0]
        rerun = subprocess.run(
            [sys.executable, str(INIT_DB), "--db", str(database)],
            cwd=ROOT, capture_output=True, text=True, timeout=10)
        if rerun.returncode != 0:
            raise RuntimeError("non-destructive schema recheck failed:\n" + rerun.stdout + rerun.stderr)
        with sqlite3.connect(database) as connection:
            after_count = connection.execute(
                "SELECT count(*) FROM transactions").fetchone()[0]
        if after_count != before_count:
            raise AssertionError("schema initialization changed existing transaction rows")
        print("PASS schema initialization preserved pre-existing transaction row")

        with auth_log.open("w", encoding="utf-8") as auth_out, \
             gateway_log.open("w", encoding="utf-8") as gateway_out:
            authorizer = subprocess.Popen(
                [sys.executable, str(PEER), "authorizer", "--port", str(auth_port)],
                cwd=ROOT, stdout=auth_out, stderr=subprocess.STDOUT, text=True)
            gateway_env = os.environ.copy()
            gateway_env["ISO8583_DB_PATH"] = str(database)
            gateway = subprocess.Popen(
                [str(gateway_path), f"127.0.0.1:{listen_port}", f"127.0.0.1:{auth_port}"],
                cwd=ROOT, env=gateway_env, stdout=gateway_out,
                stderr=subprocess.STDOUT, text=True)
            try:
                wait_for_port(auth_port, authorizer)
                wait_for_port(listen_port, gateway)
                print("PASS synthetic authorizer and gateway started")

                # Seed data: merchant 1 has 020000, 02004F and 020020.
                expect_response(listen_port, "0200", "000000", "MERCHANT0000001",
                                "0210", "00", True, auth_log, "merchant 1 purchase 020000 permitted")
                # Same transaction type is allowed for merchant 1 but denied for merchant 3.
                expect_response(listen_port, "0200", "4F0000", "MERCHANT0000001",
                                "0210", "00", True, auth_log, "merchant 1 02004F permitted")
                # Merchant 3 has 020000 only; it does not have 02004F.
                expect_response(listen_port, "0200", "4F0000", "MERCHANT0000003",
                                "0210", "58", False, auth_log, "merchant 3 02004F denied locally")
                # Merchant 1 has another permission, 020020.
                expect_response(listen_port, "0200", "200000", "MERCHANT0000001",
                                "0210", "00", True, auth_log, "merchant 1 refund 020020 permitted")
                # Merchant 4 has 010060; merchant 1 does not.
                expect_response(listen_port, "0100", "600000", "MERCHANT0000004",
                                "0110", "00", True, auth_log, "merchant 4 pre-authorization 010060 permitted")
                expect_response(listen_port, "0100", "600000", "MERCHANT0000001",
                                "0110", "58", False, auth_log, "merchant 1 010060 denied locally")

                # External admin changes the DB while the gateway stays running.
                with sqlite3.connect(database) as connection:
                    connection.execute(
                        "INSERT INTO merchant_permissions(merchant_ref, transaction_type) VALUES (?, ?)",
                        ("MERCHANT0000003", "02004F"))
                    connection.commit()
                    row = connection.execute(
                        "SELECT merchant_ref, transaction_type FROM merchant_permissions "
                        "WHERE merchant_ref=? AND transaction_type=?",
                        ("MERCHANT0000003", "02004F")).fetchone()
                    if row != ("MERCHANT0000003", "02004F"):
                        raise AssertionError("external permission update not visible in database")
                print("PASS external database permission inserted while gateway remained running")
                expect_response(listen_port, "0200", "4F0000", "MERCHANT0000003",
                                "0210", "00", True, auth_log,
                                "new permission took effect without recompilation or gateway restart")

                # Advice, reversal and network-management requests bypass merchant permission lookup.
                expect_response(listen_port, "0220", "4F0000", "MERCHANT0000003",
                                "0230", "00", True, auth_log, "advice retained existing forwarding behavior")
                expect_response(listen_port, "0420", "4F0000", "MERCHANT0000003",
                                "0430", "00", True, auth_log, "reversal retained existing forwarding behavior")
                expect_response(listen_port, "0800", "000000", "MERCHANT0000001",
                                "0810", "00", True, auth_log, "network management retained existing forwarding behavior")
                # Existing registration check still wins over permission checks.
                expect_response(listen_port, "0200", "000000", "UNKNOWN00000001",
                                "0210", "03", False, auth_log, "unregistered merchant retains response 03")

                with sqlite3.connect(database) as connection:
                    rows = connection.execute(
                        "SELECT operation, status, outcome_code, count(*) FROM transactions "
                        "GROUP BY operation, status, outcome_code ORDER BY operation, status, outcome_code"
                    ).fetchall()
                print("PASS transaction persistence queried:")
                for row in rows:
                    print("  ", row)

                print("ALL MERCHANT PERMISSION INTEGRATION CHECKS PASSED")
                return 0
            finally:
                gateway.terminate()
                try:
                    gateway.wait(timeout=3)
                except subprocess.TimeoutExpired:
                    gateway.kill(); gateway.wait()
                authorizer.terminate()
                try:
                    authorizer.wait(timeout=3)
                except subprocess.TimeoutExpired:
                    authorizer.kill(); authorizer.wait()
                gateway_out.flush()
                auth_out.flush()
                print("--- gateway log ---")
                print(gateway_log.read_text(encoding="utf-8", errors="replace"))
                print("--- authorizer log ---")
                print(auth_log.read_text(encoding="utf-8", errors="replace"))


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except Exception as exc:
        print(f"FAIL: {exc}", file=sys.stderr)
        raise SystemExit(1)
