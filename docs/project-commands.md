# Historical project command verification (2 December 2026)

The [project command test](../tests/test_project_commands.py) launches `brucev4` in fresh processes against the supplied map to check calculation and reload behavior. It tests `mix` and `distance` with `(1,2)`, `(2,1)`, `(9,11)`, `(11,9)`, `(1,1)`, `(9,9)`, cross-core `(1,9)` and unknown `(9,9999)`; it checks `allowed` for all 256 ordered pairs of the 16 states, repeated three times. It validates dump JSON and checks that read-only commands do not change project files. Four Python test cases passed in the dated direct run (822 CLI processes). The then-current CTest results were 3/3 Core and 22/22 Auth targets. This review reran the Core suite (3/3); the Auth suite was unavailable without development Libsodium.

| Observation on the supplied data | Recorded result |
|---|---|
| `mix 9 11` | First eight output coordinates `[-1081, 2478, -6195, 1517, -741, 6573, -125, 2717]`; no persistent new state |
| `distance 9 11` | `L1 distance: 6917531` |
| `allowed 9 11` | `Not allowed by any rule.` with exit 0 |
| `allowed 9 9` | `Allowed by RuleIDs: 1,2` |
| `dump --out FILE` | Valid JSON with 1,024 axes, 16 states, 5×5 viewer grid and derived allowed edges; three exports had identical bytes in the historical check |

Only self transitions were allowed on this pseudo-random map: 16 positive and 240 negative ordered pairs. The dump intentionally excludes self edges. Cross-core `mix`/`distance` exit 3; unknown state exits 2. A dump is **not** an importable project by itself. For commands and working-directory requirements, use the [CLI reference](cli.md); for loader semantics, see [architecture](architecture.md). Historic checksum values are sensitive to deliberate project or export-format changes and are not an interface guarantee.
