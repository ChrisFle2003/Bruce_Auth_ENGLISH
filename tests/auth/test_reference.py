#!/usr/bin/env python3
"""Independent, deterministic crypto oracle and artificial-only leak checks.

Usage: test_reference.py PROBE BRUCE_AUTH [OFFICIAL_LIBSODIUM_SO]
Only Python's standard library is needed. The oracle uses hashlib/hmac and the
official libsodium shared library's Argon2id function, never production codecs.
All credentials and stores in this test are newly created artificial fixtures.
"""

import base64
import ctypes
import dataclasses
import hashlib
import hmac
import json
import math
import pathlib
import random
import re
import struct
import subprocess
import sys
import tempfile
import time

MARKER = b"ARTIFICIAL-TEST-ONLY:"
DOMAIN = b"bruce-auth-v1"


def require(condition, message):
    if not condition:
        raise AssertionError(message)


def text(value):
    return struct.pack(">I", len(value)) + value


def domain(name):
    return text(DOMAIN) + text(name)


def sha256(value):
    return hashlib.sha256(value).digest()


def mac(key, value):
    return hmac.digest(key, value, "sha256")


@dataclasses.dataclass(frozen=True)
class Fixture:
    user: bytes
    password: bytes
    factor: bytes
    seed: bytes
    root: bytes
    salt: bytes
    version: int

    def wire(self):
        require(self.user.startswith(b"artificial_"), "fixture user lacks artificial marker")
        require(self.password.startswith(MARKER), "fixture password lacks artificial marker")
        require(len(self.user) <= 64 and len(self.password) <= 1024, "fixture exceeds wire bounds")
        require([len(self.factor), len(self.seed), len(self.root), len(self.salt)] == [32, 32, 32, 16], "fixture has invalid fixed field")
        return (struct.pack(">I64sI1024s", len(self.user), self.user, len(self.password), self.password)
                + self.factor + self.seed + self.root + self.salt + struct.pack(">Q", self.version))


def load_sodium(probe, explicit):
    if explicit:
        path = pathlib.Path(explicit).resolve(strict=True)
    else:
        result = subprocess.run(["ldd", str(probe)], capture_output=True, timeout=5, check=True)
        match = re.search(rb"libsodium\.so[^\s]*\s+=>\s+(\S+)", result.stdout)
        require(match is not None, "cannot resolve actual linked libsodium; pass its official .so path")
        path = pathlib.Path(match.group(1).decode()).resolve(strict=True)
    require(path.is_file() and path.read_bytes()[:4] == b"\x7fELF", "libsodium must be an actual ELF shared library")
    require("shim" not in str(path).lower(), "test shims are forbidden for the independent oracle")
    library = ctypes.CDLL(str(path))
    library.sodium_init.argtypes = []
    library.sodium_init.restype = ctypes.c_int
    require(library.sodium_init() >= 0, "official libsodium initialization failed")
    library.sodium_version_string.argtypes = []
    library.sodium_version_string.restype = ctypes.c_char_p
    version = library.sodium_version_string().decode("ascii")
    parsed = re.match(r"(\d+)\.(\d+)\.(\d+)", version)
    require(parsed is not None and tuple(map(int, parsed.groups())) >= (1, 0, 18), "libsodium >= 1.0.18 is required")
    library.crypto_pwhash_alg_argon2id13.argtypes = []
    library.crypto_pwhash_alg_argon2id13.restype = ctypes.c_int
    algorithm = library.crypto_pwhash_alg_argon2id13()
    require(algorithm == 2, "unexpected official Argon2id13 algorithm identifier")
    library.crypto_pwhash.argtypes = [ctypes.c_void_p, ctypes.c_ulonglong,
                                    ctypes.c_void_p, ctypes.c_ulonglong,
                                    ctypes.c_void_p, ctypes.c_ulonglong,
                                    ctypes.c_size_t, ctypes.c_int]
    library.crypto_pwhash.restype = ctypes.c_int

    def argon2id(password, salt):
        # Explicit byte lengths preserve embedded NULs in the 32-byte prehash.
        require(len(password) == 32 and len(salt) == 16, "invalid independent KDF input lengths")
        output = ctypes.create_string_buffer(32)
        password_buffer = ctypes.create_string_buffer(password, len(password))
        salt_buffer = ctypes.create_string_buffer(salt, len(salt))
        result = library.crypto_pwhash(output, 32, password_buffer, len(password),
                                      salt_buffer, 3, 64 * 1024 * 1024, algorithm)
        require(result == 0, "official Argon2id computation failed")
        return output.raw

    return argon2id, version


def fingerprint(case):
    return sha256(domain(b"fingerprint") + text(case.user) + text(case.password) + case.factor)


def vector_bytes(case, value):
    rotation = value[0] & 15
    words = []
    for block in range(64):
        digest = mac(case.seed, domain(b"embedding") + value + struct.pack(">QI", case.version, block))
        for unsigned in struct.unpack(">16H", digest):
            rotated = ((unsigned << rotation) | (unsigned >> ((16 - rotation) & 15))) & 0xFFFF
            words.append(rotated if rotated < 32768 else rotated - 65536)
    require(len(words) == 1024, "independent embedding length mismatch")
    return struct.pack(">1024h", *words)


def reference(case, argon2id):
    value = fingerprint(case)
    vector = vector_bytes(case, value)
    prefix = text(case.user) + struct.pack(">Q", case.version) + value
    pepper = mac(case.root, domain(b"pepper") + text(case.user))
    credential_prehash = mac(pepper, domain(b"credential") + prefix + vector)
    binding = mac(case.seed, domain(b"baseline-state") + value + struct.pack(">Q", case.version))
    baseline_prehash = mac(pepper, domain(b"baseline") + prefix + binding)
    return {
        "fingerprint": value.hex(),
        "vector_sha256": sha256(vector).hex(),
        "verifier": argon2id(credential_prehash, case.salt).hex(),
        "baseline_verifier": argon2id(baseline_prehash, case.salt).hex(),
    }


def fixture_cases():
    base = Fixture(b"artificial_ref", MARKER + b"password\x00\xff",
                   bytes(range(32)), bytes(range(32, 64)), bytes(range(64, 96)),
                   bytes(range(96, 112)), 1)
    cases = [("pinned", base)]
    changes = {
        "user": b"artificial_ref2",
        "password": base.password + b"\x00",
        "factor": bytes([base.factor[0] ^ 1]) + base.factor[1:],
        "seed": bytes([base.seed[0] ^ 1]) + base.seed[1:],
        "root": bytes([base.root[0] ^ 1]) + base.root[1:],
        "salt": bytes([base.salt[0] ^ 1]) + base.salt[1:],
        "version": (1 << 64) - 1,
    }
    cases.extend((name, dataclasses.replace(base, **{name: value})) for name, value in changes.items())
    generator = random.Random(0x4252554345415554)

    def random_bytes(count):
        return bytes(generator.randrange(256) for _ in range(count))

    for index in range(8):
        password_length = [1, 7, 31, 255, 512, 1001, 13, 69][index]
        # Every random credential has a NUL and non-UTF-8 byte; the longest is
        # exactly the public API's 1024-byte maximum including the marker.
        password = MARKER + b"\x00\xff" + random_bytes(password_length)
        cases.append((f"random-{index}", Fixture(
            f"artificial_random_{index}_{generator.randrange(1 << 32):08x}".encode(),
            password, random_bytes(32), random_bytes(32), random_bytes(32), random_bytes(16),
            [0, 1, 255, 256, (1 << 32) + 1, (1 << 63), (1 << 64) - 1, generator.randrange(1 << 64)][index])))
    return cases


# This known-answer tuple is separate from the computed oracle. Any future
# intentional pipeline change must explicitly update these compatibility pins.
PINNED = {
    "fingerprint": "d0d5c075a826c5e3518b304ed8e7d08816fc757a30ffca676433d0324c0f8b46",
    "vector_sha256": "6d2c62fa485adb3eac28bbea5cd975ad05373a6ffb9363b8034f59a19d51018e",
    "verifier": "b80e441d26ceed3cb74cbd437ec40a92420f3cfe87b0ff41a2d0f69c8cdec210",
    "baseline_verifier": "7c9f338f088680a212dbe5ceeaae5bbc81f4ffa41795d62ee752534d2d14952d",
}


def compare_fixtures(probe, argon2id):
    cases = fixture_cases()
    payload = b"BRTEST01" + struct.pack(">I", len(cases)) + b"".join(case.wire() for _, case in cases)
    completed = subprocess.run([str(probe), "fixtures"], input=payload, capture_output=True, timeout=25)
    require(completed.returncode == 0, "artificial C++ fixture probe failed")
    require(not completed.stderr, "artificial C++ fixture probe unexpectedly wrote stderr")
    response = json.loads(completed.stdout)
    require(response.get("schema") == 1 and len(response["fixtures"]) == len(cases), "unexpected C++ fixture response")
    expected_cases = []
    for (name, case), actual in zip(cases, response["fixtures"]):
        expected = reference(case, argon2id)
        require(actual == expected, f"C++/independent Python disagreement for artificial case {name}")
        expected_cases.append(expected)
    require(expected_cases[0] == PINNED, "independent oracle disagrees with pinned compatibility tuple")
    base = expected_cases[0]
    for (name, _), result in zip(cases[1:8], expected_cases[1:8]):
        for field in ("verifier", "baseline_verifier"):
            require(result[field] != base[field], f"{name} did not bind the {field}")
        require((result["fingerprint"] != base["fingerprint"]) == (name in ("user", "password", "factor")), f"unexpected fingerprint dependency for {name}")
        require((result["vector_sha256"] != base["vector_sha256"]) == (name in ("user", "password", "factor", "seed", "version")), f"unexpected vector dependency for {name}")
    # Enforce the probe's narrow, artificial-only input boundary as well.
    for invalid in (b"", payload[:-1], payload + b"\x00", b"REALDATA" + payload[8:]):
        rejected = subprocess.run([str(probe), "fixtures"], input=invalid, capture_output=True, timeout=5)
        require(rejected.returncode != 0, "fixture probe accepted malformed artificial framing")
    return len(cases)


def secret_patterns(value):
    require(len(value) >= 16, "secret scan pattern is too short")
    return (value, value.hex().encode(), value.hex().upper().encode(), base64.b64encode(value))


def scan(data, artifacts, scope):
    for label, value in artifacts:
        for pattern in secret_patterns(value):
            require(pattern not in data, f"artificial {label} appeared in {scope}")


def cli_leakcheck(executable):
    with tempfile.TemporaryDirectory(prefix="bruce-auth-artificial-cli-reference-") as temporary:
        base = pathlib.Path(temporary)
        db, secret = base / "db", base / "secret"
        factor_path = base / "factor"
        factor = b"ARTIFICIAL-FACTOR-CLI-ONLY:\x00\xffexact bytes"
        password = MARKER + b"cli-password\x00\xff"
        user = b"artificial_cli_ref"
        factor_path.write_bytes(factor)
        artifacts = [("password", password), ("factor bytes", factor), ("factor digest", sha256(factor))]
        fingerprint_value = sha256(domain(b"fingerprint") + text(user) + text(password) + sha256(factor))
        artifacts.append(("fingerprint", fingerprint_value))
        outputs = []

        def call(command, *arguments, credential=None, expected=0):
            argv = [str(executable), command, "--db", str(db), "--secret-store", str(secret), *map(str, arguments)]
            if credential is not None:
                argv.extend(("--password-fd", "0"))
            completed = subprocess.run(argv, input=credential, capture_output=True, timeout=10)
            require(completed.returncode == expected, f"artificial CLI {command} returned an unexpected status")
            outputs.extend((completed.stdout, completed.stderr))

        def capture_state():
            root_data = (secret / ".root").read_bytes()
            require(root_data[:8] == b"BRROOT01" and len(root_data) == 72, "unexpected artificial root format")
            root = root_data[40:72]
            state = (secret / ("u-" + sha256(user).hex())).read_bytes()
            require(state[:8] == b"BRACTV01", "unexpected artificial active format")
            size = struct.unpack_from(">I", state, 40)[0]
            require(state[44:44 + size] == user, "artificial active user differs")
            version = struct.unpack_from(">Q", state, 44 + size)[0]
            seed = state[52 + size:84 + size]
            require(len(seed) == 32, "truncated artificial active seed")
            case = Fixture(user, password, sha256(factor), seed, root, b"\x00" * 16, version)
            artifacts.extend((("root key", root), ("seed", seed),
                              ("pepper", mac(root, domain(b"pepper") + text(user))),
                              ("serialized vector", vector_bytes(case, fingerprint_value))))

        call("init")
        call("register", "--user", user.decode(), "--factor-file", factor_path, credential=password)
        capture_state()
        call("status", "--user", user.decode())
        wrong_password = MARKER + b"deliberately-wrong\x00\xff"
        artifacts.append(("wrong password", wrong_password))
        call("login", "--user", user.decode(), "--factor-file", factor_path, credential=wrong_password, expected=2)
        call("login", "--user", user.decode(), "--factor-file", factor_path, credential=password)
        capture_state()
        call("status", "--user", user.decode())
        backup, recovery_key = base / "backup", base / "recovery-key"
        call("backup", "--out", backup, "--recovery-key-out", recovery_key)
        # All captured states are checked against every output, including outputs
        # emitted before their capture. Public usernames/salts/verifiers/store IDs
        # and record metadata are intentionally not classified as secrets.
        for output in outputs:
            scan(output, artifacts, "CLI output")
        public_files = list(db.iterdir())
        require(len(list(db.glob("r-*"))) == 2, "artificial CLI history did not advance exactly once")
        for path in public_files:
            scan(path.name.encode() + b"\n" + path.read_bytes(), artifacts, "public CLI store")
        scan(backup.read_bytes(), artifacts, "encrypted CLI backup")
        return {"public_files_scanned": len(public_files), "output_streams_scanned": len(outputs), "backup_scanned": True}


def resource_check(probe):
    completed = subprocess.run([str(probe), "leakcheck"], capture_output=True, timeout=15)
    require(completed.returncode == 0 and not completed.stderr, "artificial API leak/resource probe failed")
    report = json.loads(completed.stdout)
    require(report.get("schema") == 1 and report.get("synthetic_only") is True and report.get("public_scan_passed") is True, "invalid leak/resource report")
    require(report.get("successful_logins") == 3, "resource report must measure three actual successful logins")
    require([entry["records"] for entry in report["history"]] == [1, 2, 3, 4], "public history grew unexpectedly")
    sizes = [entry["bytes"] for entry in report["history"]]
    require(sizes[0] > 0 and all(sizes[i] - sizes[i - 1] == sizes[0] for i in range(1, 4)), "public history does not grow by exactly one fixed-size record per login")
    for key in ("login_ms", "baseline_verifier_ms", "embedding_verifier_ms"):
        require(len(report[key]) == 3 and all(math.isfinite(value) and value > 0 for value in report[key]), "invalid measured latency samples")
    require(report["peak_rss_kib"] > 0, "invalid actual peak RSS measurement")
    require((report["argon_memory_kib"], report["argon_passes"], report["argon_lanes"]) == (65536, 3, 1), "comparison used unexpected KDF settings")
    return report


def main():
    require(len(sys.argv) in (3, 4), "usage: test_reference.py PROBE BRUCE_AUTH [OFFICIAL_LIBSODIUM_SO]")
    probe, executable = (pathlib.Path(value).resolve(strict=True) for value in sys.argv[1:3])
    started = time.monotonic()
    argon2id, version = load_sodium(probe, sys.argv[3] if len(sys.argv) == 4 else None)
    count = compare_fixtures(probe, argon2id)
    cli = cli_leakcheck(executable)
    resources = resource_check(probe)
    print(json.dumps({"reference_cases": count, "libsodium_version": version, "cli_secret_scan": cli,
                      "resources": resources, "elapsed_seconds": round(time.monotonic() - started, 3)}, sort_keys=True))


if __name__ == "__main__":
    try:
        main()
    except Exception as error:
        # Failure messages identify only a synthetic test stage or artifact label.
        print(f"auth reference test failed: {error}", file=sys.stderr)
        sys.exit(1)
