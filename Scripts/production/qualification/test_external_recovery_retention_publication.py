"""Portable checks of external Android recovery ownership publication."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / (
    "Build/Android/src/com/epicgames/unreal/OGExternalBackupStore.java"
)


class ExternalRecoveryRetentionPublication(unittest.TestCase):
    def test_durable_ownership_precedes_any_rotation_delete(self):
        rotate = SOURCE.read_text().split("private static void rememberAndRotate(", 1)[1]
        rotate = rotate.split("private static boolean deleteOwnedDocument", 1)[0]
        self.assertRegex(rotate, r"if \(!preferences\.edit\(\)\.putString\(key, admitted\.toString\(\)\)\.commit\(\)")
        self.assertLess(rotate.index("throw new IllegalStateException"), rotate.index("!deleteOwnedDocument"))
        self.assertLess(rotate.index("!deleteOwnedDocument"), rotate.index("putString(key, kept.toString())"))

    def test_just_published_document_cannot_be_a_rotation_candidate(self):
        rotate = SOURCE.read_text().split("private static void rememberAndRotate(", 1)[1]
        self.assertIn("seenUris.add(published.toString())", rotate)
        self.assertIn("!seenUris.add(uri)", rotate)
        self.assertIn("for (int index = 1; index < admitted.length(); ++index)", rotate)
