#!/usr/bin/env python3
"""Exercise the real lexicon generator and C++ loader in temporary projects."""
import importlib.util
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

REPO = Path(__file__).resolve().parents[1]
BRUCE = Path(sys.argv.pop(1)).resolve()
GENERATOR = REPO / "tools" / "generate_lexicon_vectors.py"
spec = importlib.util.spec_from_file_location("lexicon_generator", GENERATOR)
generator = importlib.util.module_from_spec(spec)
spec.loader.exec_module(generator)


class ProjectGeneration(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(prefix="bruce-project-generation-")
        self.project = Path(self.tmp.name)
        (self.project / "lexicon").mkdir()

    def tearDown(self):
        self.tmp.cleanup()

    def lexicon(self, terms):
        (self.project / "lexicon" / "lexicon.json").write_text(
            json.dumps({"terms": terms}), encoding="utf-8"
        )

    def run_ok(self, *args):
        result = subprocess.run(list(map(str, args)), capture_output=True,
                                text=True, timeout=30)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        return result.stdout

    def apply(self):
        return self.run_ok(sys.executable, "-B", GENERATOR, "--project",
                           self.project, "--apply")

    def test_shipped_lexicon_generates_all_six_letters_and_ten_digits(self):
        shutil.copyfile(REPO / "project/lexicon/lexicon.json",
                        self.project / "lexicon/lexicon.json")
        self.apply()
        self.assertEqual(self.run_ok(BRUCE, "--project", self.project, "validate"),
                         "OK\n")
        info = self.run_ok(BRUCE, "--project", self.project, "info")
        self.assertIn("Axes: 1024\n", info)
        self.assertIn("States: 16 (last_id=16)\n", info)
        self.assertIn("Rules: 2\n", info)
        entries = json.loads((self.project / "lexicon/lexicon.json").read_text())["terms"]
        self.assertEqual({e["term"] for e in entries}, set("ABCDEF0123456789"))
        ids = {e["term"]: e["state_id"] for e in entries}
        self.assertEqual(ids["3"], 9)
        self.assertEqual(ids["5"], 11)
        self.assertEqual(self.run_ok(BRUCE, "--project", self.project, "list-states"),
                         "".join(f"{i}\n" for i in range(1, 17)))
        dump = self.project / "export.json"
        self.run_ok(BRUCE, "--project", self.project, "dump", "--out", dump)
        self.assertTrue(dump.is_file())
        exported = json.loads(dump.read_text())
        self.assertEqual(len(exported["axes"]["items"]), 1024)
        self.assertEqual(len(exported["states"]), 16)
        self.assertEqual({core["id"] for core in exported["cores"]}, {2, 3})
        for state in exported["states"]:
            self.assertEqual(len(state["vector"]), 1024)
            self.assertTrue(all(-10000 <= value <= 10000 for value in state["vector"]))
        source = json.loads((self.project / "states/states.json").read_text())["states"]
        self.assertEqual({s["id"]: s["vector"] for s in exported["states"]},
                         {s["id"]: s["vector"] for s in source})

    def test_digit_only_preview_defines_the_referenced_core(self):
        self.lexicon([{"term": "3", "state_id": 9}, {"term": "5", "state_id": 11}])
        self.run_ok(sys.executable, "-B", GENERATOR, "--project", self.project)
        result = generator.generate_project(self.project)
        self.assertEqual({c["id"] for c in result.files["cores/cores.json"]["cores"]}, {3})
        self.assertEqual({s["core_id"] for s in result.files["states/states.json"]["states"]}, {3})
        self.assertFalse((self.project / "axes").exists())

    def test_apply_bootstraps_no_manifest_project_and_backs_up_on_repeat(self):
        self.lexicon([{"term": "A", "state_id": 1}, {"term": "B", "state_id": 2}])
        self.apply()
        self.assertEqual(self.run_ok(BRUCE, "--project", self.project, "validate"), "OK\n")
        expected = ("axes/axes.json", "cores/cores.json", "states/states.json",
                    "rules/rules.json", "projections/projections.json",
                    "fields/field_1.json", "meta/viewer.json")
        before = {name: (self.project / name).read_bytes() for name in expected}
        self.apply()
        for name, original in before.items():
            self.assertEqual((self.project / name).read_bytes(), original)
        backups = list((self.project / "backups/lexicon-vector-generator").iterdir())
        self.assertEqual(len(backups), 2)
        self.assertTrue(any(all((b / name).is_file() and
                               (b / name).read_bytes() == contents
                               for name, contents in before.items()) for b in backups))
        self.assertEqual(self.run_ok(BRUCE, "--project", self.project, "validate"), "OK\n")

    def test_existing_manifest_preserves_additional_active_states(self):
        self.lexicon([{"term": "A", "state_id": 1}, {"term": "B", "state_id": 2}])
        states = self.project / "states"
        states.mkdir()
        manifest = states / "manifest.json"
        custom = states / "custom.json"
        manifest.write_text(json.dumps({"files": ["states.json", "custom.json"]}))
        custom.write_text(json.dumps({"states": [{"id": 99, "core_id": 2,
                                                   "vector": [0] * 1024}]}))
        before = (manifest.read_bytes(), custom.read_bytes())
        self.apply()
        self.assertEqual((manifest.read_bytes(), custom.read_bytes()), before)
        self.assertIn("States: 3 (last_id=99)\n",
                      self.run_ok(BRUCE, "--project", self.project, "info"))

    def test_existing_manifest_rejects_incompatible_vector_before_writes(self):
        self.lexicon([{"term": "A", "state_id": 1}])
        states = self.project / "states"
        states.mkdir()
        (states / "manifest.json").write_text(json.dumps({"files": ["custom.json"]}))
        (states / "custom.json").write_text(json.dumps({"states": [
            {"id": 99, "core_id": 2, "vector": [0, 0, 0]}]}))
        result = subprocess.run([sys.executable, "-B", str(GENERATOR), "--project",
                                 str(self.project), "--apply"], capture_output=True,
                                text=True, timeout=30)
        self.assertEqual(result.returncode, 2, result.stdout + result.stderr)
        self.assertIn("exactly 1024 values", result.stdout)
        self.assertFalse((self.project / "axes").exists())
        self.assertFalse((self.project / "backups").exists())


if __name__ == "__main__":
    unittest.main()
