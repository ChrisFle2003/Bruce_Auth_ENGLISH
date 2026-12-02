# Bundled numerical project

The project contains 16 distinct lexicon terms (`A`–`F`, `1`–`9`, `0`). State 9 is `3`; state 11 is `5`. Its generated files use seed 42, 1,024 signed-integer dimensions and a scale from −10,000 to +10,000. The coordinates are deterministic pseudorandom initialization, not semantic embeddings. Auth does not use this project.

| Path | Meaning | Read by current C++ loader? |
|---|---|---|
| `lexicon/lexicon.json` | Term to state ID input for generator and optional router | Router only |
| `axes/axes.json` | Scale and axis labels | Yes, required |
| `states/states.json` | 16 immutable state vectors and core IDs | Yes, unless manifest selects other files |
| `cores/cores.json` | Display names, active cores 2/3 | Yes, optional |
| `rules/rules.json` | Two per-axis delta rules | Yes, required |
| `meta/viewer.json` | Axes 0/1 and 5×5 dump grid | Yes, optional |
| `projections/projections.json`, `fields/field_1.json` | Generator metadata | No |

From the repository root, after building with `core-debug` as in the [quick start](../README.md):

```bash
./build/core-debug/brucev4 --project project validate
./build/core-debug/brucev4 --project project info
./build/core-debug/brucev4 --project project distance 9 11
python3 -B tools/generate_lexicon_vectors.py --project project
```

These are read-only operations; `validate` means successful loading, **not** JSON Schema validation. The last line is a generator preview. To create a dump, use `dump --out build/project-dump.json` from the root after building; it writes or truncates that destination. To append states/rules, copy the project to a writable temporary location with a `changes/` directory first. The [CLI reference](../docs/cli.md) covers every command and a complete small example.

`python3 -B tools/generate_lexicon_vectors.py --project project --dimensions 1024 --scale 10000 --seed 42 --apply` replaces seven files and stores previous copies under `project/backups/lexicon-vector-generator/`. Run it only when you intend to change project data. The generator does not back up lexicon, patches or router files; preserve the whole map separately. The [generation report](../docs/project-generation.md) records the historical correction of the duplicate `5`; [command checks](../docs/project-commands.md) describe repeatability on the bundled project.

The loader uses a global scale and clamps imported coordinates. It checks vector lengths and ascending explicit IDs. Optional state manifest, fallback order, patch replay and viewer export are described in [architecture](../docs/architecture.md). Schemas in [`io/schema/`](../io/schema/project_v4.schema.json) are informational and not invoked by `validate`. Router policy/action files are not included.
