#include "Animation/OGSharedPoseAdaptation.h"
#include "Characters/OGNativeAttachment.h"
#include "Animation/OGSharedMotionControllerComponent.h"
#include "Characters/OGCharacterAppearanceComponent.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/SkeletalMesh.h"
#include "Components/SceneComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"

namespace
{
bool SupportFrame(UPrimitiveComponent* Surface,FName Bone,int32 Item,FTransform& Out)
{
    if (!IsValid(Surface) || !Surface->IsRegistered()) return false;
    if (const auto* Instances=Cast<UInstancedStaticMeshComponent>(Surface))
    {
        if (Item<0 || Item>=Instances->GetInstanceCount() || !Instances->GetInstanceTransform(Item,Out,true)) return false;
    }
    else if (!Bone.IsNone())
    {
        if (!OGNativeAttachment::Exists(Surface,Bone)) return false;
        Out=Surface->GetSocketTransform(Bone,RTS_World);
    }
    else Out=Surface->GetComponentTransform();
    return Out.IsValid() && Out.GetScale3D().GetAbs().GetMin()>SMALL_NUMBER;
}
bool Applies(const TArray<FName>& Actions,const TArray<FName>& Required,const UOGSharedMotionControllerComponent& Motion)
{
    if (!Actions.Contains(Motion.CurrentAction)) return false;
    for (const auto Capability:Required) if (!Motion.Capabilities.Contains(Capability)) return false;
    return true;
}
UOGSharedMotionControllerComponent* FindMotion(AActor* Owner)
{
    if (!Owner) return nullptr;
    if (auto* Appearance=Owner->FindComponentByClass<UOGCharacterAppearanceComponent>())
    {
        if (auto* Motion=Appearance->GetMotionController()) return Motion;
        if (Appearance->GetActiveDefinition()) return nullptr; // withheld or interrupted published body
    }
    return Owner->FindComponentByClass<UOGSharedMotionControllerComponent>();
}
}
UOGSharedPoseAdaptationReceiver::UOGSharedPoseAdaptationReceiver()
{
    AcceptedSystem=TEXT("pose_adaptation"); ExclusiveChannels.Add(TEXT("animation.pose_adaptation"));
}
bool UOGSharedPoseAdaptationReceiver::PrepareDefinition_Implementation(UDataAsset* Asset,
    const FOGDefinitionBindingContext& Context,FString& Error)
{
    bWaitingForNativeParts=false;
    auto* D=Cast<UOGSharedPoseAdaptationDefinition>(Asset); auto* Motion=FindMotion(GetOwner());
    auto* Owner=GetWorld() && GetWorld()->GetGameInstance()?GetWorld()->GetGameInstance()->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
    if (Prepared || bActive || !D || !D->ValidateDefinition(Error) || !Owner || !Owner->IsCoreReady() || !NativeAssetAuthority)
    { if (Error.IsEmpty()) Error=TEXT("Pose adaptation requires its installed source and current World."); return false; }
    if (!Motion || Motion->GetNativeParts().IsEmpty())
    { bWaitingForNativeParts=true; Error=TEXT("Pose adaptation is waiting for its actual native body."); return false; }
    if (!D->CompatibleRigProfiles.Contains(Motion->RigProfile))
    { Error=TEXT("The actual native body requires a compatible authored pose adaptation."); return false; }
    auto Lease=NativeAssetAuthority->Duplicate(Error); if (!Lease) return false;
    TArray<TSharedPtr<const FOGReferenceMotionClip,ESPMode::ThreadSafe>> CandidateClips;
    TArray<TUniquePtr<FOGDefinitionConsumerLease>> CandidateSources;
    TArray<FPart> CandidateParts;
    if (!PrepareLayers(D,Motion,Owner,CandidateClips,CandidateSources,CandidateParts,Error,&bWaitingForNativeParts)) return false;
    Prepared=D; BoundContext=Context; Controller=Motion; Core=Owner; DefinitionSource=MoveTemp(Lease);
    Clips=MoveTemp(CandidateClips); ClipSources=MoveTemp(CandidateSources); Parts=MoveTemp(CandidateParts);
    return true;
}
bool UOGSharedPoseAdaptationReceiver::PrepareLayers(const UOGSharedPoseAdaptationDefinition* D,
    UOGSharedMotionControllerComponent* Motion,UOGGameCoreSubsystem* Owner,
    TArray<TSharedPtr<const FOGReferenceMotionClip,ESPMode::ThreadSafe>>& CandidateClips,
    TArray<TUniquePtr<FOGDefinitionConsumerLease>>& CandidateSources,
    TArray<FPart>& CandidateParts,FString& Error,bool* Waiting)
{
    if (!IsValid(D) || !IsValid(Motion) || !IsValid(Owner) || !Owner->IsCoreReady() ||
        !D->CompatibleRigProfiles.Contains(Motion->RigProfile))
    { Error=TEXT("Pose layers require a compatible actual rig and a live World."); return false; }
    CandidateClips.Reset(); CandidateSources.Reset();
    for (const auto& Layer:D->Layers)
    {
        TUniquePtr<FOGDefinitionConsumerLease> ClipLease;
        auto Clip=FOGSharedReferenceLibrary::Load(Layer.SourceClip,Error,Owner->GetOptionalPackageHost(),&ClipLease);
        if (!Clip || !ClipLease || !ClipLease->ValidateResidency(Error) || Clip->Duration<=0)
        { if (Error.IsEmpty()) Error=TEXT("An original pose-layer clip is unavailable or has no temporal source."); return false; }
        CandidateClips.Add(MoveTemp(Clip)); CandidateSources.Add(MoveTemp(ClipLease));
    }
    return BuildNativeBindings(D,Motion,Owner,CandidateClips,CandidateParts,Error,Waiting);
}
bool UOGSharedPoseAdaptationReceiver::BuildNativeBindings(const UOGSharedPoseAdaptationDefinition* D,
    UOGSharedMotionControllerComponent* Motion,UOGGameCoreSubsystem* Owner,
    const TArray<TSharedPtr<const FOGReferenceMotionClip,ESPMode::ThreadSafe>>& CandidateClips,
    TArray<FPart>& CandidateParts,FString& Error,bool* Waiting)
{
    if (!D || !Motion || !Owner || !D->CompatibleRigProfiles.Contains(Motion->RigProfile) ||
        Motion->GetNativeParts().IsEmpty() || CandidateClips.Num()!=D->Layers.Num())
    { Error=TEXT("The replacement requires its actual compatible pose rig and original layer clips."); return false; }
    CandidateParts.Reset(); TArray<bool> UsedLayers,UsedChains,UsedBalance;
    UsedLayers.Init(false,D->Layers.Num()); UsedChains.Init(false,D->Chains.Num());
    UsedBalance.Init(false,D->BalanceGroups.Num());
    for (const auto& PartRef:Motion->GetNativeParts())
    {
        auto* Part=PartRef.Get();
        if (!IsValid(Part) || !Part->GetSkeletalMeshAsset())
        { if (Waiting) *Waiting=true; Error=TEXT("A current modular body part is unavailable."); return false; }
        FPart Bound; Bound.Component=Part;
        if (!Bound.Rig.Bind(Part,Error)) return false;
        Bound.Mappings.SetNum(D->Layers.Num()); Bound.Masks.SetNum(D->Layers.Num()); Bound.Chains.SetNum(D->Chains.Num());
        Bound.LimitBones.SetNum(D->Chains.Num()); Bound.Plants.SetNum(D->Chains.Num());
        for (int32 I=0;I<D->Layers.Num();++I)
        {
            const auto& Layer=D->Layers[I];
            if (!Layer.ComponentTag.IsNone() && !Part->ComponentHasTag(Layer.ComponentTag)) continue;
            if (!Bound.Rig.Map(*CandidateClips[I],Motion->PartSourceAliases(Part),Bound.Mappings[I],Error,Owner->GetOptionalPackageHost(),&Motion->PartSourceLengths(Part),Motion->PartExcludedTracks(Part))) return false;
            if (!Bound.Mappings[I].ContainsByPredicate([](const auto& C){return !C.bExcluded;}))
            { Error=TEXT("The selected pose layer has no original channels on this native part."); return false; }
            auto& Mask=Bound.Masks[I]; Mask.Init(0.f,Bound.Rig.Parents.Num());
            for (const auto& Term:Layer.Mask)
            {
                const int32* Root=Bound.Rig.Bones.Find(Motion->ResolvePartSourceBone(Part,Term.Bone));
                if (!Root) { Error=TEXT("An authored pose mask does not match the actual selected body part."); return false; }
                for (int32 Bone=0;Bone<Mask.Num();++Bone)
                {
                    int32 Cursor=Bone; bool Included=Bone==*Root;
                    while (!Included && Term.bIncludeDescendants && Cursor!=INDEX_NONE)
                    { Cursor=Bound.Rig.Parents[Cursor]; Included=Cursor==*Root; }
                    if (Included) Mask[Bone]=FMath::Max(Mask[Bone],Term.Weight);
                }
            }
            UsedLayers[I]=true;
        }
        for (int32 I=0;I<D->Chains.Num();++I)
        {
            const auto& Chain=D->Chains[I];
            if (!Chain.ComponentTag.IsNone() && !Part->ComponentHasTag(Chain.ComponentTag)) continue;
            auto& Bones=Bound.Chains[I];
            for (const auto Name:Chain.Bones)
            {
                const auto* Bone=Bound.Rig.Bones.Find(Motion->ResolvePartSourceBone(Part,Name));
                if (!Bone || (!Bones.IsEmpty() && Bound.Rig.Parents[*Bone]!=Bones.Last()))
                { Error=TEXT("The authored adaptation chain is not contiguous in the actual body part."); return false; }
                Bones.Add(*Bone);
            }
            for (const auto& Limit:Chain.JointLimits)
            {
                const auto* Bone=Bound.Rig.Bones.Find(Motion->ResolvePartSourceBone(Part,Limit.Bone));
                if (!Bone || !Bones.Contains(*Bone) || Bound.LimitBones[I].Contains(*Bone))
                { Error=TEXT("The actual rig cannot provide distinct authored joints for this constrained chain."); return false; }
                Bound.LimitBones[I].Add(*Bone);
            }
            UsedChains[I]=true;
        }
        if (!BindBalance(*D,*Motion,Bound,UsedBalance,Error)) return false;
        CandidateParts.Add(MoveTemp(Bound));
    }
    if (UsedLayers.Contains(false) || UsedChains.Contains(false) || UsedBalance.Contains(false))
    { Error=TEXT("An authored pose layer, physical chain or balance group has no actual selected body part."); return false; }
    return true;
}
bool UOGSharedPoseAdaptationReceiver::StageNativeHandoff(UOGSharedMotionControllerComponent* Previous,
    UOGSharedMotionControllerComponent* Candidate,TArray<FPart>& CandidateParts,FString& Error)
{
    if (!IsInGameThread() || !bActive || Controller.Get()!=Previous || !Prepared ||
        !IsValid(Candidate) || Candidate->GetOwner()!=GetOwner() || !Candidate->IsRegistered() ||
        !Core.IsValid() || !Core->IsCoreReady() || !DefinitionSource || !DefinitionSource->ValidateResidency(Error))
    { if (Error.IsEmpty()) Error=TEXT("The live pose adaptation authority cannot prepare a native replacement."); return false; }
    for (const auto& Source:ClipSources) if (!Source || !Source->ValidateResidency(Error)) return false;
    const bool bWasWaiting=bWaitingForNativeParts;
    const bool bPrepared=BuildNativeBindings(Prepared.Get(),Candidate,Core.Get(),Clips,CandidateParts,Error);
    bWaitingForNativeParts=bWasWaiting;
    return bPrepared && ValidateNativeHandoff(Previous,Candidate,CandidateParts,Error);
}
bool UOGSharedPoseAdaptationReceiver::ValidateNativeHandoff(UOGSharedMotionControllerComponent* Previous,
    UOGSharedMotionControllerComponent* Candidate,const TArray<FPart>& CandidateParts,FString& Error) const
{
    if (!bActive || HasPerformedAnchor() || Controller.Get()!=Previous || !Prepared || !IsValid(Candidate) || !Candidate->IsRegistered() ||
        !Core.IsValid() || !Core->IsCoreReady() || !DefinitionSource || !DefinitionSource->ValidateResidency(Error) ||
        CandidateParts.Num()!=Candidate->GetNativeParts().Num())
    { if (Error.IsEmpty()) Error=TEXT("The staged pose adaptation lost its source or replacement body."); return false; }
    for (const auto& Source:ClipSources) if (!Source || !Source->ValidateResidency(Error)) return false;
    for (int32 I=0;I<CandidateParts.Num();++I)
    {
        const auto* Part=CandidateParts[I].Component.Get();
        if (!IsValid(Part) || !Part->IsRegistered() || Part!=Candidate->GetNativeParts()[I].Get() ||
            !Part->GetSkeletalMeshAsset() || CandidateParts[I].Rig.Mesh.Get()!=Part->GetSkeletalMeshAsset())
        { Error=TEXT("The staged pose rig changed before native publication."); return false; }
    }
    return true;
}
void UOGSharedPoseAdaptationReceiver::CommitNativeHandoff(UOGSharedMotionControllerComponent* Candidate,
    TArray<FPart>&& CandidateParts,const TSet<USceneComponent*>& Retiring)
{
    // Cancel already captured worker frames before replacing the part mapping.
    if (FrameCancellation) *FrameCancellation=true;
    FrameCancellation=MakeShared<FThreadSafeBool,ESPMode::ThreadSafe>(false);
    Controller=Candidate; Parts=MoveTemp(CandidateParts);
    // New native rig: no stale planted contacts or inertial state. Unrelated
    // real external anchors retain their identity; retired-body anchors do not.
    for (auto It=Anchors.CreateIterator();It;++It)
        if (It.Value().bPerformed || !It.Value().Component.IsValid() || Retiring.Contains(It.Value().Component.Get())) It.RemoveCurrent();
    Status.Reset(); bWaitingForNativeParts=false;
}
void UOGSharedPoseAdaptationReceiver::ActivateDefinition_Implementation()
{
    if (bActive || !Prepared || !Controller.IsValid() || !Core.IsValid()) return;
    FrameCancellation=MakeShared<FThreadSafeBool,ESPMode::ThreadSafe>(false);
    bActive=true; ReleaseHandle=Core->OnCanonicalRuntimeReleasing.AddUObject(this,&ThisClass::ReleaseDefinition);
}
void UOGSharedPoseAdaptationReceiver::ReleaseDefinition_Implementation()
{
    bActive=false;
    if (FrameCancellation) { *FrameCancellation=true; FrameCancellation.Reset(); }
    bWaitingForNativeParts=false;
    if (Core.IsValid()) Core->OnCanonicalRuntimeReleasing.Remove(ReleaseHandle);
    ReleaseHandle.Reset(); Anchors.Reset(); Parts.Reset(); Clips.Reset(); ClipSources.Reset();
    DefinitionSource.Reset(); Prepared=nullptr; Controller.Reset(); Core.Reset();
}
bool UOGSharedPoseAdaptationReceiver::BindPhysicalAnchor(FName Key,USceneComponent* Anchor,FName Socket)
{
    if (!bActive || !Prepared || !IsValid(Anchor) || !Anchor->IsRegistered() || Anchor->GetWorld()!=GetWorld() ||
        (!Socket.IsNone() && !OGNativeAttachment::Live(Anchor,Socket))) return false;
    const auto* Chain=Prepared->Chains.FindByPredicate([&](const auto& C){return C.Key==Key;});
    if (!Chain || Chain->Target!=EOGSharedPoseTarget::PhysicalAnchor) return false;
    if (const auto* Existing=Anchors.Find(Key); Existing && Existing->bPerformed && Existing->Performer.IsValid()) return false;
    InvalidateAnchorFrames();
    FAnchor Row; Row.Component=Anchor; Row.Socket=Socket;
    Anchors.Add(Key,MoveTemp(Row)); return true;
}
void UOGSharedPoseAdaptationReceiver::ReleasePhysicalAnchor(FName Key)
{
    const auto* Existing=Anchors.Find(Key);
    if (!Existing || (Existing->bPerformed && Existing->Performer.IsValid())) return;
    InvalidateAnchorFrames(); Anchors.Remove(Key);
}
void UOGSharedPoseAdaptationReceiver::InvalidateAnchorFrames()
{
    if (!FrameCancellation) return;
    *FrameCancellation=true;
    FrameCancellation=MakeShared<FThreadSafeBool,ESPMode::ThreadSafe>(false);
}
bool UOGSharedPoseAdaptationReceiver::HasPerformedAnchor() const
{
    for (const auto& Pair:Anchors)
        if (Pair.Value.bPerformed && Pair.Value.Performer.IsValid()) return true;
    return false;
}
bool UOGSharedPoseAdaptationReceiver::CanPerformReach(const UObject* Owner,FName Key,FName Action,FName Source,FString& Error) const
{
    const auto* Motion=Controller.Get();
    const auto* Existing=Anchors.Find(Key);
    if (!IsValid(Owner) || Owner->GetWorld()!=GetWorld() || !bActive || !Prepared || !Motion || !FrameCancellation ||
        !DefinitionSource || !DefinitionSource->ValidateResidency(Error) || Source.IsNone() ||
        (Existing && (!Existing->bPerformed || (Existing->Performer.IsValid() && Existing->Performer.Get()!=Owner))))
    { if (Error.IsEmpty()) Error=TEXT("The action does not own this physical reach or its source."); return false; }
    const int32 Index=Prepared->Chains.IndexOfByPredicate([&](const auto& C){return C.Key==Key;});
    if (!Prepared->Chains.IsValidIndex(Index))
    { Error=TEXT("The actual rig does not declare this physical reach."); return false; }
    const auto& Chain=Prepared->Chains[Index];
    if (Chain.Target!=EOGSharedPoseTarget::PhysicalAnchor || Chain.Weight<=0 ||
        !Chain.PrimaryActions.Contains(Action) ||
        Chain.RequiredCapabilities.ContainsByPredicate([&](const auto C){return !Motion->Capabilities.Contains(C);}) ||
        (!Chain.ContactWindows.IsEmpty() && !Chain.ContactWindows.ContainsByPredicate([&](const auto& W){return W.SourceClip==Source;})))
    { Error=TEXT("This exact action, source clip or current body cannot perform the authored reach."); return false; }
    bool Found=false;
    for (const auto& Part:Parts)
    {
        if (!Part.Chains.IsValidIndex(Index) || Part.Chains[Index].IsEmpty()) continue;
        auto* Mesh=Part.Component.Get();
        if (!Mesh || !Mesh->IsRegistered() || Mesh->GetSkeletalMeshAsset()!=Part.Rig.Mesh.Get() ||
            !Mesh->GetVisibleFlag() || Mesh->bHiddenInGame || Mesh->GetOwner()!=GetOwner())
        { Error=TEXT("A native part required by this reach has been withdrawn."); return false; }
        Found=true;
    }
    if (!Found) Error=TEXT("This reach no longer selects any actual body part.");
    return Found;
}
bool UOGSharedPoseAdaptationReceiver::BindPerformedReach(UObject* Owner,FName Key,USceneComponent* Component,
    FName Socket,const FVector& Offset,bool Replace,FString& Error)
{
    auto* Motion=Controller.Get();
    if (!Motion || !Motion->IsPlayingAction() || !IsValid(Component) || !Component->IsRegistered() ||
        Component->GetWorld()!=GetWorld() || Socket.IsNone() || !OGNativeAttachment::Exists(Component,Socket) ||
        !Offset.IsFinite() || !CanPerformReach(Owner,Key,Motion->CurrentAction,Motion->CurrentSourceClipId,Error))
    { if (Error.IsEmpty()) Error=TEXT("A performed reach lost its native source, target or socket."); return false; }
    const auto Transform=Component->GetSocketTransform(Socket,RTS_World);
    if (!Transform.IsValid() || Transform.GetScale3D().GetMin()<=SMALL_NUMBER || !Transform.TransformPosition(Offset).IsFinite())
    { Error=TEXT("An observed target cannot supply a valid native frame."); return false; }
    const auto Generation=Motion->GetPlaybackGeneration();
    if (const auto* Row=Anchors.Find(Key); Row && Row->Performer.IsValid())
    {
        if (Row->Generation!=Generation)
        { Error=TEXT("A different performance still owns the reach."); return false; }
        if (Component==Row->Component.Get() && Row->Socket==Socket && Row->Offset==Offset) return true;
    }
    if (!Replace) { Error=TEXT("An interaction reach changed outside an approved staging boundary."); return false; }
    InvalidateAnchorFrames();
    auto& Saved=Anchors.FindOrAdd(Key);
    Saved.Component=Component; Saved.Socket=Socket; Saved.Offset=Offset;
    Saved.bPerformed=true; Saved.Performer=Owner; Saved.Generation=Generation;
    return true;
}
void UOGSharedPoseAdaptationReceiver::EndPerformedReach(const UObject* Owner,FName Key,uint64 Generation)
{
    const auto* Row=Anchors.Find(Key);
    if (!Row || !Row->bPerformed || Row->Performer.Get()!=Owner || Row->Generation!=Generation) return;
    InvalidateAnchorFrames(); Anchors.Remove(Key);
}
bool UOGSharedPoseAdaptationReceiver::ResolveTarget(const FPart& Part,const FOGSharedPoseChain& Chain,
    const TArray<int32>& Bones,const TArray<FTransform>& Pose,FPlant* Plant,bool& Found,FVector& Target,
    TOptional<FVector>& Normal,FString& Error) const
{
    Found=false; Normal.Reset(); auto* Mesh=Part.Component.Get();
    if (!Mesh || !GetWorld() || Bones.IsEmpty()) return false;
    TArray<FTransform> ComponentPose;
    if (!FOGSharedPoseMath::ComponentPose(Part.Rig.Parents,Pose,ComponentPose,Error)) return false;
    const FTransform MeshToWorld=Mesh->GetComponentTransform();
    if (!MeshToWorld.IsValid() || MeshToWorld.GetScale3D().GetMin()<=SMALL_NUMBER)
    { Error=TEXT("The actual adapted body has a nonfinite or degenerate physical transform."); return false; }
    const FVector Effector=MeshToWorld.TransformPosition(ComponentPose[Bones.Last()].GetTranslation());
    if (!Effector.IsFinite()) { Error=TEXT("The adapted body's current effector is outside the native spatial representation."); return false; }
    FVector WorldTarget,WorldNormal; bool HasNormal=false;
    if (Chain.Target==EOGSharedPoseTarget::GroundContact)
    {
        const FVector Direction=MeshToWorld.TransformVector(Chain.TraceDirection).GetSafeNormal();
        // Re-trace at the old patch in its moving support frame. Never use
        // a remembered point as a substitute for collision this frame.
        FVector Probe=Effector;
        FTransform Support;
        bool Holding=Plant && SupportFrame(Plant->Support.Get(),Plant->Bone,Plant->Item,Support);
        if (Holding)
        {
            const FVector Patch=Support.TransformPosition(Plant->SupportPoint);
            Holding=Patch.IsFinite() && FVector::Dist(Patch,Effector)<=Chain.MaximumAdjustmentCentimeters;
            if (Holding) Probe=Patch+Direction*FVector::DotProduct(Effector-Patch,Direction);
        }
        if (Plant && !Holding) Plant->Support.Reset();
        const FVector Start=Probe-Direction*Chain.TraceStartOffsetCentimeters;
        const FVector End=Start+Direction*Chain.TraceDistanceCentimeters;
        FCollisionQueryParams Query(SCENE_QUERY_STAT(SharedPoseGround),Chain.bTraceComplex,GetOwner());
        TArray<AActor*> Attached; GetOwner()->GetAttachedActors(Attached,true,true); Query.AddIgnoredActors(Attached);
        FHitResult Hit;
        const bool HitGround=Chain.TraceRadiusCentimeters>0
            ?GetWorld()->SweepSingleByChannel(Hit,Start,End,FQuat::Identity,Chain.TraceChannel,FCollisionShape::MakeSphere(Chain.TraceRadiusCentimeters),Query)
            :GetWorld()->LineTraceSingleByChannel(Hit,Start,End,Chain.TraceChannel,Query);
        if (!HitGround || !Hit.bBlockingHit || Hit.bStartPenetrating || Hit.ImpactPoint.ContainsNaN() ||
            Hit.ImpactNormal.ContainsNaN() || !Hit.ImpactNormal.IsNormalized())
        { if (Plant) Plant->Support.Reset(); return true; }
        if (Holding && (Hit.GetComponent()!=Plant->Support.Get() || Hit.BoneName!=Plant->Bone || Hit.Item!=Plant->Item ||
            FVector::Dist(Hit.ImpactPoint,Support.TransformPosition(Plant->SupportPoint))>Chain.ToleranceCentimeters))
        { Plant->Support.Reset(); return true; }
        if (Plant && !Holding && SupportFrame(Hit.GetComponent(),Hit.BoneName,Hit.Item,Support))
        {
            Plant->Support=Hit.GetComponent(); Plant->Bone=Hit.BoneName; Plant->Item=Hit.Item;
            Plant->SupportPoint=Support.InverseTransformPosition(Hit.ImpactPoint);
        }
        WorldNormal=Hit.ImpactNormal; HasNormal=true;
        WorldTarget=Hit.ImpactPoint+WorldNormal*Chain.ContactOffsetCentimeters;
    }
    else
    {
        USceneComponent* Anchor=nullptr; FName Socket=Chain.TargetSocket;
        FVector Offset=FVector::ZeroVector;
        if (Chain.Target==EOGSharedPoseTarget::PhysicalAnchor)
        {
            const auto* Binding=Anchors.Find(Chain.Key); if (!Binding) return true;
            if (Binding->bPerformed && (!Binding->Performer.IsValid() || !Controller.IsValid() ||
                Controller->GetPlaybackGeneration()!=Binding->Generation)) return true;
            Offset=Binding->Offset;
            Anchor=Binding->Component.Get(); Socket=Binding->Socket;
        }
        else if (Chain.Target==EOGSharedPoseTarget::SceneParticipant)
        {
            auto* Motion=Controller.Get();
            auto* Partner=Motion?Motion->ResolveSceneRole(Chain.TargetSceneRole):nullptr;
            if (!Partner) return true;
            for (const auto& Ref:Partner->GetNativeParts())
            {
                auto* Candidate=Ref.Get();
                if (!IsValid(Candidate) || !Candidate->IsRegistered() || !Candidate->ComponentHasTag(Chain.TargetComponentTag)) continue;
                if (Anchor) { Error=TEXT("Scene contact requires a unique native part on the selected role."); return false; }
                Anchor=Candidate;
            }
            if (Anchor && !Socket.IsNone())
            {
                Socket=Partner->ResolvePartSourceBone(Cast<USkeletalMeshComponent>(Anchor),Socket);
                if (Socket.IsNone()) return true; // An omitted joint is not the component root.
            }
        }
        else
        {
            TArray<AActor*> Actors; Actors.Add(GetOwner()); TArray<AActor*> Attached;
            GetOwner()->GetAttachedActors(Attached,true,true); Actors.Append(Attached);
            for (auto* Actor:Actors)
            {
                if (!IsValid(Actor) || Actor->IsActorBeingDestroyed()) continue;
                TArray<USceneComponent*> Components; Actor->GetComponents(Components);
                for (auto* Candidate:Components) if (Candidate->IsRegistered() && Candidate->ComponentHasTag(Chain.TargetComponentTag))
                {
                    if (Anchor) { Error=TEXT("Physical pose target tag resolves to several actual components."); return false; }
                    Anchor=Candidate;
                }
            }
        }
        if (!IsValid(Anchor) || !Anchor->IsRegistered() || Anchor->GetWorld()!=GetWorld() ||
            (!Socket.IsNone() && !OGNativeAttachment::Exists(Anchor,Socket))) return true;
        const FTransform Frame=Socket.IsNone()?Anchor->GetComponentTransform():Anchor->GetSocketTransform(Socket,RTS_World);
        if (!OGNativeAttachment::ValidFrame(Frame)) { Error=TEXT("The actual pose target has an invalid native attachment transform."); return false; }
        WorldTarget=Frame.TransformPosition(Offset); WorldNormal=Frame.TransformVectorNoScale(Chain.TipNormalAxis).GetSafeNormal(); HasNormal=true;
    }
    Target=MeshToWorld.InverseTransformPosition(WorldTarget);
    if (HasNormal) Normal=MeshToWorld.InverseTransformVector(WorldNormal).GetSafeNormal();
    Found=!Target.ContainsNaN(); return Found;
}
bool UOGSharedPoseAdaptationReceiver::Apply(USkeletalMeshComponent& Part,TArray<FTransform>& InOut,FString& Error)
{
    FOGSharedPoseFrame Frame;
    auto* Bound=Parts.FindByPredicate([&](const auto& P){return P.Component.Get()==&Part;});
    if (!Bound) { Error=TEXT("The reference body part has no bound adaptation."); return false; }
    if (!Capture(Part,InOut,Frame,Error)) { Bound->Secondary={}; return false; }
    return FOGSharedPoseMath::ApplyFrame(Frame,InOut,Error,&Bound->Secondary);
}
bool UOGSharedPoseAdaptationReceiver::Capture(USkeletalMeshComponent& Part,const TArray<FTransform>& ProbePose,
    FOGSharedPoseFrame& Out,FString& Error)
{
    Out={};
    auto* Motion=Controller.Get();
    if (!IsInGameThread() || !bActive || !Prepared || !Motion || !FrameCancellation || !DefinitionSource ||
        !DefinitionSource->ValidateResidency(Error)) return false;
    if (!Core.IsValid() || !Core->IsCoreReady() || !Prepared->CompatibleRigProfiles.Contains(Motion->RigProfile))
    { Error=TEXT("The pose adaptation no longer owns its current canonical body context."); return false; }
    for (const auto& Source:ClipSources) if (!Source || !Source->ValidateResidency(Error)) return false;
    auto* Bound=Parts.FindByPredicate([&](const auto& P){return P.Component.Get()==&Part;});
    if (!Bound || Bound->Rig.Mesh.Get()!=Part.GetSkeletalMeshAsset() || Bound->Rig.ReferencePose.Num()!=ProbePose.Num())
    { Error=TEXT("The physical form changed; its actual pose adaptation must be rebound."); return false; }
    FOGSharedPoseFrame Frame; Frame.Parents=Bound->Rig.Parents; Frame.Reference=Bound->Rig.ReferencePose;
    Frame.Cancellation=FrameCancellation; Frame.PartToWorld=Part.GetComponentTransform();
    if (!Frame.PartToWorld.IsValid() || Frame.PartToWorld.GetScale3D().GetMin()<=SMALL_NUMBER)
    { Error=TEXT("The actual body cannot provide a finite physical pose frame."); return false; }
    auto Candidate=ProbePose;
    const double PrimaryTime=Motion->GetSourcePlaybackSeconds(),Duration=Motion->GetSourceDurationSeconds();
    if (!FMath::IsFinite(PrimaryTime) || !FMath::IsFinite(Duration) || PrimaryTime<0 || Duration<=0) return false;
    Frame.SampleSeconds=PrimaryTime;
    Frame.Generation=Motion->GetPlaybackGeneration();
    if (!GetWorld()) return false;
    Frame.GravityZ=GetWorld()->GetGravityZ();
    const double PrimaryPhaseTime=Motion->IsLoopingAction()?FMath::Fmod(PrimaryTime,Duration):FMath::Min(PrimaryTime,Duration);
    for (int32 I=0;I<Prepared->Layers.Num();++I)
    {
        const auto& Layer=Prepared->Layers[I];
        if (Bound->Masks[I].IsEmpty() || !Applies(Layer.PrimaryActions,Layer.RequiredCapabilities,*Motion)) continue;
        double Time=Layer.Time==EOGSharedPoseTime::SourcePhase?PrimaryPhaseTime/Duration*Clips[I]->Duration:PrimaryTime;
        Time=Time*Layer.Rate+Layer.SourceOffsetSeconds;
        if (Layer.bLoop) Time=FMath::Fmod(Time,static_cast<double>(Clips[I]->Duration));
        else Time=FMath::Clamp(Time,0.,static_cast<double>(Clips[I]->Duration));
        float Weight=Layer.Weight;
        if (Layer.BlendInSeconds>0) Weight*=FMath::Clamp(static_cast<float>(PrimaryTime/Layer.BlendInSeconds),0.f,1.f);
        if (!Motion->IsLoopingAction() && Layer.BlendOutSeconds>0)
            Weight*=FMath::Clamp(static_cast<float>((Duration-PrimaryTime)/Layer.BlendOutSeconds),0.f,1.f);
        FOGSharedPoseFrame::FLayer Overlay; Overlay.Mask=Bound->Masks[I]; Overlay.Blend=Layer.Blend; Overlay.Weight=Weight;
        if (!Bound->Rig.Evaluate(*Clips[I],Bound->Mappings[I],Time,Overlay.Pose) ||
            !FOGSharedPoseMath::Blend(Bound->Rig.ReferencePose,Overlay.Pose,Overlay.Mask,Layer.Blend,Weight,Candidate,Error)) return false;
        Frame.Layers.Add(MoveTemp(Overlay));
    }
    auto Plants=Bound->Plants;
    FOGSharedSecondaryState CollisionNext;
    CollisionNext.Generation=Frame.Generation; CollisionNext.SampleSeconds=Frame.SampleSeconds;
    CollisionNext.Binding=Frame.Cancellation;
    const double Phase=PrimaryPhaseTime/Duration;
    const double Cycle=Motion->IsLoopingAction()?FMath::FloorToDouble(PrimaryTime/Duration):0.;
    for (int32 I=0;I<Prepared->Chains.Num();++I)
    {
        const auto& Chain=Prepared->Chains[I];
        auto& State=Plants[I];
        if (Bound->Chains[I].IsEmpty() || !Applies(Chain.PrimaryActions,Chain.RequiredCapabilities,*Motion))
        { State={}; continue; }
        const int32 Window=Chain.ContactWindows.IndexOfByPredicate([&](const auto& W){
            return W.SourceClip==Motion->CurrentSourceClipId && Phase>=W.StartPhase && Phase<W.EndPhase;
        });
        FPlant* Plant=nullptr;
        double Influence=1.;
        if (Window!=INDEX_NONE)
        {
            const auto& W=Chain.ContactWindows[Window];
            if (W.bPlantOnSupport)
            {
                if (State.Generation!=Motion->GetPlaybackGeneration() || State.Window!=Window ||
                    State.Cycle!=Cycle || PrimaryTime<State.SampleSeconds) State={};
                State.Generation=Motion->GetPlaybackGeneration(); State.Window=Window;
                State.Cycle=Cycle; State.SampleSeconds=PrimaryTime; Plant=&State;
            }
            if (W.AttackPhase>0) Influence=FMath::Min(Influence,(Phase-W.StartPhase)/W.AttackPhase);
            if (W.ReleasePhase>0) Influence=FMath::Min(Influence,(W.EndPhase-Phase)/W.ReleasePhase);
            Influence=Influence*Influence*(3.-2.*Influence);
        }
        if (!Plant) State={};
        bool Found=false; FVector Target; TOptional<FVector> Normal;
        const bool Secondary=Chain.Target==EOGSharedPoseTarget::SecondaryMotion;
        if (!Secondary && (Chain.ContactWindows.IsEmpty() || Window!=INDEX_NONE) &&
            !ResolveTarget(*Bound,Chain,Bound->Chains[I],Candidate,Plant,Found,Target,Normal,Error)) return false;
        if (Influence<=0) Found=false;
        bool bCapturedSecondary=false;
        if (Secondary)
        {
            if (Chain.SecondaryMaximumLOD!=INDEX_NONE && Part.GetPredictedLODLevel()>Chain.SecondaryMaximumLOD)
            { State={}; continue; }
            if (Chain.SecondaryCollisionRadiusCentimeters>0)
            {
                TArray<FTransform> Components;
                if (!FOGSharedPoseMath::ComponentPose(Frame.Parents,Candidate,Components,Error)) return false;
                const int32 TipBone=Bound->Chains[I].Last();
                if (!Components.IsValidIndex(TipBone)) return false;
                const FVector Driver=Frame.PartToWorld.TransformPosition(Components[TipBone].GetTranslation());
                FVector Proposed;
                if (!FOGSharedPoseMath::AdvanceSecondaryTip(Frame,Chain,Driver,Bound->CollisionSecondary,CollisionNext,Proposed,Error)) return false;
                // The exact rendered bone is the starting position, not a guessed
                // prior contact. All collision queries remain on the game thread.
                const FVector Start=Part.GetBoneTransform(TipBone).GetTranslation();
                if (!Start.IsFinite() || !Proposed.IsFinite()) return false;
                FCollisionQueryParams Query(SCENE_QUERY_STAT(SharedSecondarySweep),Chain.bTraceComplex);
                Query.AddIgnoredComponent(&Part);
                if (!Chain.bSecondaryCollideWithOwner)
                {
                    Query.AddIgnoredActor(GetOwner());
                    TArray<AActor*> Attached; GetOwner()->GetAttachedActors(Attached,true,true); Query.AddIgnoredActors(Attached);
                }
                FHitResult Hit;
                const bool Blocked=GetWorld()->SweepSingleByChannel(Hit,Start,Proposed,FQuat::Identity,Chain.TraceChannel,
                    FCollisionShape::MakeSphere(Chain.SecondaryCollisionRadiusCentimeters),Query);
                if (Blocked && Hit.bBlockingHit)
                {
                    if (Hit.bStartPenetrating || !Hit.Location.IsFinite() || !Hit.Normal.IsNormalized())
                    {
                        // No fabricated depenetration or contact: discard this
                        // secondary correction and restart from the source pose.
                        CollisionNext.Tips.Remove(Chain.Key); continue;
                    }
                    Proposed=Hit.Location;
                    auto& Tip=CollisionNext.Tips.FindChecked(Chain.Key);
                    Tip.Position=Proposed;
                    Tip.Velocity-=Hit.Normal*FMath::Min(0.,FVector::DotProduct(Tip.Velocity,Hit.Normal));
                }
                // A collision-constrained target outside the authored reach is
                // not approximated by a different, unqueried point.
                if (FVector::Dist(Driver,Proposed)>Chain.MaximumAdjustmentCentimeters)
                { CollisionNext.Tips.Remove(Chain.Key); continue; }
                Target=Frame.PartToWorld.InverseTransformPosition(Proposed);
                Found=Target.IsFinite(); bCapturedSecondary=Found;
                if (!Found) return false;
            }
        }
        if (Secondary || Found || !Chain.JointLimits.IsEmpty())
        {
            FOGSharedPoseFrame::FChain Captured; Captured.Source=Chain; Captured.Bones=Bound->Chains[I];
            Captured.LimitBones=Bound->LimitBones[I]; Captured.bHasPhysicalTarget=Found;
            Captured.bCapturedSecondaryTarget=bCapturedSecondary;
            if (Found)
            {
                Captured.Target=Target; Captured.Normal=Normal;
                Captured.Source.Weight*=static_cast<float>(Influence);
                if (Plant && Plant->Support.IsValid() && Normal.IsSet() && !Bound->Balance.IsEmpty())
                {
                    FTransform Support;
                    if (SupportFrame(Plant->Support.Get(),Plant->Bone,Plant->Item,Support))
                    {
                        const FVector Patch=Support.TransformPosition(Plant->SupportPoint);
                        const FVector Up=Frame.PartToWorld.TransformVector(Normal.GetValue()).GetSafeNormal();
                        const FVector Measured=Frame.PartToWorld.TransformPosition(Target)-Up*Chain.ContactOffsetCentimeters;
                        if (Patch.IsFinite() && Up.IsNormalized() && FVector::Dist(Patch,Measured)<=Chain.ToleranceCentimeters)
                            Captured.ObservedPatch=Patch;
                    }
                }
            }
            Frame.Chains.Add(MoveTemp(Captured));
        }
    }
    Bound->Plants=MoveTemp(Plants);
    Bound->CollisionSecondary=MoveTemp(CollisionNext);
    if (!Bound->Balance.IsEmpty()) CaptureBalance(*Motion,*Bound,Candidate,Frame);
    if (Frame.Layers.IsEmpty() && Frame.Chains.IsEmpty()) return true;
    Out=MoveTemp(Frame); return true;
}
bool UOGSharedPoseAdaptationReceiver::ApplyReferencePose(UOGSharedMotionControllerComponent& Motion,
    USkeletalMeshComponent& Part,TArray<FTransform>& InOut,FString& Error)
{
    if (!Motion.GetOwner()) return true;
    TArray<UOGSharedPoseAdaptationReceiver*> Receivers; Motion.GetOwner()->GetComponents(Receivers);
    UOGSharedPoseAdaptationReceiver* Active=nullptr;
    for (auto* Receiver:Receivers) if (Receiver->bActive && Receiver->Controller.Get()==&Motion)
    {
        if (Active) { Error=TEXT("Several native consumers claim this body's pose adaptation channel."); return false; }
        Active=Receiver;
    }
    if (!Active) return true;
    const bool Applied=Active->Apply(Part,InOut,Error); Active->Status=Applied?FString():Error; return Applied;
}
bool UOGSharedPoseAdaptationReceiver::CaptureNativeFrame(UOGSharedMotionControllerComponent& Motion,
    USkeletalMeshComponent& Part,const TArray<FTransform>& ProbePose,FOGSharedPoseFrame& Out,FString& Error)
{
    Out={};
    if (!IsInGameThread() || !Motion.GetOwner()) return false;
    TArray<UOGSharedPoseAdaptationReceiver*> Receivers; Motion.GetOwner()->GetComponents(Receivers);
    UOGSharedPoseAdaptationReceiver* Active=nullptr;
    for (auto* Receiver:Receivers) if (Receiver->bActive && Receiver->Controller.Get()==&Motion)
    {
        if (Active) { Error=TEXT("Several native consumers claim this body's pose adaptation channel."); return false; }
        Active=Receiver;
    }
    if (!Active) return true;
    for (const auto& Other:Motion.GetNativeParts())
        if (Other && Other.Get()!=&Part && Other->LeaderPoseComponent.Get()==&Part && !CanShareNativePose(Motion,Part,*Other))
        {
            Error=TEXT("The current leader/follower cohort needs distinct authored adaptation; the next source action will bind separate genuine rig drivers.");
            Active->Status=Error; return false;
        }
    const bool Captured=Active->Capture(Part,ProbePose,Out,Error); Active->Status=Captured?FString():Error; return Captured;
}
bool UOGSharedPoseAdaptationReceiver::CanShareNativePose(const UOGSharedMotionControllerComponent& Motion,
    const USkeletalMeshComponent& A,const USkeletalMeshComponent& B)
{
    if (&A==&B || !Motion.GetOwner()) return true;
    // Do not collapse independently authored rigs into one driver even when
    // their current rest topology happens to match.
    if (Motion.HasPartSourceRig(&A) || Motion.HasPartSourceRig(&B)) return false;
    // Imported clothing must retain its independent native pose/simulation.
    if ((A.GetSkeletalMeshAsset() && !A.GetSkeletalMeshAsset()->GetMeshClothingAssets().IsEmpty()) ||
        (B.GetSkeletalMeshAsset() && !B.GetSkeletalMeshAsset()->GetMeshClothingAssets().IsEmpty())) return false;
    TArray<UOGSharedPoseAdaptationReceiver*> Receivers; Motion.GetOwner()->GetComponents(Receivers);
    for (const auto* Receiver:Receivers) if (Receiver->bActive && Receiver->Controller.Get()==&Motion)
    {
        const auto* Left=Receiver->Parts.FindByPredicate([&](const auto& P){return P.Component.Get()==&A;});
        const auto* Right=Receiver->Parts.FindByPredicate([&](const auto& P){return P.Component.Get()==&B;});
        if (!Left || !Right || !Left->Balance.IsEmpty() || !Right->Balance.IsEmpty() ||
            Left->Masks!=Right->Masks || Left->Chains!=Right->Chains || Left->LimitBones!=Right->LimitBones) return false;
        for (const auto& Chain:Left->Chains)
            if (!Chain.IsEmpty() && !A.GetComponentTransform().Equals(B.GetComponentTransform())) return false;
    }
    return true;
}
void UOGSharedPoseAdaptationReceiver::EndPlay(const EEndPlayReason::Type Reason)
{ ReleaseDefinition(); Super::EndPlay(Reason); }
