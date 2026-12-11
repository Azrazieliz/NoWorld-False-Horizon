"""Portable source contract for committed rule-driven story alternatives."""
from pathlib import Path
import unittest

SOURCE = (Path(__file__).resolve().parents[3] /
          "Source/OfflineGame/Private/Narrative/OGNarrativeService.cpp").read_text()


class NarrativeBranchOrigin(unittest.TestCase):
    def test_exact_origin_has_owner_clock_and_branch_value(self):
        reader = SOURCE.split("bool LoadLocks(", 1)[1].split("\nbool ", 1)[0]
        for marker in ('TEXT("lock_receipts")', 'Store.TryReadWorldEvent(ReceiptId',
                       'Receipt.PrimaryEntity!=Ruler', 'Receipt.WorldTick>P.ResolveWorldTick',
                       'Receipt.EventType!=NarrativeReceiptType', 'Branch==Pair.Key',
                       'Selected==(*Value).Value'):
            self.assertIn(marker, reader)

    def test_writer_keeps_prior_proof_and_records_only_new_lock(self):
        writer = SOURCE.split("bool FOGNarrativeService::Apply(", 1)[1]
        self.assertIn("LoadLocks(Store,C.RulerId,Locks,Exists,P,Error,&Origins)", writer)
        self.assertIn("Origins->SetStringField(Lock.BranchId.Value,RequestId.ToString())", writer)
        self.assertLess(writer.index("cannot overwrite a prior choice"), writer.index("Origins->SetStringField"))
        self.assertLess(writer.index('SetObjectField(TEXT("lock_receipts")'), writer.index("Store.AppendWorldEvent(Event"))
