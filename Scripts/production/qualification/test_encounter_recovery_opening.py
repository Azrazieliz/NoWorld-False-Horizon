"""Portable checks of the canonical C++ encounter recovery provenance wiring."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Runtime/OGGameCoreEncounterRecovery.cpp"


class EncounterRecoveryOpeningTests(unittest.TestCase):
    def test_writer_checks_opening_before_saving_including_completion(self):
        source = SOURCE.read_text()
        writer = source.split("::PersistNativeEncounter(", 1)[1].split("::RestoreOwnedNativeEncounter(", 1)[0]
        self.assertIn("ReadCanonicalEncounterOpening(*WorldStore", writer)
        self.assertIn('SetStringField(TEXT("opening_receipt_id")', writer)
        self.assertLess(writer.index('SetStringField(TEXT("opening_receipt_id")'), writer.index("if (Supported && !Complete)"))

    def test_restore_checks_opening_and_definition_before_live_publication(self):
        source = SOURCE.read_text()
        restore = source.split("::RestoreOwnedNativeEncounter(", 1)[1]
        self.assertIn('Record->HasField(TEXT("opening_receipt_id"))', restore)
        self.assertIn("ReadCanonicalEncounterOpening(*WorldStore", restore)
        self.assertIn("Candidate->GetState().EncounterDefinitionId!=OpeningDefinition", restore)
        self.assertLess(restore.index("ReadCanonicalEncounterOpening(*WorldStore"), restore.index('if (State==TEXT("completed"))'))
        opening = source.split("bool ReadCanonicalEncounterOpening(", 1)[1].split("::PersistNativeEncounter(", 1)[0]
        self.assertIn('Opening.EventType!=TEXT("combat.encounter_started")', opening)
        self.assertIn("Opening.PrimaryEntity!=Ruler", opening)
        self.assertIn("Opening.WorldTick>LatestTick", opening)
        self.assertIn("OpeningBattle!=Battle", opening)

    def test_legacy_missing_definition_is_unknown_but_malformed_present_is_rejected(self):
        source = SOURCE.read_text()
        opening = source.split("bool ReadCanonicalEncounterOpening(", 1)[1].split("::PersistNativeEncounter(", 1)[0]
        self.assertIn('if (Payload->HasField(TEXT("encounter_definition_id")))', opening)
        self.assertIn('!Payload->TryGetStringField(TEXT("encounter_definition_id"),Id) || !FOGContentId(Id).IsValid()', opening)
        self.assertIn('Definition=FOGContentId();', opening)
        writer = source.split("::PersistNativeEncounter(", 1)[1].split("::RestoreOwnedNativeEncounter(", 1)[0]
        self.assertIn("OpeningDefinition.IsValid() && OpeningDefinition!=BattleState.EncounterDefinitionId", writer)
        restore = source.split("::RestoreOwnedNativeEncounter(", 1)[1]
        self.assertIn("HasOpeningLink && OpeningDefinition.IsValid() && Candidate->GetState().EncounterDefinitionId!=OpeningDefinition", restore)
