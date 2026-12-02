#!/usr/bin/env python3
"""Check real CLI calculations and deterministic reloads of the shipped project."""
import hashlib
import json
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import unittest

REPO = Path(__file__).resolve().parents[1]
BRUCE = Path(sys.argv.pop(1)).resolve()
PROJECT = REPO / "project"
PAIRS = ((1, 2), (2, 1), (9, 11), (11, 9), (1, 1), (9, 9), (1, 9), (9, 9999))
REPORT = {}


def load(name):
    return json.loads((PROJECT / name).read_text(encoding="utf-8"))


class ProjectCommands(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.before = {p: hashlib.sha256(p.read_bytes()).digest()
                      for p in PROJECT.rglob("*") if p.is_file()}
        cls.states = {s["id"]: s for s in load("states/states.json")["states"]}
        cls.rules = load("rules/rules.json")["rules"]
        cls.axes = load("axes/axes.json")
        cls.viewer = load("meta/viewer.json")

    @classmethod
    def tearDownClass(cls):
        after = {p: hashlib.sha256(p.read_bytes()).digest()
                 for p in PROJECT.rglob("*") if p.is_file()}
        if after != cls.before:
            raise AssertionError("CLI checks modified the project files")

    def call(self, command, *args):
        result = subprocess.run([str(BRUCE), "--project", str(PROJECT), command,
                                 *map(str, args)], capture_output=True, timeout=30)
        return result.returncode, result.stdout, result.stderr

    def reloaded(self, command, *args):
        # Every invocation constructs and loads a new Project in a new process.
        first = self.call(command, *args)
        for _ in range(2):
            self.assertEqual(self.call(command, *args), first)
        return first

    def allowed_rules(self, a, b):
        if a["core_id"] != b["core_id"]:
            return []
        deltas = [abs(x-y) for x, y in zip(a["vector"], b["vector"])]
        return [r["id"] for r in self.rules
                if all(delta <= limit for delta, limit in zip(deltas, r["max_abs_delta"]))]

    def check_pair_error(self, result, a, b):
        if a not in self.states or b not in self.states:
            self.assertEqual(result, (2, b"", b"Unknown state id(s)\n"))
            return True
        if self.states[a]["core_id"] != self.states[b]["core_id"]:
            self.assertEqual(result, (3, b"", b"Core mismatch (strict)\n"))
            return True
        return False

    def test_mix_matches_integer_midpoints_after_three_loads(self):
        for a, b in PAIRS:
            with self.subTest(a=a, b=b):
                result = self.reloaded("mix", a, b)
                if self.check_pair_error(result, a, b):
                    continue
                self.assertEqual((result[0], result[2]), (0, b""))
                values = list(map(int, re.findall(rb"^  .* : (-?\d+)$", result[1], re.M)))
                lo, hi = self.axes["scale"]["min"], self.axes["scale"]["max"]
                expected = []
                for x, y in zip(self.states[a]["vector"], self.states[b]["vector"]):
                    total = x+y
                    midpoint = (abs(total)//2) * (-1 if total < 0 else 1)
                    expected.append(max(lo, min(hi, midpoint)))
                self.assertEqual(len(values), 1024)
                self.assertEqual(values, expected)
                score = float(result[1].decode().split("Collapse-to-neutral: ")[1])
                self.assertAlmostEqual(score, 1-sum(map(abs, values))/(1024*max(abs(lo), abs(hi))),
                                       delta=0.00000051)
                if (a, b) == (9, 11):
                    REPORT["mix_9_11"] = {"coordinates": len(values), "first_8": values[:8],
                                           "stdout_sha256": hashlib.sha256(result[1]).hexdigest()}

    def test_distance_matches_source_vectors_after_three_loads(self):
        for a, b in PAIRS:
            with self.subTest(a=a, b=b):
                result = self.reloaded("distance", a, b)
                if self.check_pair_error(result, a, b):
                    continue
                distance = sum(abs(x-y) for x, y in zip(self.states[a]["vector"],
                                                        self.states[b]["vector"]))
                self.assertEqual(result, (0, f"L1 distance: {distance}\n".encode(), b""))
                if (a, b) == (9, 11):
                    self.assertEqual(distance, 6917531)
                    REPORT["distance_9_11"] = distance

    def test_allowed_matches_all_state_pairs_after_three_loads(self):
        accepted = 0
        for a in self.states.values():
            for b in self.states.values():
                rules = self.allowed_rules(a, b)
                expected = ("Allowed by RuleIDs: " + ",".join(map(str, rules)) + "\n"
                            if rules else "Not allowed by any rule.\n")
                with self.subTest(a=a["id"], b=b["id"]):
                    self.assertEqual(self.reloaded("allowed", a["id"], b["id"]),
                                     (0, expected.encode(), b""))
                accepted += bool(rules)
        self.assertEqual(self.reloaded("allowed", 9, 9999),
                         (2, b"", b"Unknown state id(s)\n"))
        REPORT["allowed"] = {"pairs": len(self.states)**2, "accepted_pairs": accepted,
                              "self_9": self.allowed_rules(self.states[9], self.states[9]),
                              "from_9_to_11": self.allowed_rules(self.states[9], self.states[11])}

    def test_dump_is_byte_identical_and_contains_loaded_values(self):
        with tempfile.TemporaryDirectory(prefix="bruce-project-dump-") as name:
            dumps = []
            for i in range(3):
                out = Path(name) / f"dump-{i}.json"
                self.assertEqual(self.call("dump", "--out", out),
                                 (0, f"Wrote: {out}\n".encode(), b""))
                dumps.append(out.read_bytes())
            self.assertEqual(dumps[0], dumps[1])
            self.assertEqual(dumps[0], dumps[2])
            data = json.loads(dumps[0])
        self.assertEqual(data["cores"], load("cores/cores.json")["cores"])
        self.assertEqual(data["axes"]["scale"], self.axes["scale"])
        self.assertEqual(data["axes"]["items"], self.axes["axes"])
        self.assertEqual(data["states"], [{k: s[k] for k in ("id", "core_id", "vector")}
                                          for _, s in sorted(self.states.items())])
        self.assertEqual(data["rules"], [{k: r[k] for k in ("id", "name", "max_abs_delta")}
                                         for r in self.rules])
        view = data["view2d"]
        self.assertEqual((view["x_axis"], view["y_axis"], view["grid"]), (0, 1, 5))
        expected_cells = [[[] for _ in range(5)] for _ in range(5)]
        lo, hi = self.axes["scale"]["min"], self.axes["scale"]["max"]
        for sid, state in sorted(self.states.items()):
            x = min(4, max(0, (state["vector"][0]-lo)*5//(hi-lo+1)))
            y = min(4, max(0, (state["vector"][1]-lo)*5//(hi-lo+1)))
            expected_cells[y][x].append(sid)
        self.assertEqual(view["cells"], expected_cells)
        expected_from = []
        for sid, source in sorted(self.states.items()):
            edges = []
            for tid, target in self.states.items():
                rules = self.allowed_rules(source, target)
                if sid == tid or not rules:
                    continue
                distance = sum(abs(x-y) for x, y in zip(source["vector"], target["vector"]))
                edges.append({"to_id": tid, "l1": distance, "rule_ids": sorted(rules)})
            edges.sort(key=lambda e: (e["l1"], e["to_id"]))
            expected_from.append({"from_id": sid, "edges": edges[:128]})
        self.assertEqual(data["allowed"]["from"], expected_from)
        REPORT["dump"] = {"bytes": len(dumps[0]), "sha256": hashlib.sha256(dumps[0]).hexdigest(),
                          "states": len(data["states"]), "axes": len(data["axes"]["items"])}


if __name__ == "__main__":
    result = unittest.main(exit=False)
    print(json.dumps(REPORT, indent=2, sort_keys=True))
    sys.exit(not result.result.wasSuccessful())
