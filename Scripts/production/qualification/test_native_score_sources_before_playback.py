"""Portable call-path fixture for adaptive-score definition and audio ownership."""
from pathlib import Path
import unittest

SCORE = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Runtime/OGAdaptiveScoreComponent.cpp"


class NativeScoreSourcesBeforePlayback(unittest.TestCase):
    def test_exact_native_score_leased_before_loading_or_registering_event(self):
        src=SCORE.read_text().split("::RefreshScore(",1)[1]
        flow=("AcquireAssetConsumer(Published,Host,Error,true)", "Lease->ValidateAsset(ScorePath,Error)",
              "RequestAsyncLoad(ScorePath", "VerifyScoreAudioSources(", "Dispatcher->RegisterVerifiedEventDefinition(")
        order=[src.index(needle) for needle in flow]
        self.assertEqual(order,sorted(order))
        self.assertIn("FSoftObjectPath(Candidate)!=RequestedScorePath",src)
        self.assertIn("LastAttemptedScoreRevision!=DefinitionRevision",src)
        finish=src.split("::FinishScoreLoad(",1)[1].split("::RefreshLayer(",1)[0]
        self.assertLess(finish.index("Generation!=LoadGeneration"),finish.index("PendingScoreLease->ValidateAsset"))
        self.assertLess(finish.index("PendingScoreLease->ValidateAsset"),finish.index("VerifyScoreAudioSources("))
        self.assertLess(finish.index("VerifyScoreAudioSources("),finish.index("RegisterVerifiedEventDefinition("))

    def test_audio_consumers_cannot_borrow_raw_paths_outside_the_score_closure(self):
        src=SCORE.read_text()
        verify=src.split("bool VerifyScoreAudioSources(",1)[1].split("bool ReservedScoreTag",1)[0]
        for field in ("Definition.Sound.Get()", "Definition.SoftSound.ToSoftObjectPath()",
                      "Definition.Attenuation.Get()", "Definition.SoftAttenuation.ToSoftObjectPath()"):
            self.assertIn(field,verify)
        self.assertIn("Lease.ValidateAsset",verify)
        refresh=src.split("::RefreshScore(",1)[1].split("::HandleEventPlayed(",1)[0]
        self.assertIn("ActiveScoreLease->ValidateAsset",refresh)
        self.assertLess(refresh.index("ClearOwnedScore(); return;",refresh.index("ActiveScoreLease->ValidateAsset")),
                        refresh.index("RefreshLayer(Layer,Tags,bWorld)"))
        layer=src.split("::RefreshLayer(",1)[1]
        self.assertIn("ActiveScore->SelectLayer(Layer,Tags,bWorld)",layer)


if __name__ == "__main__":
    unittest.main()
