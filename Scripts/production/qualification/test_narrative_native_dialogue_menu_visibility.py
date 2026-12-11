from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame"


class NarrativeNativeDialogueMenuVisibilityTests(unittest.TestCase):
    def test_native_list_does_not_treat_past_state_as_current_access(self):
        session = (SOURCE / "Private/Narrative/OGNarrativeSessionSubsystem.cpp").read_text()
        menu = session.split("::ReadSubjectDialogues(", 1)[1].split("::ReadConversation(", 1)[0]
        self.assertIn(".ListVisibleDialogues(Catalog, Context", menu)
        self.assertNotIn("State.bExists ||", menu)
        self.assertNotIn("Out.Add(Definition)", menu)

    def test_menu_and_conversation_share_current_role_conditions(self):
        service = (SOURCE / "Private/Narrative/OGNarrativeService.cpp").read_text()
        rules = service.split("bool ReviewDialogueVisibility(", 1)[1].split("bool FOGNarrativeService::ListVisibleDialogues", 1)[0]
        for rule in ("ContextCheck", "SubjectCheck", "Conditions", "LoadDialogue", "DefinitionHash", "UpdatedWorldTick"):
            self.assertIn(rule, rules)
        menu, detail = service.split("::ListVisibleDialogues(", 1)[1].split("::GetConversation(", 1)
        self.assertIn("ReviewDialogueVisibility", menu)
        self.assertIn("ReviewDialogueVisibility", detail)
        self.assertIn("D.DialogueId, D.DisplayName", menu)
