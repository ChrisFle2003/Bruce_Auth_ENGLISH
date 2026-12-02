# Auth security model and limits

BRUCE Auth is a local experimental reference implementation, not a remote access service or audited cryptographic product. The core credential check relies on Libsodium HMAC, SHA-256, Argon2id and Secretbox plus protected local files. The extra 1,024-coordinate transformation has no demonstrated security advantage. Its rotation is reversible. No quantum-resistant security claim follows from dimension, factor-file size or version rotation.

## Protected operations

The CLI receives password bytes from a hidden terminal or explicit nonterminal FD, and hashes exact factor-file bytes; it does not accept a password CLI option or environment variable. The store checks file type, owner, hard-link count and permissions; it rejects symlinked storage paths, pairs public and secret roots through a store ID, verifies active MACs and public chains, and serializes cooperating commits with locks. A successful login updates a seed, salt, verifier and version. Backup encrypts an authenticated snapshot with a separately generated recovery key. Fixed-time equality is used for relevant digest comparisons, but whole-program timing is not constant.

## Threat boundaries

| Situation | Consequence / operational response |
|---|---|
| Attacker reads the secret root or runs as its owner | Root key and seeds may become accessible; permissions and cooperative locks are not HSM isolation or same-UID sandboxing. |
| Attacker obtains root and user state | Offline password/factor candidates can be tested. Use strong password bytes and a separately protected random factor; the technical password minimum of one byte is weak. |
| Password and factor both intercepted | The same credentials can still be reused after a version advance. Version rotation does not stop phishing or credential replay. |
| Old valid active state or complete backup replayed | Local integrity does not prove freshness. No external monotonic trust anchor exists; restoring a backup deliberately resets state. |
| Factor file changes or is lost | Login fails even with the right password. A photo or public/empty file supplies little or no secret entropy; retain an exact separate copy of a random factor. |
| Store and recovery material lost | There is no password reset or reconstruction mechanism; test recovery into an empty destination with artificial data. |
| Process memory, swap or dump read | Secrets may be present despite buffer erasure; no complete protection for registers, copies, swap or core dumps. |
| Slow workload or malicious inputs | Argon uses 64 MiB per derivation, two cooperative KDF slots exist, history and snapshot work grow, locks have no timeout, and there is no network rate limit or automatic pruning. |
| Network filesystem or real power loss | Lock, rename and sync assumptions may fail. Process-abort tests do not establish hardware power-loss durability. |

Unknown-user and known-user paths may differ in timing. This implementation has no session, challenge-response protocol, online abuse protection, service authorization, HSM, or secure network transport. The local password/factor login is the only supported authentication workflow. The keyed transformation, rotation, KDF composition and backup handling require independent security review before a sensitive deployment. Historic test reports are evidence for their specific builds and inputs, not a blanket certification.

See the [protocol](protocol.md) for precise fields and limits, the [usage guide](README.md) for store operation, the [historical reports](history/README.md) for past fault/sanitizer campaigns, and the [power-loss plan](power-loss-preparation.md) for a check that has not been run. No current Auth build or test was possible in this copy because Libsodium development files were absent.
