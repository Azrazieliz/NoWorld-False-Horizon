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

    def test_reentrant_authority_has_snapshot_and_start_fence(self):
        src=(RUNTIME/"OGSemanticAudioRuntime.cpp").read_text()
        verify=src.split("bool VerifyEventPaths(",1)[1].split("constexpr int32 MaxOwnedEvents",1)[0]
        self.assertIn("TSharedPtr<FOGDefinitionConsumerLease> Lease",verify)
        self.assertIn("bVerified && IsCurrent()",verify)
        play=src.split("::PlaySemanticEventWithEnvelope(",1)[1].split("::FinishPendingEvent(",1)[0]
        self.assertLess(play.index("const auto Def=*Found"),play.index("ValidateEventSource("))
        self.assertLess(play.index("StartingEvents.Add(EventName)"),play.index("ValidateEventSource("))
        self.assertLess(play.index("IsStartCurrent(EventName,Generation,Def)"),play.index("PendingEvents.Add("))
        finish=src.split("::FinishPendingEvent(",1)[1].split("::PlayResolvedEvent(",1)[0]
        self.assertLess(finish.index("ValidateEventSource("),finish.index("auto* Current=Definitions.Find"))
        resolved=src.split("::PlayResolvedEvent(",1)[1].split("::StopSemanticEvent(",1)[0]
        self.assertIn("ON_SCOPE_EXIT { if (!bPublished) StopActiveEvent(Event); }",resolved)
        self.assertLess(resolved.index("ActiveEvents.Add(MoveTemp(Event))"),resolved.index("bPublished=true"))
        self.assertIn("InterruptedStarts.Add(EventName)",src)

    def test_audio_retains_the_existing_source_until_its_consumers_are_dropped(self):
        src=(RUNTIME/"OGSemanticAudioRuntime.cpp").read_text()
        self.assertIn("EventSources.Add(EventName,MoveTemp(Source))",src)
        self.assertIn("OnCanonicalRuntimeReleasing.AddUObject(this,&ThisClass::DiscardVerifiedEventSources)",src)
        unreg=src.split("::UnregisterEventDefinition(",1)[1].split("::HasAuthoredSound",1)[0]
        self.assertLess(unreg.index("TSharedPtr<FOGDefinitionConsumerLease> RetainedSource"),unreg.index("EventSources.RemoveAndCopyValue(EventName,RetainedSource)"))
        self.assertLess(unreg.index("EventSources.RemoveAndCopyValue(EventName,RetainedSource)"),unreg.index("StopSemanticEvent("))
        self.assertNotIn("RetainedSource.Reset()",unreg)
        register=src.split("::RegisterDefinition(",1)[1].split("::RegisterVerifiedEventDefinition(",1)[0]
        self.assertLess(register.index("EventSources.RemoveAndCopyValue(EventName,RetainedSource)"),register.index("StopSemanticEvent("))
        self.assertLess(register.index("StopSemanticEvent("),register.index("Registration!=DefinitionGeneration"))
        score=(RUNTIME/"OGAdaptiveScoreComponent.cpp").read_text()
        self.assertIn("const auto Lease=ActiveScoreLease",score)
        self.assertIn("RegisterVerifiedEventDefinition(Event,Rule.Audio,Lease,Error)",score)
        clear=score.split("::ClearOwnedScore(",1)[1]
        self.assertLess(clear.index("UnregisterEventDefinition(Pair.Value)"),clear.index("RetiredLease.Reset()"))


if __name__ == "__main__":
    unittest.main()
