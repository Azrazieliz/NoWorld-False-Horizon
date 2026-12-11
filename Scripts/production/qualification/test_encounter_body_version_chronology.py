from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Runtime"


class EncounterBodyVersionChronologyTests(unittest.TestCase):
    def test_initial_encounter_and_ongoing_actions_share_owned_version_authority(self):
        cpp = (ROOT / "OGGameCoreEncounterDefinitions.cpp").read_text(encoding="utf-8")
        admission, action = cpp.split("::ValidateCanonicalEncounterParticipants(", 1)[1].split(
            "::ReconcileOwnedActionBaseline(", 1)
        self.assertIn("ValidateCurrentVersionAt(*WorldStore,Copy,WorldTick,Error)", admission)
        self.assertIn("ValidateCanonicalEncounterParticipants(Candidate.GetState(),ActiveCombatRulerId,GetCanonicalWorldTick(),Error)",
                      action)
        opening = (ROOT / "OGGameCoreSubsystem.cpp").read_text(encoding="utf-8").split(
            "::StartOwnedMechanismEncounter(", 1)[1]
        self.assertLess(opening.index("ValidateCanonicalEncounterParticipants(DevelopedState,RulerId"),
                        opening.index("ProjectCombatUnit(Unit, OutError)"))
