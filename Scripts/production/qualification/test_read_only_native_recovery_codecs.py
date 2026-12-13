"""Portable call-path checks for read-only native checkpoint codecs."""
from pathlib import Path
import unittest

ROOT = Path(__file__).resolve().parents[3] / "Source/OfflineGame"


class ReadOnlyNativeRecoveryCodecsTests(unittest.TestCase):
    def test_registered_codec_is_read_only_and_capture_stays_on_its_exact_transaction(self):
        contract = (ROOT / "Public/Combat/OGCombatRecoveryProvider.h").read_text()
        self.assertIn("const FOGTurnBattle&,const IOGWorldStore&", contract)
        self.assertIn("TFunction<bool(const IOGWorldStore&", contract)
        cpp = (ROOT / "Private/Runtime/OGGameCoreRecoveryProviders.cpp").read_text()
        capture = cpp.split("::CaptureCombatRecoveryProvider(", 1)[1].split("::RestoreCombatRecoveryProvider(", 1)[0]
        self.assertIn("SourceStore->TryGetActiveTransactionReadStamp(Before)", capture)
        self.assertIn("Factory.Capture(Battle,*SourceStore", capture)
        self.assertIn("WorldStore.Get()!=SourceStore", capture)
        self.assertIn("After!=Before", capture)

    def test_restore_cannot_publish_after_source_world_or_tick_changes(self):
        cpp = (ROOT / "Private/Runtime/OGGameCoreEncounterRecovery.cpp").read_text()
        load = cpp.split("::RestoreOwnedNativeEncounter(", 1)[1].split("::CompleteNativeWorldRecovery(", 1)[0]
        self.assertIn("TryGetCanonicalReadStamp(AdmissionStamp)", load)
        self.assertIn("AdmissionWorldTick=GetCanonicalWorldTick()", load)
        self.assertIn("Committed.WorldTick,AdmissionWorldTick,HealthChanged,Error", load)
        self.assertIn("WorldStore.Get()!=AdmissionStore", load)
        self.assertIn("PublicationStamp!=AdmissionStamp", load)
        self.assertIn("GetCanonicalWorldTick()!=AdmissionWorldTick", load)
        self.assertEqual(load.count("if (!SameAdmission())"), 2)
        self.assertLess(load.index("if (!SameAdmission())"), load.index("BindSourceCapabilities") if "BindSourceCapabilities" in load
                        else load.index("Bindings.SourceCapabilities"))
        self.assertLess(load.index("PublicationStamp!=AdmissionStamp"), load.index("OwnedLuminousTurnBattle=MoveTemp(Candidate)"))
        # Only the explicitly retained terminal interaction handoff may
        # settle its marker; callback decoding and running publication remain read-only.
        self.assertEqual(load.count("BeginTransaction("), 1)
        terminal = load.split('if (State==TEXT("completed") || State==TEXT("provider_required"))', 1)[1].split('if (State==TEXT("completed"))', 1)[0]
        self.assertLess(terminal.index("!SameAdmission()"), terminal.index("BeginTransaction("))
        self.assertIn("CurrentJson!=Json || CurrentRevision!=Revision", terminal)
        self.assertLess(terminal.index('Record->RemoveField(TEXT("interaction_handoff"))'), terminal.index("CommitTransaction(Error)"))
        self.assertIn("TryGetCanonicalReadStamp(AdmissionStamp)", terminal.split("CommitTransaction(Error)", 1)[1])
        running = load.split("RestoreCombatRecoveryProvider(", 1)[1]
        self.assertNotIn("BeginTransaction(", running)
