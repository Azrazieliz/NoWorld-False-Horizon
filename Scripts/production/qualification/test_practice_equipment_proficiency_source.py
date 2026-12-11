from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class PracticeEquipmentProficiencySourceTests(unittest.TestCase):
    def test_object_practice_stores_its_committed_source_and_reuses_verified_history(self):
        object_action = (SOURCE / "Objects/OGObjectActionService.cpp").read_text()
        self.assertIn(".ReadVerifiedProficiency(Copy.ManifestationId", object_action)
        self.assertIn("SetPracticeProficiency(Fresh.PracticeAfter,Event.EventId,Error)", object_action)
        self.assertLess(object_action.index("Store.AppendWorldEvent(Event,Error)) ||"),
                        object_action.index("SetPracticeProficiency(Fresh.PracticeAfter,Event.EventId,Error)"))

    def test_development_admits_only_actual_linked_outcome_for_claimed_practice(self):
        development = (SOURCE / "Progression/OGCharacterDevelopmentService.cpp").read_text()
        inventory = (SOURCE / "World/OGInventoryEquipmentService.cpp").read_text()
        self.assertIn(".ReadVerifiedProficiency(Copy,Need.ProficiencyId", development)
        for condition in ("Event.WorldTick != Record.UpdatedWorldTick", "Event.RelatedEntities.Contains(ToolId)",
                          "Event.RelatedEntities.Contains(Record.OwnerEntityId)", "After != Record.ProficiencyValue",
                          "Grade != Record.GradeId.ToString()", "After <= Before"):
            self.assertIn(condition, inventory)
