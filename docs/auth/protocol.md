# `bruce-auth-v1` format and derivation

This describes the experimental local format implemented in `src/auth/crypto.cpp`, `store.cpp`, `service.cpp` and `codec.hpp`. Integers are unsigned big endian. `LP(x) = uint32_be(length(x)) || x`; text is exact bytes without Unicode normalization. `D(label) = LP("bruce-auth-v1") || LP(label)`. Parsers require exact magic, length and version; extra bytes are rejected.

## Credential derivation

```text
file = SHA256(exact factor-file bytes)
F = SHA256(D("fingerprint") || LP(user) || LP(password) || file)
B[j] = HMAC-SHA256(seed, D("embedding") || F || uint64_be(version) || uint32_be(j)), j=0..63
r = F[0] & 15
```

The 2,048 output bytes from the 64 blocks are interpreted as big-endian 16-bit words, rotated left by `r` bits, masked to 16 bits and mapped bijectively to signed 16-bit coordinates. The 1,024 coordinates are serialized back as big-endian 16-bit two's-complement `V`. There is no floating point or clamp in this Auth representation.

```text
pepper = HMAC-SHA256(root, D("pepper") || LP(user))
P = HMAC-SHA256(pepper, D("credential") || LP(user) || uint64_be(version) || F || V)
verifier = Argon2id-v1.3(P, random salt[16], m=65536 KiB, t=3, p=1, output=32)
```

The complete fingerprint participates in derivation. Rotation is not an independent cryptographic primitive; this is a keyed pseudorandom representation, not a trained semantic embedding. The `bench_auth` baseline uses a separate `baseline` domain and one HMAC state binding in place of vector construction; its output is incompatible, while root/user secrets and Argon costs stay the same.

## Files and commits

| File / magic | Contents after 8-byte magic |
|---|---|
| `.root` / `BRROOT01` | Store ID[32], root key[32] |
| `.pair` / `BRPAIR01` | Store ID[32] |
| `.ready` | Exactly store ID[32], with no magic |
| Public `r-<sha256(record)>` / `BRPUB001` | LP(user), version u64, suite u32=1, m u32=65536, t u32=3, p u32=1, salt[16], verifier[32], predecessor record hash[32], predecessor chain[32] |
| Active `u-<sha256(user)>` / `BRACTV01` | Store ID[32], LP(user), version u64, seed[32], public hash[32], chain[32], MAC[32] |

Hashes in filenames are lower-case hexadecimal. `integrity_key = HMAC-SHA256(root, D("integrity") || LP(""))`; the active MAC covers all preceding active bytes. `chain = SHA256(D("chain") || previous_chain || public_record_hash)`. Version 1 has zero predecessor fields. A successful login uses a new random seed and salt. Public records are at most 4,096 bytes; active/other secret records at most 512 bytes. Overflow and mismatched stores are rejected.

Under the process mutex and an exclusive `flock`, commit validates the existing active MAC, public hash and history, writes and syncs a new public record and DB directory, writes/syncs a temporary private record, then renames it into the active position and syncs the secret directory. The rename is the logical activation. A final sync error yields `CommitUnclear`, never an automatic rollback. Init and restore publish readiness last through atomic rename. Hardware durability also depends on the filesystem and storage device.

## Backup and restore

The backup envelope is `BRBACK01 || nonce[24] || secretbox_MAC[16] || ciphertext` using Libsodium Secretbox (XSalsa20-Poly1305) and a fresh random 32-byte recovery key. Its plaintext is `BRSNAP01 || entry_count[u32] || entries`, where each entry is `section[u32] || LP(validated filename) || LP(file contents)` and section 0 is DB, 1 is secret. Limits: 1,000,000 entries, 256 MiB plaintext and 256 MiB + 48 bytes encrypted. Restore checks sections, duplicates, suite, store pairing, hashes, MACs, active history and size bounds before writing the destination. It recreates `.ready` after writing files; `.lock`, `.ready` and temporary files are not included in the snapshot. It does not merge an existing store.
