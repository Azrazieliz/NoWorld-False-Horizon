"""Portable source contract for releasing exact canonical vitality reservations."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Combat/OGCombatVitalityService.cpp"


class VitalityReservationReplacementTests(unittest.TestCase):
    def test_different_recovery_battle_cannot_release_before_its_receipt_is_proven(self):
        proof = SOURCE.read_text().split("bool ReadCommittedEncounterReservation(", 1)[1].split("bool EncodeVitality(", 1)[0]
        release = proof.index("if (RecoveredBattle!=Saved.BattleId) return true")
        for evidence in ("Store.TryReadWorldEvent(Receipt", "Last.PrimaryEntity!=Ruler",
                         "Last.RelatedEntities.Contains(RecoveredBattle)", "LastBattle!=RecoveredBattle",
                         "CommittedStatus!=static_cast<uint8>(Expected)",
                         'Recovery->HasField(TEXT("opening_receipt_id"))',
                         'RecoveredOpening.EventType!=TEXT("combat.encounter_started")',
                         "RecoveredOpening.WorldTick>Last.WorldTick"):
            self.assertLess(proof.index(evidence), release)

    def test_historical_no_row_still_does_not_invent_recovery_authority(self):
        proof = SOURCE.read_text().split("bool ReadCommittedEncounterReservation(", 1)[1].split("bool EncodeVitality(", 1)[0]
        self.assertIn("if (!Found) return true; // legacy standalone receipt", proof)
