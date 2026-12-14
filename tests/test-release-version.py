# SPDX-License-Identifier: LGPL-3.0-or-later
"""Check release guards without modifying Git history or contacting GitHub."""

from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "scripts"))
import prepare_release as release


class ReleaseVersion(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        root = Path(temp.name)
        (root / ".git").mkdir()
        self.info = dict(source_version="0.84.1-fork0.1.100",
                         source_commit="a" * 40, dirty=False)
        for mock in (patch.object(release, "ROOT", root),
                     patch.object(release, "source", return_value=self.info)):
            mock.start()
            self.addCleanup(mock.stop)

    def test_previous_tags_are_compared_numerically(self):
        with patch.object(release, "git", side_effect=["main", "v0.0.9\nv0.0.99"]):
            self.assertEqual(release.release_identity(), self.info)

    def test_published_number_cannot_move_to_another_commit(self):
        with patch.object(release, "git", side_effect=["main", "v0.0.100", "b" * 40]):
            with self.assertRaises(ValueError):
                release.release_identity()
        with patch.object(release, "git", side_effect=["main", "v0.0.100", "a" * 40]):
            self.assertEqual(release.release_identity(), self.info)

    def test_rewound_history_cannot_publish_older_version(self):
        with patch.object(release, "git", side_effect=["main", "v0.0.101"]):
            with self.assertRaises(ValueError):
                release.release_identity()

    def test_dirty_and_partial_checkouts_are_rejected(self):
        self.info["dirty"] = True
        with self.assertRaises(ValueError):
            release.release_identity()
        self.info.update(dirty=False, source_version="0.84.1-fork0.0.shallow")
        with patch.object(release, "git", return_value="main"):
            with self.assertRaises(ValueError):
                release.release_identity()


if __name__ == "__main__":
    unittest.main()
