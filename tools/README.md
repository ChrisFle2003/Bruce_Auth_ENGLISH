# Auxiliary tools

Run commands from the repository root with Python 3. `generate_lexicon_vectors.py` uses only the standard library. Its default preview reads `project/lexicon/lexicon.json`, validates a 1,024-dimensional project with scale 10,000 and seed 42, and prints a summary without writing files:

```bash
python3 -B tools/generate_lexicon_vectors.py --project project
```

`--lexicon FILE` overrides the input; `--dimensions N`, `--scale N`, `--seed N` adjust generation; `--random-seed` prints a new seed and is mutually exclusive with `--seed`. `--apply` validates, creates a backup directory and replaces seven generated project files. Existing manifests and patches can constrain the effective project. See the [project guide](../project/README.md) and [full option reference](../docs/cli.md#lexicon-generator-reference). Coordinates are deterministic pseudorandom numbers, not trained embeddings.

`benchmark_windows.py` calls a fixed `out/build/x64-Release/bench_mix_v4.exe` path 20 times and summarizes the results. It requires that executable to have been built separately. This wrapper and the Visual Studio settings were not exercised on Linux in the current review.
