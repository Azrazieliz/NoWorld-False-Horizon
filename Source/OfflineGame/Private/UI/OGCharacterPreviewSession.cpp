#include "UI/OGGate12CharacterPreviewStage.h"

#include "Animation/OGSharedMotionControllerComponent.h"
#include "Animation/OGSharedPacket.h"
#include "Characters/OGCharacterAppearanceComponent.h"
#include "Characters/OGNativeCharacterSurface.h"
#include "Components/SceneCaptureComponent2D.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/StaticMesh.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Kismet/KismetRenderingLibrary.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "Runtime/OGPlayerProfileSettings.h"

struct AOGGate12CharacterPreviewStage::FPreviewSession
{
    FOGCharacterVisualPin Pin;
    TWeakObjectPtr<UOGCharacterAppearanceComponent> Body;
    TWeakObjectPtr<UOGSharedMotionControllerComponent> Controller;
    TSharedPtr<FOGSharedMotionAcquisition> Warm;
    TArray<TWeakObjectPtr<UPrimitiveComponent>> Accepted;
    uint64 Publication=0,SurfaceRevision=0,Playback=0;
    FName Action,Motion;
    bool bHasBody=false,bLive=false,bDirty=true,bBlank=true,bUpdating=false;
    bool bPending=true,bRest=false,bOpeningConsumed=false,bAwaitingPose=true;
};

bool AOGGate12CharacterPreviewStage::BeginApprovedCapture(FOGCharacterVisualPin Pin)
{
    if (Session || !IsValid(PreviewActor) || !IsValid(Capture) || !IsValid(RenderTarget)) return false;
    TInlineComponentArray<UOGCharacterAppearanceComponent*> Bodies;
    PreviewActor->GetComponents(Bodies);
    if (Bodies.Num()>1 || (Bodies.Num()==1 && !IsValid(Bodies[0]))) return false;
    Session=MakeShared<FPreviewSession>();
    Session->Pin=MoveTemp(Pin);
    if (!Bodies.IsEmpty()) { Session->Body=Bodies[0]; Session->bHasBody=true; }
    Capture->bCaptureEveryFrame=false;
    Capture->bCaptureOnMovement=false;
    Capture->ShowOnlyActors.Reset();
    Capture->ShowOnlyComponents.Reset();
    ConfigureApprovedCapture(Session->Pin.Surface!=TEXT("Roster"));
    const auto Initial=Session;
    return Initial && UpdateApprovedCapture(0.f) && Session==Initial && !Initial->bBlank;
}

void AOGGate12CharacterPreviewStage::ConfigureApprovedCapture(bool bLive)
{
    const auto State=Session;
    if (!State) return;
    State->bLive=bLive && State->Pin.Surface!=TEXT("Roster");
    SetActorTickInterval(State->bLive?1.f/30.f:0.25f);
    SetActorTickEnabled(true); // frozen cards still notice withdrawal and republishing
    if (!State->bLive) StopPerformance(State);
}

void AOGGate12CharacterPreviewStage::DirtyApprovedCapture()
{
    if (Session) Session->bDirty=true;
}

void AOGGate12CharacterPreviewStage::EndApprovedCapture()
{
    const auto State=MoveTemp(Session);
    if (State) StopPerformance(State);
}

void AOGGate12CharacterPreviewStage::ApplyInspectionProfile(const FOGPlayerProfileSettings& Profile)
{
    const auto State=Session;
    if (!State) return;
    if (State->Pin.bSafe!=Profile.bSfwPresentation) { ReleasePreview(); return; }
    if (bInspectionReducedMotion==Profile.bReducedMotion) return;
    bInspectionReducedMotion=Profile.bReducedMotion;
    State->bDirty=true;
    if (bInspectionReducedMotion) StopPerformance(State);
    else if (!State->bOpeningConsumed || State->bRest) State->bPending=true;
}

void AOGGate12CharacterPreviewStage::FitActualGeometry()
{
    if (!Session || !Capture || !PreviewActor) return;
    FBox Bounds(ForceInit);
    InspectionRadius=0.;
    for (const auto& Weak:Capture->ShowOnlyComponents)
    {
        auto* Part=Weak.Get();
        if (!Part || Part->GetOwner()!=PreviewActor || !Part->IsRegistered() ||
            !Part->IsVisible() || Part->bHiddenInGame) return;
        Part->UpdateBounds();
        const FBox Box=Part->Bounds.GetBox();
        if (!Box.IsValid || !Box.Min.IsFinite() || !Box.Max.IsFinite()) return;
        Bounds+=Box;
    }
    if (!Bounds.IsValid) return;
    const auto Center=GetActorTransform().InverseTransformPosition(Bounds.GetCenter());
    const double Radius=Bounds.GetExtent().Size();
    if (!Center.IsFinite() || !FMath::IsFinite(Radius) || Radius<=UE_SMALL_NUMBER) return;
    InspectionCenter=Center;
    InspectionRadius=Radius;
    UpdateInspectionCamera();
}

bool AOGGate12CharacterPreviewStage::UpdateApprovedCapture(float DeltaSeconds)
{
    const auto State=Session;
    if (!State || State->bUpdating) return false;
    TGuardValue<bool> Guard(State->bUpdating,true);
    auto* Core=PreviewCore.Get();
    const auto Current=[&]()
    {
        return State==Session && IsValid(this) && !IsActorBeingDestroyed() && IsValid(Core) &&
            Core==PreviewCore.Get() && IsValid(Capture) && IsValid(RenderTarget) && Capture->TextureTarget==RenderTarget &&
            IsValid(PreviewActor) && PreviewActor->GetOwner()==this && !PreviewActor->IsActorBeingDestroyed() &&
            !PreviewActor->GetActorEnableCollision() && !PreviewActor->IsHidden() &&
            IsValid(PreviewActor->GetRootComponent()) && PreviewActor->GetRootComponent()->IsAttachedTo(ModelTurntable) &&
            State->Pin.Check(Core) && State==Session;
    };
    if (!Current() || !ValidatePreviewSource() || !Current()) return false;
    auto* Body=State->Body.Get();
    if (State->bHasBody && (!Body || !Body->IsRegistered() || Body->GetOwner()!=PreviewActor || !Body->bOwnedBound ||
        Body->BoundCore.Get()!=Core || Body->OwnedBinding.Ruler!=State->Pin.Ruler ||
        Body->OwnedBinding.ContractOwner!=State->Pin.ContractOwner || Body->OwnedBinding.Identity!=State->Pin.Identity ||
        Body->OwnedBinding.Manifestation!=State->Pin.Copy || Body->OwnedBinding.Version!=State->Pin.Version ||
        Body->bSfwPresentation!=State->Pin.bSafe || Body->bReleasing)) return false;

    // A live publication can replace every part or change just an equipped
    // item. Never keep the previous image while new privacy/rig work waits.
    const auto Blank=[&]()
    {
        if (State!=Session) return false;
        if (!State->bBlank)
        {
            State->bBlank=true;
            Capture->ShowOnlyComponents.Reset();
            UKismetRenderingLibrary::ClearRenderTarget2D(this,RenderTarget,RenderTarget->ClearColor);
        }
        StopPerformance(State);
        return State==Session;
    };
    // A world event can land between the receiver's regular tick and this
    // post-update sample. Consume its pending refresh exactly once instead
    // of making an unrelated commit interrupt a current presentation.
    if (Body && Body->bRefreshRequested && !Body->bRefreshing && !Body->bInstalling && !Body->bUpdatingEquipment)
    {
        Body->bRefreshRequested=false;
        Body->CanonicalRefreshElapsedSeconds=0.f;
        FString Error;
        if (!Body->PrepareCanonicalRefresh(Error,true)) return Blank();
        if (!Current() || !IsValid(Body) || Body->OwnedBinding.Version!=State->Pin.Version) return false;
    }
    FBox Published(ForceInit);
    if (Body && !Body->ReadPublishedCameraBounds(Published)) return Blank();
    if (!Current() || (State->bHasBody && !IsValid(Body))) return false;
    const uint64 Serial=Body?Body->PublicationSerial:0;
    if (Body && Serial!=State->Publication)
    {
        StopPerformance(State);
        if (!Current() || !IsValid(Body) || Serial!=Body->PublicationSerial) return false;
        State->Publication=Serial;
        State->bDirty=true;
        // Never replay a reveal because clothing changed while it was open.
        State->bPending=!State->bOpeningConsumed || State->Pin.Surface!=TEXT("Acquisition");
        State->bRest=false;
    }
    const uint64 Surface=Body && Body->ActiveSurface?Body->ActiveSurface->GetAppearanceRevision():0;
    if (Surface!=State->SurfaceRevision) { State->SurfaceRevision=Surface; State->bDirty=true; }

    if (Body && DeltaSeconds>0.f && State->bLive && !bInspectionReducedMotion)
    {
        AdvancePerformance(State);
        if (!Current() || !IsValid(Body)) return false;
        if (Body->PublicationSerial!=Serial || Body->bRefreshRequested || Body->bPrivacyWithheld ||
            Body->bCanonicalWithheld || Body->bReleasing || Body->bInstalling || Body->bRefreshing ||
            Body->bSfwPresentation!=State->Pin.bSafe) return Blank();
    }

    // Existing approved, direct-mesh classes have no modular appearance
    // receiver. They can contribute their own visible mesh components only.
    // A modular actor instead admits ONLY its current published parts and
    // mounts. Hidden candidates, physics proxies and children never enter.
    auto& Parts=State->Accepted;
    Parts.Reset();
    if (Body)
    {
        Parts.Reserve(Body->ActiveParts.Num());
        for (const auto& Mesh:Body->ActiveParts)
        {
            if (!IsValid(Mesh.Get()) || !Mesh->IsRegistered() || Mesh->GetOwner()!=PreviewActor) return Blank();
            if (Mesh->IsVisible() && !Mesh->bHiddenInGame) Parts.Emplace(Mesh.Get());
        }
        if (Parts.IsEmpty() || !Body->AppendPublishedPreviewEquipment(Parts)) return Blank();
    }
    else
    {
        TInlineComponentArray<UPrimitiveComponent*> Components;
        PreviewActor->GetComponents(Components);
        bool bSkeletal=false;
        for (auto* Part:Components)
        {
            if (!IsValid(Part) || Part->GetOwner()!=PreviewActor || !Part->IsRegistered() ||
                !Part->IsVisible() || Part->bHiddenInGame || !Part->GetComponentTransform().IsValid()) continue;
            if (const auto* Skeletal=Cast<USkeletalMeshComponent>(Part))
            {
                if (!IsValid(Skeletal->GetSkeletalMeshAsset())) return Blank();
                bSkeletal=true;
            }
            else if (const auto* Static=Cast<UStaticMeshComponent>(Part))
            {
                if (!IsValid(Static->GetStaticMesh())) return Blank();
            }
            else continue;
            Parts.Emplace(Part);
        }
        if (!bSkeletal) return Blank();
    }
    const bool bReframe=State->bBlank || Capture->ShowOnlyComponents!=Parts;
    Capture->bCaptureEveryFrame=false;
    Capture->bCaptureOnMovement=false;
    Capture->ShowOnlyActors.Reset();
    if (bReframe)
    {
        Capture->ShowOnlyComponents=Parts;
        FitActualGeometry();
    }
    if (InspectionRadius<=UE_SMALL_NUMBER || !Current()) return false;

    const auto Budget=Core->GetPerformanceTelemetry();
    const int32 Target=FMath::Max(1,Budget.TargetFps);
    const bool bConstrained=Budget.Profile==EOGPerformanceProfile::Thermal30 ||
        Budget.AverageFrameMs>1000.0/Target || Budget.LastFrameMs>2000.0/Target;
    const float Interval=State->bLive?1.f/FMath::Min(Target,bConstrained?15:30):0.25f;
    if (!FMath::IsNearlyEqual(PrimaryActorTick.TickInterval,Interval)) SetActorTickInterval(Interval);
    if (State->bLive && !bInspectionReducedMotion && State->Pin.Surface==TEXT("Inspection") &&
        !bManualInspection && FMath::IsFinite(DeltaSeconds) && DeltaSeconds>0.f)
    {
        InspectionYaw=FMath::UnwindDegrees(InspectionYaw+9.f*DeltaSeconds);
        UpdateInspectionCamera();
    }
    // bCaptureEveryFrame ignores the stage tick interval. Render only on
    // this post-update sample or a new frozen publication.
    const bool bAnimated=!Body || (Body->GetMotionController() && Body->GetMotionController()->IsPlayingAction()) ||
        Body->ActiveClothEnabled.Contains(true) || Body->ActiveArticulation.IsValid() || !Body->Performances.IsEmpty();
    if (State->bDirty || bReframe || State->bAwaitingPose || (State->bLive && !bInspectionReducedMotion && bAnimated))
    {
        State->bAwaitingPose=DeltaSeconds<=0.f || bReframe || bAnimated;
        if (bInspectionReducedMotion || !State->bLive) State->bAwaitingPose=DeltaSeconds<=0.f || bReframe;
        State->bDirty=false;
        State->bBlank=false;
        Capture->CaptureScene();
    }
    return State==Session;
}

void AOGGate12CharacterPreviewStage::StopPerformance(const TSharedPtr<FPreviewSession>& State)
{
    if (!State) return;
    auto* Motion=State->Controller.Get();
    const uint64 Generation=State->Playback;
    State->Controller.Reset();
    State->Warm.Reset(); // detach any cold packet without keeping its host alive
    State->Action=State->Motion=NAME_None;
    State->Playback=0;
    if (!Motion) return;
    Motion->OnNativeMotionFinished.RemoveAll(this);
    if (Generation && Motion->GetPlaybackGeneration()==Generation && Motion->IsIndependentAppearanceBoundary())
        Motion->StopOwnedPresentationAction(Generation);
}

void AOGGate12CharacterPreviewStage::OnPerformanceEnded(
    UOGSharedMotionControllerComponent* Controller,FName Action,FName MotionId)
{
    const auto State=Session;
    if (!State || State->Controller.Get()!=Controller || !IsValid(Controller) || !State->Playback ||
        State->Action!=Action || State->Motion!=MotionId ||
        !Controller->IsDispatchingNativeMotionCompletion(MotionId,State->Playback)) return;
    Controller->OnNativeMotionFinished.RemoveAll(this);
    State->Controller.Reset();
    State->Playback=0;
    State->bDirty=true;
    // Leave the controller's native completion scope first. Only the next
    // validated frame may request its paired follow-through.
    if (!State->bRest) { State->bRest=true; State->bPending=true; }
}

void AOGGate12CharacterPreviewStage::AdvancePerformance(const TSharedPtr<FPreviewSession>& State)
{
    if (!State || State!=Session || !State->bHasBody || !State->bLive || bInspectionReducedMotion) return;
    const auto Body=State->Body;
    if (!Body.IsValid()) return;
    auto* Motion=Body->GetMotionController();
    if (!IsValid(Motion) || Motion->GetOwner()!=PreviewActor || !Motion->IsIndependentAppearanceBoundary() ||
        Motion->bPermitAuthoritativeRootMotion) return;
    if (State->Playback)
    {
        if (State->Controller.Get()==Motion && Motion->IsPlayingAction() &&
            Motion->GetPlaybackGeneration()==State->Playback) return;
        // An interrupted action cannot manufacture a natural completion.
        StopPerformance(State);
        State->bDirty=true;
        return;
    }
    if (!State->bPending || Motion->IsPlayingAction() || (State->Warm && State->Warm->StillOwned)) return;

    const auto* Found=Body->ActiveWardrobeContract.PreviewPerformances.FindByPredicate(
        [&](const auto& Entry){ return Entry.Surface==State->Pin.Surface; });
    if (!Found || (State->bRest && Found->RestAction.IsNone())) { State->bPending=false; return; }
    const auto Cue=*Found;
    const FName Action=State->bRest?Cue.RestAction:Cue.Action;
    const FName Clip=State->bRest?Cue.RestSourceClipId:Cue.SourceClipId;
    const uint64 Serial=Body->PublicationSerial,Before=Motion->GetPlaybackGeneration();
    const auto Current=[&]()
    {
        return IsValid(this) && State==Session && State->bLive && !bInspectionReducedMotion &&
            Body.IsValid() && Body->PublicationSerial==Serial && Body->GetMotionController()==Motion &&
            !Body->bInstalling && !Body->bReleasing && !Body->bRefreshRequested && !Body->bRefreshing &&
            IsValid(Motion) && IsValid(PreviewActor) && !PreviewActor->GetActorEnableCollision() &&
            Motion->GetOwner()==PreviewActor && !Motion->bPermitAuthoritativeRootMotion &&
            Motion->IsIndependentAppearanceBoundary() && PreviewDefinitionLease.IsValid();
    };
    const auto Revision=FOGSharedReferenceLibrary::GetSourceRevision(Motion->GetMotionHost());
    if (!Current() || Motion->GetPlaybackGeneration()!=Before) return;
    if (!State->Warm || State->Warm->SourceRevision!=Revision ||
        State->Warm->NativeRigRevision!=Motion->GetNativeRigRevision() ||
        State->Warm->Outfit!=Motion->OutfitProfile || State->Warm->Capabilities!=Motion->Capabilities)
    {
        State->Warm=MakeShared<FOGSharedMotionAcquisition>();
        State->Warm->SourceRevision=Revision;
        State->Warm->NativeRigRevision=Motion->GetNativeRigRevision();
        State->Warm->Outfit=Motion->OutfitProfile;
        State->Warm->Capabilities=Motion->Capabilities;
    }
    const auto Warm=State->Warm;
    Warm->StillOwned=[&]()
    {
        return Current() && State->Warm==Warm && !Motion->IsPlayingAction() &&
            Motion->GetPlaybackGeneration()==Before && Motion->GetNativeRigRevision()==Warm->NativeRigRevision &&
            Motion->OutfitProfile==Warm->Outfit && Motion->Capabilities==Warm->Capabilities;
    };
    // The existing portable gate excludes roots, authored contacts, locked
    // multi-actor scenes and audience-gated actions. No synthesized substitute.
    const bool Started=Motion->PlayResolvedAction(Action,Cue.MotionContext,false,1,NAME_None,Clip,
        true,nullptr,0.f,Warm.Get());
    Warm->StillOwned=nullptr;
    if (!Current() || State->Warm!=Warm || !State->Pin.Check(PreviewCore.Get()) || !Current() ||
        (Started && (Motion->GetPlaybackGeneration()!=Before+1 || !Motion->IsPlayingAction() ||
            Motion->CurrentAction!=Action || Motion->CurrentSourceClipId!=Clip)))
    {
        if (Started && IsValid(Motion) && Motion->GetPlaybackGeneration()==Before+1)
            Motion->StopOwnedPresentationAction(Before+1);
        return;
    }
    if (!Started && Warm->bWaiting) return;
    State->Warm.Reset();
    State->bPending=false;
    if (!Started) return;
    State->bOpeningConsumed=true;
    State->Controller=Motion;
    State->Action=Action;
    State->Motion=Motion->CurrentMotionId;
    State->Playback=Motion->GetPlaybackGeneration();
    Motion->OnNativeMotionFinished.AddUObject(this,&ThisClass::OnPerformanceEnded);
    State->bDirty=true;
}
