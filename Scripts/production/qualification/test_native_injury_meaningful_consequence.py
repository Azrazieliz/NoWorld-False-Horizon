"""Portable distinction between an injury operation and a changed World state."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame"


class NativeInjuryMeaningfulConsequence(unittest.TestCase):
    def test_exact_repeat_is_not_a_persistent_injury_change(self):
        cpp = (SOURCE / "Private/Runtime/OGFoundationCharacterRuntime.cpp").read_text()
        branch = cpp.split("bool FOGFoundationCharacterRuntime::SetInjury", 1)[1]
        duplicate = branch.index("FName(*PreviousState)==Injury && PreviousSeverity==Severity")
        self.assertLess(branch.index("ValidateInjuryObservationTick(*State,Tick,Error)"), duplicate)
        self.assertIn("PriorTick > Tick", cpp.split("::ValidateInjuryObservationTick(", 1)[1]
                      .split("::SetInjury(", 1)[0])
        self.assertLess(duplicate, branch.index("AddHistory(State, Severity == 0"))
        header = (SOURCE / "Public/Runtime/OGFoundationCharacterRuntime.h").read_text()
        self.assertIn("bool bOnlyOnStateChange=false", header)

    def test_scoped_constitution_cannot_borrow_future_injury_state_or_severity(self):
        cpp = (SOURCE / "Private/Characters/OGCharacterConstitution.cpp").read_text()
        state = cpp.split("case EOGConstitutionConditionKind::EntityState:", 1)[1]
        state, severity = state.split("case EOGConstitutionConditionKind::InjurySeverity:", 1)
        severity = severity.split("default:", 1)[0]
        self.assertIn('C.EntityField==TEXT("injury_state")', state)
        for condition, match in [(state, "Match=Value"), (severity, "Match=Severity")]:
            self.assertLess(condition.index("ValidateInjuryObservationTick("), condition.index(match))

    def test_both_operation_bodies_require_exact_owned_manifestation_as_of_action(self):
        cpp = (SOURCE / "Private/Combat/OGCanonicalCombatOperations.cpp").read_text()
        body = cpp.split("bool ReadParticipant(", 1)[1].split("bool ReadInjury(", 1)[0]
        self.assertIn('Found!=(Kind==TEXT("character_manifestation"))', body)
        self.assertIn("Copy.ManifestationId!=Unit.UnitEntityId", body)
        self.assertIn("Copy.AcquisitionWorldTick>Tick", body)
        self.assertIn("!Found || FOGCharacterProgressionService::ValidateCurrentVersionAt(Store,Copy,Tick,Error)", body)
        self.assertIn("ReadParticipant(Store,Source,Tick,SourceState,Error)", cpp)
        self.assertIn("ReadParticipant(Store,Target,Tick,TargetState,Error)", cpp)
        self.assertIn("ReadParticipant(Store,Target,Tick,AfterState,Error)", cpp)

    def test_native_operation_retains_no_change_receipt_but_not_false_chronicle(self):
        cpp = (SOURCE / "Private/Combat/OGCanonicalCombatOperations.cpp").read_text()
        self.assertIn("EventId,Tick,Error,true)", cpp)
        self.assertIn("Changed=FName(*Before)!=FName(*After) || BeforeSeverity!=AfterSeverity", cpp)
        self.assertIn('TEXT("injury_unchanged")', cpp)
        self.assertIn("Event.bChronicleEligible=Changed", cpp)
        self.assertIn("!Store.AppendWorldEvent(Event,Error)", cpp)


if __name__ == "__main__":
    unittest.main()
