"""Portable call-path evidence for package-owned asynchronous audio."""
from pathlib import Path
import unittest

RUNTIME = Path(__file__).resolve().parents[3] / "Source/OfflineGame/Private/Runtime"


class SemanticAudioNativeSourceHandoff(unittest.TestCase):
    def test_async_queue_and_completion_revalidate_exact_authority(self):
        src=(RUNTIME/"OGSemanticAudioRuntime.cpp").read_text()
        play=src.split("::PlaySemanticEvent(",1)[1].split("::FinishPendingEvent(",1)[0]
        finish=src.split("::FinishPendingEvent(",1)[1].split("::PlayResolvedEvent(",1)[0]
        self.assertLess(play.index("ValidateEventSource("),play.index("RequestAsyncLoad("))
        self.assertLess(finish.index("ValidateEventSource("),finish.index("ResolveExactAudioAsset("))
        self.assertLess(src.index("FSoftObjectPath(Loaded)==Soft.ToSoftObjectPath()"),src.index("::PlayResolvedEvent("))

    def test_audio_retains_the_existing_source_until_its_consumers_are_dropped(self):
        src=(RUNTIME/"OGSemanticAudioRuntime.cpp").read_text()
        self.assertIn("EventSources.Add(EventName,Source)",src)
        self.assertIn("OnCanonicalRuntimeReleasing.AddUObject(this,&ThisClass::DiscardVerifiedEventSources)",src)
        unreg=src.split("::UnregisterEventDefinition(",1)[1].split("::HasAuthoredSound",1)[0]
        self.assertLess(unreg.index("StopSemanticEvent("),unreg.index("EventSources.Remove("))
        score=(RUNTIME/"OGAdaptiveScoreComponent.cpp").read_text()
        self.assertIn("RegisterVerifiedEventDefinition(Event,Rule.Audio,ActiveScoreLease,Error)",score)


if __name__ == "__main__":
    unittest.main()
