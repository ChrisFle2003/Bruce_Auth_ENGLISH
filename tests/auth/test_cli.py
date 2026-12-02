#!/usr/bin/env python3
"""Black-box CLI acceptance tests; uses real crypto and isolated temporary stores."""
import os
import pty
import select
import signal
import termios
import time
import pathlib
import subprocess
import sys
import tempfile
import unittest

EXE = sys.argv.pop(1)

class CLI(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(prefix="bruce-auth-cli-")
        self.base = pathlib.Path(self.tmp.name)
        self.db = self.base / "db"
        self.secret = self.base / "secret"
        self.factor = self.base / "factor"
        self.factor.write_bytes(b"private exact bytes\x00\xff")
        self.call("init")

    def tearDown(self):
        self.tmp.cleanup()

    def call(self, cmd, *args, password=None, expected=0):
        argv = [EXE, cmd, "--db", str(self.db), "--secret-store", str(self.secret), *map(str, args)]
        if password is not None:
            argv += ["--password-fd", "0"]
        r = subprocess.run(argv, input=password, capture_output=True, timeout=30)
        self.assertEqual(r.returncode, expected, (r.returncode, r.stdout, r.stderr))
        if password:
            self.assertNotIn(password, r.stdout + r.stderr)
        return r

    def register(self):
        return self.call("register", "--user", "Alice", "--factor-file", self.factor, password=b"secret password")

    def test_legacy_kdf_slots_with_owner_permissions_are_repaired(self):
        self.register()
        for name in (".kdf-0", ".kdf-1"):
            slot = self.secret / name
            if not slot.exists():
                slot.write_bytes(b"")
            for mode in (0, 0o200, 0o400):
                os.chmod(slot, mode)
                self.call("login", "--user", "Alice", "--factor-file", self.factor,
                          password=b"secret password")
                self.assertEqual(slot.stat().st_mode & 0o777, 0o600)
        self.assertIn(b"version=7", self.call("status", "--user", "Alice").stdout)

    def test_legacy_member_lock_with_owner_permissions_is_repaired(self):
        self.register()
        member = self.secret / ".members.lock"
        if not member.exists():
            member.write_bytes(b"")
        os.chmod(member, 0)
        self.call("register", "--user", "Bob", "--factor-file", self.factor,
                  password=b"secret password")
        self.call("backup", "--out", self.base / "archive",
                  "--recovery-key-out", self.base / "key")
        self.assertEqual(member.stat().st_mode & 0o777, 0o600)

    def test_legacy_lock_repair_rejects_unsafe_file_types_and_links(self):
        self.register()
        slot = self.secret / ".kdf-0"
        if slot.exists():
            slot.unlink()
        outside = self.base / "outside"
        outside.write_bytes(b"")
        os.chmod(outside, 0)
        slot.symlink_to(outside)
        self.call("login", "--user", "Alice", "--factor-file", self.factor,
                  password=b"secret password", expected=1)
        self.assertEqual(outside.stat().st_mode & 0o777, 0)
        slot.unlink()
        os.link(outside, slot)
        self.call("login", "--user", "Alice", "--factor-file", self.factor,
                  password=b"secret password", expected=1)
        self.assertEqual(outside.stat().st_mode & 0o777, 0)
        slot.unlink()
        os.chmod(outside, 0o644)
        slot.write_bytes(b"")
        os.chmod(slot, 0o644)
        self.call("login", "--user", "Alice", "--factor-file", self.factor,
                  password=b"secret password", expected=1)
        self.assertEqual(slot.stat().st_mode & 0o777, 0o644)
        slot.unlink()
        slot.mkdir()
        self.call("login", "--user", "Alice", "--factor-file", self.factor,
                  password=b"secret password", expected=1)
        slot.rmdir()
        os.mkfifo(slot, 0o600)
        self.call("login", "--user", "Alice", "--factor-file", self.factor,
                  password=b"secret password", expected=1)

    def test_legacy_member_lock_rejects_unsafe_links_without_recovery_output(self):
        self.register()
        member = self.secret / ".members.lock"
        if member.exists():
            member.unlink()
        outside = self.base / "outside-member"
        outside.write_bytes(b"")
        os.chmod(outside, 0)
        archive, key = self.base / "archive", self.base / "key"
        member.symlink_to(outside)
        self.call("backup", "--out", archive, "--recovery-key-out", key,
                  expected=1)
        self.assertFalse(archive.exists() or key.exists())
        self.assertEqual(outside.stat().st_mode & 0o777, 0)
        member.unlink()
        os.link(outside, member)
        self.call("backup", "--out", archive, "--recovery-key-out", key,
                  expected=1)
        self.assertFalse(archive.exists() or key.exists())
        self.assertEqual(outside.stat().st_mode & 0o777, 0)

    def test_login_and_restart(self):
        self.register()
        self.call("login", "--user", "Alice", "--factor-file", self.factor, password=b"wrong", expected=2)
        self.assertIn(b"version=1", self.call("status", "--user", "Alice").stdout)
        self.call("login", "--user", "Alice", "--factor-file", self.factor, password=b"secret password")
        self.assertIn(b"version=2", self.call("status", "--user", "Alice").stdout)

    def test_exact_file_and_password_bytes(self):
        self.register()
        self.factor.write_bytes(b"changed")
        self.call("login", "--user", "Alice", "--factor-file", self.factor, password=b"secret password", expected=2)
        self.call("register", "--user", "Bob", "--factor-file", self.factor, password=b"p\x00ass\n")
        self.call("login", "--user", "Bob", "--factor-file", self.factor, password=b"p\x00ass\n")

    def test_parallel_logins(self):
        self.register()
        argv = [EXE, "login", "--db", str(self.db), "--secret-store", str(self.secret), "--user", "Alice", "--factor-file", str(self.factor), "--password-fd", "0"]
        children = [subprocess.Popen(argv, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE) for _ in range(2)]
        for p in children:
            p.stdin.write(b"secret password")
            p.stdin.close()
            p.stdin = None
        for p in children:
            output = p.communicate(timeout=30)
            self.assertEqual(p.returncode, 0, output)
        self.assertIn(b"version=3", self.call("status", "--user", "Alice").stdout)

    def active(self):
        return next(self.secret.glob("u-*"))

    def test_rejects_tampered_public_record(self):
        self.register()
        p = next(self.db.glob("r-*"))
        original = p.read_bytes()
        for value in (b"", b"bad", b"x" * 4097, original + b"extra"):
            p.write_bytes(value)
            self.call("status", "--user", "Alice", expected=1)
        p.write_bytes(original)
        self.call("status", "--user", "Alice")

    def test_rejects_active_symlink_hardlink_and_permissions(self):
        self.register()
        active = self.active()
        original = active.read_bytes()
        os.chmod(active, 0o644)
        self.call("status", "--user", "Alice", expected=1)
        os.chmod(active, 0o600)
        hard = self.base / "hard"
        os.link(active, hard)
        self.call("status", "--user", "Alice", expected=1)
        hard.unlink()
        active.unlink()
        hard.write_bytes(original)
        os.chmod(hard, 0o600)
        active.symlink_to(hard)
        self.call("status", "--user", "Alice", expected=1)

    def test_rejects_truncated_active_and_root(self):
        self.register()
        active = self.active()
        original = active.read_bytes()
        active.write_bytes(original[:-1])
        self.call("status", "--user", "Alice", expected=1)
        active.write_bytes(original)
        root = self.secret / ".root"
        root.write_bytes(root.read_bytes()[:-1])
        self.call("status", "--user", "Alice", expected=1)

    def test_factor_size_and_type_limits(self):
        with self.factor.open("wb") as f:
            f.truncate((1 << 30) + 1)
        self.call("register", "--user", "Alice", "--factor-file", self.factor, password=b"secret", expected=1)
        self.factor.unlink()
        os.mkfifo(self.factor)
        self.call("register", "--user", "Alice", "--factor-file", self.factor, password=b"secret", expected=1)

    def test_restore_wrong_key_and_no_overwrite(self):
        self.register()
        backup, key = self.base / "backup", self.base / "key"
        self.call("backup", "--out", backup, "--recovery-key-out", key)
        original_key = key.read_bytes()
        key.write_bytes(b"x" * 32)
        self.call("restore", "--in", backup, "--recovery-key-file", key, expected=1)
        key.write_bytes(original_key)
        self.call("restore", "--in", backup, "--recovery-key-file", key, expected=1)
        self.call("backup", "--out", backup, "--recovery-key-out", key, expected=1)
        self.call("status", "--user", "Alice")

    def test_secret_replay_is_documented_not_prevented(self):
        self.register()
        active = self.active()
        old = active.read_bytes()
        self.call("login", "--user", "Alice", "--factor-file", self.factor, password=b"secret password")
        active.write_bytes(old)
        self.assertIn(b"version=1", self.call("status", "--user", "Alice").stdout)

    def test_trailing_directory_separators(self):
        self.register()
        r = subprocess.run([EXE, "status", "--db", str(self.db) + "/", "--secret-store", str(self.secret) + "/", "--user", "Alice"], capture_output=True, timeout=30)
        self.assertEqual(r.returncode, 0, r.stderr)

    def test_public_only_rollback_rejected(self):
        self.register()
        original = next(self.db.glob("r-*")).read_bytes()
        previous = set(self.db.glob("r-*"))
        self.call("login", "--user", "Alice", "--factor-file", self.factor, password=b"secret password")
        current = next(iter(set(self.db.glob("r-*")) - previous))
        current.write_bytes(original)
        self.call("status", "--user", "Alice", expected=1)

    def test_exact_1024_byte_password(self):
        password = b"z" * 1024
        self.call("register", "--user", "Alice", "--factor-file", self.factor, password=password)
        self.call("login", "--user", "Alice", "--factor-file", self.factor, password=password)

    def test_ancestor_symlink_and_lockfile_types(self):
        self.register()
        link = self.base / "alias"
        link.symlink_to(self.base, target_is_directory=True)
        old_db = self.db
        self.db = link / "db"
        self.call("status", "--user", "Alice", expected=1)
        self.db = old_db
        lock = self.secret / ".lock"
        lock.unlink()
        os.mkfifo(lock, 0o600)
        self.call("status", "--user", "Alice", expected=1)
        lock.unlink()
        lock.symlink_to(self.secret / ".root")
        self.call("status", "--user", "Alice", expected=1)

    def terminal(self, interrupt=False):
        argv = [EXE, "register", "--db", str(self.db), "--secret-store", str(self.secret), "--user", "Alice", "--factor-file", str(self.factor)]
        pid, master = pty.fork()
        if pid == 0:
            os.execv(EXE, argv)
        output = b""
        reaped = False
        try:
            deadline = time.monotonic() + 10
            while b"Password: " not in output:
                self.assertLess(time.monotonic(), deadline)
                if select.select([master], [], [], 0.1)[0]:
                    output += os.read(master, 4096)
            self.assertFalse(termios.tcgetattr(master)[3] & termios.ECHO)
            if interrupt:
                os.kill(pid, signal.SIGTERM)
            else:
                os.write(master, b"tty-secret-password\n")
            deadline = time.monotonic() + 10
            while True:
                result, status = os.waitpid(pid, os.WNOHANG)
                if result:
                    reaped = True
                    break
                self.assertLess(time.monotonic(), deadline)
                time.sleep(0.01)
            self.assertEqual(os.waitstatus_to_exitcode(status), 143 if interrupt else 0)
            self.assertTrue(termios.tcgetattr(master)[3] & termios.ECHO)
            while select.select([master], [], [], 0)[0]:
                try:
                    chunk = os.read(master, 4096)
                except OSError:
                    break
                if not chunk:
                    break
                output += chunk
            self.assertNotIn(b"tty-secret-password", output)
        finally:
            os.close(master)
            if not reaped:
                try:
                    os.kill(pid, signal.SIGKILL)
                    os.waitpid(pid, 0)
                except ProcessLookupError:
                    pass

    def test_terminal_echo_restored(self):
        self.terminal()

    def test_terminal_echo_restored_on_signal(self):
        self.terminal(interrupt=True)

    def test_rejects_bad_inputs(self):
        self.call("register", "--user", "../bad", "--factor-file", self.factor, password=b"never-echo-this-password", expected=1)
        self.call("register", "--user", "Bob", "--factor-file", self.factor, password=b"", expected=1)
        self.call("register", "--user", "Bob", "--factor-file", self.factor, password=b"x" * 1025, expected=1)
        self.call("login", "--password", "DO_NOT_ECHO", expected=1)

if __name__ == "__main__":
    unittest.main()
