#include "Runtime/OGNativePresentationSequence.h"

#include "Animation/OGSharedMotionControllerComponent.h"
#include "Combat/OGTurnContactActionComponent.h"
#include "Interaction/OGInteractionParticipantComponent.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "Engine/AssetManager.h"
#include "Engine/GameInstance.h"
#include "Engine/StreamableManager.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/ForceFeedbackEffect.h"
#include "Sound/SoundBase.h"
#include "Sound/SoundAttenuation.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "UObject/StrongObjectPtr.h"
#include "Misc/ScopeExit.h"

namespace
{
bool HasMedia(const FOGSemanticAudioEventDefinition& Audio)
{
    return Audio.Sound || !Audio.SoftSound.IsNull() || Audio.Haptic || !Audio.SoftHaptic.IsNull() ||
        (Audio.bAllowCaptionWithoutSound && !Audio.Captions.IsEmpty());
}
bool ValidateMedia(const FOGSemanticAudioEventDefinition& Audio,FString& Error)
{
    if (!HasMedia(Audio)) { Error=TEXT("An audiovisual cue needs authored sound, haptic or explicit text-only captions."); return false; }
    if (!FMath::IsFinite(Audio.Gain) || Audio.Gain<0 || Audio.Gain>1 ||
        !FMath::IsFinite(Audio.HapticGain) || Audio.HapticGain<0 || Audio.HapticGain>1 ||
        !FMath::IsFinite(Audio.CooldownSeconds) || Audio.CooldownSeconds<0 ||
        (Audio.bSpatial && (Audio.Sound || !Audio.SoftSound.IsNull()) && !Audio.Attenuation && Audio.SoftAttenuation.IsNull()))
    { Error=TEXT("Audiovisual cues require finite gains/timing and authored spatial attenuation."); return false; }
    for (const auto& Caption:Audio.Captions)
        if (Caption.Text.IsEmpty() || !FMath::IsFinite(Caption.StartSeconds) || Caption.StartSeconds<0 ||
            !FMath::IsFinite(Caption.DurationSeconds) || Caption.DurationSeconds<=0)
        { Error=TEXT("Caption cues require actual text and finite positive timing."); return false; }
    return true;
}
void MediaAssets(const FOGSemanticAudioEventDefinition& Audio,TArray<FSoftObjectPath>& Out)
{
    if (Audio.Sound) Out.AddUnique(FSoftObjectPath(Audio.Sound.Get()));
    if (!Audio.SoftSound.IsNull()) Out.AddUnique(Audio.SoftSound.ToSoftObjectPath());
    if (Audio.Attenuation) Out.AddUnique(FSoftObjectPath(Audio.Attenuation.Get()));
    if (!Audio.SoftAttenuation.IsNull()) Out.AddUnique(Audio.SoftAttenuation.ToSoftObjectPath());
    if (Audio.Haptic) Out.AddUnique(FSoftObjectPath(Audio.Haptic.Get()));
    if (!Audio.SoftHaptic.IsNull()) Out.AddUnique(Audio.SoftHaptic.ToSoftObjectPath());
}
bool ReadyMedia(const FOGSemanticAudioEventDefinition& Audio)
{
    return (Audio.Sound || Audio.SoftSound.IsNull() || Audio.SoftSound.IsValid()) &&
        (Audio.Attenuation || Audio.SoftAttenuation.IsNull() || Audio.SoftAttenuation.IsValid()) &&
        (Audio.Haptic || Audio.SoftHaptic.IsNull() || Audio.SoftHaptic.IsValid());
}
TSharedPtr<FJsonObject> ReadCinematicPreferences(const FString& Json)
{
    TSharedPtr<FJsonObject> Root;
    if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json),Root) || !Root) Root=MakeShared<FJsonObject>();
    return Root;
}
bool HasObservedVisibility(const APlayerController& Viewer,const AActor* Subject)
{
    if (!IsValid(Subject) || Subject->IsHidden() || Subject->IsActorBeingDestroyed() || Viewer.GetWorld()!=Subject->GetWorld())
        return false;
    const APawn* Body=Viewer.GetPawn();
    if (Body==Subject) return true;
    // The presentation camera may now be closer to the observed subject.
    // Visibility permission is based on the ordinary physical observer.
    const AActor* Observer=Body?static_cast<const AActor*>(Body):Viewer.GetViewTarget();
    if (!IsValid(Observer)) return false;
    FVector Eye; FRotator Rotation;
    Observer->GetActorEyesViewPoint(Eye,Rotation);
    return Eye.IsFinite() && Viewer.LineOfSightTo(Subject,Eye);
}
}

bool UOGNativePresentationSequenceDefinition::ValidateDefinition_Implementation(FString& Error) const
{
    if (!Super::ValidateDefinition_Implementation(Error)) return false;
    if (System!=TEXT("presentation_sequence") || OriginalSourceReference.TrimStartAndEnd().IsEmpty() || Rules.IsEmpty())
    { Error=TEXT("Native presentation sequences require their registered namespace, original source and authored routes."); return false; }
    TSet<FName> Ids; TSet<FString> Selectors;
    for (const auto& Rule:Rules)
    {
        const FString Selector=Rule.MotionAction.ToString()+TEXT("|")+Rule.RequiredSourceClip.ToString();
        if (Rule.RuleId.IsNone() || Rule.MotionAction.IsNone() || Ids.Contains(Rule.RuleId) || Selectors.Contains(Selector) ||
            !FMath::IsFinite(Rule.ShortenedCameraSeconds) || Rule.ShortenedCameraSeconds<0)
        { Error=TEXT("Presentation routes require unique stable IDs, unambiguous semantic source selection and finite timing."); return false; }
        if (Rule.bFrameStagedTurnGroup && !Rule.bCameraEnabled)
        { Error=TEXT("A staged turn group requires an enabled native camera."); return false; }
        if (Rule.bCameraEnabled && !Rule.Camera.Validate(Error)) return false;
        TSet<FName> Cues;
        for (const auto& Cue:Rule.AudioCues)
        {
            if (Cue.CueId.IsNone() || Cues.Contains(Cue.CueId) || !FMath::IsFinite(Cue.SourceSeconds) || Cue.SourceSeconds<0 ||
                !FMath::IsFinite(Cue.FadeOutSeconds) || Cue.FadeOutSeconds<0 || !ValidateMedia(Cue.Audio,Error))
            { if (Error.IsEmpty()) Error=TEXT("Audio cues require unique names and finite source timing."); return false; }
            if (HasMedia(Cue.PrivacyAudio) && !ValidateMedia(Cue.PrivacyAudio,Error)) return false;
            Cues.Add(Cue.CueId);
        }
        Ids.Add(Rule.RuleId); Selectors.Add(Selector);
    }
    return true;
}
const FOGNativePresentationSequenceRule* UOGNativePresentationSequenceDefinition::Select(FName Action,FName Clip) const
{
    const FOGNativePresentationSequenceRule* Shared=nullptr;
    for (const auto& Rule:Rules)
        if (Rule.MotionAction==Action)
        {
            if (!Rule.RequiredSourceClip.IsNone() && Rule.RequiredSourceClip==Clip) return &Rule;
            if (Rule.RequiredSourceClip.IsNone()) Shared=&Rule;
        }
    return Shared;
}
void UOGNativePresentationSequenceDefinition::GatherAudioAssets(TArray<FSoftObjectPath>& Out) const
{
    Out.Reset();
    for (const auto& Rule:Rules)
        for (const auto& Cue:Rule.AudioCues)
        { MediaAssets(Cue.Audio,Out); MediaAssets(Cue.PrivacyAudio,Out); }
}

UOGNativePresentationSequenceReceiver::UOGNativePresentationSequenceReceiver()
{
    AcceptedSystem=TEXT("presentation_sequence"); ExclusiveChannels={TEXT("presentation.sequence")};
    PrimaryComponentTick.bCanEverTick=true; PrimaryComponentTick.bStartWithTickEnabled=false;
    PrimaryComponentTick.TickGroup=TG_PostUpdateWork;
}
bool UOGNativePresentationSequenceReceiver::PrepareDefinition_Implementation(UDataAsset* Asset,
    const FOGDefinitionBindingContext& Context,FString& Error)
{
    auto* Definition=Cast<UOGNativePresentationSequenceDefinition>(Asset);
    if (!Definition || !Context.EntityId.IsValid() || !GetOwner() || !NativeAssetAuthority ||
        !Definition->ValidateDefinition(Error)) return false;
    auto Consumer=NativeAssetAuthority->Duplicate(Error);
    if (!Consumer) return false;
    TArray<FSoftObjectPath> Assets; Definition->GatherAudioAssets(Assets);
    for (const auto& Path:Assets) if (!Consumer->ValidateAsset(Path,Error)) return false;
    Prepared=Definition; Source=MakeShareable(Consumer.Release());
    return true;
}
void UOGNativePresentationSequenceReceiver::ActivateDefinition_Implementation()
{
    if (!Prepared || !Source || bReleasing) return;
    SetActive(true); SetComponentTickEnabled(true);
    if (auto* GI=GetWorld()?GetWorld()->GetGameInstance():nullptr)
    {
        Core=GI->GetSubsystem<UOGGameCoreSubsystem>();
        if (Core.IsValid()) CoreReleaseHandle=Core->OnCanonicalRuntimeReleasing.AddUObject(this,&ThisClass::ReleaseDefinition_Implementation);
        PresentationMode=GI->GetSubsystem<UOGPresentationModeSubsystem>();
        if (PresentationMode.IsValid()) PresentationMode->OnPresentationModeChanged.AddUniqueDynamic(this,&ThisClass::HandlePresentationMode);
    }
    FOGPlayerProfileSettings Profile; FString Error;
    if (!FOGPlayerProfileSettingsService::Load(FOGPlayerProfileSettingsService::DefaultProfilePath(),Profile,Error)) Profile.bSfwPresentation=true;
    ApplyProfile(Profile);
    ProfileHandle=FOGPlayerProfileSettingsService::OnSettingsChanged().AddUObject(this,&ThisClass::ApplyProfile);
    TArray<FSoftObjectPath> Assets; Prepared->GatherAudioAssets(Assets);
    if (!Assets.IsEmpty()) Preload=UAssetManager::GetStreamableManager().RequestAsyncLoad(Assets);
    FindMotion();
}
void UOGNativePresentationSequenceReceiver::FindMotion()
{
    if (!IsActive() || !IsValid(GetOwner()) || bReleasing) return;
    // A surviving controller on the same actor need not own the current body.
    // Reconcile against the exact registered multipart/native binding.
    TArray<USkeletalMeshComponent*> Parts; UOGSharedMotionControllerComponent* Actual=nullptr; FString Error;
    if (!UOGInteractionParticipantComponent::DiscoverNativeBinding(GetOwner(),Parts,Actual,Error)) Actual=nullptr;
    if (Motion.Get()==Actual && (Actual || !MotionStartHandle.IsValid())) return;
    const TWeakObjectPtr<UOGSharedMotionControllerComponent> Candidate=Actual;
    EndSequence(true,true);
    if (!IsActive() || !Prepared || !Source || bReleasing) return;
    if (Motion.IsValid())
    {
        Motion->OnNativeMotionStarted.Remove(MotionStartHandle); Motion->OnNativeMotionFinished.Remove(MotionFinishHandle);
        RemoveTickPrerequisiteComponent(Motion.Get());
    }
    Motion.Reset(); MotionStartHandle.Reset(); MotionFinishHandle.Reset();
    Actual=Candidate.Get();
    if (!Actual || !Actual->IsRegistered() || Actual->GetOwner()!=GetOwner()) return;
    Motion=Actual;
    AddTickPrerequisiteComponent(Actual);
    MotionStartHandle=Actual->OnNativeMotionStarted.AddUObject(this,&ThisClass::HandleMotionStarted);
    MotionFinishHandle=Actual->OnNativeMotionFinished.AddUObject(this,&ThisClass::HandleMotionFinished);
    ObservedGeneration=Actual->GetPlaybackGeneration();
    if (Actual->IsPlayingAction()) BeginSequence(ObservedGeneration,true);
}
bool UOGNativePresentationSequenceReceiver::ResolveLocalViewer(const FOGNativePresentationSequenceRule& Rule,APlayerController*& Out) const
{
    Out=nullptr;
    if (!GetWorld() || !GetOwner() || GetOwner()->IsHidden() || GetWorld()->GetNetMode()==NM_DedicatedServer ||
        (PresentationMode.IsValid() && PresentationMode->GetMode()!=EOGPresentationMode::World)) return false;
    if (const auto* Pawn=Cast<APawn>(GetOwner());Pawn && Pawn->IsLocallyControlled()) Out=Cast<APlayerController>(Pawn->GetController());
    if (Out && Out->GetPawn()==GetOwner()) return true;
    if (!Rule.bAllowObservedSubject) return false;
    Out=GetWorld()->GetFirstPlayerController();
    if (!Out || !Out->IsLocalController() || !HasObservedVisibility(*Out,GetOwner())) { Out=nullptr; return false; }
    FVector Origin,Extent; GetOwner()->GetActorBounds(false,Origin,Extent,true);
    FVector2D Screen; int32 Width=0,Height=0; Out->GetViewportSize(Width,Height);
    if (Width<=0 || Height<=0 || !Out->ProjectWorldLocationToScreen(Origin,Screen,true) ||
        Screen.X<0 || Screen.Y<0 || Screen.X>Width || Screen.Y>Height) { Out=nullptr; return false; }
    return true;
}
void UOGNativePresentationSequenceReceiver::HandleMotionStarted(UOGSharedMotionControllerComponent* Actual,uint64 Generation)
{
    if (Actual!=Motion.Get() || !IsActive() || bReleasing || bEnding) return;
    // A start broadcast may precede the next receiver tick after body replacement.
    TArray<USkeletalMeshComponent*> Parts; UOGSharedMotionControllerComponent* Current=nullptr; FString Error;
    if (!UOGInteractionParticipantComponent::DiscoverNativeBinding(GetOwner(),Parts,Current,Error) || Current!=Actual)
    { FindMotion(); return; }
    ObservedGeneration=Generation;
    EndSequence(true);
    BeginSequence(Generation,false);
}
bool UOGNativePresentationSequenceReceiver::IsSequenceCurrent(uint64 Epoch) const
{
    return SequenceEpoch==Epoch && IsActive() && !bReleasing && !bEnding &&
        IsValid(Prepared.Get()) && Prepared->Rules.IsValidIndex(ActiveRule) && Source.IsValid();
}

void UOGNativePresentationSequenceReceiver::BeginSequence(uint64 Generation,bool LateJoin)
{
    if (!IsActive() || bEnding || bReleasing || !Prepared || !Motion.IsValid() || !Motion->IsPlayingAction() ||
        Motion->GetPlaybackGeneration()!=Generation || !Source) return;
    const uint64 Epoch=++SequenceEpoch;
    const TStrongObjectPtr<UOGNativePresentationSequenceDefinition> Definition(Prepared.Get());
    const auto RetainedSource=Source;
    const auto ControllerMotion=Motion;
    const auto* Rule=Definition->Select(Motion->CurrentAction,Motion->CurrentSourceClipId);
    FString Error;
    if (!Rule || !RetainedSource->ValidateResidency(Error) || SequenceEpoch!=Epoch ||
        Prepared.Get()!=Definition.Get() || Source!=RetainedSource || Motion!=ControllerMotion ||
        !IsActive() || bEnding || bReleasing || !Motion.IsValid() ||
        !Motion->IsPlayingAction() || Motion->GetPlaybackGeneration()!=Generation) return;
    APlayerController* Controller=nullptr;
    if (!ResolveLocalViewer(*Rule,Controller)) return;
    const double Duration=Motion->GetSourceDurationSeconds();
    if (!FMath::IsFinite(Duration) || Duration<=0) return;
    if ((Rule->bCameraEnabled && (Rule->Camera.Keys.IsEmpty() || Rule->Camera.Keys.Last().SourceSeconds>Duration)) ||
        Rule->AudioCues.ContainsByPredicate([&](const auto& Cue){return Cue.SourceSeconds>Duration;}))
    { Status=TEXT("Presentation keys extend beyond the actual shared source animation."); return; }
    ActiveRule=Prepared->Rules.IndexOfByPredicate([&](const auto& Candidate){return &Candidate==Rule;});
    ActiveGeneration=Generation; SourceDuration=Duration;
    Viewer=Controller; ViewerPawn=Controller->GetPawn(); ViewerTarget=Controller->GetViewTarget();
    Camera=GetWorld()->GetSubsystem<UOGNativeCameraDirector>();
    CueCycles.Reset(); PreviousSourceSeconds=LateJoin?Motion->GetSourcePlaybackSeconds():0;
    bPaused=false; bCameraPresented=false;
    CinematicKey=TEXT("native_sequence|")+Prepared->DefinitionId.ToString()+TEXT("|")+Rule->RuleId.ToString()+TEXT("|")+Motion->CurrentSourceClipId.ToString();
    if (Rule->bCameraEnabled && Camera.IsValid() && CameraAllowed(*Rule))
    {
        const auto Director=Camera;
        FGuid Candidate;
        // Motion-start delegates fire before StartImmediateCombatAction has
        // installed its active receipt. Defer, never infer an action from a clip.
        bool bRequested=false;
        if (Rule->bFrameStagedTurnGroup)
        {
            auto* Contact=GetOwner()?GetOwner()->FindComponentByClass<UOGTurnContactActionComponent>():nullptr;
            if (Contact && Contact->IsAwaitingAuthoredContact())
            { PendingTurnContact=Contact; PendingTurnReceipt=Contact->GetPendingActionReceipt(); }
        }
        else bRequested=Director->Request(this,Controller,{GetOwner()},Rule->Camera,RetainedSource,Candidate,Error);
        if (!IsSequenceCurrent(Epoch))
        {
            if (Director.IsValid() && Candidate.IsValid()) Director->Release(Candidate,this,true);
            return;
        }
        if (bRequested) CameraHandle=Candidate;
    }
    if (!Rule->AudioCues.IsEmpty() && Viewer.IsValid()) EnsureAudio(*Viewer.Get());
    if (!IsSequenceCurrent(Epoch)) return;
    Status.Reset(); AdvanceSequence(true,LateJoin);
}
bool UOGNativePresentationSequenceReceiver::EnsureAudio(APlayerController& Controller)
{
    const uint64 Epoch=SequenceEpoch;
    AActor* Owner=Controller.GetPawn()?static_cast<AActor*>(Controller.GetPawn()):static_cast<AActor*>(&Controller);
    if (!IsSequenceCurrent(Epoch) || !IsValid(Owner)) return false;
    if (Audio.IsValid() && Audio->GetOwner()==Owner && Audio->IsRegistered()) return true;
    const TWeakObjectPtr<AActor> AudioOwner=Owner;
    RetireAudio(true,true,true);
    if (!IsSequenceCurrent(Epoch) || !AudioOwner.IsValid()) return false;
    Audio.Reset();
    if (CreatedAudio)
    {
        if (auto* OldOwner=CreatedAudio->GetOwner()) OldOwner->RemoveInstanceComponent(CreatedAudio);
        auto* Retired=CreatedAudio.Get(); CreatedAudio=nullptr;
        Retired->DestroyComponent();
    }
    if (!IsSequenceCurrent(Epoch) || !AudioOwner.IsValid()) return false;
    Owner=AudioOwner.Get();
    TInlineComponentArray<UOGSemanticAudioRuntime*> Existing; Owner->GetComponents(Existing);
    for (auto* Runtime:Existing)
        if (IsValid(Runtime) && Runtime->IsRegistered() && !Runtime->ComponentTags.Contains(TEXT("OG.Sequence.PrivateAudio")))
        { Audio=Runtime; break; }
    if (!Audio.IsValid())
    {
        CreatedAudio=NewObject<UOGSemanticAudioRuntime>(Owner);
        if (!CreatedAudio) return false;
        CreatedAudio->ComponentTags.Add(TEXT("OG.PresentationPersistent"));
        CreatedAudio->ComponentTags.Add(TEXT("OG.Sequence.PrivateAudio"));
        CreatedAudio->ConfigureRoutes(nullptr,nullptr,nullptr,nullptr,false,false);
        const TWeakObjectPtr<UOGSemanticAudioRuntime> Candidate=CreatedAudio.Get();
        Owner->AddInstanceComponent(CreatedAudio); CreatedAudio->RegisterComponent();
        if (!IsSequenceCurrent(Epoch) || !Candidate.IsValid() || CreatedAudio.Get()!=Candidate.Get())
        {
            if (auto* Remaining=Candidate.Get())
            {
                if (CreatedAudio.Get()==Remaining) CreatedAudio=nullptr;
                if (auto* Parent=Remaining->GetOwner()) Parent->RemoveInstanceComponent(Remaining);
                Remaining->DestroyComponent();
            }
            return false;
        }
        Audio=Candidate;
    }
    return Audio.IsValid();
}
bool UOGNativePresentationSequenceReceiver::PlayCue(const FOGNativePresentationAudioCue& Cue)
{
    const uint64 Epoch=SequenceEpoch;
    if (!IsSequenceCurrent(Epoch) || !Audio.IsValid() || !IsValid(GetOwner())) return false;
    const auto Runtime=Audio;
    const auto RetainedSource=Source;
    const TStrongObjectPtr<UOGNativePresentationSequenceDefinition> DefinitionOwner(Prepared.Get());
    const auto Snapshot=Cue;
    const auto& Definition=bPrivacy&&Snapshot.bPrivacySensitive?Snapshot.PrivacyAudio:Snapshot.Audio;
    // Preload is independent of the action. Missing media at a source cue is
    // omitted, never presented late as a synchronized contact or voice line.
    if (!HasMedia(Definition) || !ReadyMedia(Definition)) return false;
    const FName Event(*FString::Printf(TEXT("native.sequence.%u.%llu"),GetUniqueID(),static_cast<unsigned long long>(NextAudioId++)));
    FString Error; auto AudioDefinition=Definition;
    AudioDefinition.bWorldOnly=true; AudioDefinition.bUiEvent=false;
    const auto Current=[&]()
    {
        return IsSequenceCurrent(Epoch) && Audio==Runtime && Runtime.IsValid() &&
            Prepared.Get()==DefinitionOwner.Get() && Source==RetainedSource && IsValid(GetOwner());
    };
    if (!Runtime->RegisterVerifiedEventDefinition(Event,AudioDefinition,RetainedSource,Error))
    { if (Current()) Status=Error; return false; }
    bool bPublished=false;
    ON_SCOPE_EXIT
    {
        if (!bPublished)
            if (auto* Remaining=Runtime.Get()) Remaining->UnregisterEventDefinition(Event);
    };
    if (!Current() || !Runtime->PlaySemanticEvent(Event,GetOwner()->GetActorLocation()) ||
        !Current() || !Runtime->IsSemanticEventActiveOrPending(Event)) return false;
    FOwnedAudio Owned; Owned.Event=Event; Owned.Runtime=Runtime; Owned.Generation=ActiveGeneration;
    Owned.Viewer=Viewer; Owned.ViewPawn=ViewerPawn; Owned.ViewTarget=ViewerTarget;
    Owned.bMayFinish=Snapshot.bFinishAfterNaturalMotionEnd; Owned.FadeOutSeconds=Snapshot.FadeOutSeconds;
    OwnedAudio.Add(MoveTemp(Owned));
    bPublished=true;
    return true;
}
void UOGNativePresentationSequenceReceiver::AdvanceSequence(bool Initial,bool LateJoin,TOptional<double> CompletedSourceTime)
{
    const uint64 Epoch=SequenceEpoch;
    if (!IsSequenceCurrent(Epoch) || !Motion.IsValid()) return;
    const TStrongObjectPtr<UOGNativePresentationSequenceDefinition> Definition(Prepared.Get());
    const auto RetainedSource=Source;
    const auto Rule=Definition->Rules[ActiveRule];
    if (!Viewer.IsValid() || Viewer->GetPawn()!=ViewerPawn.Get() || Viewer->GetViewTarget()!=ViewerTarget.Get() ||
        !HasObservedVisibility(*Viewer.Get(),GetOwner())) { EndSequence(true,true); return; }
    const double Time=CompletedSourceTime.IsSet()?CompletedSourceTime.GetValue():Motion->GetSourcePlaybackSeconds();
    if (!FMath::IsFinite(Time) || Time<0.f) { EndSequence(true,true); return; }
    const bool Paused=!CompletedSourceTime.IsSet() && Motion->GetExternalPacing()<=0;
    if (Paused && !bPaused) RetireAudio(false,true,true);
    if (!IsSequenceCurrent(Epoch) || !Motion.IsValid() || SourceDuration<=0) return;
    bPaused=Paused;
    const bool Looping=!CompletedSourceTime.IsSet() && Motion->IsLoopingAction();
    const double Cycles=Looping?FMath::FloorToDouble(Time/SourceDuration):0.;
    if (!FMath::IsFinite(Cycles) || Cycles>=static_cast<double>(MAX_int64)) { EndSequence(true,true); return; }
    const double Phase=Looping?FMath::Fmod(Time,SourceDuration):FMath::Min(Time,SourceDuration);
    if (!Initial && !CompletedSourceTime.IsSet() && !Paused && PendingTurnReceipt.IsValid())
    {
        const auto Contact=PendingTurnContact;
        const auto Receipt=PendingTurnReceipt;
        PendingTurnReceipt={}; PendingTurnContact.Reset();
        const auto Director=Camera;
        if (Contact.IsValid() && Contact->GetPendingActionReceipt()==Receipt && Motion->GetActiveCombatReceipt()==Receipt &&
            ActiveGeneration==Motion->GetPlaybackGeneration() && Director.IsValid() && CameraAllowed(Rule) &&
            (!Rule.bCinematic || CinematicPolicy!=TEXT("shortened") || Time<Rule.ShortenedCameraSeconds))
        {
            FGuid Candidate; FString CameraError;
            const bool bRequested=Director->RequestTurn(this,Viewer.Get(),Contact.Get(),Motion.Get(),Rule.Camera,
                RetainedSource,Candidate,CameraError);
            if (!IsSequenceCurrent(Epoch))
            {
                if (Director.IsValid() && Candidate.IsValid()) Director->Release(Candidate,this,true);
                return;
            }
            if (bRequested) CameraHandle=Candidate;
        }
    }
    if (Camera.IsValid() && CameraHandle.IsValid())
    {
        bCameraPresented|=Camera->WasPresented(CameraHandle,this);
        if (!CameraAllowed(Rule) || (Rule.bCinematic && CinematicPolicy==TEXT("shortened") && Time>=Rule.ShortenedCameraSeconds))
        { const FGuid Retired=CameraHandle; CameraHandle.Invalidate(); Camera->Release(Retired,this); }
        else if (!Camera->UpdateSourceTime(CameraHandle,this,Phase))
        {
            if (!IsSequenceCurrent(Epoch)) return;
            const FGuid Retired=CameraHandle; CameraHandle.Invalidate();
            if (Camera.IsValid()) Camera->Release(Retired,this,true);
        }
    }
    if (!IsSequenceCurrent(Epoch)) return;
    if (!Paused)
        for (const auto& Cue:Rule.AudioCues)
        {
            if (Time<Cue.SourceSeconds) continue;
            // A low-FPS frame can cross the prior loop's final cue even if
            // the next loop's cue has not arrived yet.
            const int64 CueCycle=Looping&&Cue.bRepeatEachLoop?
                static_cast<int64>(FMath::FloorToDouble((Time-Cue.SourceSeconds)/SourceDuration)):0;
            const double Due=static_cast<double>(CueCycle)*SourceDuration+Cue.SourceSeconds;
            const auto* Already=CueCycles.Find(Cue.CueId);
            if ((Already && *Already>=CueCycle) || Time<Due) continue;
            const bool Crossed=Initial?(!LateJoin || Cue.bPlayOnLateJoin):Due>=PreviousSourceSeconds;
            CueCycles.Add(Cue.CueId,CueCycle);
            if (Crossed) PlayCue(Cue);
            if (!IsSequenceCurrent(Epoch)) return;
        }
    PreviousSourceSeconds=Time;
}
void UOGNativePresentationSequenceReceiver::HandleMotionFinished(UOGSharedMotionControllerComponent* Actual,FName Action,FName MotionId)
{
    if (Actual!=Motion.Get() || !Prepared || !Prepared->Rules.IsValidIndex(ActiveRule) ||
        Prepared->Rules[ActiveRule].MotionAction!=Action || bReleasing ||
        !Actual->IsDispatchingNativeMotionCompletion(MotionId,ActiveGeneration)) return;
    // This callback is emitted by actual natural source completion. StopAction
    // already clears the controller clock, so use the captured source endpoint.
    const uint64 Expected=ActiveGeneration, Epoch=SequenceEpoch;
    AdvanceSequence(false,false,TOptional<double>(SourceDuration));
    if (IsSequenceCurrent(Epoch) && ActiveGeneration==Expected) EndSequence(false);
}
void UOGNativePresentationSequenceReceiver::RetireAudio(bool All,bool Interrupted,bool Immediately)
{
    const auto Snapshot=OwnedAudio;
    const uint64 Generation=ActiveGeneration;
    for (int32 I=Snapshot.Num()-1;I>=0;--I)
    {
        const auto& Owned=Snapshot[I];
        if (!All && Owned.Generation!=Generation) continue;
        if (!All && !Interrupted && Owned.bMayFinish) continue;
        const auto Matches=[&](const FOwnedAudio& Candidate){return Candidate.Event==Owned.Event;};
        auto* Current=OwnedAudio.FindByPredicate(Matches);
        if (!Current) continue;
        const auto Runtime=Current->Runtime;
        if (Runtime.IsValid() && !Immediately && !Current->bRetiring && Current->FadeOutSeconds>0)
        {
            // Mark before calling native audio; a callback may remove the record.
            const float Fade=Current->FadeOutSeconds;
            Current->bRetiring=true;
            if (Runtime->TransitionSemanticEvent(Owned.Event,0,Fade,true)) continue;
        }
        else if (Runtime.IsValid() && Current->bRetiring && !Immediately) continue;
        // Unregister already stops the owned event. Detach first, and never
        // dereference an array element after the callback boundary.
        if (OwnedAudio.RemoveAll(Matches)>0)
            if (auto* Remaining=Runtime.Get()) Remaining->UnregisterEventDefinition(Owned.Event);
    }
}
void UOGNativePresentationSequenceReceiver::CollectFinishedAudio()
{
    const auto Snapshot=OwnedAudio;
    for (int32 I=Snapshot.Num()-1;I>=0;--I)
    {
        const auto& Owned=Snapshot[I]; const auto Runtime=Owned.Runtime; const auto* Player=Owned.Viewer.Get();
        const bool Current=Player && Player->GetPawn()==Owned.ViewPawn.Get() && Player->GetViewTarget()==Owned.ViewTarget.Get() &&
            HasObservedVisibility(*Player,GetOwner());
        if (!Runtime.IsValid() || !Current || !Runtime->IsSemanticEventActiveOrPending(Owned.Event))
        {
            if (OwnedAudio.RemoveAll([&](const FOwnedAudio& Candidate){return Candidate.Event==Owned.Event;})>0)
                if (auto* Remaining=Runtime.Get()) Remaining->UnregisterEventDefinition(Owned.Event);
        }
    }
}
void UOGNativePresentationSequenceReceiver::EndSequence(bool Interrupted,bool Immediately)
{
    if (bEnding) return;
    ++SequenceEpoch;
    TGuardValue<bool> Guard(bEnding,true);
    if (Camera.IsValid() && CameraHandle.IsValid())
    {
        bCameraPresented|=Camera->WasPresented(CameraHandle,this);
        Camera->Release(CameraHandle,this,Immediately);
    }
    CameraHandle.Invalidate(); PendingTurnReceipt={}; PendingTurnContact.Reset();
    if (!Interrupted && bCameraPresented) MarkCinematicViewed();
    RetireAudio(false,Interrupted,Immediately);
    ActiveRule=INDEX_NONE; ActiveGeneration=0; SourceDuration=0; CueCycles.Reset();
    Viewer.Reset(); ViewerPawn.Reset(); ViewerTarget.Reset(); Camera.Reset(); CinematicKey.Reset();
    bPaused=false; bCameraPresented=false;
}
void UOGNativePresentationSequenceReceiver::ApplyProfile(const FOGPlayerProfileSettings& Profile)
{
    const bool ChangedPrivacy=bPrivacy!=Profile.bSfwPresentation;
    bPrivacy=Profile.bSfwPresentation;
    const auto Root=ReadCinematicPreferences(Profile.CinematicPreferencesJson);
    FString Policy;
    Root->TryGetStringField(TEXT("ultimate_cinematics"),Policy);
    CinematicPolicy=Policy==TEXT("always") || Policy==TEXT("shortened") || Policy==TEXT("skip_auto") || Policy==TEXT("never")?
        FName(*Policy):FName(TEXT("first_time"));
    ViewedCinematics.Reset();
    const TArray<TSharedPtr<FJsonValue>>* Seen=nullptr;
    if (Root->TryGetArrayField(TEXT("viewed_ultimate_cinematics"),Seen))
        for (const auto& Value:*Seen) { FString Key; if (Value && Value->TryGetString(Key)) ViewedCinematics.Add(Key); }
    if (ChangedPrivacy) { ++SequenceEpoch; RetireAudio(true,true,true); }
    if (!bEnding && Prepared && Prepared->Rules.IsValidIndex(ActiveRule) && !CameraAllowed(Prepared->Rules[ActiveRule]) && Camera.IsValid())
    { Camera->Release(CameraHandle,this,true); CameraHandle.Invalidate(); }
}
bool UOGNativePresentationSequenceReceiver::ClaimsFraming(const UOGSharedMotionControllerComponent& SourceMotion) const
{
    if (!IsActive() || !Prepared || bReleasing || bEnding || Motion.Get()!=&SourceMotion || !SourceMotion.IsPlayingAction()) return false;
    const auto* Rule=Prepared->Select(SourceMotion.CurrentAction,SourceMotion.CurrentSourceClipId);
    return Rule && Rule->bCameraEnabled;
}
bool UOGNativePresentationSequenceReceiver::CameraAllowed(const FOGNativePresentationSequenceRule& Rule) const
{
    if (bPrivacy && Rule.bPrivacySensitiveCamera) return false;
    if (!Rule.bCinematic) return true;
    if (CinematicPolicy==TEXT("never") || (CinematicPolicy==TEXT("shortened") && Rule.ShortenedCameraSeconds<=0) ||
        (CinematicPolicy==TEXT("first_time") && ViewedCinematics.Contains(CinematicKey)) ||
        (CinematicPolicy==TEXT("skip_auto") && Core.IsValid() && Core->IsPlayerTurnAutoEnabled())) return false;
    return true;
}
void UOGNativePresentationSequenceReceiver::MarkCinematicViewed()
{
    if (!Prepared || !Prepared->Rules.IsValidIndex(ActiveRule) || !Prepared->Rules[ActiveRule].bCinematic ||
        CinematicKey.IsEmpty() || ViewedCinematics.Contains(CinematicKey)) return;
    FOGPlayerProfileSettings Profile; FString Error;
    if (!FOGPlayerProfileSettingsService::Load(FOGPlayerProfileSettingsService::DefaultProfilePath(),Profile,Error)) return;
    const auto Root=ReadCinematicPreferences(Profile.CinematicPreferencesJson);
    TSet<FString> Seen;
    const TArray<TSharedPtr<FJsonValue>>* Existing=nullptr;
    if (Root->TryGetArrayField(TEXT("viewed_ultimate_cinematics"),Existing))
        for (const auto& Value:*Existing) { FString Key; if (Value && Value->TryGetString(Key)) Seen.Add(Key); }
    Seen.Add(CinematicKey);
    TArray<FString> Keys=Seen.Array(); Keys.Sort(); TArray<TSharedPtr<FJsonValue>> Values;
    for (const auto& Key:Keys) Values.Add(MakeShared<FJsonValueString>(Key));
    Root->SetArrayField(TEXT("viewed_ultimate_cinematics"),MoveTemp(Values));
    if (FJsonSerializer::Serialize(Root.ToSharedRef(),TJsonWriterFactory<>::Create(&Profile.CinematicPreferencesJson)))
        if (!FOGPlayerProfileSettingsService::Save(FOGPlayerProfileSettingsService::DefaultProfilePath(),Profile,Error))
            UE_LOG(LogTemp,Warning,TEXT("Cinematic presentation preference could not be saved: %s"),*Error);
}
void UOGNativePresentationSequenceReceiver::HandlePresentationMode(EOGPresentationMode Mode)
{
    if (Mode!=EOGPresentationMode::World) { EndSequence(true,true); RetireAudio(true,true,true); }
}
void UOGNativePresentationSequenceReceiver::TickComponent(float Delta,ELevelTick Tick,FActorComponentTickFunction* Function)
{
    Super::TickComponent(Delta,Tick,Function);
    if (!IsActive() || !Prepared || bReleasing) return;
    FString Error;
    const auto RetainedSource=Source;
    if (!RetainedSource || !RetainedSource->ValidateResidency(Error))
    {
        if (IsActive() && Source==RetainedSource) { Status=Error; ReleaseDefinition(); }
        return;
    }
    if (!IsActive() || Source!=RetainedSource || !Prepared || bReleasing) return;
    CollectFinishedAudio(); FindMotion();
    if (!IsActive() || !Prepared || bReleasing || !Motion.IsValid()) return;
    if (PresentationMode.IsValid() && PresentationMode->GetMode()!=EOGPresentationMode::World) return;
    if (ActiveRule!=INDEX_NONE && (!Viewer.IsValid() || Viewer->GetPawn()!=ViewerPawn.Get() || Viewer->GetViewTarget()!=ViewerTarget.Get()))
    { EndSequence(true,true); return; }
    const auto Generation=Motion->GetPlaybackGeneration();
    if (Generation!=ObservedGeneration)
    {
        // A receiver joining mid-playback observes the real phase; it never
        // claims an intro/contact cue happened at this new observer's time zero.
        ObservedGeneration=Generation; EndSequence(true);
        if (Motion->IsPlayingAction()) BeginSequence(Generation,true);
    }
    if (ActiveRule!=INDEX_NONE && !Motion->IsPlayingAction()) EndSequence(true);
    else if (ActiveRule!=INDEX_NONE) AdvanceSequence(false,false);
}
void UOGNativePresentationSequenceReceiver::ReleaseDefinition_Implementation()
{
    if (bReleasing) return;
    ++SequenceEpoch;
    TGuardValue<bool> Guard(bReleasing,true);
    SetComponentTickEnabled(false); SetActive(false);
    EndSequence(true,true); RetireAudio(true,true,true);
    if (Preload) { Preload->CancelHandle(); Preload.Reset(); }
    if (Motion.IsValid())
    {
        Motion->OnNativeMotionStarted.Remove(MotionStartHandle); Motion->OnNativeMotionFinished.Remove(MotionFinishHandle);
        RemoveTickPrerequisiteComponent(Motion.Get());
    }
    Motion.Reset(); MotionStartHandle.Reset(); MotionFinishHandle.Reset();
    if (PresentationMode.IsValid()) PresentationMode->OnPresentationModeChanged.RemoveAll(this);
    PresentationMode.Reset();
    if (Core.IsValid()) Core->OnCanonicalRuntimeReleasing.Remove(CoreReleaseHandle);
    Core.Reset(); CoreReleaseHandle.Reset();
    FOGPlayerProfileSettingsService::OnSettingsChanged().Remove(ProfileHandle); ProfileHandle.Reset();
    Audio.Reset();
    if (CreatedAudio)
    {
        if (auto* Owner=CreatedAudio->GetOwner()) Owner->RemoveInstanceComponent(CreatedAudio);
        CreatedAudio->DestroyComponent(); CreatedAudio=nullptr;
    }
    Prepared=nullptr; Source.Reset();
}
void UOGNativePresentationSequenceReceiver::EndPlay(const EEndPlayReason::Type Reason)
{ ReleaseDefinition(); Super::EndPlay(Reason); }
void UOGNativePresentationSequenceReceiver::OnComponentDestroyed(bool Hierarchy)
{ ReleaseDefinition(); Super::OnComponentDestroyed(Hierarchy); }
