"""Portable call-path evidence for the narrow manual-source Turn receipt."""
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[3] / "Source/OfflineGame"
SOURCE = ROOT / "Private"


class ManualTurnReceiptProvenanceTests(unittest.TestCase):
    def test_only_real_local_command_calls_manual_stage(self):
        manual = (SOURCE / "World/OGGate02R1LuminousCombatInput.cpp").read_text()
        command = manual.split("::SubmitApprovedLuminousWorldCommand(", 1)[1]
        self.assertIn("ReadPlayerBattleCommandSource(SourceId,SourceBody,Error)", command)
        self.assertIn("StageLocalPlayerTurnAction(", command)
        for auto in ("World/OGGate12ActualOpponentTurns.cpp", "Combat/OGNativeTurnAgentComponent.cpp"):
            self.assertNotIn("StageLocalPlayerTurnAction(", (SOURCE / auto).read_text())
        header = (ROOT / "Public/Combat/OGTurnContactActionComponent.h").read_text()
        self.assertIn("StageLocalPlayerTurnAction(", header.split("private:", 1)[1])
        contact = (SOURCE / "Combat/OGTurnContactActionComponent.cpp").read_text()
        self.assertIn("StageTurnAction(Requested,ApprovedMotionSemantic,EOGTurnCommandProvenance::Unknown,OutError)", contact)
        self.assertIn("StageTurnAction(Requested,ApprovedMotionSemantic,EOGTurnCommandProvenance::LocalPlayerContact,OutError)", contact)
        self.assertIn("StagedProvenance = Provenance", contact)
        self.assertIn("StagedProvenance = EOGTurnCommandProvenance::Unknown", contact.split("::DropStagedAction(", 1)[1])

    def test_provenance_reaches_only_exact_physical_settlement_receipt(self):
        core = (SOURCE / "Runtime/OGGameCoreSubsystem.cpp").read_text()
        action = core.split("::ApplyOwnedTurnActionTransaction(", 1)[1]
        proof = "Contact ? Contact->StagedProvenance"
        self.assertLess(action.index("OwnsResolvedPhysicalSettlement("), action.index(proof))
        owner = "TryIsPlayerBattleParticipant(Action.SourceUnitId,bStillOwned,OutError)"
        self.assertLess(action.index(owner), action.index(proof))
        self.assertLess(action.index(owner), action.index("AppendWorldEvent(ActionEvent"))
        receipt = (SOURCE / "Combat/OGCombatActionJournal.cpp").read_text()
        self.assertIn("!bRulerCommand && CommandProvenance", receipt)
        self.assertIn('CommandProvenance = TEXT("local_player_turn_contact")', receipt)
        before_commit = action.split("AppendWorldEvent(ActionEvent", 1)[0]
        # Auto may cancel an uncommitted adaptive choice, but must never
        # infer manual provenance from the toggle at settlement.
        guard = before_commit.split("if (Contact && Contact->StagedAdaptive.IsSet() &&", 1)[1].split("const auto CommandProvenance=", 1)[0]
        self.assertIn("EOGTurnCommandProvenance::LocalPlayerAutoContact", guard)
        self.assertIn("!IsPlayerTurnAutoEnabled()", guard)
        self.assertIn("StagedAdaptive->Matches(", guard)
        self.assertIn("return RollbackAction()", guard)
        self.assertNotIn("IsPlayerTurnAutoEnabled", before_commit.replace(guard, ""))
        self.assertIn("StagedAdaptive->Annotate(*ActualPayload)", before_commit)

    def test_auto_and_unproven_owned_never_masquerade_as_manual(self):
        opponent = (SOURCE / "World/OGGate12ActualOpponentTurns.cpp").read_text()
        self.assertIn("StageLocalPlayerAutoTurnAction(Action,Semantic,Error)", opponent)
        self.assertIn("StageActualTurnAction(", opponent)
        core = (SOURCE / "Runtime/OGGameCoreSubsystem.cpp").read_text()
        self.assertIn("EOGTurnCommandProvenance::OwnedWithoutInputProof", core)
        self.assertIn("!bStillOwned ? EOGTurnCommandProvenance::NonPlayer", core)
        journal = (SOURCE / "Combat/OGCombatActionJournal.cpp").read_text()
        for value in ("local_player_turn_contact", "local_player_auto_turn_contact",
                      "owned_turn_without_input_proof", "non_player_turn"):
            self.assertEqual(journal.count(f'CommandProvenance = TEXT("{value}")'), 1)
