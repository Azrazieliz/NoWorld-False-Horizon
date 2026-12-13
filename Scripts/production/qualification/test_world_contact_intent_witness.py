"""Portable link from an actually observed World contact to exact intent knowledge."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class WorldContactIntentWitness(unittest.TestCase):
    def test_only_accepted_world_contact_records_observed_move(self):
        cpp = (SOURCE / "Runtime/OGGameCoreWorldCombat.cpp").read_text()
        self.assertIn('const bool bCanObserveContact=(Operation==TEXT("combat.world_impact_resolved") ||', cpp)
        self.assertIn('Operation==TEXT("combat.world_projectile_contact") && ProjectileEvidence && ProjectileEvidence->bAcceptedBodyContact', cpp)
        self.assertIn('Cause && !Cause->TargetUnitIds.IsEmpty()', cpp)
        self.assertIn('(bCanObserveContact &&', cpp)
        self.assertLess(cpp.index("!WorldStore->AppendWorldEvent(Event,Error)"),
                        cpp.index("!OGCombatIntentKnowledge::RecordObservedAction"))
        self.assertLess(cpp.index("!OGCombatIntentKnowledge::RecordObservedAction"),
                        cpp.index("!PersistNativeEncounter"))

    def test_intent_requires_actual_owned_target_and_exact_world_source_receipt(self):
        cpp = (SOURCE / "Combat/OGCombatIntentKnowledge.cpp").read_text()
        self.assertIn('Receipt.EventType==TEXT("combat.world_impact_resolved")', cpp)
        self.assertIn("bWorldContact || Payload->HasField", cpp)
        self.assertIn('Value->TryGetStringField(TEXT("observed_target_id"),TargetText)', cpp)
        self.assertIn('Payload->TryGetArrayField(TEXT("target_unit_ids"),Targets)', cpp)
        self.assertIn("if (bObserved) { ObservedTarget=TargetId; break; }", cpp)
        self.assertIn("!IsPlayerOwned(Store, Ruler, TargetId, bObserved, Error)", cpp)
        journal = (SOURCE / "Combat/OGCombatActionJournal.cpp").read_text()
        self.assertIn('Payload->SetStringField(TEXT("resolution_json"),Cause->ResolutionJson)', journal)


if __name__ == "__main__":
    unittest.main()
