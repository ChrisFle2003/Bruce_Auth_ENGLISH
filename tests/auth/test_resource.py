#!/usr/bin/env python3
"""Synthetic orphan-record backup regression and bounded resource probe."""
import json
import os
import pathlib
import resource
import subprocess
import sys
import tempfile
import time

exe = pathlib.Path(sys.argv[1]).resolve(strict=True)
asan = len(sys.argv) > 2 and sys.argv[2] == "--asan"
assert len(sys.argv) == (3 if asan else 2)

with tempfile.TemporaryDirectory(prefix="bruce-auth-artificial-resource-") as name:
    base = pathlib.Path(name)
    db, secret = base / "db", base / "secret"
    factor = base / "factor"
    factor.write_bytes(b"ARTIFICIAL-FACTOR-ONLY")
    store = ["--db", str(db), "--secret-store", str(secret)]

    def run(command, *args, password=None, limited=False):
        def restrict():
            resource.setrlimit(resource.RLIMIT_AS, (16 << 20, 16 << 20))

        started = time.perf_counter()
        result = subprocess.run(
            [str(exe), command, *store, *map(str, args)], input=password,
            capture_output=True, timeout=60,
            preexec_fn=restrict if limited and not asan else None,
        )
        return result, round((time.perf_counter() - started) * 1000, 3)

    result, _ = run("init")
    assert result.returncode == 0, "synthetic init failed"
    result, _ = run("register", "--user", "Artificial", "--factor-file", factor,
                    "--password-fd", "0", password=b"ARTIFICIAL-PASSWORD")
    assert result.returncode == 0, "synthetic registration failed"
    result, baseline_ms = run("backup", "--out", base / "baseline",
                              "--recovery-key-out", base / "baseline-key", limited=True)
    assert result.returncode == 0, "baseline backup cannot run under the selected limit"

    for index in range(100_000):
        path = db / f"r-{index:064x}"
        fd = os.open(path, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
        os.close(fd)

    result, orphan_ms = run("backup", "--out", base / "orphan-backup",
                            "--recovery-key-out", base / "orphan-key", limited=True)
    assert result.returncode == 0, (
        f"unreferenced public files blocked a bounded backup: exit {result.returncode}"
    )
    restored = ["--db", str(base / "restored-db"),
                "--secret-store", str(base / "restored-secret")]
    recovered = subprocess.run([str(exe), "restore", *restored, "--in", str(base / "orphan-backup"),
                                "--recovery-key-file", str(base / "orphan-key")],
                               capture_output=True, timeout=60)
    assert recovered.returncode == 0, "orphan-independent backup cannot be restored"
    assert len(list((base / "restored-db").glob("r-*"))) == 1, "orphan records entered backup"
    for index in range(100_000):
        path = secret / f".tmp-artificial-{index:064x}"
        fd = os.open(path, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
        os.close(fd)
    result, secret_tmp_ms = run("backup", "--out", base / "temp-backup",
                                "--recovery-key-out", base / "temp-key", limited=True)
    assert result.returncode == 0, (
        f"unreferenced secret temp files blocked a bounded backup: exit {result.returncode}"
    )
    print(json.dumps({"synthetic_orphans": 100_000, "limit_mib": None if asan else 16,
                      "baseline_ms": baseline_ms, "orphan_ms": orphan_ms,
                      "secret_tmp_ms": secret_tmp_ms,
                      "restored_records": 1}, sort_keys=True))
