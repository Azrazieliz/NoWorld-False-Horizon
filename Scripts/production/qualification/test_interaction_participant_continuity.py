"""Portable wiring guard for already admitted interaction participants."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Interaction/OGSystemicInteractionRuntime.cpp"


class InteractionParticipantContinuityTests(unittest.TestCase):
    def test_completion_cannot_outlive_its_current_npc_and_location(self):
        source = SOURCE.read_text(encoding="utf-8")
        text = source.split("bool FOGSystemicInteractionRuntime::CommitEvent(", 1)[1]
        guarded = text.split("if (bEntering || Consequences)", 1)[1].split("if (Found) Binding->SetStringField", 1)[0]
        self.assertIn("ValidateParticipantContinuity(Store,Participant,Tick,Found,Current,Error)", guarded)
        bound = source.split("bool ValidateParticipantContinuity(", 1)[1]
        bound = bound.split("bool FOGSystemicInteractionRuntime::Restage(", 1)[0]
        self.assertIn("Store.TryReadEntity(Entity,EntityFound,Kind,State,Revision,Error)", bound)
        self.assertIn("!EntityFound || Kind!=Participant.Character.EntityKind", bound)
        self.assertIn("Participant.Character.bHasPresence", bound)
        self.assertIn("Store.TryReadWorldPresence(Entity,bPresent,Presence,Error)", bound)
        self.assertIn("Presence.LocationId!=Participant.Character.Presence.LocationId", bound)
        self.assertIn("Current.AcquisitionWorldTick>Tick", bound)
        self.assertIn('Found != (Kind==TEXT("character_manifestation"))', bound)
        self.assertIn("!Found || FOGCharacterProgressionService::ValidateCurrentVersionAt(Store,Current,Tick,Error)", bound)
        self.assertLess(text.index("if (bEntering || Consequences)"), text.index("Store.AppendWorldEvent(Event, Error)"))
        self.assertIn("if (!ApplyStatePatches(*Consequences", text)


if __name__ == "__main__":
    unittest.main()
