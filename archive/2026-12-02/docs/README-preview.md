# Bruce v4 (Preview Scaffold)

Dieses Repo ist ein **reibungsloser Start** für Bruce v4 als **Projekt-Mappe (N Dateien)**.

## Prinzip
- **Core** rechnet nur Zahlen: deterministisch, immutable States, Regeln, Übergänge.
- **Observer/CLI** lädt Projektdateien, ruft Core auf, exportiert Logs.
- JSON ist **nur Backup/Erklärung**, niemals Kernlogik.

## Build
```bash
cmake -S . -B build
cmake --build build -j
```

## Run (Beispielprojekt)
```bash
./build/brucev4 --project project info
./build/brucev4 --project project show-state 1
./build/brucev4 --project project distance 1 2
./build/brucev4 --project project mix 1 2
./build/brucev4 --project project allowed 1 2
./build/brucev4 --project project dump --out project/logs/backup.json
```

## Projekt-Mappe
`project/` enthält:
- `axes/axes.json` (Axiome)
- `states/initial.json` (Startzustände)
- `rules/rules.json` (Lernstand)
- `logs/` (Exports)

## Erweiterungspunkte (v4 next)
- StateSlice2D / StateContext (br2/brx-Idee) als `model/`
- Viewer (2D Grid) im `observer/visualize/`
- Regel-Sprache (Transitions-Formeln) im `core/rules/` (ohne Ranking)

## BRUCE Auth v1 (experimentelles Addon)

Optionales Linux/POSIX-Addon für Passwort plus exakte Faktordatei, persönlichen 1024D-Integerzustand, versionierte Login-Fortschreibung und verschlüsselte Backups. Benötigt Libsodium >=1.0.18 mit Entwicklungsheadern und pkg-config; keine automatischen Installationen.

```bash
cmake -S . -B build-auth -DBRUCE_BUILD_AUTH=ON -DCMAKE_BUILD_TYPE=Release
cmake --build build-auth -j
ctest --test-dir build-auth --output-on-failure
./build-auth/bruce-auth --help
```

[Bedienung, Protokoll und Sicherheitsgrenzen](docs/auth/README.md). Der 1024D-Schritt ist experimentell; es wird kein Sicherheitsgewinn gegenüber etablierten HMAC-/Argon2id-Verfahren oder bewiesene Quantenresistenz behauptet.
