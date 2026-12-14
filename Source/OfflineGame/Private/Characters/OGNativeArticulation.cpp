#include "OGNativeArticulation.h"

#include "Components/SkeletalMeshComponent.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Engine/SkeletalMesh.h"
#include "GameFramework/Actor.h"
#include "Misc/ScopeExit.h"
#include "PhysicsEngine/BodyInstance.h"
#include "PhysicsEngine/ConstraintInstance.h"
#include "PhysicsEngine/PhysicsAsset.h"
#include "PhysicsEngine/PhysicsConstraintTemplate.h"
#include "PhysicsEngine/SkeletalBodySetup.h"

namespace OGArticulation
{
bool Reject(FString& Error,const TCHAR* Why) { Error=Why; return false; }

bool Below(const FOGCharacterAppearancePart& Part,FName Bone,FName Parent)
{
    int32 I=Part.BoneNames.IndexOfByKey(Bone);
    while (Part.BoneNames.IsValidIndex(I))
    {
        if (Part.BoneNames[I]==Parent) return true;
        if (!Part.BoneParentIndices.IsValidIndex(I) || Part.BoneParentIndices[I]>=I) break;
        I=Part.BoneParentIndices[I];
    }
    return false;
}

bool NativeBodies(USkeletalMeshComponent& Component,const FOGCharacterArticulatedBranch& Contract,
    bool bSimulating,FString& Error)
{
    auto* Anchor=Component.GetBodyInstance(Contract.AnchorBody,false);
    if (!Anchor || !Anchor->IsValidBodyInstance() || Anchor->IsInstanceSimulatingPhysics())
        return Reject(Error,TEXT("A secondary branch lost its kinematic support body."));
    for (int32 I=0;I<Contract.DrivenBodies.Num();++I)
    {
        auto* Instance=Component.GetBodyInstance(Contract.DrivenBodies[I],false);
        auto* Joint=Component.FindConstraintInstance(Contract.Constraints[I]);
        if (!Instance || !Instance->IsValidBodyInstance() || Instance->IsInstanceSimulatingPhysics()!=bSimulating ||
            !Joint || !Joint->IsValidConstraintInstance() || Joint->IsBroken())
            return Reject(Error,TEXT("The native secondary chain lost a real body or its authored constraint."));
    }
    return true;
}

void Suspend(FOGNativeArticulation::FBranch& Branch)
{
    auto* Mesh=Branch.Mesh.Get();
    if (Mesh && Mesh->IsRegistered() && Branch.bSimulating && Mesh->GetSkeletalMeshAsset()==Branch.SourceMesh.Get() &&
        Mesh->GetPhysicsAsset()==Branch.SourcePhysics.Get())
    {
        Mesh->SetAllBodiesBelowPhysicsBlendWeight(Branch.Contract.RootBone,0.f,false,true);
        Mesh->SetAllBodiesBelowSimulatePhysics(Branch.Contract.RootBone,false,true);
    }
    Branch.bSimulating=false; Branch.Weight=0.f;
    Branch.Continuity.Reset(); Branch.PreviousWeight=0.f;
}

void Capture(const FOGNativeArticulation* Previous,FOGNativeArticulation::FBranch& Branch)
{
    if (!Previous || !Branch.Mesh.IsValid()) return;
    auto* Mesh=Branch.Mesh.Get(); const auto& C=Branch.Contract;
    const auto* Prior=Previous->Branches.FindByPredicate([&](const auto& Old)
    {
        auto* Body=Old.Mesh.Get();
        return Old.bSimulating && Body && Body->IsRegistered() && Old.Part==Branch.Part &&
            Body->GetOwner()==Mesh->GetOwner() && Body->GetPhysicsAsset()==Mesh->GetPhysicsAsset() &&
            Body->GetSkeletalMeshAsset()==Mesh->GetSkeletalMeshAsset() && Old.Contract.RootBone==C.RootBone &&
            Old.Contract.AnchorBody==C.AnchorBody && Old.Contract.DrivenBodies==C.DrivenBodies &&
            Old.Contract.Constraints==C.Constraints;
    });
    if (!Prior) return;
    auto* Old=Prior->Mesh.Get(); FString Error;
    if (!NativeBodies(*Old,C,true,Error)) return;
    const auto Anchor=Old->GetBodyInstance(C.AnchorBody,false)->GetUnrealWorldTransform();
    if (!Anchor.IsValid()) return;
    TArray<FOGNativeArticulation::FBody> Bodies;
    for (FName Name:C.DrivenBodies)
    {
        auto* Body=Old->GetBodyInstance(Name,false);
        auto& Value=Bodies.AddDefaulted_GetRef();
        Value.Transform=Body->GetUnrealWorldTransform();
        Value.Linear=Body->GetUnrealWorldVelocity();
        Value.Angular=Body->GetUnrealWorldAngularVelocityInRadians();
        if (!Value.Transform.IsValid() || !Value.Linear.IsFinite() || !Value.Angular.IsFinite()) return;
    }
    Branch.PriorFrame=Anchor; Branch.Continuity=MoveTemp(Bodies);
    Branch.PreviousWeight=FMath::Min(C.PhysicsWeight,Prior->Weight);
}

bool Begin(FOGNativeArticulation::FBranch& Branch,FString& Error)
{
    auto* Mesh=Branch.Mesh.Get(); const auto& Contract=Branch.Contract;
    if (!Mesh || !NativeBodies(*Mesh,Contract,false,Error)) return false;
    Mesh->SetAllBodiesBelowSimulatePhysics(Contract.RootBone,true,true);
    Branch.bSimulating=true;
    if (!NativeBodies(*Mesh,Contract,true,Error)) { Suspend(Branch); return false; }
    // Carry state only at the exact same physical anchor. A changed root,
    // support, privacy layer, shape or body plan starts from the actual new
    // animation pose, never from a displaced prior simulation.
    if (Branch.Continuity.Num()==Contract.DrivenBodies.Num() &&
        Mesh->GetBodyInstance(Contract.AnchorBody,false)->GetUnrealWorldTransform().Equals(Branch.PriorFrame))
    {
        for (int32 I=0;I<Contract.DrivenBodies.Num();++I)
        {
            const auto& State=Branch.Continuity[I]; const FName Bone=Contract.DrivenBodies[I];
            auto* Instance=Mesh->GetBodyInstance(Bone,false);
            Instance->SetBodyTransform(State.Transform,ETeleportType::TeleportPhysics,false);
            Mesh->SetPhysicsLinearVelocity(State.Linear,false,Bone);
            Mesh->SetPhysicsAngularVelocityInRadians(State.Angular,false,Bone);
        }
        Branch.Weight=Branch.PreviousWeight;
    }
    Branch.Continuity.Reset();
    Mesh->SetAllBodiesBelowPhysicsBlendWeight(Contract.RootBone,Branch.Weight,false,true);
    return true;
}
}

bool FOGNativeArticulation::Validate(const FOGCharacterAppearancePart& Part,const UPhysicsAsset* Asset,FString& Error)
{
    using namespace OGArticulation;
    if (Part.ArticulatedBranches.IsEmpty()) return true;
    if (Part.PhysicsAsset.IsNull() || Part.QueryBlockingChannels.IsEmpty() ||
        Part.BoneNames.Num()!=Part.BoneParentIndices.Num())
        return Reject(Error,TEXT("Articulation needs a measured hierarchy, exact physics asset and collision channels."));
    TSet<FName> Driven,Constraints,Anchors;
    TMap<FName,const USkeletalBodySetup*> Bodies;
    if (Asset)
    {
        if (Part.PhysicsAsset.ToSoftObjectPath()!=FSoftObjectPath(Asset))
            return Reject(Error,TEXT("Articulation requires the exact native physics asset."));
        for (const auto& Setup:Asset->SkeletalBodySetups)
        {
            if (!Setup || !Part.BoneNames.Contains(Setup->BoneName) || Bodies.Contains(Setup->BoneName) ||
                Setup->AggGeom.GetElementCount()==0 || Setup->PhysicsType==PhysType_Simulated)
                return Reject(Error,TEXT("Every body must be unique, shaped and able to start kinematic."));
            Bodies.Add(Setup->BoneName,Setup.Get());
        }
    }
    for (const auto& Branch:Part.ArticulatedBranches)
    {
        if (Branch.RootBone.IsNone() || Branch.AnchorBody.IsNone() || Branch.RootBone==Branch.AnchorBody ||
            !Below(Part,Branch.RootBone,Branch.AnchorBody) || !Branch.DrivenBodies.Contains(Branch.RootBone) ||
            !Part.BoneNames.Contains(Branch.AnchorBody) || Branch.DrivenBodies.Num()!=Branch.Constraints.Num() ||
            !FMath::IsFinite(Branch.PhysicsWeight) || Branch.PhysicsWeight<=0 || Branch.PhysicsWeight>1 ||
            !FMath::IsFinite(Branch.BlendSeconds) || Branch.BlendSeconds<0 || Branch.MaximumLOD<INDEX_NONE ||
            (Asset && !Bodies.Contains(Branch.AnchorBody)))
            return Reject(Error,TEXT("An articulated subtree needs its actual anchor, matching joints and finite weights."));
        Anchors.Add(Branch.AnchorBody);
        for (int32 I=0;I<Branch.DrivenBodies.Num();++I)
        {
            const auto Bone=Branch.DrivenBodies[I],Joint=Branch.Constraints[I];
            if (Bone.IsNone() || Joint.IsNone() || Driven.Contains(Bone) || Constraints.Contains(Joint) ||
                !Below(Part,Bone,Branch.RootBone))
                return Reject(Error,TEXT("Overlapping, unbound or repeated articulation sources."));
            Driven.Add(Bone); Constraints.Add(Joint);
            if (!Asset) continue;
            const auto* Setup=Bodies.FindRef(Bone);
            if (!Setup || Setup->PhysicsType==PhysType_Kinematic ||
                (Setup->DefaultInstance.GetCollisionEnabled(false)!=ECollisionEnabled::PhysicsOnly &&
                    Setup->DefaultInstance.GetCollisionEnabled(false)!=ECollisionEnabled::QueryAndPhysics))
                return Reject(Error,TEXT("The selected driven bone has no eligible physical body."));
            int32 Parent=Part.BoneParentIndices[Part.BoneNames.IndexOfByKey(Bone)];
            while (Part.BoneNames.IsValidIndex(Parent) && !Bodies.Contains(Part.BoneNames[Parent]))
            {
                const int32 Next=Part.BoneParentIndices[Parent];
                if (Next>=Parent) return Reject(Error,TEXT("Invalid physics parent chain."));
                Parent=Next;
            }
            if (!Part.BoneNames.IsValidIndex(Parent)) return Reject(Error,TEXT("A driven bone has no physical parent."));
            const auto Support=Part.BoneNames[Parent];
            if ((Bone==Branch.RootBone && Support!=Branch.AnchorBody) ||
                (Bone!=Branch.RootBone && !Branch.DrivenBodies.Contains(Support)))
                return Reject(Error,TEXT("An articulated branch would cross a separate physical support."));
            const FConstraintInstance* Instance=nullptr;
            for (const auto& Source:Asset->ConstraintSetup)
            {
                if (!Source || Source->DefaultInstance.JointName!=Joint) continue;
                if (Instance) return Reject(Error,TEXT("The selected physics joint is ambiguous."));
                Instance=&Source->DefaultInstance;
            }
            if (!Instance || !((Instance->ConstraintBone1==Bone && Instance->ConstraintBone2==Support) ||
                (Instance->ConstraintBone1==Support && Instance->ConstraintBone2==Bone)) ||
                (Instance->GetLinearXMotion()==LCM_Free && Instance->GetLinearYMotion()==LCM_Free &&
                    Instance->GetLinearZMotion()==LCM_Free))
                return Reject(Error,TEXT("The selected joint does not physically constrain this body to its parent."));
        }
        for (const auto& Entry:Bodies)
            if (Below(Part,Entry.Key,Branch.RootBone) && !Branch.DrivenBodies.Contains(Entry.Key))
                return Reject(Error,TEXT("Subtree simulation cannot take ownership of an undeclared body."));
    }
    for (FName Anchor:Anchors) if (Driven.Contains(Anchor))
        return Reject(Error,TEXT("A moving limb cannot also be a kinematic branch anchor."));
    return true;
}

ECollisionEnabled::Type FOGNativeArticulation::Collision(const FOGCharacterAppearancePart& Part)
{
    if (!Part.ArticulatedBranches.IsEmpty()) return ECollisionEnabled::QueryAndPhysics;
    return Part.QueryBlockingChannels.IsEmpty()?ECollisionEnabled::NoCollision:ECollisionEnabled::QueryOnly;
}

bool FOGNativeArticulation::Independent(const FOGCharacterAppearanceWardrobe& Wardrobe)
{
    return Wardrobe.Parts.ContainsByPredicate([](const auto& Part)
    {return !Part.ArticulatedBranches.IsEmpty() || Part.bRequireNativeCloth;});
}

bool FOGNativeArticulation::Stage(USkeletalMeshComponent& Component,const FOGCharacterAppearancePart& Part,
    const FOGNativeArticulation* Previous,FString& Error)
{
    if (Part.ArticulatedBranches.IsEmpty()) return true;
    if (!Component.IsRegistered() || !Component.bHiddenInGame || Component.GetVisibleFlag() ||
        Component.GetGenerateOverlapEvents() || !Component.GetPhysicsAsset() ||
        !Validate(Part,Component.GetPhysicsAsset(),Error)) return false;
    // Instantiate and inspect actual bodies/constraints while hidden, without
    // a collision response, overlap events, gravity-driven simulation or any
    // movement input. Remove the provisional state before returning.
    const auto Responses=Component.GetCollisionResponseToChannels();
    Component.SetCollisionResponseToAllChannels(ECR_Ignore);
    ON_SCOPE_EXIT
    {
        if (IsValid(&Component))
        {
            Component.SetCollisionEnabled(ECollisionEnabled::NoCollision);
            Component.SetCollisionResponseToChannels(Responses);
        }
    };
    Component.SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
    if (!IsValid(&Component) || !Component.IsRegistered() || !Component.IsPhysicsStateCreated())
        return OGArticulation::Reject(Error,TEXT("Native articulation could not prepare its actual physical state."));
    for (const auto& Contract:Part.ArticulatedBranches)
    {
        if (!OGArticulation::NativeBodies(Component,Contract,false,Error)) return false;
        auto& Branch=Branches.AddDefaulted_GetRef();
        Branch.Mesh=&Component; Branch.Part=Part.PartId; Branch.Contract=Contract;
        Branch.SourceMesh=Component.GetSkeletalMeshAsset(); Branch.SourcePhysics=Component.GetPhysicsAsset();
        OGArticulation::Capture(Previous,Branch);
    }
    return true;
}

bool FOGNativeArticulation::Owns(const UPrimitiveComponent* Part) const
{
    const auto* Mesh=Cast<USkeletalMeshComponent>(Part);
    if (!Mesh || !Mesh->GetPhysicsAsset() || !Branches.ContainsByPredicate([&](const auto& B)
        { return B.Mesh.Get()==Part && Mesh->GetSkeletalMeshAsset()==B.SourceMesh.Get() &&
            Mesh->GetPhysicsAsset()==B.SourcePhysics.Get(); })) return false;
    for (const auto& Setup:Mesh->GetPhysicsAsset()->SkeletalBodySetups)
    {
        if (!Setup) return false;
        auto* Instance=Mesh->GetBodyInstance(Setup->BoneName,false);
        if (Instance && Instance->IsInstanceSimulatingPhysics() && !Branches.ContainsByPredicate([&](const auto& B)
            { return B.Mesh.Get()==Part && B.bSimulating && B.Contract.DrivenBodies.Contains(Setup->BoneName); }))
            return false; // No third party may turn this into an unowned whole-body simulation.
    }
    return true;
}

void FOGNativeArticulation::Describe(FJsonObject& Payload) const
{
    if (Branches.IsEmpty()) return;
    TArray<TSharedPtr<FJsonValue>> Rows;
    for (const auto& Branch:Branches)
    {
        auto Record=MakeShared<FJsonObject>();
        Record->SetStringField(TEXT("part_id"),Branch.Part.ToString());
        Record->SetStringField(TEXT("root"),Branch.Contract.RootBone.ToString());
        Record->SetStringField(TEXT("anchor"),Branch.Contract.AnchorBody.ToString());
        if (auto* Mesh=Branch.Mesh.Get(); Mesh && Mesh->GetPhysicsAsset())
            Record->SetStringField(TEXT("physics_asset"),Mesh->GetPhysicsAsset()->GetPathName());
        TArray<TSharedPtr<FJsonValue>> Links;
        for (int32 I=0;I<Branch.Contract.DrivenBodies.Num();++I)
        {
            auto Link=MakeShared<FJsonObject>();
            Link->SetStringField(TEXT("body"),Branch.Contract.DrivenBodies[I].ToString());
            Link->SetStringField(TEXT("constraint"),Branch.Contract.Constraints[I].ToString());
            Links.Add(MakeShared<FJsonValueObject>(Link));
        }
        Record->SetArrayField(TEXT("links"),MoveTemp(Links)); Rows.Add(MakeShared<FJsonValueObject>(Record));
    }
    Payload.SetArrayField(TEXT("prepared_articulations"),MoveTemp(Rows));
}

bool FOGNativeArticulation::Update(float Seconds,bool bThermal,FString& Error)
{
    using namespace OGArticulation;
    if (!FMath::IsFinite(Seconds) || Seconds<0) return Reject(Error,TEXT("Invalid native articulation time."));
    for (auto& Branch:Branches)
    {
        auto* Part=Branch.Mesh.Get();
        if (!Part || !Part->IsRegistered() || !IsValid(Part->GetOwner()) || !Part->GetPhysicsAsset() ||
            Part->GetSkeletalMeshAsset()!=Branch.SourceMesh.Get() || Part->GetPhysicsAsset()!=Branch.SourcePhysics.Get() ||
            Part->LeaderPoseComponent.IsValid())
            return Reject(Error,TEXT("A moving part requires its actual independent registered skeletal mesh."));
        const auto& Contract=Branch.Contract;
        const bool Present=Part->GetVisibleFlag() && !Part->bHiddenInGame && !Part->GetOwner()->IsHidden() &&
            Part->GetOwner()->GetActorEnableCollision() && Part->GetCollisionEnabled()==ECollisionEnabled::QueryAndPhysics;
        const bool Available=Present && (!Contract.bSuspendOffscreen || Part->WasRecentlyRendered(0.5f)) &&
            (!Contract.bSuspendInThermalProfile || !bThermal) &&
            (Contract.MaximumLOD==INDEX_NONE || Part->GetPredictedLODLevel()<=Contract.MaximumLOD);
        if (!Present) { Suspend(Branch); continue; }
        if (!Available && !Branch.bSimulating) { Branch.Continuity.Reset(); continue; }
        if (!Branch.bSimulating && !Begin(Branch,Error)) return false;
        if (!NativeBodies(*Part,Contract,true,Error)) return false;
        const float Goal=Available?Contract.PhysicsWeight:0.f;
        const float Weight=Contract.BlendSeconds<=0?Goal:FMath::FInterpConstantTo(Branch.Weight,Goal,
            Seconds,Contract.PhysicsWeight/Contract.BlendSeconds);
        if (Weight!=Branch.Weight)
        {
            Branch.Weight=Weight;
            Part->SetAllBodiesBelowPhysicsBlendWeight(Contract.RootBone,Weight,false,true);
        }
        if (!Available && Weight<=0.f) Suspend(Branch);
    }
    return true;
}

void FOGNativeArticulation::Stop(const UPrimitiveComponent* Part)
{
    for (auto& Branch:Branches) if (!Part || Branch.Mesh.Get()==Part) OGArticulation::Suspend(Branch);
}
