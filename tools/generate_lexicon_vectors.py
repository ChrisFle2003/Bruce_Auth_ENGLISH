#!/usr/bin/env python3
"""Generate a dimension-consistent BRUCE project from a lexicon.

The generated coordinates are reproducible pseudo-random initialization, not
semantic embeddings.  Equal lexicon term, state ID, seed, and dimension always
produce the same coordinate, even if other lexicon entries are added later.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
from datetime import datetime, timezone
from pathlib import Path
import secrets
import shutil
import tempfile
from typing import Any, Callable, Mapping


DEFAULT_DIMENSIONS = 1024
DEFAULT_SCALE = 10_000
DEFAULT_SEED = 42
MAX_INT16 = 32_767
MAX_JSON_INT = 9_223_372_036_854_775_807
GENERATOR_VERSION = "bruce_lexicon_vector_generator_v1"

CORE_DEFINITIONS = (
    (1, "LEXICON_DECIMAL"),
    (2, "LEXICON_CASE"),
    (3, "LEXICON_DIGIT"),
    (4, "LEXICON_OTHER"),
)


class ValidationError(ValueError):
    """Raised when inputs cannot make a valid BRUCE project."""


class GenerationResult:
    """The in-memory output of one generator run."""

    def __init__(
        self,
        files: dict[str, Any],
        seed: int,
        dimensions: int,
        scale: int,
        applied: bool = False,
        backup_dir: Path | None = None,
    ) -> None:
        self.files = files
        self.seed = seed
        self.dimensions = dimensions
        self.scale = scale
        self.applied = applied
        self.backup_dir = backup_dir


def validate_parameters(dimensions: int, scale: int, seed: int) -> None:
    """Validate values before lexicon data is read or project files are touched."""
    if isinstance(dimensions, bool) or not isinstance(dimensions, int) or dimensions < 1:
        raise ValidationError("dimensions must be a positive integer")
    if isinstance(scale, bool) or not isinstance(scale, int) or not 1 <= scale <= MAX_INT16:
        raise ValidationError(f"scale must be an integer in 1..{MAX_INT16}")
    if isinstance(seed, bool) or not isinstance(seed, int) or not 0 <= seed <= MAX_JSON_INT:
        raise ValidationError(f"seed must be an integer in 0..{MAX_JSON_INT}")


def classify_term(term: str) -> int:
    """Map an exact lexicon term to a stable core ID."""
    if term.islower():
        return 1
    if term.isupper():
        return 2
    if term.isdigit():
        return 3
    return 4


def load_lexicon(path: Path) -> list[tuple[str, int, int]]:
    """Load exact terms as `(term, state_id, core_id)` in state-ID order."""
    try:
        root = json.loads(path.read_text(encoding="utf-8"))
    except FileNotFoundError as error:
        raise ValidationError(f"lexicon file not found: {path}") from error
    except json.JSONDecodeError as error:
        raise ValidationError(f"invalid JSON in lexicon {path}: {error.msg}") from error

    if not isinstance(root, dict) or not isinstance(root.get("terms"), list):
        raise ValidationError("lexicon must be an object containing a terms array")

    terms: list[tuple[str, int, int]] = []
    seen_terms: set[str] = set()
    seen_ids: set[int] = set()
    for index, entry in enumerate(root["terms"]):
        if not isinstance(entry, dict):
            raise ValidationError(f"lexicon term {index} must be an object")
        term = entry.get("term")
        state_id = entry.get("state_id")
        if not isinstance(term, str) or not term:
            raise ValidationError(f"lexicon term {index} needs a non-empty string term")
        if (
            isinstance(state_id, bool)
            or not isinstance(state_id, int)
            or not 1 <= state_id <= MAX_JSON_INT
        ):
            raise ValidationError(
                f"lexicon term {index} needs a positive state_id in 1..{MAX_JSON_INT}"
            )
        if term in seen_terms:
            raise ValidationError(f"duplicate exact lexicon term: {term!r}")
        if state_id in seen_ids:
            raise ValidationError(f"duplicate lexicon state_id: {state_id}")
        seen_terms.add(term)
        seen_ids.add(state_id)
        terms.append((term, state_id, classify_term(term)))

    if not terms:
        raise ValidationError("lexicon must contain at least one term")
    return sorted(terms, key=lambda item: item[1])


def coordinate(seed: int, state_id: int, term: str, dimension: int, scale: int) -> int:
    """Return one stable pseudo-random coordinate in the permitted int16 range."""
    material = (
        f"{GENERATOR_VERSION}\0{seed}\0{state_id}\0{term}\0{dimension}".encode("utf-8")
    )
    sample = int.from_bytes(hashlib.sha256(material).digest()[:8], byteorder="big")
    return sample % (2 * scale + 1) - scale


def make_vector(seed: int, state_id: int, term: str, dimensions: int, scale: int) -> list[int]:
    """Create all coordinates for one state without depending on lexicon order."""
    return [coordinate(seed, state_id, term, dimension, scale) for dimension in range(dimensions)]


def build_files(
    terms: list[tuple[str, int, int]], dimensions: int, scale: int, seed: int
) -> dict[str, Any]:
    """Build all project files whose dimensions must stay synchronized."""
    active_core_ids = {core_id for _, _, core_id in terms}
    cores = [
        {"id": core_id, "name": name}
        for core_id, name in CORE_DEFINITIONS
        if core_id in active_core_ids
    ]
    states = [
        {
            "id": state_id,
            "core_id": core_id,
            "vector": make_vector(seed, state_id, term, dimensions, scale),
            "core_version": "bruce_v6",
        }
        for term, state_id, core_id in terms
    ]
    axes = [
        {
            "negative": f"latent_dim_{index:04d}_negative",
            "positive": f"latent_dim_{index:04d}_positive",
        }
        for index in range(dimensions)
    ]
    relaxed_delta = max(1, scale // 5)
    strict_delta = max(1, scale // 10)
    projection_0 = [0] * dimensions
    projection_1 = [0] * dimensions
    projection_0[0] = 1
    projection_1[1 if dimensions > 1 else 0] = 1
    selected_core_id = cores[0]["id"]

    return {
        "cores/cores.json": {"cores": cores},
        "states/states.json": {
            "states": states,
            "meta": {
                "generator": GENERATOR_VERSION,
                "dimensions": dimensions,
                "scale": scale,
                "seed": seed,
                "vector_kind": "deterministic_pseudorandom_initialization",
            },
        },
        "axes/axes.json": {
            "scale": {"min": -scale, "max": scale},
            "axes": axes,
            "meta": {
                "generator": GENERATOR_VERSION,
                "dimensions": dimensions,
                "axis_kind": "latent_random_dimensions",
            },
        },
        "rules/rules.json": {
            "rules": [
                {
                    "id": 1,
                    "name": f"delta<={relaxed_delta} per axis",
                    "max_abs_delta": [relaxed_delta] * dimensions,
                    "kind": "max_delta",
                },
                {
                    "id": 2,
                    "name": f"strict delta<={strict_delta} per axis",
                    "max_abs_delta": [strict_delta] * dimensions,
                    "kind": "max_delta",
                },
            ],
            "meta": {
                "generator": GENERATOR_VERSION,
                "dimensions": dimensions,
                "rule_kind": "max_delta",
            },
            "core_version": "bruce_v6",
        },
        "projections/projections.json": {
            "projections": [
                {
                    "id": 1,
                    "name": "axis_0",
                    "weights": projection_0,
                    "shift": 0,
                    "clamp_min": -scale,
                    "clamp_max": scale,
                },
                {
                    "id": 2,
                    "name": "axis_1" if dimensions > 1 else "axis_0_duplicate",
                    "weights": projection_1,
                    "shift": 0,
                    "clamp_min": -scale,
                    "clamp_max": scale,
                },
            ]
        },
        "fields/field_1.json": {
            "id": 1,
            "name": f"lexicon_core_{selected_core_id}_grid",
            "selector": {"core_id": selected_core_id},
            "x_proj": 1,
            "y_proj": 2,
            "grid": 5,
        },
        "meta/viewer.json": {
            "x_axis": 0,
            "y_axis": 1 if dimensions > 1 else 0,
            "grid": 5,
            "meta": {
                "generator": GENERATOR_VERSION,
                "dimensions": dimensions,
                "vector_kind": "latent_random_dimensions",
            },
        },
    }


def validate_files(files: Mapping[str, Any], dimensions: int, scale: int) -> None:
    """Check the invariants enforced by BRUCE's C++ project loader."""
    axes = files["axes/axes.json"]["axes"]
    states = files["states/states.json"]["states"]
    rules = files["rules/rules.json"]["rules"]
    projections = files["projections/projections.json"]["projections"]
    core_ids = {core["id"] for core in files["cores/cores.json"]["cores"]}

    if len(axes) != dimensions:
        raise ValidationError("generated axes length mismatch")
    if not states or any(state["core_id"] not in core_ids for state in states):
        raise ValidationError("generated state references an unknown core")
    for state in states:
        vector = state["vector"]
        if len(vector) != dimensions or any(value < -scale or value > scale for value in vector):
            raise ValidationError("generated state vector is invalid")
    for rule in rules:
        if len(rule["max_abs_delta"]) != dimensions:
            raise ValidationError("generated rule threshold length mismatch")
    for projection in projections:
        if len(projection["weights"]) != dimensions:
            raise ValidationError("generated projection weight length mismatch")


def _read_json_file(path: Path, description: str) -> Any:
    try:
        return json.loads(path.read_text(encoding="utf-8"))
    except FileNotFoundError as error:
        raise ValidationError(f"missing {description}: {path}") from error
    except json.JSONDecodeError as error:
        raise ValidationError(f"invalid JSON in {description} {path}: {error.msg}") from error


def _manifest_files(project: Path, section: str, default_file: str) -> list[str]:
    path = project / section / "manifest.json"
    # A new project has no manifests yet. Validate the generated default file
    # instead; existing manifests still determine the active files unchanged.
    if not path.exists() and not path.is_symlink():
        return [default_file]
    manifest = _read_json_file(path, f"{section} manifest")
    files = manifest.get("files") if isinstance(manifest, dict) else None
    if not isinstance(files, list) or not all(isinstance(item, str) and item for item in files):
        raise ValidationError(f"{section} manifest must contain a files array of non-empty strings")
    for item in files:
        relative = Path(item)
        if relative.is_absolute() or ".." in relative.parts:
            raise ValidationError(f"{section} manifest contains an unsafe path: {item!r}")
    return files


def _effective_payload(project: Path, section: str, name: str, generated: Mapping[str, Any]) -> Any:
    relative = f"{section}/{name}"
    if relative in generated:
        return generated[relative]
    return _read_json_file(project / section / name, relative)


def _require_vector_length(value: Any, dimensions: int, description: str) -> None:
    if not isinstance(value, list) or len(value) != dimensions:
        raise ValidationError(f"{description} must contain exactly {dimensions} values")


def validate_effective_project(
    project: Path, generated: Mapping[str, Any], dimensions: int
) -> None:
    """Reject active project data that would make the generated dimension unloadable."""
    if not project.is_dir():
        raise ValidationError(f"project directory not found: {project}")

    state_ids: set[int] = set()
    for name in _manifest_files(project, "states", "states.json"):
        payload = _effective_payload(project, "states", name, generated)
        states = payload.get("states") if isinstance(payload, dict) else None
        if not isinstance(states, list):
            raise ValidationError(f"states/{name} must contain a states array")
        for index, state in enumerate(states):
            if not isinstance(state, dict):
                raise ValidationError(f"states/{name} entry {index} must be an object")
            _require_vector_length(
                state.get("vector"), dimensions, f"states/{name} entry {index} vector"
            )
            state_id = state.get("id")
            if isinstance(state_id, int) and not isinstance(state_id, bool):
                if state_id in state_ids:
                    raise ValidationError(f"duplicate active state ID: {state_id}")
                state_ids.add(state_id)

    for name in _manifest_files(project, "rules", "rules.json"):
        payload = _effective_payload(project, "rules", name, generated)
        rules = payload.get("rules") if isinstance(payload, dict) else None
        if not isinstance(rules, list):
            raise ValidationError(f"rules/{name} must contain a rules array")
        for index, rule in enumerate(rules):
            if not isinstance(rule, dict):
                raise ValidationError(f"rules/{name} entry {index} must be an object")
            _require_vector_length(
                rule.get("max_abs_delta"),
                dimensions,
                f"rules/{name} entry {index} max_abs_delta",
            )

    projection_ids: set[int] = set()
    for name in _manifest_files(project, "projections", "projections.json"):
        payload = _effective_payload(project, "projections", name, generated)
        projections = payload.get("projections") if isinstance(payload, dict) else None
        if not isinstance(projections, list):
            raise ValidationError(f"projections/{name} must contain a projections array")
        for index, projection in enumerate(projections):
            if not isinstance(projection, dict):
                raise ValidationError(f"projections/{name} entry {index} must be an object")
            _require_vector_length(
                projection.get("weights"),
                dimensions,
                f"projections/{name} entry {index} weights",
            )
            projection_id = projection.get("id")
            if not isinstance(projection_id, int) or isinstance(projection_id, bool):
                raise ValidationError(f"projections/{name} entry {index} needs an integer id")
            if projection_id in projection_ids:
                raise ValidationError(f"duplicate active projection ID: {projection_id}")
            projection_ids.add(projection_id)

    for name in _manifest_files(project, "fields", "field_1.json"):
        payload = _effective_payload(project, "fields", name, generated)
        if not isinstance(payload, dict):
            raise ValidationError(f"fields/{name} must be an object")
        if payload.get("x_proj") not in projection_ids or payload.get("y_proj") not in projection_ids:
            raise ValidationError(f"fields/{name} references an inactive projection")

    patch_path = project / "changes" / "patches.jsonl"
    if not patch_path.is_file():
        return
    for line_number, line in enumerate(patch_path.read_text(encoding="utf-8").splitlines(), start=1):
        if not line.strip():
            continue
        try:
            patch = json.loads(line)
        except json.JSONDecodeError as error:
            raise ValidationError(f"invalid JSON in patches.jsonl line {line_number}") from error
        if not isinstance(patch, dict):
            raise ValidationError(f"patches.jsonl line {line_number} must be an object")
        operation = patch.get("op")
        if operation == "add_state":
            _require_vector_length(
                patch.get("vector"), dimensions, f"patches.jsonl line {line_number} vector"
            )
        elif operation == "add_rule":
            _require_vector_length(
                patch.get("max_abs_delta"),
                dimensions,
                f"patches.jsonl line {line_number} max_abs_delta",
            )
        else:
            raise ValidationError(f"unknown patch operation on patches.jsonl line {line_number}")


def _json_bytes(payload: Any) -> bytes:
    return (json.dumps(payload, ensure_ascii=False, indent=2) + "\n").encode("utf-8")


def _backup_directory(project: Path) -> Path:
    root = project / "backups" / "lexicon-vector-generator"
    timestamp = datetime.now(timezone.utc).strftime("%Y%m%dT%H%M%S%fZ")
    candidate = root / timestamp
    suffix = 1
    while candidate.exists():
        candidate = root / f"{timestamp}-{suffix}"
        suffix += 1
    return candidate


def apply_files(
    project: Path,
    files: Mapping[str, Any],
    validate_project: Callable[[], None] | None = None,
) -> Path:
    """Validate, back up, and replace files while restoring on a partial failure."""
    project = project.resolve()
    if not project.is_dir():
        raise ValidationError(f"project directory not found: {project}")

    lock_dir = project / ".lexicon-vector-generator.lock"
    try:
        lock_dir.mkdir()
    except FileExistsError as error:
        raise ValidationError(f"another generator apply is already active: {lock_dir}") from error

    try:
        if validate_project is not None:
            validate_project()
        encoded = {relative: _json_bytes(payload) for relative, payload in files.items()}
        with tempfile.TemporaryDirectory(prefix=".lexicon-vector-stage-", dir=project) as stage_name:
            stage = Path(stage_name)
            for relative, contents in encoded.items():
                staged_path = stage / relative
                staged_path.parent.mkdir(parents=True, exist_ok=True)
                staged_path.write_bytes(contents)

            original_exists = {
                relative: (project / relative).is_file() for relative in encoded
            }
            backup_dir = _backup_directory(project)
            backup_dir.mkdir(parents=True, exist_ok=False)
            for relative, exists in original_exists.items():
                if exists:
                    backup_path = backup_dir / relative
                    backup_path.parent.mkdir(parents=True, exist_ok=True)
                    shutil.copy2(project / relative, backup_path)

            replaced: list[str] = []
            try:
                for relative in encoded:
                    target = project / relative
                    target.parent.mkdir(parents=True, exist_ok=True)
                    os.replace(stage / relative, target)
                    replaced.append(relative)
            except Exception as original_error:
                rollback_errors: list[Exception] = []
                for relative in reversed(replaced):
                    target = project / relative
                    try:
                        if original_exists[relative]:
                            restore_path = stage / "restore" / relative
                            restore_path.parent.mkdir(parents=True, exist_ok=True)
                            shutil.copy2(backup_dir / relative, restore_path)
                            os.replace(restore_path, target)
                        elif target.exists():
                            target.unlink()
                    except Exception as rollback_error:
                        rollback_errors.append(rollback_error)
                if rollback_errors:
                    raise RuntimeError(
                        "generation replacement failed and rollback was incomplete"
                    ) from original_error
                raise
        return backup_dir
    finally:
        lock_dir.rmdir()


def generate_project(
    project: Path | str,
    *,
    dimensions: int = DEFAULT_DIMENSIONS,
    scale: int = DEFAULT_SCALE,
    seed: int = DEFAULT_SEED,
    apply: bool = False,
    lexicon_path: Path | str | None = None,
) -> GenerationResult:
    """Generate a preview or apply a complete, dimension-compatible dataset."""
    validate_parameters(dimensions, scale, seed)
    project_path = Path(project)
    source = Path(lexicon_path) if lexicon_path is not None else project_path / "lexicon" / "lexicon.json"
    terms = load_lexicon(source)
    files = build_files(terms, dimensions, scale, seed)
    validate_files(files, dimensions, scale)

    result = GenerationResult(files, seed, dimensions, scale)
    if apply:
        result.backup_dir = apply_files(
            project_path,
            files,
            validate_project=lambda: validate_effective_project(
                project_path, files, dimensions
            ),
        )
        result.applied = True
    return result


def parse_args(argv: list[str] | None = None) -> argparse.Namespace:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--project", type=Path, default=Path("project"), help="BRUCE project directory")
    parser.add_argument("--lexicon", type=Path, help="lexicon JSON; default: PROJECT/lexicon/lexicon.json")
    parser.add_argument("--dimensions", type=int, default=DEFAULT_DIMENSIONS, help="positive vector dimension count")
    parser.add_argument("--scale", type=int, default=DEFAULT_SCALE, help="absolute int16 coordinate limit (1..32767)")
    seed_group = parser.add_mutually_exclusive_group()
    seed_group.add_argument("--seed", type=int, default=DEFAULT_SEED, help="reproducible vector seed")
    seed_group.add_argument("--random-seed", action="store_true", help="choose and print a new random seed")
    parser.add_argument("--apply", action="store_true", help="write files after validation and create backups")
    return parser.parse_args(argv)


def main(argv: list[str] | None = None) -> int:
    args = parse_args(argv)
    seed = secrets.randbits(63) if args.random_seed else args.seed
    try:
        result = generate_project(
            args.project,
            dimensions=args.dimensions,
            scale=args.scale,
            seed=seed,
            apply=args.apply,
            lexicon_path=args.lexicon,
        )
    except ValidationError as error:
        print(f"error: {error}")
        return 2

    states = result.files["states/states.json"]["states"]
    cores = result.files["cores/cores.json"]["cores"]
    mode = "applied" if result.applied else "preview"
    print(f"mode: {mode}")
    print(f"seed: {result.seed}")
    print(f"dimensions: {result.dimensions}")
    print(f"scale: ±{result.scale}")
    print(f"cores: {len(cores)}")
    print(f"states: {len(states)}")
    if result.backup_dir is not None:
        print(f"backup: {result.backup_dir}")
    if not result.applied:
        print("no project files changed; add --apply to write the generated dataset")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
