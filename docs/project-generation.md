# Historical lexicon correction and project generation (2 December 2026)

The original lexicon contained `A`–`F` and `1, 2, 5, 4, 5, 6, 7, 8, 9, 0`. Its first `5` (state ID 9) was corrected to `3`; the second `5` retains ID 11. No IDs were reassigned. The [original lexicon](../archive/2026-12-02/project/lexicon-before-correction.json) and [earlier generator](../archive/2026-12-02/tools/generate_lexicon_vectors-before-project-fix.py) are retained for comparison.

Two generator defects were also addressed historically: digit/other term classification could refer to undefined core IDs 3/4, and applying to a new project required nonexistent manifests. The present generator defines the four core categories and validates its default generated files when no manifest exists. Existing manifests remain authoritative. The C++ loader reads `states/states.json` by default without a manifest and directly loads `rules/rules.json`.

The [integration test](../tests/test_project_generation.py) covers the bundled 16 terms, digit-only preview, apply/reapply with backups, existing extra state manifest, and rejection of incompatible manifest dimensions before writes. Historically, three tests failed before the corrections; five passed afterward. It builds temporary maps and invokes the real C++ loader. `project_generation` is registered with CTest when Python 3 is found.

The historical apply command, run from the repository root, was:

```bash
python3 -B tools/generate_lexicon_vectors.py --project project --dimensions 1024 --scale 10000 --seed 42 --apply
```

It **writes** axes, cores, states, rules, projections, field and viewer files and creates a backup directory; use the [read-only preview](../project/README.md) for initial inspection. The recorded output map had 1,024 axes, 16 states and two rules. Earlier checks recorded `validate` as `OK`, `distance 9 11` as `6917531`, core CTest 2/2 and Auth CTest 21/21 for that intermediate revision. Later [command checks](project-commands.md) covered the additional test target and supersede those counts for their dated build. These Auth results were **not rerun in the current copy**.

Scope: the current C++ loader consumes axes, states, rules, optional core names and viewer settings, but not generated projections/fields. JSON schemas are informational. Reproducible pseudorandom coordinates are not trained embeddings; Auth does not consume them.
