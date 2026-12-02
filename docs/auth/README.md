# BRUCE Auth v1: experimental local addon

Auth registers a user with password bytes and the exact bytes of a factor file, then verifies and advances the stored version on each successful login. It produces no session token and runs no network service. The 1,024-coordinate representation is a keyed deterministic intermediate value, not trained ML or a proven security improvement over conventional HMAC/Argon2id. The numerical `project/` directory is unrelated.

## Build

On Linux, provide CMake 3.20+, a C++20 compiler, `make`, pkg-config, Threads, Python 3 for tests and Libsodium >=1.0.18 **development headers, library and pkg-config metadata**. From the repository root:

```bash
cmake --preset auth-release
cmake --build --preset auth-release -j2
ctest --preset auth-release
./build/auth-release/bruce-auth --help
```

The build writes `build/auth-release/`; CTest uses synthetic temporary data. CMake does not install or download packages. The `auth-local-release` preset can substitute for `auth-release` when official x86-64 Libsodium files are already available under `local-deps/libsodium/`. They are ignored by Git and absent in this copy; the local preset is not a fresh-checkout setup route. Auth tests were **not run in this review** because neither local nor system development files were present. The numerical core builds separately without Libsodium.

## Local workflow

The following commands use an interactive terminal for password input and write an artificial local store. Run from the repository root **after the `auth-release` build**, with access to `/dev/urandom` and a suitable local filesystem. They create temporary files; preserve the factor and recovery key if you need to use the store again.

```bash
AUTH="$PWD/build/auth-release/bruce-auth"
AUTH_WORK="$(mktemp -d)"
head -c 32 /dev/urandom > "$AUTH_WORK/factor.bin"
chmod 600 "$AUTH_WORK/factor.bin"
"$AUTH" init --db "$AUTH_WORK/db" --secret-store "$AUTH_WORK/secrets"
"$AUTH" register --db "$AUTH_WORK/db" --secret-store "$AUTH_WORK/secrets" --user ExampleUser --factor-file "$AUTH_WORK/factor.bin"
"$AUTH" login --db "$AUTH_WORK/db" --secret-store "$AUTH_WORK/secrets" --user ExampleUser --factor-file "$AUTH_WORK/factor.bin"
"$AUTH" status --db "$AUTH_WORK/db" --secret-store "$AUTH_WORK/secrets" --user ExampleUser
"$AUTH" backup --db "$AUTH_WORK/db" --secret-store "$AUTH_WORK/secrets" --out "$AUTH_WORK/snapshot.bin" --recovery-key-out "$AUTH_WORK/recovery.key"
"$AUTH" restore --db "$AUTH_WORK/restored-db" --secret-store "$AUTH_WORK/restored-secrets" --in "$AUTH_WORK/snapshot.bin" --recovery-key-file "$AUTH_WORK/recovery.key"
```

`register` creates version 1; each accepted `login` advances it. Restore requires new empty destinations and the separate recovery key; it does not reset or restore the external password or factor file. The backup contains the store's root key. Keep backup and recovery key apart. Never store real passwords in command arguments. Interactive input suppresses terminal echo and removes the terminal newline. For automation, `--password-fd N` reads **exact bytes through EOF**, including any newline or NUL, from a nonterminal descriptor; close the producing end.

## Operations and boundaries

Both store roots must be named and disjoint, with existing parent directories. The implementation requires owner-controlled `0700` directories and single-link regular `0600` files, rejects symlinks in store paths and uses local locks, atomic rename, and file/directory `fsync`. It expects a local filesystem with those semantics; no NFS guarantee or lock timeout. A blocked authorized process can delay others. History grows with successful logins; automatic pruning is not implemented. Backups have a 256 MiB plaintext limit and require more than that amount of working memory during validation/encryption.

Usernames are case-sensitive, 1–64 ASCII letters, digits, `_` or `-`. Passwords are 1–1,024 bytes (the minimum is a parser limit, not a strength recommendation). Factor files are regular files of up to 1 GiB. If a factor changes byte-for-byte, login fails; a public or empty factor does not supply secret entropy. Copies of root key and user seed enter process memory. Two cooperative KDF slots constrain simultaneous expensive computations; there is no remote rate limiter.

| Exit | Meaning |
|---:|---|
| 0 | Completed, including successful authentication and version advance |
| 1 | Input, integrity, path, resource or other operating error |
| 2 | Authentication rejected without advancing version |
| 3 | Active record may have been committed, but durability is unclear: reopen and inspect `status` before retrying |

The library exposes `AuthService` (`register_user`, `authenticate_and_advance`, `status`, `backup`) and `LocalSecretStore` (`initialize`, `restore`, `transaction`) through [`auth.hpp`](../../include/bruce/auth/auth.hpp). `SecretStore` and `StoreTransaction` are extension interfaces, but the supplied backend is local. For command options and scripting, see the [CLI reference](../cli.md#authentication-command-reference); for exact formats, [protocol](protocol.md); for security limits, [security](security.md). [Historical audits](history/README.md) and the [unexecuted power-loss plan](power-loss-preparation.md) are separate evidence.
