# BRUCE Command-Line Reference

This reference describes the implementation checked on **2 December 2026**. It covers the numerical project CLI, the experimental local authentication CLI, and the lexicon project generator. Examples use Bash and should be run from the repository root unless stated otherwise.

## Contents

1. [Overview and execution paths](#overview-and-execution-paths)
2. [Requirements and installation](#requirements-and-installation)
3. [Quick start](#quick-start)
4. [Command structure and global options](#command-structure-and-global-options)
5. [Project command reference](#project-command-reference)
6. [Lexicon generator reference](#lexicon-generator-reference)
7. [Authentication command reference](#authentication-command-reference)
8. [Configuration and environment variables](#configuration-and-environment-variables)
9. [Common workflows](#common-workflows)
10. [Input, output, and scripting](#input-output-and-scripting)
11. [Exit codes and error handling](#exit-codes-and-error-handling)
12. [Troubleshooting](#troubleshooting)
13. [Developer utilities](#developer-utilities)
14. [Verification and limitations](#verification-and-limitations)

## Overview and execution paths

| Entry point | Purpose | Implementation |
|---|---|---|
| `brucev4` | Load a numerical project, inspect states, calculate results, append changes, export JSON, or select a routing action | [src/cli_main.cpp](../src/cli_main.cpp), `main()` |
| `bruce-auth` | Initialize local stores, register users, authenticate and advance their versions, inspect status, and back up or restore stores | [src/auth/cli.cpp](../src/auth/cli.cpp), `main()` |
| `python3 tools/generate_lexicon_vectors.py` | Preview or write dimensionally consistent project data from a lexicon | [tools/generate_lexicon_vectors.py](../tools/generate_lexicon_vectors.py), `parse_args()`, `main()`, `generate_project()` |

`brucev4` and `bruce-auth` are separate programs. Auth does not use the project map, and project commands do not authenticate through Auth. There is no network server, remote login protocol, runtime plugin registry, or dynamically registered command set in these entry points. Commands are dispatched explicitly in the source. No command here makes an application-level network request. `route` returns an action description; it does not execute the selected action.

The repository uses C++20 and CMake, with Python standard-library tools and tests. It has no application framework or language package-manager manifest. Libsodium is discovered through pkg-config for the optional Auth target; CMake does not install or download dependencies. No CI configuration or package installation rules were found in the active source tree.

The execution paths are:

- **Project CLI:** parse `--project` and the command → `bruce::io::load_project()` → load axes, viewer settings, core names, states, rules, and optional patches → dispatch the command → numerical functions, file append, JSON export, or routing. The project is loaded before command-specific validation, including for an unknown command.
- **Auth CLI:** validate command-specific option/value pairs → require store paths → initialize/restore directly, or construct `LocalSecretStore` and `AuthService` → validate the user and hash the factor file when needed → read the password → verify or commit through the store. A successful login writes a new active version.
- **Generator:** argparse → validate parameters and exact lexicon entries → construct deterministic project payloads → validate dimensions → print a preview, or validate the effective project, stage files, back up old files, and replace generated files.

| Active area | Role |
|---|---|
| `include/bruce/core/`, `src/core_*.cpp` | Integer vectors, axes, immutable states, and transition rules |
| `include/bruce/io/`, `src/io_project_load.cpp`, `src/io_export_json.cpp`, `src/minijson.cpp` | Project loading, limited JSON parsing, and exports |
| `include/bruce/auth/`, `src/auth/` | Auth API, cryptography, binary formats, protected file access, and CLI |
| `project/` | The generated example project, including its lexicon |
| `tools/` | Generator and a separate Windows benchmark script |
| `tests/`, `bench/` | Tests and developer measurements, not additional user-facing subcommands |
| `io/schema/` | Informational JSON schemas; they are not automatically applied by `validate` |
| `archive/` | Historical artifacts; do not use relocated CMake caches as current builds |

Sources: [project loader](../src/io_project_load.cpp), [core operations](../include/bruce/core/ops/ops.hpp), [rule evaluation](../src/core_rules.cpp), [Auth service](../src/auth/service.cpp), [Auth store](../src/auth/store.cpp), and [CMake targets](../CMakeLists.txt).

## Requirements and installation

### Build requirements

| Component | Requirements |
|---|---|
| Core CLI | CMake ≥3.20, a C++20 compiler, and a build tool |
| Included CMake presets | Unix Makefiles generator and `make` |
| Generator | Python 3 and its standard library; verified with Python 3.13.5 |
| Auth CLI | Linux, POSIX file/terminal APIs, Threads, pkg-config, and Libsodium ≥1.0.18 with development headers and a linkable library |
| Tests | Core tests build with CMake; project Python tests are enabled when Python is found. Auth tests require Python when `BUILD_TESTING=ON` |

Auth also uses Linux inotify and local filesystem locking. Its supported store environment provides working `flock`, atomic `rename`, and file/directory `fsync`. Network filesystem behavior is not guaranteed. A Visual Studio configuration exists in [CMakeSettings.json](../CMakeSettings.json), but Windows was not verified in this documentation review; Auth is explicitly rejected by CMake on non-Linux systems.

### Build from source

```bash
cmake --preset core-debug
cmake --build --preset core-debug -j2
ctest --preset core-debug
```

The Core binary is `build/core-debug/brucev4`. Debug keeps the original Core test's assertions enabled.

With a system Libsodium development installation:

```bash
cmake --preset auth-release
cmake --build --preset auth-release -j2
ctest --preset auth-release
```

This produces `build/auth-release/bruce-auth` and also builds `brucev4` and the Auth developer targets. On Debian/Ubuntu the development package is named `libsodium-dev`; provide dependencies separately before configuring.

This preset requires locally extracted official x86-64 Libsodium development files under `local-deps/libsodium/`. They are absent from this working copy; use it only after providing those files:

```bash
cmake --preset auth-local-release
cmake --build --preset auth-local-release -j2
ctest --preset auth-local-release
```

Its binary is `build/auth-local-release/bruce-auth`. The local package files are ignored by Git and are not a portable SDK shipped with a checkout. The profile sets pkg-config search/sysroot variables to `local-deps/libsodium/`; it does not install a system package.

For a custom build directory, the equivalent Core configuration is:

```bash
cmake -S . -B build/custom -DBRUCE_BUILD_AUTH=OFF -DBUILD_TESTING=ON -DCMAKE_BUILD_TYPE=Debug
cmake --build build/custom -j2
```

`BRUCE_BUILD_AUTH` defaults to `OFF`. Set it to `ON` to include Auth, using an available Libsodium development installation. `BRUCE_AUTH_BUILD_FUZZ=ON` additionally enables internal GCC trace-pc test targets when Auth and testing are enabled. It is not required for normal CLI use.

There is no repository-provided `cmake --install` target for installing these executables, no Python package to install, and no shell-completion installer. Run the built binaries by path. Archived build directories contain stale absolute paths and should not be relocated and reused as builds. See [CMakePresets.json](../CMakePresets.json) and [repository layout](repository-layout.md).

## Quick start

### Inspect a temporary copy of the supplied project

```bash
BRUCE="$PWD/build/core-debug/brucev4"
WORK="$(mktemp -d)"
cp -R project "$WORK/project"

"$BRUCE" --project "$WORK/project" validate
"$BRUCE" --project "$WORK/project" info
"$BRUCE" --project "$WORK/project" distance 9 11
"$BRUCE" --project "$WORK/project" allowed 9 9
"$BRUCE" --project "$WORK/project" dump --out "$WORK/project-dump.json"
```

The supplied project has 1024 axes, 16 states, and two rules. Its term `3` maps to state 9; term `5` maps to state 11. The previously verified distance between these states is `6917531`. `validate` prints `OK`, and a self-transition is allowed by rules 1 and 2. Coordinate values are deterministic pseudo-random initialization, not trained semantic embeddings.

### Start a temporary Auth store

After building the appropriate Auth profile:

```bash
AUTH="$PWD/build/auth-release/bruce-auth"
AUTH_WORK="$(mktemp -d)"
head -c 32 /dev/urandom > "$AUTH_WORK/factor.bin"
chmod 600 "$AUTH_WORK/factor.bin"

"$AUTH" init --db "$AUTH_WORK/db" --secret-store "$AUTH_WORK/secrets"
"$AUTH" register --db "$AUTH_WORK/db" --secret-store "$AUTH_WORK/secrets" \
  --user ExampleUser --factor-file "$AUTH_WORK/factor.bin"
"$AUTH" login --db "$AUTH_WORK/db" --secret-store "$AUTH_WORK/secrets" \
  --user ExampleUser --factor-file "$AUTH_WORK/factor.bin"
"$AUTH" status --db "$AUTH_WORK/db" --secret-store "$AUTH_WORK/secrets" --user ExampleUser
```

Use a test password at each hidden terminal prompt. Registration prints `registered version=1`; the first successful login prints `authenticated and advanced`; the subsequent status is `version=2 pipeline=bruce-auth-v1`. If using the system-dependency profile, set `AUTH` to `build/auth-release/bruce-auth` instead.

Keep the original factor bytes: saving or recompressing an image changes the factor. The temporary example does not provision a production service or a session.

## Command structure and global options

Uppercase words in syntax summaries are placeholders. Replace them with actual values; square brackets mark optional arguments and are not typed literally. Example variables such as `BRUCE`, `AUTH`, `WORK`, and `DEMO` are conveniences for your shell, not configuration variables read by the programs.

### `brucev4`

```text
brucev4 --project PROJECT_DIR COMMAND [COMMAND_ARGUMENTS]
```

| Option | Required | Meaning |
|---|---|---|
| `--project PROJECT_DIR` | Yes, before the command | Project directory; relative paths resolve from the current working directory |

There are no short forms or command aliases. `--project=PATH` is not supported. There is no dedicated `--help` or `--version` implementation: invoking `brucev4` or `brucev4 --help` displays usage on stdout and exits **1**. There is no per-command help mode. The usage text currently omits the implemented `route` command.

Most Core commands manually consume their positional arguments and ignore remaining trailing arguments. Do not rely on that behavior or use trailing flags as overrides. Numeric arguments are parsed with C++ integer conversion functions rather than a strict CLI schema; some numeric prefixes followed by text are accepted. Use complete decimal integers. Not every incomplete invocation is safely rejected; always supply all operands, especially the filename after `dump --out`.

### `bruce-auth`

```text
bruce-auth COMMAND --db DB_DIR --secret-store SECRET_DIR [COMMAND_OPTIONS]
bruce-auth --help
bruce-auth help
```

| Option | Required | Meaning |
|---|---|---|
| `--db DB_DIR` | Every operational command | Public verification/history store |
| `--secret-store SECRET_DIR` | Every operational command | Secret root key and active user records |

The command is the first argument. Options after it may be reordered but must be separate `--name VALUE` pairs. Unknown, duplicate, incomplete, or command-inapplicable options fail. There are no short forms, `--name=value` syntax, password arguments, password environment settings, or operational command aliases. `help` is an alternative to the top-level `--help` view; either must be used alone and exits 0. `--version` is not supported. There is no `COMMAND --help` form.

### Generator

```text
python3 tools/generate_lexicon_vectors.py [OPTIONS]
```

It has no subcommands. `-h` and `--help` are equivalent. Argparse accepts ordinary long-option/value syntax, including `--name=value`; use complete option names. No `--version` is defined.

## Project command reference

All syntax below follows `brucev4 --project PROJECT_DIR`. All commands load the project first and then operate on the loaded states, including previously appended patches. They read no stdin.

### `info`

```text
info
```

Print the program label, axis count, state count with the last state ID, and rule count. No command options or persistent data changes. For the supplied generated map:

```text
Bruce v4
Axes: 1024
States: 16 (last_id=16)
Rules: 2
```

### `validate`

```text
validate
```

Load the project and print `OK` if loading succeeds. This exercises the loader's parsing, dimension checks, state ordering, and patch application. It does **not** run the schemas in `io/schema/`, prove all references valid, or validate every extra project file. No command options or writes.

### `list-states`

```text
list-states
```

Print one state ID per line, in ascending order, including loaded patch states. No command options or writes. This is the simplest line-oriented output for scripts.

### `show-state`

```text
show-state STATE_ID
```

`STATE_ID` identifies an existing state. Print its ID, core ID and optional core name, all axis-labelled integer coordinates, and `Collapse-to-neutral`. Missing states produce stderr `Unknown state id` and exit 2. A 1024D state produces a long human-readable listing. No writes.

```bash
"$BRUCE" --project "$WORK/project" show-state 9
```

### `mix`

```text
mix STATE_ID_A STATE_ID_B
```

Both states must exist and have the same core ID. For each axis, compute `(a + b) / 2` with integer rounding toward zero, then clamp to the axis bounds. Print `Result vector:`, the labelled coordinates, and the collapse score. Mixing does not add a persistent state or update either input.

```bash
"$BRUCE" --project "$WORK/project" mix 9 11
```

Unknown states exit 2; different cores exit 3 with `Core mismatch (strict)`. Operand order does not change this two-input calculation.

### `distance`

```text
distance STATE_ID_A STATE_ID_B
```

Both states must exist and belong to the same core. Print the integer Manhattan distance `sum(abs(a[i] - b[i]))` as `L1 distance: NUMBER`. Equal states have distance zero. Unknown states exit 2; different cores exit 3. No writes.

```bash
"$BRUCE" --project "$WORK/project" distance 9 11
```

### `allowed`

```text
allowed FROM_STATE_ID TO_STATE_ID
```

Evaluate every loaded rule. A rule allows the transition only when the states share a core and **every** coordinate difference is within that rule's corresponding `max_abs_delta`. Print either:

```text
Allowed by RuleIDs: 1,2
```

or:

```text
Not allowed by any rule.
```

Both outcomes exit 0: a negative rule decision is not a CLI failure. Unknown states exit 2. Different cores yield the negative decision, rather than the exit 3 used by `mix` and `distance`. No writes.

```bash
"$BRUCE" --project "$WORK/project" allowed 9 9
"$BRUCE" --project "$WORK/project" allowed 9 11
```

In the supplied map, the first is allowed by both rules and the second is not allowed. The previous all-pairs check found only self-transitions allowed in this particular pseudo-random dataset.

### `new-state`

```text
new-state CORE_ID V1 V2 ... VN
```

Append an `add_state` JSON Lines record to `PROJECT_DIR/changes/patches.jsonl`. `N` is the loaded number of axes. The command consumes the first N coordinate arguments, clamps each to its axis bounds, and chooses the next ID as `last_id + 1`. It does not update the base states JSON or the lexicon. The next invocation loads the appended state.

`CORE_ID` is stored as a 32-bit unsigned core identifier; use a declared core for consistent project data. The command does not check membership in the core-name table. Coordinates are parsed as signed integers. At least N are required; extra values are ignored. Missing coordinate values exit 2. The `changes/` directory must already exist; an unavailable patch output exits 3.

For the three-axis temporary map in [the workflow below](#create-and-edit-a-small-project):

```bash
"$BRUCE" --project "$DEMO" new-state 2 0 0 0
```

Verified output for a three-state starting map: `Appended add_state patch. New StateID: 4`.

### `learn-add-rule`

```text
learn-add-rule NAME D1 D2 ... DN
```

Append an `add_rule` record to the same patch file. Quote a name containing spaces. Supply one per-axis threshold for each of the N axes. The command assigns `max(existing rule IDs) + 1`; the next invocation loads it. It does not modify `rules/rules.json` or train a model.

Threshold arguments are parsed as signed integers, made nonnegative, and then narrowed to 16-bit values without a range check. Use **0 through 32767** to avoid wrapping. At least N values are required; extra values are ignored. Missing thresholds exit 2; inability to open the patch file exits 3.

```bash
"$BRUCE" --project "$DEMO" learn-add-rule "wide rule" 20 20 20
```

For the example's two original rules, this prints `Appended add_rule patch. New RuleID: 3`.

The two patch-writing commands have no interprocess writer lock or `fsync` durability protocol. Run one project writer at a time; successful output is not the same durability guarantee as an Auth commit. Back up project data before editing it. These details are derived from `main()` and the patch loader; crash behavior of these project commands was not retested for this documentation.

### `dump`

```text
dump --out OUTPUT_JSON
```

`--out` is required immediately after `dump`, followed by its filename. Export the loaded project to JSON and print `Wrote: OUTPUT_JSON`. The parent directory must exist. The file is opened with truncation: an existing file at this path is overwritten. Keep it outside active input directories to avoid overwriting a source file or having it discovered as another states file.

The JSON contains `cores`, `axes` (`scale` and `items`), `states`, `rules`, `view2d`, and `allowed`. The viewer bins selected coordinates into a grid. The transition export excludes self-transitions, orders edges by distance then target ID, and limits them to 128 per source state.

```bash
"$BRUCE" --project "$WORK/project" dump --out "$WORK/project-dump.json"
```

This is an explanatory export, not an Auth backup or a directly loadable project directory. There is no dump-import CLI. The exporter reports open failures through the general exception path; it does not verify every later stream write or durable storage. Always provide the filename: incomplete `dump --out` parsing is not robust and was not executed in this review.

### `route`

```text
route --text TEXT [--lexicon LEXICON_JSON ...]
```

Select a state and action from whitespace-separated text, using the loaded numerical project. `--text` must have a nonempty argument; quote it to keep multiple words in one argument. `--lexicon` may be repeated. No stdin mode or short options are provided. Unrecognized trailing arguments are ignored by this command's parser; repeated complete `--text` options use the last value.

Without explicit lexicons, regular `.json` files in `PROJECT_DIR/lexicon/` are loaded in sorted filename order. An explicit lexicon path is relative to the **working directory**, not automatically to `PROJECT_DIR`. Later lexicons override earlier entries for the same lowercased term; explicit files are used in their argument order.

Additional required files are `PROJECT_DIR/router/actions.json` and `PROJECT_DIR/router/policy.json`. They are absent from the supplied generated project. The generator does not create them. See [the temporary routing workflow](#configure-a-temporary-router) for verified fixture formats.

Routing performs these steps:

1. Split text on space, tab, carriage return, or newline and lowercase it for ASCII matching. Punctuation is not stripped. Unknown tokens are ignored; the lexicon's `policy.unknown` field is not read.
2. The first matched token supplies the initial vector and fixes the core. Its referenced state must exist. Mix subsequent matched vectors sequentially into the query, ignoring later missing states and other cores. This is order-sensitive pairwise mixing, not an equal average of all tokens.
3. Find the nearest loaded state in that core by L1 distance. A tie chooses the lowest state ID.
4. Map its state ID through the policy, or use `default_action_id` (default 0 if absent). A missing action name is printed as `UNKNOWN_ACTION`.

If no known tokens are found, return the default action with `chosen_state_id: null` and reason `no known tokens`. Otherwise, the JSON includes `core_id`, `query_vector`, `chosen_state_id`, and `distance_l1`. Both responses also include `input`, `lexicons`, `tokens`, `used`, `action`, and `why`. `used` lists lexicon matches, including later matches ignored during mixing; it is not proof every listed vector contributed.

The router uses regular expressions, not the general project JSON parser. Use simple entries with fields in exactly the demonstrated order: `term` then `state_id`; `action_id` then `name`; and `state_id` then `action_id`. Extra fields inside these small objects or JSON-escaped identifiers may not match. Container names around these arrays are not used to enforce a schema.

Missing text or absent auto-discovered lexicons exit 2. A missing first referenced state exits 3. File and numeric parsing exceptions exit 10. Normal action selection writes one JSON object to stdout and changes no project file.

Core command sources: [dispatcher and argument handling](../src/cli_main.cpp), [usage text](../include/bruce/observer/cli_usage.hpp), [operations](../include/bruce/core/ops/ops.hpp), [rules](../src/core_rules.cpp), [patch loading](../src/io_project_load.cpp), and [export](../src/io_export_json.cpp).

## Lexicon generator reference

```text
python3 tools/generate_lexicon_vectors.py
  [--project PROJECT_DIR] [--lexicon LEXICON_JSON]
  [--dimensions N] [--scale S] [--seed SEED | --random-seed] [--apply]
```

| Option | Type and default | Validation and effect |
|---|---|---|
| `-h`, `--help` | Flag | Print argparse help and exit 0 |
| `--project` | Path; `project` | Directory to use; relative to the working directory. Must exist for `--apply` |
| `--lexicon` | Path; `PROJECT_DIR/lexicon/lexicon.json` | Alternative input file. An explicit relative path resolves from the working directory |
| `--dimensions` | Integer; `1024` | Positive number of coordinates; no application-level upper limit is enforced |
| `--scale` | Integer; `10000` | Absolute coordinate bound, 1–32767 inclusive |
| `--seed` | Integer; `42` | Reproducible seed, 0–9223372036854775807 inclusive |
| `--random-seed` | Flag; off | Choose a random 63-bit seed and print it; mutually exclusive with `--seed` |
| `--apply` | Flag; off | Write generated files after validation and create a backup directory |

The input is a JSON object with a nonempty `terms` array. Every entry needs a nonempty string `term` and an integer `state_id` from 1 through 9223372036854775807. IDs and **exact** terms must be unique; booleans are not integer IDs. Terms are sorted by state ID before generation. For example:

```json
{"terms":[{"term":"A","state_id":1},{"term":"B","state_id":2},{"term":"1","state_id":3}]}
```

Core assignment follows Python's `islower()`, `isupper()`, and `isdigit()`, in that order, otherwise the final category:

| Core ID | Stored name | Classification |
|---|---|---|
| 1 | `LEXICON_DECIMAL` | `term.islower()`; this historical name does not describe the actual lowercase test |
| 2 | `LEXICON_CASE` | `term.isupper()` |
| 3 | `LEXICON_DIGIT` | `term.isdigit()` |
| 4 | `LEXICON_OTHER` | Remaining terms |

Only active categories are emitted. Generator term uniqueness is case-sensitive, but routing lowercases terms; two valid generator terms such as `A` and `a` therefore collide in the router.

Coordinates depend on the exact term, state ID, seed, dimension index, and generator version. Equal inputs produce equal coordinates. The result is deterministic pseudo-random initialization, not learned semantics. The generator currently writes a legacy `core_version: "bruce_v6"` metadata label in some files; the v4 loader ignores it. It is not a CLI version or evidence of a separate v6 executable.

Without `--apply`, the tool computes and validates the generated payloads and prints a summary without writing project files. It does not validate all existing patches/manifests in preview mode. With `--apply`, it also checks active manifest-selected files, projection references, and patch dimensions before replacing these seven paths:

```text
axes/axes.json
cores/cores.json
states/states.json
rules/rules.json
projections/projections.json
fields/field_1.json
meta/viewer.json
```

Existing manifests remain in place. If one is absent, the generator validates its default generated file instead. Existing files being replaced are copied to `PROJECT_DIR/backups/lexicon-vector-generator/UTC_TIMESTAMP/`; a first run with no previous generated files can produce an empty backup directory. The lexicon itself is not backed up or edited by this command.

Apply uses `.lexicon-vector-generator.lock`, a staging directory, and per-file replacement. It attempts rollback after ordinary replacement exceptions. This is not a single atomic or power-loss-safe commit across all seven files. A terminated process can leave its directory lock behind. `changes/` and router configuration are not created by the generator; create them yourself when using the corresponding Core commands. Large dimension counts can consume substantial memory and time.

Verified preview format for the three-term, three-axis workflow below:

```text
mode: preview
seed: 42
dimensions: 3
scale: ±10
cores: 2
states: 3
no project files changed; add --apply to write the generated dataset
```

Apply uses `mode: applied` and prints `backup: PATH` instead of the final preview line. Validation failures caught by `main()` print `error: MESSAGE` to **stdout** and exit 2. Argparse errors go to stderr and exit 2. Other uncaught filesystem/runtime failures can produce a Python traceback and a nonzero exit, generally 1. See [generator implementation](../tools/generate_lexicon_vectors.py).

## Authentication command reference

Auth v1 combines a password, exact factor-file digest, secret user state, HMAC, and fixed-cost Argon2id verification. Successful authentication replaces the secret state, salt, and verifier at the next version. The 1024D representation is experimental; neither additional cryptographic strength nor quantum resistance is established by its size or rotation.

### Shared input rules

| Input | Rules |
|---|---|
| Username | 1–64 ASCII characters from `A-Z`, `a-z`, `0-9`, `_`, `-`; case-sensitive |
| Password | Exactly 1–1024 bytes; no normalization |
| Factor file | Readable regular file, at most 1 GiB; the final path component must not be a symlink. Exact streamed bytes are SHA-256 hashed, without image decoding or normalization |
| Store paths | Nonempty, distinct, non-overlapping directory trees; no `..` path components or symlinks in traversal. Relative paths resolve from the working directory |
| Store directories | Owned by the process user with mode `0700`. `init`/`restore` create only the final directory component; its parents must already exist |
| Store/backup/key files | Regular files owned by the process user, mode `0600`, one hard link |

An empty factor file is accepted but does not add secret entropy. Factor filenames and permissions are not part of its digest; changing any file byte changes it. Store paths have no defaults and no environment fallback.

### Password input

`register` and `login` support one optional password setting:

```text
--password-fd FD
```

`FD` must parse completely as a nonnegative integer and must not refer to a terminal. The program reads **until EOF**, preserving NUL, carriage return, and newline bytes. The producer must close the pipe or the command can wait indefinitely. Redirected stdin is only used when explicitly selected with `--password-fd 0`; `-` is not a special password or factor-file value.

Without the option, the CLI opens `/dev/tty`, prints `Password: ` there, disables echo, and reads until the first newline. That newline is not included in the password. The prompt and following newline go to the terminal, not stdout/stderr. Piping stdin alone does not bypass this terminal mode. Terminal echo restoration and interruption behavior are covered by the existing PTY tests.

For noninteractive use, a caller can provide a protected file of exact password bytes:

```bash
# Set PASSWORD_FILE to your protected local test-password file; no trailing LF unless intended.
"$AUTH" login --db "$AUTH_WORK/db" --secret-store "$AUTH_WORK/secrets" \
  --user ExampleUser --factor-file "$AUTH_WORK/factor.bin" \
  --password-fd 3 3< "$PASSWORD_FILE"
```

There is deliberately no `--password VALUE` or password environment variable. The factor is hashed before password input is requested, so a bad factor path can fail before any prompt.

### `init`

```text
bruce-auth init --db DB_DIR --secret-store SECRET_DIR
```

Initialize an empty store pair, generate its random pairing identifier and secret root key, and publish its readiness records. No password is requested. Both directories must be empty, except for an allowed `.lock` artifact; existing initialized stores are not overwritten. New roots are created with protected permissions. Success prints `initialized`.

Side effects: creates store directories when absent, lock files, secret `.root`, public `.pair`, and both `.ready` markers. An interrupted or failed initialization may leave an incomplete store. Use new empty paths for a retry; do not manufacture readiness markers.

### `register`

```text
bruce-auth register --db DB_DIR --secret-store SECRET_DIR
  --user NAME --factor-file FACTOR_FILE [--password-fd FD]
```

Create a previously absent username at version 1. `--user` and `--factor-file` are required. Obtain the password by the rules above. This creates a random secret user state, salt, public verifier/history record, and authenticated active record. Success prints `registered version=1`. An existing username is an operational error, exit 1, rather than a replacement or reset.

```bash
"$AUTH" register --db "$AUTH_WORK/db" --secret-store "$AUTH_WORK/secrets" \
  --user AnotherUser --factor-file "$AUTH_WORK/factor.bin"
```

### `login`

```text
bruce-auth login --db DB_DIR --secret-store SECRET_DIR
  --user NAME --factor-file FACTOR_FILE [--password-fd FD]
```

Verify the existing user's password and exact file factor against the current state. On success, generate the next state and salt, write the next public history record, atomically activate the next secret record, and print `authenticated and advanced`. The version advances once per successful committed login.

Wrong credentials or an absent username print `authentication rejected` to stderr and exit 2 without advancing the authentication state. Locks and other operational files can still be created or repaired. Corrupt records and invalid input are operational errors, normally exit 1. Concurrent changes trigger revalidation; after eight stale attempts the operation fails with `authentication state changed repeatedly; retry later` rather than advancing stale state.

No session, access token, or encryption key is returned. The same correct password and original factor remain valid after state advancement. There is no old-version fallback.

### `status`

```text
bruce-auth status --db DB_DIR --secret-store SECRET_DIR --user NAME
```

Read and validate the user's current active record and print one line:

```text
version=2 pipeline=bruce-auth-v1
```

No password or factor is requested, but access to both protected stores is required. The command does not advance the version. An unknown username fails with exit 1 and `error: unknown user`. No seed, pepper, vector, or fingerprint is printed.

### `backup`

```text
bruce-auth backup --db DB_DIR --secret-store SECRET_DIR
  --out BACKUP_FILE --recovery-key-out KEY_FILE
```

Both output options are required. Capture a consistent snapshot of both stores, including reachable authenticated history, then encrypt it with Libsodium Secretbox and a fresh random 32-byte recovery key. No password is requested. Both output paths must be different and outside both stores; their parent directories must exist. Neither output may already exist.

The recovery key is written and synchronized before the backup file. Success prints:

```text
backup written; keep the recovery key separately
```

A failure after snapshot creation can leave a key file or an incomplete backup; retries need new output paths. Snapshot validation failure occurs before recovery output is written. Large or repeatedly changing stores can fail in a controlled way. The plaintext limit is 256 MiB and the framed encrypted limit is 256 MiB + 48 bytes; total RAM use can exceed the plaintext size.

The backup includes root and active secret state but not the password or original factor bytes. Keep the key separately from the backup and both protected. The split between local directories is not HSM isolation.

### `restore`

```text
bruce-auth restore --db NEW_DB_DIR --secret-store NEW_SECRET_DIR
  --in BACKUP_FILE --recovery-key-file KEY_FILE
```

Both input options are required. Read a 32-byte recovery-key file, authenticate/decrypt the backup, validate its records and complete history, and write a store pair into **empty** target roots. A target may contain only the allowed lock artifact. This is not an in-place rollback or merge. Input files must be outside the target store roots and satisfy the protected-file checks. Parents of target roots must exist; missing final roots can be created.

Success prints `restored`. The restored user's original password and factor file are still needed to log in. A wrong key, malformed backup, or incompatible format fails; a partially written restore is not a valid active store. For interrupted or uncertain activation, use the exit-code guidance below.

```bash
"$AUTH" backup --db "$AUTH_WORK/db" --secret-store "$AUTH_WORK/secrets" \
  --out "$AUTH_WORK/snapshot.bin" --recovery-key-out "$AUTH_WORK/recovery.key"
"$AUTH" restore --db "$AUTH_WORK/restored-db" --secret-store "$AUTH_WORK/restored-secrets" \
  --in "$AUTH_WORK/snapshot.bin" --recovery-key-file "$AUTH_WORK/recovery.key"
"$AUTH" status --db "$AUTH_WORK/restored-db" --secret-store "$AUTH_WORK/restored-secrets" \
  --user ExampleUser
```

Store operations may wait on cooperative locks without a timeout. Two KDF slots limit concurrent verification work, not the number of waiting processes. The password KDF uses fixed Argon2id parameters: 64 MiB, three passes, one lane. History grows with successful logins; automatic history pruning is not implemented. Permission-limited repair exists only for strictly checked legacy lock files, not arbitrary secret records. See [legacy lock recovery](auth/history/legacy-lock-recovery.md) for the manual procedure when repair is refused.

Sources: [Auth parser and terminal handling](../src/auth/cli.cpp), [input hashing and validation](../src/auth/crypto.cpp), [service](../src/auth/service.cpp), [store lifecycle](../src/auth/store.cpp), and [protected filesystem access](../src/auth/files.hpp). The [Auth protocol](auth/protocol.md) and [security model](auth/security.md) provide additional implementation detail and boundaries.

## Configuration and environment variables

None of the three public entry points reads an application `.env` file, user configuration directory, password variable, or environment-based project/store path. There is no shared “flags override environment override configuration” hierarchy. Configuration is specific to each program:

| Program | Actual selection and precedence |
|---|---|
| Core | Required `--project` selects one map. Its files provide axes, rules, and viewer configuration; appended patches are applied after base states and rules. No corresponding environment override exists |
| Router | Explicit `--lexicon` options replace auto-discovery; later files override earlier lowercased terms. Last complete `--text` wins |
| Auth | Required flags supply all store and command paths. Fixed pipeline/KDF parameters are checked in stored records; there are no CLI overrides for them |
| Generator | Explicit flags replace built-in defaults. `--lexicon` overrides the default file beneath `--project`. `--seed` and `--random-seed` cannot be combined |

### Project files and load order

1. If readable, `meta/schema_version.txt` must have first line `bruce_v4_project_v1`.
2. `axes/axes.json` must define a nonempty `axes` array of `negative`/`positive` labels and a `scale` with `min` and `max`. It determines N. Use integer bounds representable as signed 16-bit values.
3. Optional `meta/viewer.json` supplies `x_axis`, `y_axis`, and `grid`. With no readable file the defaults are axis 0, axis 1 if available (otherwise 0), and grid 5. In a present file, omitted fields retain the struct defaults of x=0, y=0, grid=5. Grid 0 is changed to 5; out-of-range axis indices fail.
4. Optional `cores/cores.json` provides names for core IDs.
5. A readable, **nonempty** `states/manifest.json` `files` array selects files in its listed order, relative to `states/`. Otherwise the loader tries `states/states.json`, then `states/initial.json`, then other `.json` files in that directory sorted by filename. The manifest itself is excluded from that final scan.
6. `rules/rules.json` supplies rules. The C++ loader does not consult `rules/manifest.json`, even though the generator checks it if present.
7. If readable, `changes/patches.jsonl` is replayed line by line. Blank lines are ignored; supported operations are `add_state` and `add_rule`.

State vectors and rule threshold vectors must have exactly N entries. State coordinates are clamped on import. Explicit nonzero state IDs must be unique and strictly increasing across load order; missing/zero IDs are allocated. Optional unreadable files can be treated as absent; required files fail to load. This is a limited loader, not a complete schema validator.

The Core JSON parser accepts integer numbers, not floating-point/exponent numbers, and does not implement `\uXXXX` string escapes. Use simple JSON produced by the generator for numerical project data. The generator uses Python's full JSON parser; the router uses its separate regex-based extraction. Extra `fields/` and `projections/` data are generated but not consumed by this v4 loader.

### Build environment versus runtime environment

`PKG_CONFIG_PATH`, `PKG_CONFIG_LIBDIR`, and `PKG_CONFIG_SYSROOT_DIR` influence dependency discovery by build tools. They are not Auth runtime configuration. The local-dependency preset sets the latter two; a caller's additional pkg-config search paths can still affect discovery. `CMAKE_BUILD_TYPE`, `BUILD_TESTING`, `BRUCE_BUILD_AUTH`, and `BRUCE_AUTH_BUILD_FUZZ` are CMake configuration values, not application environment variables. Keep them separate from runtime CLI arguments.

All ordinary relative input/output paths resolve from the invoking working directory, except manifest entries and automatically selected project files, which are joined to their project section. There is no automatic project-root discovery or `~` expansion by these parsers; your shell may expand an unquoted tilde before invocation.

## Common workflows

### Create and edit a small project

This complete example creates only temporary files and uses three axes so that manual command operands remain readable:

```bash
BRUCE="$PWD/build/core-debug/brucev4"
GENERATOR="$PWD/tools/generate_lexicon_vectors.py"
DEMO="$(mktemp -d)"
mkdir -p "$DEMO/lexicon" "$DEMO/changes" "$DEMO/router"
cat > "$DEMO/lexicon/lexicon.json" <<'JSON'
{"terms":[{"term":"A","state_id":1},{"term":"B","state_id":2},{"term":"1","state_id":3}]}
JSON

python3 -B "$GENERATOR" --project "$DEMO" --dimensions 3 --scale 10 --seed 42
python3 -B "$GENERATOR" --project "$DEMO" --dimensions 3 --scale 10 --seed 42 --apply
"$BRUCE" --project "$DEMO" info
"$BRUCE" --project "$DEMO" mix 1 2
"$BRUCE" --project "$DEMO" distance 1 2
"$BRUCE" --project "$DEMO" new-state 2 0 0 0
"$BRUCE" --project "$DEMO" learn-add-rule "wide rule" 20 20 20
"$BRUCE" --project "$DEMO" show-state 4
"$BRUCE" --project "$DEMO" allowed 1 2
"$BRUCE" --project "$DEMO" dump --out "$DEMO/export.json"
```

The initial `info` output is:

```text
Bruce v4
Axes: 3
States: 3 (last_id=3)
Rules: 2
```

The original `distance 1 2` is `L1 distance: 27`. After the patches, state 4 is available on reload and `allowed 1 2` prints `Allowed by RuleIDs: 3`. The export includes four states and three rules. Re-running these patch commands appends additional records and IDs; it is not an idempotent update.

### Configure a temporary router

Continue with `DEMO` from the preceding example:

```bash
cat > "$DEMO/router/actions.json" <<'JSON'
{"actions":[{"action_id":0,"name":"NO_MATCH"},{"action_id":1,"name":"LETTER_A"},{"action_id":2,"name":"LETTER_B"}]}
JSON
cat > "$DEMO/router/policy.json" <<'JSON'
{"default_action_id":0,"state_to_action":[{"state_id":1,"action_id":1},{"state_id":2,"action_id":2}]}
JSON

"$BRUCE" --project "$DEMO" route --text "A"
"$BRUCE" --project "$DEMO" route --text "not-known"
"$BRUCE" --project "$DEMO" route --text "A 1"
```

The first selects state 1 and action `LETTER_A`. The second returns `chosen_state_id: null` and `NO_MATCH`. The third reports both token matches but uses only the first token's letter core in the query.

An explicit later lexicon can override a term:

```bash
cat > "$DEMO/override.json" <<'JSON'
{"terms":[{"term":"A","state_id":2}]}
JSON
"$BRUCE" --project "$DEMO" route --text "A" \
  --lexicon "$DEMO/lexicon/lexicon.json" --lexicon "$DEMO/override.json"
```

This selects state 2 and action `LETTER_B`. The override file is outside the auto-scanned `lexicon/` directory, so it only participates when explicitly supplied.

### Back up before changing generated data

The generator backs up only the seven files it replaces. It does not back up the lexicon, custom manifest-selected files, router files, or patches. Preserve the complete map separately before changing terms, IDs, seed, scale, or dimensions. In particular, changing an ID or term changes its deterministic vector. Existing patch/manifest dimensions can prevent apply, and conflicts such as duplicate IDs can prevent the next Core load. Run `validate` after changes.

For Auth, use `backup` and restore into new roots as shown above. A Core JSON dump cannot substitute for an Auth backup. Restoring Auth does not reset a password or replace a missing factor file.

## Input, output, and scripting

| Interface | stdout | stderr / other channel | stdin |
|---|---|---|---|
| Core inspection/calculation | Human-readable text; IDs one per line for `list-states` | Operand, reference, or exception messages | Not read |
| Core `route` | One JSON object on success | Input/file/reference errors | Not read; text is an argument |
| Core `dump` | `Wrote: PATH` | Exceptions | Not read; JSON is written to the named file |
| Generator | Summary, backup path, or caught `error: MESSAGE` validation failure | Argparse usage/errors or uncaught Python traceback | Not read |
| Auth | Success/status lines and top-level help | Operational errors and login rejection; the password prompt uses `/dev/tty` | Only read when a password FD explicitly selects it |

There is no general `--json`, `--quiet`, `--verbose`, `--debug`, color-control, or stdin-file flag on the public programs. JSON export/routing are the available machine-readable Core paths. Auth status is plain `key=value` text, not JSON. Neither Auth login nor project calculation returns a reusable session credential.

For example, extract a routing field with Python rather than parsing a human-readable vector:

```bash
"$BRUCE" --project "$DEMO" route --text "A" |
  python3 -c 'import json,sys; print(json.load(sys.stdin)["action"]["name"])'
```

Check exit codes before consuming output. In Bash, `set -o pipefail` also makes an upstream CLI failure visible when using a pipeline. Use `printf '%s'` rather than `echo` when a synthetic password stream must not gain a newline; for real use, obtain password bytes from a protected source instead of embedding them in command arguments or environment variables.

The Core `Collapse-to-neutral` scalar measures normalized closeness to zero: `1 - sum(abs(coordinates)) / sum(axis_max_abs)`, limited to 0–1. It is not a probability or authentication score. Human-readable floating-point formatting is not a lossless vector serialization; use the JSON dump when coordinates must be preserved.

## Exit codes and error handling

### Core CLI

| Exit | Meaning |
|---:|---|
| 0 | Successful load/calculation/export/append/routing, including a negative `allowed` decision |
| 1 | Usage/unknown-command path; usage is written to stdout |
| 2 | Unknown requested state, insufficient coordinate/threshold arguments, missing routing text, or no auto-discovered lexicons |
| 3 | Core mismatch for `mix`/`distance`, failure to open the patch file, or missing first routing state reference |
| 10 | Caught C++ exception, usually parsing, file loading, or numeric conversion; stderr starts with `Error: ` |

These are command-specific return paths, not a complete guarantee for malformed inputs. The manual parser and integer narrowing leave unsupported cases; supply complete syntax and sensible bounded integer values.

### Auth CLI

| Exit | Meaning |
|---:|---|
| 0 | Command completed, or top-level help was shown |
| 1 | Invalid option/input, unknown status user, duplicate registration, integrity failure, filesystem/resource error, or unsupported command |
| 2 | `login` rejected; authentication version not advanced |
| 3 | `CommitUnclear`: an atomic activation occurred but its durability could not be confirmed |

Ordinary errors start with `error: ` on stderr; login rejection is exactly `authentication rejected`. An unclear-commit message is written directly to stderr. Do not equate exit 3 with a rejected password or blindly repeat the write: reopen the store through a new invocation and inspect `status`. A login may already have advanced before its final success output was interrupted. Incomplete init/restore roots should not be activated by manually editing readiness markers.

During terminal password input, handlers for SIGINT, SIGTERM, SIGHUP, SIGQUIT, and SIGTSTP attempt to restore terminal settings and exit with `128 + signal` rather than completing the command. Outside that input phase ordinary OS signal handling applies.

### Generator

| Exit | Meaning |
|---:|---|
| 0 | Help, successful preview, or successful apply |
| 2 | Argparse failure or caught `ValidationError`; distinguish stderr argparse text from stdout `error: MESSAGE` |
| Other nonzero, generally 1 | Uncaught exception, for example an I/O failure; inspect the traceback |

## Troubleshooting

| Symptom | Explanation and next step |
|---|---|
| `brucev4 --help` returns 1 | Expected current behavior: usage display has no dedicated success-valued help branch |
| `route` is absent from usage | It is implemented in the dispatcher; use this reference and provide the additional router files |
| `Error: minijson: cannot open file` | Check `--project`, working directory, and required axes/rules/state files. A lexicon alone is not a complete numerical map |
| `state.vector length mismatch axes` or rule threshold mismatch | All active vectors must match the loaded axis count, including manifest files and patches |
| `duplicate or non-monotonic state id` | Check explicit IDs and their file/patch load order; generating new base states does not erase old patches |
| `Core mismatch (strict)` | Choose inputs from the same core for `mix`/`distance`; `allowed` instead returns a negative decision for cross-core pairs |
| `Not allowed by any rule.` with exit 0 | This is a rule result. Every coordinate must satisfy a rule; the supplied high-dimensional pseudo-random states generally have no allowed non-self transitions |
| Router cannot open `actions.json`/`policy.json` | These files are not generated automatically; follow the temporary router fixture above |
| Router ignores an apparently valid term or binding | Use the demonstrated object field order and simple identifiers; the regex extractor is not a full JSON reader |
| `duplicate exact lexicon term` | Correct the input lexicon; the generator rejects duplicate exact terms rather than silently choosing one |
| Generator says another apply is active | Check whether a generator is still running. A terminated process can leave `.lexicon-vector-generator.lock`; do not disturb a live operation. Resolve a stale lock only after confirming the writer is gone and preserving project data |
| Auth cannot compile/link Libsodium | Runtime libraries alone are insufficient. Provide headers and pkg-config metadata, or use the existing local-dependency preset when its files are present |
| `unknown, duplicate or incomplete option` | Auth requires command-specific `--name VALUE` pairs. Remove duplicates, inappropriate flags, and equals-style options |
| `no terminal; use --password-fd with a pipe` | Explicitly supply a non-terminal password FD and close its producer at EOF |
| Auth waits indefinitely | Check for an unclosed password pipe or another process holding a cooperative store/KDF lock; locks have no timeout |
| Credentials work interactively but fail through a pipe | Compare exact password bytes: a trailing newline in FD mode is part of the password. Also preserve the original factor bytes |
| Auth rejects permissions, symlinks, or hard links | Check ownership, `0700` directories, and single-link regular `0600` files. Do not broadly relax checks; use the documented legacy-lock recovery procedure where applicable |
| Auth backup output already exists | Choose new output paths. The key is created first, and a previous failed export may have left an artifact |
| Auth restore rejects the destination | Use a separate empty pair with existing parent directories. Restore does not merge or overwrite initialized stores |
| A build was moved under `archive/` | Configure a fresh build with a current preset. Cached absolute paths are not relocatable |

## Developer utilities

These are built measurement/test programs, not additional subcommands or a supported deployment service. Do not assume they implement `--help`: some ignore arguments and start a workload. No timing here establishes cryptographic strength.

### Core microbenchmark

```text
bench_mix_v4 [--test mix|allowed|nearest|e2e] [--mode best|worst]
  [--loops INTEGER] [--runs INTEGER] [--warmup INTEGER]
  [--dims INTEGER] [--N INTEGER]
```

| Option | Default | Effect |
|---|---|---|
| `--test` | `mix` | Calculation/workload; unknown values fall back to mix |
| `--mode` | `best` | `allowed` fixture selection; `worst` fails at the first axis, other values use the best fixture |
| `--loops` | `200000` | Repetitions per sample; nonpositive values become 1 |
| `--runs` | `1` | Sample count; nonpositive values become 1 |
| `--warmup` | `0` | Warmup runs; negative values become 0 |
| `--dims` | `7` | Dimensions; nonpositive values become 1 |
| `--N` | `10000` | Corpus size for nearest/e2e; nonpositive values become 1 |

It prints a text line ending in `: NUMBER us` with the median sample. Unknown switches are ignored; missing recognized option values exit 2. Invalid numeric strings can throw uncaught exceptions. It uses generated in-memory data and no project path. A small verified invocation is:

```bash
./build/core-debug/bench_mix_v4 --test mix --dims 3 --loops 1 --runs 1 --warmup 0 --N 2
```

### Auth measurements and internal tests

| Utility | Invocation | Role and side effects |
|---|---|---|
| `bench_auth` | `bench_auth baseline\|embedding [RUNS]` | RUNS defaults to 5 and must be 1–100. Uses synthetic fixed input, runs real Argon2id, prints JSON with timing, peak RSS and KDF parameters. Errors go to stderr with exit 1 |
| `bench_auth_storage` | `bench_auth_storage` | Filesystem-heavy synthetic history/user/tempfile benchmark under `/tmp`; includes 100000 tempfiles, reports text measurements, and removes its own test tree. Not rerun for this reference |
| `bench_auth_lock_stress` | `bench_auth_lock_stress` | Mixed synthetic login/registration/status/backup/restore workload under `/tmp`, reports text measurements and cleans its test tree. Not rerun for this reference |
| Windows wrapper | `python3 tools/benchmark_windows.py` | No CLI option parser. Runs the fixed `out/build/x64-Release/bench_mix_v4.exe` command 20 times and summarizes microseconds. Not verified on Linux |
| `test_core`, `test_auth_*`, Python test drivers | Prefer `ctest --preset core-debug` or `ctest --preset auth-local-release` | Internal test interfaces, not user commands. Python drivers often require the built executable path |
| `fuzz_auth`, `test_auth_reference_probe` | Internal test harnesses | Optional/focused test entry points; use CTest and the historical verification reports rather than treating them as public CLIs |

On a host with a built Auth benchmark:

```bash
./build/auth-release/bench_auth baseline 1
./build/auth-release/bench_auth embedding 1
```

Both modes were exercised with one run in the earlier CLI review; they were not run in this checkout. No performance or security conclusion follows from those samples. Sources: [Core benchmark](../bench/bench_mix_v4.cpp), [Auth comparison](../bench/bench_auth.cpp), [storage benchmark](../bench/bench_auth_storage.cpp), [mixed-load benchmark](../bench/bench_auth_lock_stress.cpp), and [Windows wrapper](../tools/benchmark_windows.py).

## Verification and limitations

### Executed in an earlier CLI documentation review

- **55 local probes in the earlier CLI documentation review**, all with the expected exit status, covering top-level help/version behavior; generator preview/apply; all 11 Core commands; positional/reference errors; working-directory resolution; numeric-prefix parsing; routing defaults, core selection, and lexicon precedence; all six Auth operations; password rejection; duplicate/equals-style option syntax; restored login; all four tiny Core benchmark modes; and both one-run Auth comparison modes.
- **5/5 project-generation integration tests passed**, exit 0, through `python3 -B tests/test_project_generation.py build/core-debug/brucev4`. They use temporary maps, including backup-on-repeat and existing manifest handling.
- **20/20 Auth CLI tests passed**, exit 0, through `python3 -B tests/auth/test_cli.py build/auth-local-release/bruce-auth`. They use artificial stores and include PTY password/echo handling, permissions, rejection, parallel login, backup/restore, and known replay boundaries.
- **All 22 Bash blocks passed `bash -n`**. The three complete small-project/routing workflow blocks and the copied-project quick start were also extracted from this document and executed successfully in temporary directories, with their expected calculation, reload, and routing results.
- **Reference coverage and links were checked**: all 11 Core dispatch branches, all six operational Auth commands, all seven explicit generator options plus help; 78 local file/heading links across this reference and its updated navigation pages resolved correctly.

No `AGENTS.md` file was present in the repository tree inspected; repository instructions were supplied by the user. Functional probes used temporary project data, router fixtures, artificial passwords/factors, and new temporary stores. No production store or repository project data was changed for documentation validation. Help was only invoked after inspecting each parser. Existing compiled binaries were used; checksums confirmed that all 80 recorded source/configuration/tool/test/project files remained unchanged. No source code, tests, build configuration, packages, or generated project data were changed by this documentation task.

### Source-derived and not rerun here

The configuration/load-order descriptions, filesystem durability limitations, resource bounds, signal branches, generator rollback behavior, unsupported malformed-argument cases, and developer workload descriptions are derived from the cited implementations. Only the specific paths listed above were dynamically exercised. That review did not rerun the earlier full sanitizer, fuzzing, crash-injection, all-pairs reload, or stress campaigns. The current checkout verification below is narrower. Earlier [project command verification](project-commands.md) and [Auth audit history](auth/history/README.md) remain separate evidence.

The system-dependency Auth build, Windows setup/wrapper, fresh package installation, hardware power-loss recovery, and malformed invocations that could hit unsafe parser paths were not verified here. There is no implemented dump import, router execution engine, remote Auth service, session management, or HSM integration to document. Secret-store replay and lack of HSM isolation remain known Auth architecture limits. The finite checks establish the examples and observed behavior, not a proof of correctness for arbitrary inputs.

### Current checkout verification (2 December 2026)

The current review freshly configured and built `core-debug`, passed 3/3 Core CTest targets, ran `brucev4 --project project validate` and `info`, and ran a read-only generator preview. It did not repeat the older 55 CLI probes or Auth tests. `pkg-config` did not find Libsodium and the ignored local package files are absent, so Auth build and examples remain source-reviewed here. Earlier observations above describe their historical environment.
