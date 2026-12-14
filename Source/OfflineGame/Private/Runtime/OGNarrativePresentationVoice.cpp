#include "Runtime/OGNarrativePresentation.h"

#include "Animation/OGSharedMotionControllerComponent.h"
#include "Characters/OGCharacterAppearanceComponent.h"
#include "Components/AudioComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "Runtime/OGCanonicalCharacterPresentation.h"
#include "Runtime/OGGate12RulerSessionSubsystem.h"
#include "Sound/SoundWave.h"

bool FOGNarrativeMediaCue::NeedsWaveform() const
{
    return bAutoAdvanceAfterVoice || !SpeechShapes.IsEmpty() || !SpeechExpressions.IsEmpty() ||
        !ListenerGaze.IsEmpty() || !DeliverySourceClip.IsNone();
}

bool FOGNarrativeMediaCue::ValidateTimedWave(const USoundWave* Wave,FString& Error) const
{
    if (!IsValid(Wave) || Wave->bLooping || (!Voice.Sound && Voice.SoftSound.IsNull()) ||
        (Voice.Sound && Voice.Sound.Get()!=Wave) ||
        (!Voice.SoftSound.IsNull() && Voice.SoftSound.ToSoftObjectPath().ToString()!=Wave->GetPathName()))
    { Error=TEXT("Speech timing requires the exact direct nonlooping recording."); return false; }
    const double Duration=Wave->GetDuration();
    const auto Within=[Duration](const auto& Track)
    { return !Track.Keys.IsEmpty() && Track.Keys.Last().SourceSeconds<=Duration; };
    if (!FMath::IsFinite(Duration) || Duration<=0 ||
        SpeechShapes.ContainsByPredicate([&](const auto& Track){return !Within(Track);}) ||
        SpeechExpressions.ContainsByPredicate([&](const auto& Track){return !Within(Track);}) ||
        (!ListenerGaze.IsEmpty() && ListenerGaze.Last().SourceSeconds>Duration))
    { Error=TEXT("The declared performance is outside the measured recording duration."); return false; }
    return true;
}

void UOGNativeNarrativePresenter::AttachVoiceObserver(FName Event,UAudioComponent* Component)
{
    if (!IsInGameThread() || bStoppingMedia || Event!=AudioEvent || !Audio.IsValid() ||
        !MediaDefinition || !MediaDefinition->Cues.IsValidIndex(MediaCueIndex)) return;
    if (VoiceInstance || !IsValid(Component) || !Component->IsRegistered() ||
        Component->GetOwner()!=Audio->GetOwner()) { bTimingInvalid=true; return; }
    FOGSemanticAudioTransport Transport;
    if (!Audio->ReadSemanticTransport(Event,Transport) || Transport.bPending || !Transport.Instance)
    { bTimingInvalid=true; return; }
    VoiceInstance=Transport.Instance;
    const auto& Cue=MediaDefinition->Cues[MediaCueIndex];
    USoundBase* PlayingSound=Component->Sound;
    auto* Wave=Cast<USoundWave>(PlayingSound);
    FString Error;
    if (!Cue.ValidateTimedWave(Wave,Error) || !MediaSource ||
        !MediaSource->ValidateAsset(FSoftObjectPath(Wave),Error))
    {
        // A mixer child, redirected recording or looping cue cannot certify
        // the time of a line. Audio remains available; never guess lips.
        bTimingInvalid=true; return;
    }
    VoicePlayer=Component; VerifiedWave=Wave; WaveDuration=Wave->GetDuration();
    Component->OnAudioPlaybackPercentNative.AddUObject(this,&ThisClass::ObserveVoicePercent);
}

void UOGNativeNarrativePresenter::ObserveVoicePercent(
    const UAudioComponent* Component,const USoundWave* Wave,float Percent)
{
    if (!IsInGameThread() || bStoppingMedia || bPaused || bBackground || bTimingInvalid ||
        !VoiceInstance || !IsValid(Component) || VoicePlayer.Get()!=Component) return;
    if (!IsValid(Wave) || Wave!=VerifiedWave.Get() || Component->Sound!=Wave ||
        Wave->GetDuration()!=WaveDuration || !FMath::IsFinite(Percent) || Percent<0 || Percent>1 ||
        WaveDuration*Percent<LastNativeSeconds)
    { bTimingInvalid=true; bSawWaveEnd=false; return; }
    LastNativeSeconds=WaveDuration*Percent;
    // A vanished component alone cannot distinguish completion from Stop(),
    // focus loss or revocation. No observed endpoint means manual advance.
    bSawWaveEnd=Percent==1.f;
}

USkeletalMeshComponent* UOGNativeNarrativePresenter::ObserveListener(const FOGNarrativeMediaCue& Cue) const
{
    auto* Listener=ViewerPawn.Get();
    auto* Speaker=SpeakerBody.Get();
    auto* PC=GetWorld()?GetWorld()->GetFirstPlayerController():nullptr;
    auto* Ruler=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
    if (!Listener || !Speaker || Speaker==Listener || !PC || !PC->IsLocalController() || PC->GetPawn()!=Listener ||
        !Listener->IsLocallyControlled() || Listener->IsHidden() || Listener->IsActorBeingDestroyed() ||
        !Ruler || !Ruler->IsBoundToStoredRuler() || Ruler->BoundRulerId!=BoundRuler ||
        !PC->LineOfSightTo(Speaker) || Cue.ListenerPartTag.IsNone() || Cue.ListenerSocket.IsNone()) return nullptr;
    const auto ListenerId=Ruler->SelectedManifestationId.IsValid()?Ruler->SelectedManifestationId:BoundRuler;
    if (ListenerId!=ObservedListener || (!Cue.DialogueId.IsValid() && !HasSpeakerBinding(Listener,ListenerId))) return nullptr;
    USkeletalMeshComponent* Selected=nullptr;
    TInlineComponentArray<USkeletalMeshComponent*> Meshes; Listener->GetComponents(Meshes);
    const auto* Appearance=Listener->FindComponentByClass<UOGCharacterAppearanceComponent>();
    const auto* Controller=Appearance?Appearance->GetMotionController():nullptr;
    for (auto* Mesh:Meshes)
    {
        if (!IsValid(Mesh) || !Mesh->IsRegistered() || Mesh->GetOwner()!=Listener ||
            Mesh->bHiddenInGame || !Mesh->GetVisibleFlag() || !Mesh->ComponentHasTag(Cue.ListenerPartTag) ||
            !Mesh->DoesSocketExist(Cue.ListenerSocket) || !Mesh->GetSocketLocation(Cue.ListenerSocket).IsFinite() ||
            (Appearance && (!Controller || !Controller->GetNativeParts().Contains(Mesh)))) continue;
        if (Selected) return nullptr;
        Selected=Mesh;
    }
    if (!Selected) return nullptr;
    FCollisionQueryParams Query(SCENE_QUERY_STAT(OGObservedDiscourseGaze),false,Speaker);
    FHitResult Hit;
    if (GetWorld()->LineTraceSingleByChannel(Hit,Speaker->GetActorLocation(),Selected->GetSocketLocation(Cue.ListenerSocket),
        ECC_Visibility,Query) && Hit.GetActor()!=Listener) return nullptr;
    return Selected;
}

void UOGNativeNarrativePresenter::StopDelivery()
{
    auto* Motion=Delivery.Get();
    const uint64 Previous=DeliveryGeneration;
    Delivery.Reset(); DeliveryGeneration=0;
    if (Motion && Motion->bObservedPerformanceClock && Motion->GetPlaybackGeneration()==Previous &&
        Motion->IsIndependentAppearanceBoundary()) Motion->StopAction();
}

bool UOGNativeNarrativePresenter::UpdateDelivery(UOGSharedMotionControllerComponent& Motion,
    const FOGNarrativeMediaCue& Cue,double Seconds)
{
    if (Cue.DeliverySourceClip.IsNone()) return true;
    if (Delivery.Get()!=&Motion || DeliveryGeneration!=Motion.GetPlaybackGeneration())
    {
        StopDelivery();
        if (!IsValid(&Motion)) return false;
        // Never interrupt an existing traversal, action, scene or encounter
        // for a delivery pose. Its native face can still consume this line.
        if (Motion.IsPlayingAction() || Motion.CombatScope.IsValid() || !Motion.IsIndependentAppearanceBoundary())
            return true;
        const FName Event=AudioEvent;
        if (!Motion.PlayResolvedAction(Cue.DeliveryAction,Cue.DeliveryContext,false,1,NAME_None,Cue.DeliverySourceClip,true))
            return false;
        if (!IsValid(&Motion)) return false;
        if (AudioEvent!=Event || !Motion.IsPlayingAction() || Motion.CurrentSourceClipId!=Cue.DeliverySourceClip ||
            Motion.CurrentAction!=Cue.DeliveryAction || !Motion.bPortablePresentation ||
            !Motion.IsIndependentAppearanceBoundary())
        {
            if (Motion.IsPlayingAction() && Motion.CurrentSourceClipId==Cue.DeliverySourceClip &&
                Motion.bPortablePresentation && Motion.IsIndependentAppearanceBoundary()) Motion.StopAction();
            return false;
        }
        Delivery=&Motion; DeliveryGeneration=Motion.GetPlaybackGeneration();
        Motion.bObservedPerformanceClock=true;
        if (!Motion.SetExternalPacing(0.f)) { StopDelivery(); return false; }
    }
    if (!Motion.bObservedPerformanceClock || !Motion.IsIndependentAppearanceBoundary() ||
        Motion.CurrentSourceClipId!=Cue.DeliverySourceClip || !FMath::IsFinite(Seconds) || Seconds<0 ||
        Seconds>MAX_flt || Motion.GetExternalPacing()!=0.f) return false;
    return Motion.RestorePlaybackPhase(static_cast<float>(Seconds)) &&
        Delivery.IsValid() && Motion.GetPlaybackGeneration()==DeliveryGeneration;
}
