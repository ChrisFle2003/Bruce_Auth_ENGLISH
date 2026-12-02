# Architecture and data flow

## Boundaries

The numerical engine (`bruce_core`) does not parse JSON or access the filesystem. `bruce_io` constructs an in-memory `Project` and writes exports. `brucev4` is the command dispatcher and implements the optional text router. The Auth addon (`bruce_auth` and `bruce-auth`) has its own cryptographic and storage path; it does not call `bruce_io` or consume `project/`.

```mermaid
flowchart TD
  Files["Project JSON and patches"] --> Loader["bruce_io loader"]
  Loader --> Project["Axes, states, rules"]
  Project --> CLI["brucev4 commands"]
  CLI --> Output["Text, route JSON, dump"]
  CLI --> Patches["Append patches.jsonl"]
  AuthCLI["bruce-auth"] --> Service["AuthService"]
  Service --> Crypto["Libsodium derivation"]
  Service --> Store["LocalSecretStore"]
```

## Numerical project lifecycle

`brucev4 --project PATH COMMAND` loads a fresh project **before** dispatching every command. `load_project()` checks optional `meta/schema_version.txt` (`bruce_v4_project_v1`), loads required axes, optional viewer and core labels, states, required rules and optional JSONL patches in that order. State-file selection is: nonempty `states/manifest.json` file list, else `states/states.json`, else `states/initial.json`, else sorted JSON files in `states/`. This is a precedence chain, not a merge of all sources. Patches are replayed after base rules and states. Missing `changes/patches.jsonl` is allowed. `new-state` and `learn-add-rule` append one event; they need an existing writable `changes/` directory, and the next invocation reloads the result. There is no transactional project commit or dump importer.

`OwnedAxes` holds one global signed 16-bit scale and display labels. Import and `new-state` clamp coordinates into it. `StateStore` requires positive, unique, monotonically increasing explicit IDs. `RuleSet::allows` requires equal core IDs and per-axis absolute differences no greater than each rule's threshold. `mix` takes a coordinate-wise arithmetic mean (integer truncation toward zero) and clamps it; `distance` returns L1 distance. Both require matching cores. `collapse_to_neutral` reports normalized closeness to zero; it is not a probability.

`dump` writes sorted states and core names, rules, a 2D observer projection and up to 128 allowed outgoing edges per source state, excluding self edges, ordered by distance then target ID. Viewer settings affect only this export. The generator also writes `projections/` and `fields/` files that the current C++ loader does not read. JSON schemas under `io/schema/` describe formats but are not executed as a validation gate by the loader. See the [project guide](../project/README.md).

## Text routing

`route` reads `router/actions.json` and `router/policy.json`, which are **not in the bundled project**. It discovers sorted `lexicon/*.json` files unless explicit `--lexicon` flags are given; later files overwrite earlier term mappings. It splits text on ASCII whitespace, lowercases ASCII, ignores unknown terms, then mixes referenced state vectors within the first known token's core. The nearest state in that core minimizes L1 distance, with lowest ID breaking ties. Policy maps it to an action or uses the default. No-known-token input returns the default without a vector. The router uses regular expressions with field-order assumptions rather than the project JSON parser; see [reference and example](cli.md#common-workflows). This is an action **selection**, not action execution or access control.

## Local authentication

`bruce-auth` parses exact option/value pairs, obtains password bytes from a hidden terminal or a nonterminal FD, and hashes exact factor-file bytes. `AuthService` calls `SecretStore` transactions for registration, login/version advancement, status and encrypted snapshot backup. `LocalSecretStore` validates paired DB/secret roots, locks operations, checks authenticated active state and public record history, then writes a new public record and atomically activates a private record. The Auth derivation uses domain-separated HMAC, a keyed 1,024-coordinate representation and Argon2id. Backup uses a separate random recovery key and Libsodium Secretbox. The [wire/file format](auth/protocol.md) and [threat boundaries](auth/security.md) give the details.

There is no network listener, session token, identity federation, HSM, SQL database or automatic schema migration. Filesystem ownership, permissions and locking are part of the trust model. A successful local login advances a stored version; it does not grant authorization to another service.

## Public C++ surfaces

| Header | Interface |
|---|---|
| [`core/axes/axis_registry.hpp`](../include/bruce/core/axes/axis_registry.hpp) | Borrowed axis spans, owned axis storage and coordinate clamp. Keep the owner alive while using its view. |
| [`core/state/state_store.hpp`](../include/bruce/core/state/state_store.hpp) | Create/insert/get immutable states and sorted IDs. |
| [`core/rules/rule_set.hpp`](../include/bruce/core/rules/rule_set.hpp) | Add/find rules and evaluate allowed transitions. |
| [`core/ops/ops.hpp`](../include/bruce/core/ops/ops.hpp) | Inline mix, distance and collapse calculations; vector-size preconditions are assertions. |
| [`io/project.hpp`](../include/bruce/io/project.hpp) | `Project`, `load_project(path)` and `export_json(path, project)`; the header's old `initial.json` comment does not describe the current fallback order. |
| [`auth/auth.hpp`](../include/bruce/auth/auth.hpp), [`auth/crypto.hpp`](../include/bruce/auth/crypto.hpp) | Store transaction/service abstractions and derivation helpers; experimental and Linux-backed in this build. |

The [`Transition`](../include/bruce/core/transitions/transition.hpp) type and `Project::transitions` vector exist, but the current loader does not populate that vector. Use the rule calculations and dump's derived `allowed` output rather than assuming stored transitions.
