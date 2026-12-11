"""Portable source contract for same-tick quest objective evidence."""
from pathlib import Path
import unittest

SOURCE = (Path(__file__).resolve().parents[3] /
          "Source/OfflineGame/Private/Narrative/OGNarrativeService.cpp").read_text()


class QuestAcceptanceBaselineOrigin(unittest.TestCase):
    def test_baseline_uses_order_independent_unambiguous_fingerprint(self):
        digest = SOURCE.split("FString AcceptanceBaselineFingerprint(", 1)[1].split("bool LoadQuest(", 1)[0]
        self.assertIn("Keys.Sort(", digest)
        self.assertIn("Events.Sort()", digest)
        self.assertIn("LexToString(Events.Num())", digest)
        self.assertIn("return Digest(Stamp)", digest)

    def test_acceptance_receipt_binds_baseline_and_recovery_checks_it(self):
        reader = SOURCE.split("bool LoadQuest(", 1)[1].split("bool LoadDialogue(", 1)[0]
        self.assertIn('Evidence->HasField(TEXT("acceptance_baseline_hash"))', reader)
        self.assertIn("AcceptedBaselineHash!=AcceptanceBaselineFingerprint(Out)", reader)
        writer = SOURCE.split("bool FOGNarrativeService::Apply(", 1)[1]
        self.assertIn('Receipt->SetStringField(TEXT("acceptance_baseline_hash"),AcceptanceBaselineFingerprint(Quote.Quest))', writer)
