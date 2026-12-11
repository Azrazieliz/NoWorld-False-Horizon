"""Portable call-path evidence for the opening's same-context setup references."""
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private"


class TurnOpeningSetupReferencesTests(unittest.TestCase):
    def test_setup_snapshot_uses_real_pre_reaction_bindings_and_effective_tactics(self):
        journal = (SOURCE / "Combat/OGCombatActionJournal.cpp").read_text()
        proof = journal.split("::CaptureTurnOpeningSetupReferences(", 1)[1]
        proof = proof.split("::BuildEncounterStartedEvent(", 1)[0]
        for exact in ("Store.IsWriteTransactionActive()", "State.EncounterDefinitionId.IsValid()",
                      "Copy.OwningRulerId!=Ruler", "Copy.ActiveVersionId!=Unit.SkillSet.CurrentForm",
                      "Store.ListEquipmentBindings(", "Store.TryReadItemInstance(", "Binding.SlotId",
                      "Item.DefinitionId", "Item.CurrentRankId", "Item.QualityId", "Item.DurabilityStateJson",
                      "Tactics.EncodeApplicableRules(", "DefinitionPackageClosure", "DefinitionSourceClosure"):
            self.assertIn(exact, proof)
        for absent in ("CurrentHp", "Stats.Attack", "Stats.Defense"):
            self.assertNotIn(absent, proof)
        tactics = (SOURCE / "Combat/OGPlayerTurnTactics.cpp").read_text()
        encoder = tactics.split("::EncodeApplicableRules(", 1)[1].split("::Read(", 1)[0]
        self.assertIn('ApplicablePolicies(Team', encoder)
        evaluator = tactics.split("::CollectRules(", 1)[1].split("::EncodeApplicableRules(", 1)[0]
        self.assertIn('ApplicablePolicies(Team', evaluator)

    def test_opening_proof_is_committed_with_formation_without_granting_eligibility(self):
        source = (SOURCE / "Runtime/OGGameCoreSubsystem.cpp").read_text()
        opening = source.split("FOGCanonicalReadStamp OpeningStamp;", 1)[1].split("LastNativeBattleOutcome=", 1)[0]
        self.assertLess(opening.index("CaptureTurnOpeningSetupReferences("), opening.index("ResolveNativeOpeningReactions("))
        self.assertIn("OpeningEvent,OutError,SetupReferences", opening)
        self.assertLess(opening.index("AppendWorldEvent(OpeningEvent"), opening.index("CommitTransaction(OutError)"))
        journal = (SOURCE / "Combat/OGCombatActionJournal.cpp").read_text()
        self.assertIn('SetObjectField(TEXT("opening_setup_references"),SetupReferences)', journal)
        self.assertNotIn("trusted_auto_clear", opening)
