# Historical verification with official Libsodium headers

**Historical report (1 December 2026).** This records tests run in an earlier working tree with locally extracted official Libsodium 1.0.18 packages. Those development files, old builds and their logs are absent from this checkout. None of the following Auth campaigns was rerun for the present documentation work. Current build commands are in the [Auth guide](../README.md).

An attempted system package installation failed under `no new privileges`. Official package files were then extracted locally, with the development package hash compared against the APT index. Fresh Release and Debug+UBSan builds using official headers passed their then-current 8/8 CTest targets (including 16 CLI cases) with no reported compiler or sanitizer errors. An earlier temporary ABI-declaration test was superseded by these official-header builds; it is not a supported dependency route.

## Extended security checks

The later configuration added concurrency, lifecycle fault and independent-reference tests. Recorded results were Release 11/11, Debug+UBSan 11/11 and Debug+ASan/UBSan 15/15 CTest targets (the last includes four short parser fuzz tests), all passing. A TSan-instrumented mixed concurrency test passed three times without a reported race; it did not instrument the external Libsodium library. The first LeakSanitizer attempt failed for environment `ptrace` reasons, even on the core test. ASan was rerun with leak detection disabled: this tests memory-access errors but **does not establish leak freedom**.

Four additional GCC trace-pc campaigns used 5,000 synthetic inputs each and seed `20261201`:

| Mode | Accepted | Rejected as malformed | New corpus items |
|---|---:|---:|---:|
| `codec` | 1,016 | 3,984 | 16 |
| `envelope` | 157 | 4,843 | 5 |
| `snapshot` | 168 | 4,832 | 22 |
| `records` | 208 | 4,792 | 23 |

Snapshot/record cases re-sealed mutated plaintext with an artificial valid key to reach parsing behind the Secretbox check. Every 32nd case was a valid control. These are bounded campaigns, not LLVM libFuzzer or a proof of complete path coverage. The lifecycle matrix ran 118 injected abort/error/partial-write scenarios at 51 unique write/sync/rename call positions. Independent Python hashlib/HMAC and Argon reference checks matched 16 synthetic cases. The targeted scan did not find selected artificial secrets in public records, CLI output or encrypted backups. These observations are limited to the inputs and environment. Process termination is **not** a hardware power-loss test; see the [unexecuted plan](../power-loss-preparation.md).
