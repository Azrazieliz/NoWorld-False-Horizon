"""Portable contract for non-omniscient authored faction replies."""
from pathlib import Path
import unittest

WORLD = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/World"


class DiplomacyAuthoredKnowledgePolicy(unittest.TestCase):
    def test_authored_knowledge_belongs_to_responder_and_reuses_canonical_proof(self):
        src = (WORLD / "OGFactionDiplomacyPolicy.cpp").read_text()
        self.assertIn("Fact.Owner!=EOGFactionNegotiator::RespondingFaction", src)
        self.assertIn("Fact.Owner!=EOGFactionNegotiator::RespondingLeader", src)
        self.assertIn("Rule.Knowledge.IsEmpty()", src)
        self.assertIn("TryReadKnowledgeFact(Observer,Expected.FactKey,Target", src)
        self.assertIn("VerifyKnowledgeEvidence(Fact,AsOfWorldTick,Proven,Error)", src)
        self.assertIn("Fact.BeliefState!=Expected.RequiredBelief", src)
        self.assertIn("if (!Expected.ExactValueJson.IsEmpty()", src)
        self.assertIn("if (!Rule.Knowledge.IsEmpty())", src)

    def test_native_contact_and_archived_ui_use_same_world_authority(self):
        world = (WORLD / "OGRulerDiplomacyService.cpp").read_text()
        self.assertLess(world.index("VerifyKnowledgeEvidence(Fact,AsOfWorldTick"),
                        world.index("Contacts.FindOrAdd"))
        ui = (WORLD.parent / "UI/OGUiViewModelService.cpp").read_text()
        self.assertIn("VerifyKnowledgeEvidence(Fact,AsOfWorldTick,Visible,Error)", ui)
