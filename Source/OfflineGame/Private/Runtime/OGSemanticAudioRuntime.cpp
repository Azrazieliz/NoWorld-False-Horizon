#include "Runtime/OGSemanticAudioRuntime.h"

#include "Components/AudioComponent.h"
#include "Components/ForceFeedbackComponent.h"
#include "Content/OGDefinitionLibrary.h"
#include "Engine/AssetManager.h"
#include "Engine/StreamableManager.h"
#include "Engine/World.h"
#include "Engine/GameInstance.h"
#include "GameFramework/ForceFeedbackEffect.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "Kismet/GameplayStatics.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "UObject/Package.h"
#include "Sound/SoundAttenuation.h"
#include "Sound/SoundBase.h"
#include "Sound/SoundWave.h"
#include "Sound/SoundClass.h"
#include "Sound/SoundMix.h"

namespace
{
    template<typename T>
    T* ResolveExactAudioAsset(T* Hard,const TSoftObjectPtr<T>& Soft)
    {
        if (Hard) return Hard;
        auto* Loaded=Soft.Get();
        return Loaded && FSoftObjectPath(Loaded)==Soft.ToSoftObjectPath()?Loaded:nullptr;
    }

    bool VerifyEventPaths(const FOGSemanticAudioEventDefinition& Definition,const FOGDefinitionConsumerLease* Lease,
        FOGOptionalPackageHost* Host,FString& Error)
    {
        const auto Verify=[&](const UObject* Loaded,const FSoftObjectPath& Path)
        {
            // An already-created local transient sound has no installed file
            // to borrow. Ordinary package paths always need explicit proof.
            if (Loaded && Loaded->GetOutermost()==GetTransientPackage()) return true;
            if (Path.IsNull()) return true;
            if (Lease) return Lease->ValidateAsset(Path,Error);
            return FOGDefinitionConsumerLease::ForBase(Host,Path,Error).IsValid();
        };
        return Verify(Definition.Sound.Get(),Definition.Sound?FSoftObjectPath(Definition.Sound.Get()):Definition.SoftSound.ToSoftObjectPath()) &&
            Verify(Definition.Attenuation.Get(),Definition.Attenuation?FSoftObjectPath(Definition.Attenuation.Get()):Definition.SoftAttenuation.ToSoftObjectPath()) &&
            Verify(Definition.Haptic.Get(),Definition.Haptic?FSoftObjectPath(Definition.Haptic.Get()):Definition.SoftHaptic.ToSoftObjectPath());
    }

    constexpr int32 MaxOwnedEvents = 32;
    float SafeUnit(float Value)
    {
        return FMath::IsFinite(Value) ? FMath::Clamp(Value, 0.0f, 1.0f) : 0.0f;
    }
    bool SameCaption(const FOGSemanticCaptionProjection& A, const FOGSemanticCaptionProjection& B)
    {
        return A.bVisible == B.bVisible && A.EventName == B.EventName
            && A.Text.EqualTo(B.Text) && A.Speaker.EqualTo(B.Speaker)
            && A.bClosedCaption == B.bClosedCaption && A.Presentation == B.Presentation
            && A.Readability == B.Readability;
    }
}

UOGSemanticAudioRuntime::UOGSemanticAudioRuntime()
{
    PrimaryComponentTick.bCanEverTick = true;
    PrimaryComponentTick.bStartWithTickEnabled = false;
    PrimaryComponentTick.TickInterval = 0.05f;
}

bool UOGSemanticAudioRuntime::IsLocalPresentation() const
{
    if (!GetWorld() || GetWorld()->GetNetMode() == NM_DedicatedServer) return false;
    const APawn* Pawn = Cast<APawn>(GetOwner());
    return !Pawn || Pawn->IsLocallyControlled();
}

void UOGSemanticAudioRuntime::ConfigureRoutes(
    USoundClass* Music, USoundClass* Voice, USoundClass* Sfx, USoundClass* Ambience,
    bool bRoutesIncludeProfileGain, bool bMasterHandledExternally)
{
    // A class override is captured when Play starts. Stop only our instances
    // before replacing the route; never modify an authored sound's class.
    if (MusicRoute != Music || VoiceRoute != Voice || SfxRoute != Sfx || AmbienceRoute != Ambience)
        CancelOwnedPresentation();
    MusicRoute = Music;
    VoiceRoute = Voice;
    SfxRoute = Sfx;
    AmbienceRoute = Ambience;
    bExternalRouteGain = bRoutesIncludeProfileGain;
    bExternalMasterGain = bMasterHandledExternally;
    UpdateActiveGains();
}

void UOGSemanticAudioRuntime::ApplyProfile(const FOGPlayerProfileSettings& Profile)
{
    AppliedProfile = Profile; // a projection of the canonical profile service, no second store
    ApplyDynamicRangeMix();
    UpdateActiveGains();
    UpdateCaption();
}

void UOGSemanticAudioRuntime::ConfigureDynamicRangeMixes(USoundMix* Full, USoundMix* Night, USoundMix* Compressed)
{
    ReleaseDynamicRangeMixOwnership();
    FullMix = Full;
    NightMix = Night;
    CompressedMix = Compressed;
    bOwnDynamicRangeMix = true;
    ApplyDynamicRangeMix();
    UpdateActiveGains();
}

void UOGSemanticAudioRuntime::ReleaseDynamicRangeMixOwnership()
{
    if (OwnedActiveMix && GetWorld())
        UGameplayStatics::PopSoundMixModifier(this, OwnedActiveMix);
    OwnedActiveMix = nullptr;
    bOwnDynamicRangeMix = false;
    FullMix = nullptr;
    NightMix = nullptr;
    CompressedMix = nullptr;
    UpdateActiveGains();
}

void UOGSemanticAudioRuntime::ApplyDynamicRangeMix()
{
    if (!bOwnDynamicRangeMix || !GetWorld()) return;
    USoundMix* Desired = AppliedProfile.DynamicRangeProfile == FName(TEXT("night")) ? NightMix.Get()
        : AppliedProfile.DynamicRangeProfile == FName(TEXT("compressed")) ? CompressedMix.Get() : FullMix.Get();
    if (Desired == OwnedActiveMix) return;
    if (OwnedActiveMix) UGameplayStatics::PopSoundMixModifier(this, OwnedActiveMix);
    OwnedActiveMix = Desired;
    if (Desired) UGameplayStatics::PushSoundMixModifier(this, Desired);
}

USoundClass* UOGSemanticAudioRuntime::GetRoute(EOGSemanticAudioCategory Category) const
{
    switch (Category)
    {
    case EOGSemanticAudioCategory::Music: return MusicRoute;
    case EOGSemanticAudioCategory::Voice: return VoiceRoute;
    case EOGSemanticAudioCategory::Ambience: return AmbienceRoute;
    default: return SfxRoute;
    }
}

float UOGSemanticAudioRuntime::GetDynamicFallbackGain(EOGSemanticAudioCategory Category) const
{
    // This is a category-balance fallback, not fabricated compressor processing.
    if (OwnedActiveMix || Category == EOGSemanticAudioCategory::Voice) return 1.0f;
    if (AppliedProfile.DynamicRangeProfile == FName(TEXT("night")))
    {
        if (Category == EOGSemanticAudioCategory::Music) return 0.86f;
        if (Category == EOGSemanticAudioCategory::Ambience) return 0.76f;
        return 0.68f;
    }
    if (AppliedProfile.DynamicRangeProfile == FName(TEXT("compressed")))
    {
        if (Category == EOGSemanticAudioCategory::Music) return 0.92f;
        if (Category == EOGSemanticAudioCategory::Ambience) return 0.88f;
        return 0.82f;
    }
    return 1.0f;
}

float UOGSemanticAudioRuntime::GetEventGain(const FOGSemanticAudioEventDefinition& Definition) const
{
    float Gain = SafeUnit(Definition.Gain);
    if (!bExternalMasterGain) Gain *= SafeUnit(AppliedProfile.MasterVolume);
    if (!bExternalRouteGain || !GetRoute(Definition.Category))
    {
        float CategoryGain = AppliedProfile.SfxVolume;
        switch (Definition.Category)
        {
        case EOGSemanticAudioCategory::Music: CategoryGain = AppliedProfile.MusicVolume; break;
        case EOGSemanticAudioCategory::Voice: CategoryGain = AppliedProfile.VoiceVolume; break;
        case EOGSemanticAudioCategory::Ambience: CategoryGain = AppliedProfile.AmbienceVolume; break;
        default: break;
        }
        Gain *= SafeUnit(CategoryGain) * GetDynamicFallbackGain(Definition.Category);
    }
    return Gain;
}

void UOGSemanticAudioRuntime::RegisterEventDefinition(FName EventName, const FOGSemanticAudioEventDefinition& Definition)
{
    RegisterDefinition(EventName,Definition,{});
}

bool UOGSemanticAudioRuntime::RegisterDefinition(FName EventName,FOGSemanticAudioEventDefinition Clean,
    TSharedPtr<FOGDefinitionConsumerLease> Source)
{
    if (EventName.IsNone() || bCancellingPresentation || bDiscardingSources || bEndingPresentation) return false;
    const uint64 Registration=++DefinitionGeneration;
    TSharedPtr<FOGDefinitionConsumerLease> RetainedSource;
    EventSources.RemoveAndCopyValue(EventName,RetainedSource);
    Definitions.Remove(EventName); LastPlayedAt.Remove(EventName);
    StopSemanticEvent(EventName);
    if (Registration!=DefinitionGeneration || bCancellingPresentation || bDiscardingSources || bEndingPresentation)
        return false;
    Clean.Gain = SafeUnit(Clean.Gain);
    Clean.HapticGain = SafeUnit(Clean.HapticGain);
    Clean.CooldownSeconds = FMath::IsFinite(Clean.CooldownSeconds) ? FMath::Max(0.0f, Clean.CooldownSeconds) : 0.0f;
    Clean.Captions.RemoveAll([](const FOGSemanticCaptionCue& Cue)
    {
        return Cue.Text.IsEmpty() || !FMath::IsFinite(Cue.StartSeconds)
            || !FMath::IsFinite(Cue.DurationSeconds) || Cue.StartSeconds < 0.0f || Cue.DurationSeconds <= 0.0f;
    });
    Clean.Captions.Sort([](const FOGSemanticCaptionCue& A, const FOGSemanticCaptionCue& B)
    {
        return A.StartSeconds < B.StartSeconds;
    });
    Definitions.Add(EventName, MoveTemp(Clean));
    if (Source) EventSources.Add(EventName,MoveTemp(Source));
    return true;
}

bool UOGSemanticAudioRuntime::RegisterVerifiedEventDefinition(FName EventName,
    const FOGSemanticAudioEventDefinition& Definition,const TSharedPtr<FOGDefinitionConsumerLease>& Source,FString& Error)
{
    if (EventName.IsNone() || !Source || !VerifyEventPaths(Definition,Source.Get(),nullptr,Error)) return false;
    if (RegisterDefinition(EventName,Definition,Source)) return true;
    Error=TEXT("The semantic audio source changed during registration."); return false;
}

bool UOGSemanticAudioRuntime::ValidateEventSource(FName EventName,const FOGSemanticAudioEventDefinition& Definition) const
{
    FString Error;
    const auto* Source=EventSources.Find(EventName);
    auto* Host=PackageCore.IsValid()?PackageCore->GetOptionalPackageHost():nullptr;
    return VerifyEventPaths(Definition,Source?Source->Get():nullptr,Host,Error);
}

void UOGSemanticAudioRuntime::DiscardVerifiedEventSources()
{
    if (bDiscardingSources) return;
    TGuardValue<bool> Discarding(bDiscardingSources,true);
    ++DefinitionGeneration;
    TArray<FName> Names;
    EventSources.GetKeys(Names);
    for (FName Name:Names) UnregisterEventDefinition(Name);
}

void UOGSemanticAudioRuntime::UnregisterEventDefinition(FName EventName)
{
    ++DefinitionGeneration;
    TSharedPtr<FOGDefinitionConsumerLease> RetainedSource;
    EventSources.RemoveAndCopyValue(EventName,RetainedSource);
    Definitions.Remove(EventName);
    LastPlayedAt.Remove(EventName);
    StopSemanticEvent(EventName);
}

bool UOGSemanticAudioRuntime::HasAuthoredSound(FName EventName) const
{
    const auto* Def = Definitions.Find(EventName);
    return Def && (Def->Sound || !Def->SoftSound.IsNull());
}

bool UOGSemanticAudioRuntime::HasAuthoredCaptions(FName EventName) const
{
    const auto* Def = Definitions.Find(EventName);
    return Def && !Def->Captions.IsEmpty();
}

FOGSemanticAudioPlaybackProjection UOGSemanticAudioRuntime::GetPlaybackProjection(FName EventName) const
{
    FOGSemanticAudioPlaybackProjection Result;
    if (const auto* Definition = Definitions.Find(EventName))
    {
        Result.bRegistered = true;
        Result.Category = Definition->Category;
        Result.Route = GetRoute(Definition->Category);
        Result.EventGain = GetEventGain(*Definition);
    }
    return Result;
}

FOGSemanticAudioOwnershipProjection UOGSemanticAudioRuntime::GetOwnershipProjection() const
{
    FOGSemanticAudioOwnershipProjection Result;
    Result.ActiveEvents = ActiveEvents.Num();
    Result.PendingEvents = PendingEvents.Num();
    Result.AudioComponents = OwnedAudio.Num();
    Result.FeedbackComponents = OwnedFeedback.Num();
    Result.bOwnsDynamicRange = bOwnDynamicRangeMix;
    Result.ActiveMix = OwnedActiveMix;
    return Result;
}

bool UOGSemanticAudioRuntime::PlaySemanticEvent(FName EventName, FVector Location)
{
    return PlaySemanticEventWithEnvelope(EventName,Location,1.f);
}

bool UOGSemanticAudioRuntime::PlaySemanticEventWithEnvelope(FName EventName,FVector Location,float InitialEnvelopeGain)
{
    if (bCancellingPresentation || bDiscardingSources || bEndingPresentation ||
        !FMath::IsFinite(InitialEnvelopeGain) || InitialEnvelopeGain<0.f || InitialEnvelopeGain>1.f) return false;
    const auto* Def = Definitions.Find(EventName);
    if (!Def || !IsLocalPresentation() || (Def->bWorldOnly && !bWorldActive) || Location.ContainsNaN()) return false;
    const double Now = GetWorld()->GetTimeSeconds();
    if (const double* Last = LastPlayedAt.Find(EventName))
        if (Now - *Last < Def->CooldownSeconds) return false;
    if (PendingEvents.ContainsByPredicate([EventName](const FPendingEvent& P) { return P.Name == EventName; }))
        return false;

    if (!ValidateEventSource(EventName,*Def)) return false;

    TArray<FSoftObjectPath> Paths;
    if (!Def->Sound && !Def->SoftSound.IsNull() && !Def->SoftSound.IsValid()) Paths.AddUnique(Def->SoftSound.ToSoftObjectPath());
    if (!Def->Attenuation && !Def->SoftAttenuation.IsNull() && !Def->SoftAttenuation.IsValid()) Paths.AddUnique(Def->SoftAttenuation.ToSoftObjectPath());
    if (AppliedProfile.bHapticsEnabled && !Def->Haptic && !Def->SoftHaptic.IsNull() && !Def->SoftHaptic.IsValid())
        Paths.AddUnique(Def->SoftHaptic.ToSoftObjectPath());
    if (!Paths.IsEmpty())
    {
        if (PendingEvents.Num() >= MaxOwnedEvents) return false;
        const uint64 Token = NextSequence++;
        FPendingEvent Pending;
        Pending.Name = EventName;
        Pending.Location = Location;
        Pending.Token = Token;
        Pending.InitialEnvelopeGain = InitialEnvelopeGain;
        // Start stalled so the ownership record exists even for an immediate completion.
        Pending.Handle = UAssetManager::GetStreamableManager().RequestAsyncLoad(
            Paths, FStreamableDelegate::CreateUObject(this, &UOGSemanticAudioRuntime::FinishPendingEvent, Token),
            FStreamableManager::DefaultAsyncLoadPriority, false, true);
        if (!Pending.Handle) return false;
        const auto Started=Pending.Handle;
        PendingEvents.Add(MoveTemp(Pending));
        Started->StartStalledHandle();
        return true;
    }
    return PlayResolvedEvent(EventName, *Def, Location, InitialEnvelopeGain);
}

void UOGSemanticAudioRuntime::FinishPendingEvent(uint64 Token)
{
    const int32 Index = PendingEvents.IndexOfByPredicate([Token](const FPendingEvent& P) { return P.Token == Token; });
    if (Index == INDEX_NONE) return;
    if (PendingEvents[Index].bPaused) { PendingEvents[Index].bReady=true; return; }
    FPendingEvent Pending = MoveTemp(PendingEvents[Index]);
    PendingEvents.RemoveAt(Index);
    auto* Def = Definitions.Find(Pending.Name);
    if (!Def || bCancellingPresentation || bDiscardingSources || bEndingPresentation ||
        !IsLocalPresentation() || (Def->bWorldOnly && !bWorldActive)) return;
    if (!ValidateEventSource(Pending.Name,*Def)) return;
    // Hold resolved assets through reflected definition references after releasing the handle.
    if (!Def->Sound) Def->Sound = ResolveExactAudioAsset(Def->Sound.Get(),Def->SoftSound);
    if (!Def->Attenuation) Def->Attenuation = ResolveExactAudioAsset(Def->Attenuation.Get(),Def->SoftAttenuation);
    if (!Def->Haptic) Def->Haptic = ResolveExactAudioAsset(Def->Haptic.Get(),Def->SoftHaptic);
    PlayResolvedEvent(Pending.Name, *Def, Pending.Location, Pending.InitialEnvelopeGain);
}

bool UOGSemanticAudioRuntime::PlayResolvedEvent(FName EventName,
    const FOGSemanticAudioEventDefinition& Definition, const FVector& Location,float InitialEnvelopeGain)
{
    if (ActiveEvents.Num() >= MaxOwnedEvents || !GetWorld()) return false;
    USoundBase* Sound = ResolveExactAudioAsset(Definition.Sound.Get(),Definition.SoftSound);
    USoundAttenuation* Attenuation = ResolveExactAudioAsset(Definition.Attenuation.Get(),Definition.SoftAttenuation);
    UForceFeedbackEffect* Haptic = ResolveExactAudioAsset(Definition.Haptic.Get(),Definition.SoftHaptic);
    FActiveEvent Event;
    Event.Name = EventName;
    Event.Definition = Definition;
    Event.StartedAt = GetWorld()->GetTimeSeconds();
    Event.Sequence = NextSequence++;
    Event.EnvelopeFrom = Event.EnvelopeTo = InitialEnvelopeGain;
    Event.EnvelopeStartedAt = Event.MixStartedAt = Event.StartedAt;

    // A spatial event must have authored attenuation to avoid an unbounded loud source.
    if (Sound && (!Definition.bSpatial || Attenuation))
    {
        UAudioComponent* Audio = NewObject<UAudioComponent>(GetOwner() ? GetOwner() : static_cast<UObject*>(this));
        Audio->bAutoActivate = false;
        Audio->bAutoDestroy = false;
        Audio->bStopWhenOwnerDestroyed = true;
        Audio->bIsUISound = Definition.bUiEvent;
        Audio->bAllowSpatialization = Definition.bSpatial;
        Audio->bSuppressSubtitles = !Definition.Captions.IsEmpty();
        // Verified UE 5.8 API: set the per-component override before registration/play.
        Audio->SoundClassOverride = GetRoute(Definition.Category);
        Audio->SetSound(Sound);
        Audio->OnAudioPlaybackPercentNative.AddUObject(this,&ThisClass::ObserveNativeSourceTime);
        if (Definition.bSpatial) Audio->SetAttenuationSettings(Attenuation);
        else
        {
            FSoundAttenuationSettings TwoDimensional;
            TwoDimensional.bAttenuate = false;
            TwoDimensional.bSpatialize = false;
            TwoDimensional.bAttenuateWithLPF = false;
            Audio->SetAttenuationOverrides(TwoDimensional);
        }
        Audio->SetVolumeMultiplier(GetInstanceGain(Event));
        Audio->RegisterComponentWithWorld(GetWorld());
        Audio->SetWorldLocation(Location);
        for (const auto& Pair : EnvironmentParameters) Audio->SetFloatParameter(Pair.Key, Pair.Value);
        OwnedAudio.Add(Audio);
        Event.Audio = Audio;
        Audio->Play();
        Event.bSoundStarted = Audio->IsPlaying();
        if (!Event.bSoundStarted)
        {
            Audio->DestroyComponent();
            OwnedAudio.Remove(Audio);
            Event.Audio.Reset();
        }
    }

    const APawn* Pawn = Cast<APawn>(GetOwner());
    if (Haptic && Pawn && Pawn->IsLocallyControlled() && AppliedProfile.bHapticsEnabled
        && SafeUnit(AppliedProfile.HapticsIntensity) > 0.0f && Definition.HapticGain > 0.0f)
    {
        UForceFeedbackComponent* Feedback = NewObject<UForceFeedbackComponent>(GetOwner());
        Feedback->bAutoActivate = false;
        Feedback->bAutoDestroy = false;
        Feedback->bStopWhenOwnerDestroyed = true;
        Feedback->SetForceFeedbackEffect(Haptic);
        Feedback->SetIntensityMultiplier(SafeUnit(AppliedProfile.HapticsIntensity) * Definition.HapticGain);
        if (GetOwner()->GetRootComponent()) Feedback->SetupAttachment(GetOwner()->GetRootComponent());
        Feedback->RegisterComponentWithWorld(GetWorld());
        OwnedFeedback.Add(Feedback);
        Event.Feedback = Feedback;
        Feedback->Play();
    }

    const bool bCaption = !Definition.Captions.IsEmpty() && (Event.bSoundStarted || Definition.bAllowCaptionWithoutSound);
    if (!Event.bSoundStarted && !Event.Feedback.IsValid() && !bCaption) return false;
    LastPlayedAt.Add(EventName, Event.StartedAt);
    const TWeakObjectPtr<UAudioComponent> PlayedAudio = Event.Audio;
    const uint64 Sequence=Event.Sequence;
    ActiveEvents.Add(MoveTemp(Event));
    SetComponentTickEnabled(true);
    UpdateCaption();
    const auto StillActive=[&](const FActiveEvent& Instance){return Instance.Sequence==Sequence;};
    if (ActiveEvents.ContainsByPredicate(StillActive))
        OnSemanticEventPlayed.Broadcast(EventName, PlayedAudio.Get());
    return true;
}

void UOGSemanticAudioRuntime::StopActiveEvent(FActiveEvent& Event)
{
    if (UAudioComponent* Audio = Event.Audio.Get())
    {
        const auto Instance=Event.Audio;
        OwnedAudio.Remove(Audio);
        Audio->OnAudioPlaybackPercentNative.RemoveAll(this);
        Audio->Stop();
        if (auto* Remaining=Instance.Get()) Remaining->DestroyComponent();
    }
    if (UForceFeedbackComponent* Feedback = Event.Feedback.Get())
    {
        const auto Instance=Event.Feedback;
        OwnedFeedback.Remove(Feedback);
        Feedback->Stop();
        if (auto* Remaining=Instance.Get()) Remaining->DestroyComponent();
    }
    Event.Audio.Reset();
    Event.Feedback.Reset();
}

double UOGSemanticAudioRuntime::EventClock(const FActiveEvent& Event) const
{
    const double Now=Event.bPaused?Event.PausedAt:(GetWorld()?GetWorld()->GetTimeSeconds():Event.StartedAt);
    return FMath::Max(Event.StartedAt,Now-Event.PausedSeconds);
}

void UOGSemanticAudioRuntime::ObserveNativeSourceTime(const UAudioComponent* Component,
    const USoundWave* Wave,float Percent)
{
    if (!IsInGameThread() || !Component || !Wave || !FMath::IsFinite(Percent) || Percent<0 || Percent>1) return;
    for (auto& Event:ActiveEvents)
    {
        // A SoundCue can mix multiple waveforms; one child's percent is not the
        // cue's transport. Only the exact directly playing waveform is usable.
        if (Event.Audio.Get()!=Component || Event.bPaused || Component->Sound!=Wave) continue;
        const double Duration=Wave->GetDuration();
        if (!FMath::IsFinite(Duration) || Duration<=0) return;
        Event.NativeSourceSeconds=Duration*Percent;
        Event.bHasNativeSourceTime=true;
        return;
    }
}

bool UOGSemanticAudioRuntime::PauseSemanticEvent(FName Name,bool Paused)
{
    bool Found=false;
    TArray<uint64> Ready;
    for (auto& Pending:PendingEvents) if (Pending.Name==Name)
    {
        Found=true; Pending.bPaused=Paused;
        if (!Paused && Pending.bReady) Ready.Add(Pending.Token);
    }
    const double Now=GetWorld()?GetWorld()->GetTimeSeconds():0;
    for (auto& Event:ActiveEvents) if (Event.Name==Name)
    {
        Found=true;
        if (Event.bPaused==Paused) continue;
        if (Paused) Event.PausedAt=Now;
        else Event.PausedSeconds+=FMath::Max(0.,Now-Event.PausedAt);
        Event.bPaused=Paused;
        if (auto* Audio=Event.Audio.Get()) Audio->SetPaused(Paused);
        // A one-shot haptic has no source-faithful seek. Stop it on interruption;
        // resuming sound must not replay an old contact vibration.
        if (Paused) if (auto* Feedback=Event.Feedback.Get()) Feedback->Stop();
    }
    for (const uint64 Token:Ready) FinishPendingEvent(Token);
    UpdateCaption();
    return Found;
}

bool UOGSemanticAudioRuntime::ReadSemanticTransport(FName Name,FOGSemanticAudioTransport& Out) const
{
    Out={};
    for (const auto& Pending:PendingEvents) if (Pending.Name==Name)
    { Out.bPending=true; Out.bPaused=Pending.bPaused; Out.Instance=Pending.Token; return true; }
    const FActiveEvent* Latest=nullptr;
    for (const auto& Event:ActiveEvents) if (Event.Name==Name && (!Latest || Event.Sequence>Latest->Sequence)) Latest=&Event;
    if (!Latest) return false;
    Out.Instance=Latest->Sequence; Out.bPaused=Latest->bPaused;
    Out.PresentationSeconds=EventClock(*Latest)-Latest->StartedAt;
    Out.bHasNativeSourceTime=Latest->bHasNativeSourceTime;
    Out.NativeSourceSeconds=Latest->NativeSourceSeconds;
    if (const auto* Audio=Latest->Audio.Get()) Out.bPlaying=Audio->IsPlaying()&&!Out.bPaused;
    return true;
}

void UOGSemanticAudioRuntime::StopSemanticEvent(FName EventName)
{
    // Detach ownership before native stops can invoke user callbacks.
    TArray<FPendingEvent> Abandoned;
    TArray<FActiveEvent> Retired;
    for (int32 I = PendingEvents.Num() - 1; I >= 0; --I)
    {
        if (PendingEvents[I].Name != EventName) continue;
        Abandoned.Add(MoveTemp(PendingEvents[I]));
        PendingEvents.RemoveAt(I);
    }
    for (int32 I = ActiveEvents.Num() - 1; I >= 0; --I)
    {
        if (ActiveEvents[I].Name != EventName) continue;
        Retired.Add(MoveTemp(ActiveEvents[I]));
        ActiveEvents.RemoveAt(I);
    }
    for (auto& Pending:Abandoned) if (Pending.Handle) Pending.Handle->CancelHandle();
    for (auto& Event:Retired) StopActiveEvent(Event);
    UpdateCaption();
    SetComponentTickEnabled(!ActiveEvents.IsEmpty());
}

float UOGSemanticAudioRuntime::GetEnvelopeGain(const FActiveEvent& Event) const
{
    const double Now = EventClock(Event);
    const float Alpha = Event.EnvelopeSeconds > 0.f
        ? static_cast<float>(FMath::Clamp((Now - Event.EnvelopeStartedAt) / Event.EnvelopeSeconds, 0.0, 1.0)) : 1.f;
    return FMath::Lerp(Event.EnvelopeFrom, Event.EnvelopeTo, Alpha);
}

float UOGSemanticAudioRuntime::GetMixGain(const FActiveEvent& Event) const
{
    const double Now=EventClock(Event);
    const float Alpha=Event.MixSeconds>0.f?
        static_cast<float>(FMath::Clamp((Now-Event.MixStartedAt)/Event.MixSeconds,0.0,1.0)):1.f;
    return FMath::Lerp(Event.MixFrom,Event.MixTo,Alpha);
}

float UOGSemanticAudioRuntime::GetInstanceGain(const FActiveEvent& Event) const
{
    return GetEventGain(Event.Definition)*GetEnvelopeGain(Event)*GetMixGain(Event);
}

bool UOGSemanticAudioRuntime::IsCategoryPlaying(EOGSemanticAudioCategory Category) const
{
    for (const auto& Event:ActiveEvents)
        if (Event.Definition.Category==Category)
            if (const UAudioComponent* Component=Event.Audio.Get())
            {
                const EAudioComponentPlayState State=Component->GetPlayState();
                if (State==EAudioComponentPlayState::Playing || State==EAudioComponentPlayState::FadingIn ||
                    State==EAudioComponentPlayState::FadingOut) return true;
            }
    return false;
}

bool UOGSemanticAudioRuntime::IsSemanticEventActiveOrPending(FName EventName) const
{
    return ActiveEvents.ContainsByPredicate([EventName](const FActiveEvent& E) { return E.Name == EventName; }) ||
        PendingEvents.ContainsByPredicate([EventName](const FPendingEvent& E) { return E.Name == EventName; });
}

bool UOGSemanticAudioRuntime::IsSemanticSoundActiveOrPending(FName EventName) const
{
    return ActiveEvents.ContainsByPredicate([EventName](const FActiveEvent& Event)
    {
        const auto* Component=Event.Audio.Get();
        return Event.Name==EventName && Component && Component->GetPlayState()!=EAudioComponentPlayState::Stopped;
    }) || PendingEvents.ContainsByPredicate([EventName](const FPendingEvent& Event){return Event.Name==EventName;});
}

bool UOGSemanticAudioRuntime::TransitionSemanticEvent(FName EventName, float TargetGain,
    float Seconds, bool bStopWhenSilent)
{
    if (!FMath::IsFinite(TargetGain) || TargetGain < 0.f || TargetGain > 1.f ||
        !FMath::IsFinite(Seconds) || Seconds < 0.f || !GetWorld()) return false;
    // A pending old score must be cancelled before its delayed load can play.
    if (bStopWhenSilent && TargetGain == 0.f)
    {
        for (int32 I = PendingEvents.Num() - 1; I >= 0; --I)
        {
            if (PendingEvents[I].Name != EventName) continue;
            auto Handle = PendingEvents[I].Handle;
            PendingEvents.RemoveAt(I);
            if (Handle) Handle->CancelHandle();
        }
    }
    bool bFound = false;
    for (FActiveEvent& Event : ActiveEvents)
    {
        if (Event.Name != EventName) continue;
        bFound = true;
        Event.EnvelopeFrom = GetEnvelopeGain(Event);
        Event.EnvelopeTo = TargetGain;
        Event.EnvelopeStartedAt = EventClock(Event);
        Event.EnvelopeSeconds = Seconds;
        Event.bStopAtEnvelopeEnd = bStopWhenSilent && TargetGain == 0.f;
        if (UAudioComponent* Audio = Event.Audio.Get())
            Audio->SetVolumeMultiplier(GetInstanceGain(Event));
    }
    if (bFound) SetComponentTickEnabled(true);
    return bFound;
}

bool UOGSemanticAudioRuntime::TransitionSemanticMix(FName EventName,float TargetGain,float Seconds)
{
    if (!GetWorld() || !FMath::IsFinite(TargetGain) || TargetGain<0.f || TargetGain>1.f ||
        !FMath::IsFinite(Seconds) || Seconds<0.f) return false;
    bool Found=false;
    for (auto& Event:ActiveEvents)
    {
        if (Event.Name!=EventName) continue;
        Found=true;
        // Repeated context observations must not restart a still-running fade.
        if (Event.MixTo==TargetGain) continue;
        Event.MixFrom=GetMixGain(Event); Event.MixTo=TargetGain;
        Event.MixStartedAt=EventClock(Event); Event.MixSeconds=Seconds;
        if (UAudioComponent* Component=Event.Audio.Get()) Component->SetVolumeMultiplier(GetInstanceGain(Event));
    }
    if (Found) SetComponentTickEnabled(true);
    return Found;
}

void UOGSemanticAudioRuntime::CancelOwnedPresentation()
{
    if (bCancellingPresentation) return;
    TGuardValue<bool> CancelGuard(bCancellingPresentation,true);
    ++DefinitionGeneration;
    TArray<FPendingEvent> Cancelled = MoveTemp(PendingEvents);
    PendingEvents.Reset();
    TArray<FActiveEvent> Retired=MoveTemp(ActiveEvents);
    ActiveEvents.Reset();
    for (auto& Pending : Cancelled) if (Pending.Handle) Pending.Handle->CancelHandle();
    for (auto& Event : Retired) StopActiveEvent(Event);
    OwnedAudio.Reset();
    OwnedFeedback.Reset();
    LastPlayedAt.Reset();
    UpdateCaption();
    SetComponentTickEnabled(false);
}

void UOGSemanticAudioRuntime::SetWorldPresentationActive(bool bActive)
{
    bWorldActive = bActive;
    if (bActive) return;
    TArray<FName> WorldNames;
    for (const auto& Pair : Definitions) if (Pair.Value.bWorldOnly) WorldNames.Add(Pair.Key);
    for (FName Name : WorldNames) StopSemanticEvent(Name);
}

void UOGSemanticAudioRuntime::SetEnvironmentState(FName StateName, float Value)
{
    if (StateName.IsNone() || !FMath::IsFinite(Value)) return;
    if (const float* Previous = EnvironmentParameters.Find(StateName); Previous && *Previous == Value) return;
    EnvironmentParameters.Add(StateName, Value);
    for (const auto& Event : ActiveEvents)
        if (UAudioComponent* Audio = Event.Audio.Get()) Audio->SetFloatParameter(StateName, Value);
}

void UOGSemanticAudioRuntime::UpdateActiveGains()
{
    for (auto& Event : ActiveEvents)
    {
        if (UAudioComponent* Audio = Event.Audio.Get()) Audio->SetVolumeMultiplier(GetInstanceGain(Event));
        if (UForceFeedbackComponent* Feedback = Event.Feedback.Get())
        {
            if (!AppliedProfile.bHapticsEnabled || SafeUnit(AppliedProfile.HapticsIntensity) <= 0.0f)
            {
                Feedback->Stop();
                Feedback->DestroyComponent();
                OwnedFeedback.Remove(Feedback);
                Event.Feedback.Reset();
            }
            else Feedback->SetIntensityMultiplier(SafeUnit(AppliedProfile.HapticsIntensity) * Event.Definition.HapticGain);
        }
    }
}

void UOGSemanticAudioRuntime::UpdateCaption()
{
    FOGSemanticCaptionProjection Next;
    Next.Presentation = AppliedProfile.SubtitlePresentation;
    Next.Readability = AppliedProfile.UiReadabilityProfile;
    int32 BestPriority = MIN_int32;
    uint64 BestSequence = 0;
    if (AppliedProfile.bSubtitlesEnabled)
    {
        for (const auto& Event : ActiveEvents)
        {
            if (!Event.bSoundStarted && !Event.Definition.bAllowCaptionWithoutSound) continue;
            const double Age = EventClock(Event) - Event.StartedAt;
            for (const auto& Cue : Event.Definition.Captions)
            {
                if (Age < Cue.StartSeconds || Age >= Cue.StartSeconds + Cue.DurationSeconds) continue;
                if (Event.Definition.CaptionPriority < BestPriority
                    || (Event.Definition.CaptionPriority == BestPriority && Event.Sequence < BestSequence)) continue;
                BestPriority = Event.Definition.CaptionPriority;
                BestSequence = Event.Sequence;
                Next.bVisible = true;
                Next.EventName = Event.Name;
                Next.Text = Cue.Text;
                Next.Speaker = Cue.Speaker;
                Next.bClosedCaption = Cue.bClosedCaption;
                Next.RemainingSeconds = static_cast<float>(Cue.StartSeconds + Cue.DurationSeconds - Age);
            }
        }
    }
    const bool bChanged = !SameCaption(CurrentCaption, Next);
    CurrentCaption = MoveTemp(Next);
    if (bChanged)
    {
        const FOGSemanticCaptionProjection BroadcastCaption = CurrentCaption;
        OnCaptionChanged.Broadcast(BroadcastCaption);
    }
}

void UOGSemanticAudioRuntime::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
    Super::TickComponent(DeltaTime, TickType, ThisTickFunction);
    if (!IsLocalPresentation()) { CancelOwnedPresentation(); return; }
    TArray<FActiveEvent> Retired;
    for (int32 I = ActiveEvents.Num() - 1; I >= 0; --I)
    {
        auto& Event = ActiveEvents[I];
        if (Event.bPaused) continue;
        if (Event.bStopAtEnvelopeEnd && EventClock(Event) - Event.EnvelopeStartedAt >= Event.EnvelopeSeconds)
        {
            Retired.Add(MoveTemp(Event));
            ActiveEvents.RemoveAt(I);
            continue;
        }
        if (UAudioComponent* Audio = Event.Audio.Get())
            Audio->SetVolumeMultiplier(GetInstanceGain(Event));
        bool bPendingCaption = false;
        if (Event.bSoundStarted || Event.Definition.bAllowCaptionWithoutSound)
            for (const auto& Cue : Event.Definition.Captions)
                if (EventClock(Event) - Event.StartedAt < Cue.StartSeconds + Cue.DurationSeconds) { bPendingCaption = true; break; }
        const UAudioComponent* Audio = Event.Audio.Get();
        const UForceFeedbackComponent* Feedback = Event.Feedback.Get();
        if ((!Audio || !Audio->IsPlaying()) && (!Feedback || !Feedback->IsActive()) && !bPendingCaption)
        {
            Retired.Add(MoveTemp(Event));
            ActiveEvents.RemoveAt(I);
        }
    }
    for (auto& Event:Retired) StopActiveEvent(Event);
    UpdateCaption();
    SetComponentTickEnabled(!ActiveEvents.IsEmpty());
}

void UOGSemanticAudioRuntime::BeginPlay()
{
    Super::BeginPlay();
    if (UGameInstance* Game=GetWorld()?GetWorld()->GetGameInstance():nullptr)
        if (auto* Core=Game->GetSubsystem<UOGGameCoreSubsystem>())
        {
            PackageCore=Core;
            Core->OnCanonicalRuntimeReleasing.AddUObject(this,&ThisClass::DiscardVerifiedEventSources);
        }
    if (UGameInstance* Instance = GetWorld() ? GetWorld()->GetGameInstance() : nullptr)
        if (auto* Mode = Instance->GetSubsystem<UOGPresentationModeSubsystem>())
        {
            Mode->OnPresentationModeChanged.AddDynamic(this, &UOGSemanticAudioRuntime::HandlePresentationModeChanged);
            HandlePresentationModeChanged(Mode->GetMode());
        }
}

void UOGSemanticAudioRuntime::HandlePresentationModeChanged(EOGPresentationMode Mode)
{ SetWorldPresentationActive(Mode == EOGPresentationMode::World); }

void UOGSemanticAudioRuntime::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
    bEndingPresentation=true;
    if (UGameInstance* Instance = GetWorld() ? GetWorld()->GetGameInstance() : nullptr)
        if (auto* Mode = Instance->GetSubsystem<UOGPresentationModeSubsystem>())
            Mode->OnPresentationModeChanged.RemoveDynamic(this, &UOGSemanticAudioRuntime::HandlePresentationModeChanged);
    CancelOwnedPresentation();
    DiscardVerifiedEventSources();
    if (auto* Core=PackageCore.Get()) Core->OnCanonicalRuntimeReleasing.RemoveAll(this);
    PackageCore.Reset();
    ReleaseDynamicRangeMixOwnership();
    OnCaptionChanged.Clear();
    OnSemanticEventPlayed.Clear();
    Super::EndPlay(EndPlayReason);
}
