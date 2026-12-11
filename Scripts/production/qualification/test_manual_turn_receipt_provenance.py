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
        self.assertIn("StageTurnAction(Requested,ApprovedMotionSemantic,false,OutError)", contact)
        self.assertIn("StageTurnAction(Requested,ApprovedMotionSemantic,true,OutError)", contact)
        self.assertIn("bStagedLocalPlayerCommand = bLocalPlayerCommand", contact)
        self.assertIn("bStagedLocalPlayerCommand = false", contact.split("::DropStagedAction(", 1)[1])

    def test_provenance_reaches_only_exact_physical_settlement_receipt(self):
        core = (SOURCE / "Runtime/OGGameCoreSubsystem.cpp").read_text()
        action = core.split("::ApplyOwnedTurnActionTransaction(", 1)[1]
        proof = "Contact && Contact->bStagedLocalPlayerCommand"
        self.assertLess(action.index("OwnsResolvedPhysicalSettlement("), action.index(proof))
        owner = "TryIsPlayerBattleParticipant(Action.SourceUnitId,bStillOwned,OutError)"
        self.assertLess(action.index(proof), action.index(owner))
        self.assertLess(action.index(owner), action.index("AppendWorldEvent(ActionEvent"))
        receipt = (SOURCE / "Combat/OGCombatActionJournal.cpp").read_text()
        self.assertIn("!bRulerCommand && bLocalPlayerCommand", receipt)
        self.assertIn('TEXT("command_provenance"), TEXT("local_player_turn_contact")', receipt)
        self.assertNotIn("IsPlayerTurnAutoEnabled", action.split("AppendWorldEvent(ActionEvent", 1)[0])
