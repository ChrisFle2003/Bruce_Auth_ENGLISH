# Hardware power-loss test plan (not executed)

**Status, 2 December 2026:** No isolated VM with a disposable virtual disk and hard power cut was verified in this documentation review; no power-loss result is claimed. Historical process-abort and injected I/O tests are different experiments. This is a plan for a separately authorized disposable environment, not an instruction to interrupt a host system or a production store.

Use a dedicated VM and test disk with no host user-data mounts. Record hypervisor, guest OS/kernel, filesystem, mount flags and virtual device. Start each case from a known snapshot with artificial account and factor. Have the guest report an I/O checkpoint over a channel separate from the test disk; hard-stop only that VM, repeat cases and evaluate actual post-restart states. A checkpoint does not prove exactly when the disk wrote data.

| Operation | Boundaries to exercise | Post-restart acceptance check |
|---|---|---|
| Init | Write `.root` and `.pair`, sync both roots, publish public then secret `.ready` | Complete store or controlled incomplete state; never manually create markers. |
| Register/login | Write/sync public record, write/sync temporary private record, rename and sync secret directory | Old or new valid version, no missing authenticated predecessor; after confirmed commit expect new version. |
| Lock creation | New `.lock`, `.kdf-*`, `.members.lock`; bounded repair of legacy lock permissions | Safe recreation/repair or controlled rejection, no unintended file type/permission acceptance. |
| Backup | Snapshot, recovery key and encrypted output with sync of parent directories | Source remains usable; a present complete backup plus key restores into empty roots. |
| Restore | Validated file writes and sync, public then secret readiness | Complete destination or controlled incomplete rejection; source/backup unchanged. |

For each outcome, inspect paired store readiness, `status`, artificial login, version and public history, and restore into a new empty destination where relevant. Preserve failed synthetic cases for diagnosis. The source also creates `.lock` using `O_CREAT|O_EXCL` before a later permission change; treat a crash in that interval as a **hypothesis to test**, not a confirmed observed defect. See [protocol](protocol.md), [store implementation](../../src/auth/store.cpp), [file operations](../../src/auth/files.hpp) and [historical verification](history/verification.md).
