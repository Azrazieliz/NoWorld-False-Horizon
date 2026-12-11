"""Portable checks of existing native recovery reader/writer parity."""
import base64
from pathlib import Path
import unittest

SOURCE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Runtime/OGGameCoreEncounterRecovery.cpp"


class RecoveryWriterParityTests(unittest.TestCase):
    def test_existing_base64_budget_boundary_is_checked_before_encoding(self):
        cpp = SOURCE.read_text()
        self.assertIn("4*((static_cast<int64>(Bytes.Num())+2)/3)", cpp)
        self.assertIn("EncodedLength>MaximumCharacters", cpp)
        raw_limit = 6 * 1024 * 1024
        wire_limit = 8 * 1024 * 1024
        for n in (raw_limit - 1, raw_limit, raw_limit + 1):
            self.assertEqual(len(base64.b64encode(bytes(n))), 4 * ((n + 2) // 3))
        self.assertLessEqual(len(base64.b64encode(bytes(raw_limit))), wire_limit)
        self.assertGreater(len(base64.b64encode(bytes(raw_limit + 1))), wire_limit)

    def test_physical_invariants_and_budgets_are_shared(self):
        cpp = SOURCE.read_text()
        write = cpp.split("::PersistNativeEncounter(", 1)[1].split("::CheckpointOwnedNativeEncounter(", 1)[0]
        read = cpp.split("::RestoreOwnedNativeEncounter(", 1)[1]
        self.assertIn("VerifyPhysicalRecoveryCheckpoint(Candidate,Physical,bRequiresSources,Error)", write)
        self.assertIn("VerifyPhysicalRecoveryCheckpoint(*Candidate,Physical,bRequiresSources,Error)", read)
        self.assertIn("MaximumRecoveryRuntimeCharacters", write)
        self.assertIn("MaximumRecoveryRuntimeCharacters", read)
        self.assertIn("MaximumRecoveryRankCharacters", write)
        self.assertIn("MaximumRecoveryRankCharacters", read)
        self.assertIn("MaximumRecoveryPhysicalCharacters", write)
        self.assertIn("MaximumRecoveryPhysicalCharacters", read)
        self.assertLess(write.index("VerifyPhysicalRecoveryCheckpoint("), write.index("UpsertEntity("))
        proof = cpp.split("bool VerifyPhysicalRecoveryCheckpoint(", 1)[1].split("bool ReadCanonicalEncounterOpening(", 1)[0]
        for exact in ("Bodies.Contains(Body.UnitId)", "Body.Transform.GetRotation().IsNormalized()",
                      "Body.Velocity.ContainsNaN()", "bRequiresSources && Body.SourceActorClassPath.IsEmpty()", "PhysicalCasts.Contains(Cast.CastId)",
                      "CastIds.Contains(Cast.CastId)", "PhysicalCasts.Num()!=CastIds.Num()"):
            self.assertIn(exact, proof)
