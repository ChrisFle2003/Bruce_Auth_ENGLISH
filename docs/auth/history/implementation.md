# BRUCE Auth v1 implementation ledger

> Historical record: commands and counts apply to the runs at the time. Old build paths are described in the [repository map](../../repository-layout.md); use the [current guide](../README.md) for new builds.


Spec: approved BRUCE Auth v1 plan in this conversation.
Execution: inline, test-first. No Git metadata available; work in requested folder.
No automatic dependency installations/downloads.

Tasks: crypto contract; durable store; auth/CLI; backup/restore; integration/security comparison.
Pre-flight: crypto produces canonical records consumed by store and service; service owns advancement, store owns commit.
Ruling: use strict binary records rather than existing minijson, which is not suitable for security metadata.
Ruling: Linux/POSIX local reference only; same-UID/root compromise is outside the isolation boundary.
Ruling: stable store-wide flock serializes separate descriptors across threads/processes; process mutex also protects operations.
Ruling: absent official libsodium headers must not be bypassed in the shipped build. Any temporary ABI verification is reported separately.

Crypto: initial test failed for absent interface; six behavior checks subsequently passed against installed runtime. Independent Python hashlib/HMAC + runtime Argon2 produced fixed vectors now pinned in C++ tests.
Store: initial link failure for absent implementation; seven store checks pass.
Service/CLI: missing implementation initially failed; register/login/backup/restore checks and ten CLI scenarios pass. One test incorrectly looked for a one-byte password in generic error text; replaced its input with a distinctive secret fixture.
Fault injection: real fsync wrapper and child process termination exercise all four login durability boundaries, plus uncertain-transaction quarantine.
Ruling: backups include only authenticated reachable history; malformed orphan public records are inert. Regression reproduced restore failure before correction, then passed.
Codec boundary regression reproduced unchecked integer append at 256MiB; fixed all writes to share the same size check.
Ruling: init/restore publish the final secret ready marker by atomic rename; post-rename sync failures are CommitUnclear as well.

Independent review: no critical auth bypass found; important restore issues were index-free O(users*records) search and missing full-history validation. Reproduced missing-predecessor acceptance, then indexed records and validated each chain to zero before writes. Added 256-account restore fixture.
Review boundary issue: 256MiB snapshot envelope incorrectly shared the plaintext bound. Added exact-limit framing regression; envelope allows the required 48-byte overhead.
Additional tests: 16 black-box CLI scenarios including PTY echo/signal restoration, exact1024-byte acceptance, lock FIFO/symlink, public-only rollback rejection and explicit secret-replay limitation. Added short-write, write/rename/close failures and malformed authenticated recovery payloads.

Trailing-separator regression: reproduced rejection of valid store paths ending in /; normalize trailing separators before protected directory traversal.

Final verification:
- Default/core build: cmake -S . -B /tmp/bruce-auth-core -DBRUCE_BUILD_AUTH=OFF -DCMAKE_BUILD_TYPE=Debug; build → exit0; ctest → 1/1 pass (assertions enabled).
- Auth Release against real installed runtime with temporary ABI-only development declarations: cmake --build /tmp/bruce-auth-abi/build -j4 → exit0; ctest --test-dir /tmp/bruce-auth-abi/build --output-on-failure → 8/8 pass, including16 CLI cases. No compiler diagnostics.
- Auth Debug + UndefinedBehaviorSanitizer, same temporary ABI setup: build → exit0; ctest --test-dir /tmp/bruce-auth-abi/ubsan --output-on-failure → 8/8 pass, no sanitizer failures.
- Missing pkg-config/development installation: regular BRUCE_BUILD_AUTH=ON configure → exit1 with explicit dependency message.
- Metadata-present/header-missing fixture initially configured successfully (regression); added actual header/link probe. Configure now → exit1 with explicit development-header/library message.
- No packages installed/downloaded; no supported-header build claim. Official development headers remain an environment prerequisite.
Tasks complete in working folder; no Git metadata, commits, merge, or publication.


Official-header follow-up (2026-12-01): user explicitly authorized libsodium-dev installation. sudo failed due to environment no-new-privileges; no restriction was changed. Official Debian libsodium-dev and libsodium23 packages 1.0.18-1+deb13u1 downloaded via APT, development archive SHA256 matched package index, extracted locally under build-auth-deps. No temporary ABI declarations used in fresh official builds.
- build-auth-official Release: configure0, build0, CTest0; 8/8 pass, 16 CLI scenarios, no warnings, 8.94s.
- build-auth-official-ubsan Debug: configure0, build0, CTest0; 8/8 pass, 16 CLI scenarios, no UBSan findings or warnings, 20.51s. Core assertions enabled in Debug; Auth test checks remain active under NDEBUG.
- Compiler include flags and executable linkage confirmed local official package paths. System package database remains unchanged; those local package files belonged to that older workspace and are absent from this copy.

Extended security-test follow-up (2026-12-01): connected the already prepared concurrency, lifecycle-fault, and independent-reference tests to CMake. GCC trace-pc fuzz campaigns remain optional under `BRUCE_AUTH_BUILD_FUZZ=ON`. The first ASan/LSan run failed on all 12 then-configured targets because LeakSanitizer cannot run under the environment's `ptrace`; rerunning with `detect_leaks=0` passed and does not establish leak freedom. Fresh incremental builds with official Libsodium headers passed Release CTest 11/11, Debug+UBSan CTest 11/11, and Debug+ASan/UBSan CTest 15/15. Four separate ASan fuzz runs of 5,000 inputs each passed. The lifecycle matrix passed 118 injected crash/error/partial-write scenarios at 51 call positions. The mixed concurrency test passed three times under TSan without a race report. The independent Python oracle matched 16 synthetic cases and the targeted synthetic secret scan found no matches in public files, CLI output, or encrypted backups. Details, commands, limitations and measurements: `docs/auth/history/verification.md`.

Final read-only test review found two harness assurance flaws and one wording error. The concurrent registration test now suppresses only the expected duplicate-user error; all other errors fail. The fuzz campaign now samples its fixed valid seed every 32 cases and asserts acceptance, instead of drawing a possibly invalid mutated corpus entry. The 118 fault count is documented as scenarios at 51 unique call positions. Before the fuzz fix, `snapshot 128 424242` passed with only 3 accepted inputs; after the fix it passed with 5, including four guaranteed controls. Rebuilt and repeated the affected sanitizer suites after the changes.
