# Historical recovery of legacy lock files

**Historical report (2 December 2026); Auth tests not repeated in this checkout.** Before protected publication was added, an interrupted operation under restrictive `umask` could leave an empty `.kdf-0`, `.kdf-1` or `.members.lock` at mode `0000`. New publication prevents further such artifacts but did not repair old stores. The synthetic before-fix CLI observations were:

| Legacy mode `0000` file | `status` exit | Login exit | Register exit | Backup exit |
|---|---:|---:|---:|---:|
| `.kdf-0` or `.kdf-1` | 0 | 1 | 1 | 0 |
| `.members.lock` | 0 | 0 | 1 | 1 |

The repaired `open_legacy_lock()` in [`files.hpp`](../../../src/auth/files.hpp) applies **only** to these three empty lock files. It opens without following a symlink and checks held inode, regular type, current UID, one link, zero length and permission bits within `0600`. Only modes `0000`, `0200`, `0400` are eligible for `0600` restoration. An inode-bound Linux `fchmodat2(AT_EMPTY_PATH)` changes the held object, followed by metadata/inode rechecks and sync. Other permissions, content, owner, link count or type are rejected without modifying the entry. If the required syscall or sync fails, there is no path-based `chmod` fallback. A race test substituted a symlink between inspection and change: only the held original inode changed; the foreign test target remained unchanged and the swapped name was rejected. CLI tests covered eligible modes and rejection of symlinks, hardlinks, `0644`, directories and FIFOs. A foreign UID was checked in code but not dynamically tested without privilege.

## Manual investigation for rejected artifacts

1. Stop **all** processes using that store so none can retain a lock on an old inode. Inspect the owners and permissions of both roots. Make an owner-only protected offline copy of both; it contains secrets.
2. Without dereferencing names, inspect type, UID, link count, mode and size of **only** `.kdf-0`, `.kdf-1` and `.members.lock`. Investigate unexpected owners, links or content; do not follow a symlink to change its target.
3. Once the cause is understood, move only the affected empty lock artifacts to a private quarantine directory outside both store roots. Do **not** remove `.lock`, `.root`, `.ready`, `u-*` or `r-*`. If ownership or integrity is in doubt, keep the store offline and obtain qualified help.
4. Check `status`, login with the real retained credentials, make a new backup and recovery key, then restore into a **new empty** test store and check its version. Retain the quarantine according to your local policy.

A malicious same-UID process can still change names while you investigate; this procedure does not isolate a compromised account. Recorded targeted CLI tests failed 2/3 before the fix and passed 4/4 after it; the final then-current Release and UBSan suites passed 20/20 each. Their old build paths and logs are unavailable in this copy. No foreign-UID, real power-loss or exhaustive same-UID adversary campaign was run; see [power-loss plan](../power-loss-preparation.md) and [security model](../security.md).
