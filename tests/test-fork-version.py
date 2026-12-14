# SPDX-License-Identifier: LGPL-3.0-or-later
"""Exercise release labels and counter state without writing to the checkout."""

import json
import os
import sys
import tempfile
import unittest
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "scripts"))
import fork_version as version


class Versions(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        self.counter = self.root / "build" / "next"
        counter_env = patch.dict(os.environ, BUILD_COUNTER_FILE=str(self.counter))
        counter_env.start()
        self.addCleanup(counter_env.stop)
        (self.root / "FORK-VERSION").write_text("0.84.1-fork2.3.0\n")
        self.export()

    def export(self, commit="a" * 40, count=99, dirty=False):
        info = dict(source_version=version.compose("0.84.1", 2, 3, count),
                    source_commit=commit, dirty=dirty)
        (self.root / "ARCHIVE-COMMIT").write_text(commit + "\n")
        (self.root / "SOURCE-VERSION.json").write_text(json.dumps(info))

    def reserve(self, directory="out"):
        return version.reserve(self.root, self.root / directory)

    def test_checkout_count(self):
        root = version.ROOT
        if not (root / ".git").exists():
            self.skipTest("unpacked archive")
        info = version.source(root)
        if info["source_version"].endswith(".shallow"):
            self.skipTest("incomplete history")
        base = (root / "FORK-BASE").read_text().strip()
        commits = version.git(root, "rev-list", "--first-parent", base + "..HEAD")
        self.assertEqual(version.public_version(info), f"0.0.{len(commits.splitlines())}")

    def test_public_count_has_no_carry_and_builds_are_per_commit(self):
        stamp = self.reserve()
        self.assertEqual(stamp["public_version"], "0.0.99")
        self.assertEqual(stamp["build_version"], "0.84.1-fork2.3.99-0")
        self.export(dirty=True)
        self.assertEqual(self.reserve()["build_number"], 1)
        self.export(commit="b" * 40)
        self.assertEqual(self.reserve()["build_number"], 0)
        self.export(commit="c" * 40, count=100)
        stamp = self.reserve()
        self.assertEqual(stamp["public_version"], "0.0.100")
        self.assertEqual(stamp["build_version"], "0.84.1-fork2.3.100-0")
        self.export()
        self.assertEqual(self.reserve()["build_number"], 2)

    def test_parallel_builds(self):
        with ThreadPoolExecutor(max_workers=4) as pool:
            stamps = pool.map(self.reserve, (f"build-{i}" for i in range(8)))
            self.assertEqual(sorted(s["build_number"] for s in stamps), list(range(8)))

    def test_unnumbered_archive_has_no_public_version(self):
        (self.root / "SOURCE-VERSION.json").unlink()
        stamp = self.reserve()
        self.assertEqual(stamp["build_version"], "0.84.1-fork2.3.archive-0")
        with self.assertRaises(ValueError):
            version.public_version(stamp)

    def test_mismatched_archive_and_upstream_do_not_allocate(self):
        with self.assertRaises(ValueError):
            version.build_identity(self.root, self.root / "out" / "stamp.c", "1.0.0")
        (self.root / "ARCHIVE-COMMIT").write_text("b" * 40)
        with self.assertRaises(ValueError):
            self.reserve()
        self.assertFalse(self.counter.exists())

    def test_invalid_counter_leaves_the_last_build_intact(self):
        self.reserve()
        previous = (self.root / "out" / "BUILD-VERSION").read_bytes()
        self.counter.write_text("invalid")
        with self.assertRaises(ValueError):
            self.reserve()
        self.assertEqual((self.root / "out" / "BUILD-VERSION").read_bytes(), previous)

    def test_history_and_upstream_counters_remain_independent(self):
        (self.root / ".git").mkdir()
        (self.root / "FORK-BASE").write_text("b" * 40)
        lock = ".git/history.lock"
        head = "a" * 40
        anchor = "c" * 40
        with patch.object(version, "git", side_effect=[lock, head]):
            self.assertEqual(version.bump_history(self.root), "0.84.1-fork2.4.0")
        answers = [lock, anchor, "", "1", anchor, head]
        with patch.object(version, "git", side_effect=answers):
            actual = version.bump_rebase(self.root, anchor, "0.84.2")
        self.assertEqual(actual, "0.84.2-fork3.4.0")
        ledger = json.loads((self.root / "FORK-HISTORY.json").read_text())
        self.assertEqual([e["kind"] for e in ledger["events"]], ["history-rewrite", "rebase"])
        self.assertEqual((self.root / "FORK-BASE").read_text().strip(), anchor)

    def test_shallow_checkouts_never_count_only_the_visible_tip(self):
        (self.root / ".git").mkdir()
        (self.root / "FORK-BASE").write_text("b" * 40)
        answers = ["a" * 40, "true", "a" * 40, ""]
        with patch.object(version, "git", side_effect=answers):
            stamp = version.source(self.root)
        self.assertTrue(stamp["source_version"].endswith(".shallow"))
        with self.assertRaises(ValueError):
            version.public_version(stamp)


if __name__ == "__main__":
    unittest.main()
