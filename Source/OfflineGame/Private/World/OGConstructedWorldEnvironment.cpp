#include "World/OGWorldConstructionComponent.h"
#include "World/OGWorldSimulationReceiver.h"
#include "World/OGWorldSurfaceComponent.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "PhysicsEngine/BodyInstance.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "CollisionQueryParams.h"

bool UOGWorldConstructionComponent::HasAdmittedWorldContent() const
{
    if (!IsInGameThread() || !IsRegistered() || bClearing || !GetOwner() || GetOwner()->IsActorBeingDestroyed() ||
        !Definition || !Definition->Environment.bEnabled || !ConstructionId.IsValid() ||
        Snapshot.Request.RequestId!=ConstructionId || !Snapshot.ReceiptId.IsValid() ||
        !ParentFrame.IsValid() || ParentFrame->GetOwner()!=GetOwner() ||
        !ParentFrame->IsAvailableForWorldPlacement() || !ParentFrame->GetComponentTransform().IsValid() ||
        !ParentFrame->GetComponentScale().Equals(FVector::OneVector)) return false;
    auto* GI=GetWorld()?GetWorld()->GetGameInstance():nullptr;
    auto* Current=GI?GI->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
    auto* Store=Current?Current->GetWorldStore():nullptr; FString Error;
    return Current && Current==Core.Get() && Current->IsCoreReady() && Store && Store->IsOpen() &&
        !Store->IsWriteTransactionActive() && Source && Source->ValidateResidency(Error);
}

bool UOGWorldConstructionComponent::HasPublishedEnvironment() const
{
    if (!HasAdmittedWorldContent() || bRefresh || Residency!=EOGWorldConstructionResidency::Ready ||
        Preparation!=EPreparation::None || Frames.Num()!=Snapshot.Nodes.Num() ||
        (Meshes.IsEmpty() && Surfaces.IsEmpty())) return false;
    for (const auto& Frame:Frames)
        if (!IsValid(Frame.Get()) || !Frame->IsAvailableForWorldPlacement()) return false;
    for (const auto& Mesh:Meshes)
        if (!IsValid(Mesh.Get()) || !Mesh->IsRegistered()) return false;
    for (const auto& Surface:Surfaces)
        if (!IsValid(Surface.Get()) || !Surface->IsRegistered() || !Surface->IsPublished()) return false;
    return true;
}

bool UOGWorldConstructionComponent::IsWorldContentReadyForEntry() const
{
    return HasPublishedEnvironment() && Definition->Environment.bProvidesWorldEntry;
}

bool UOGWorldConstructionComponent::RequiresWorldEntryReadiness() const
{
    // The composition flag covers the interval before the source has loaded;
    // an admitted source may also explicitly claim entry responsibility.
    return bRequiredForWorldEntry || (Definition && Definition->Environment.bProvidesWorldEntry);
}

bool UOGWorldConstructionComponent::CoversWorldPosition(const FVector& Position) const
{
    if (Position.ContainsNaN() || !HasAdmittedWorldContent()) return false;
    const FVector Local=ParentFrame->GetComponentTransform().InverseTransformPosition(Position);
    if (Local.ContainsNaN()) return false;
    const auto& Domain=Definition->Environment;
    return Local.X>=Domain.BoundsMinimum.X && Local.X<=Domain.BoundsMaximum.X &&
        Local.Y>=Domain.BoundsMinimum.Y && Local.Y<=Domain.BoundsMaximum.Y &&
        Local.Z>=Domain.BoundsMinimum.Z && Local.Z<=Domain.BoundsMaximum.Z;
}

bool UOGWorldConstructionComponent::ResolveRecoveryPosition(FVector& Out) const
{
    // A geographic construction is not authority to invent a safe spawn,
    // checkpoint or recovery. The existing actual last-safe-body path remains.
    Out=FVector::ZeroVector; return false;
}

bool UOGWorldConstructionComponent::IsGroundStreaming() const
{
    return HasAdmittedWorldContent() && (bRefresh || Residency==EOGWorldConstructionResidency::Loading ||
        Residency==EOGWorldConstructionResidency::Realizing ||
        Surfaces.ContainsByPredicate([](const auto& Surface)
        { return IsValid(Surface.Get()) && !Surface->IsUnavailable() && !Surface->IsPublished(); }));
}

bool UOGWorldConstructionComponent::TraceEnvironmentGround(const FVector& Position,FHitResult& OutHit) const
{
    OutHit=FHitResult();
    if (!CoversWorldPosition(Position) || !HasPublishedEnvironment()) return false;
    const auto& Domain=Definition->Environment;
    const FVector Start=Position+FVector(0,0,Domain.GroundTraceAboveCentimeters);
    const FVector End=Position-FVector(0,0,Domain.GroundTraceBelowCentimeters);
    if (Start.ContainsNaN() || End.ContainsNaN()) return false;
    FCollisionQueryParams Params(SCENE_QUERY_STAT(OGConstructedGround),true);
    Params.bReturnFaceIndex=true; bool bFound=false;
    const auto Accept=[&](const FHitResult& Hit)
    {
        FOGEntityId Location;
        if (!FMath::IsFinite(Hit.Time) || Hit.ImpactPoint.ContainsNaN() || !ResolveHitLocation(Hit,Location)) return;
        if (!bFound || Hit.Time<OutHit.Time) { OutHit=Hit; bFound=true; }
    };
    for (const auto& Pair:MeshGroups)
    {
        const auto* Archetype=Definition->Archetypes.FindByPredicate([&](const auto& A){return A.Key==Pair.Key;});
        auto* Mesh=Meshes.IsValidIndex(Pair.Value)?Meshes[Pair.Value].Get():nullptr;
        if (!Archetype || Archetype->bWaterSurface || !IsValid(Mesh) || !Mesh->IsRegistered() ||
            !Mesh->K2_IsQueryCollisionEnabled()) continue;
        FHitResult Hit;
        if (Mesh->LineTraceComponent(Hit,Start,End,Params)) Accept(Hit);
    }
    for (const auto& Surface:Surfaces)
    {
        const auto* Archetype=Definition->Archetypes.FindByPredicate([&](const auto& A){return A.Key==Surface->GetArchetypeKey();});
        if (!Archetype || Archetype->bWaterSurface) continue;
        FHitResult Hit;
        if (Surface->TracePublishedSurface(Start,End,Hit)) Accept(Hit);
    }
    return bFound;
}

bool UOGWorldConstructionComponent::QueryEnvironmentWater(const FVector& Position,float& OutSurfaceZ) const
{
    FOGWorldWaterState State;
    const bool Found=QueryEnvironmentWaterState(Position,State);
    OutSurfaceZ=Found?State.SurfaceZ:0.0f;
    return Found;
}

bool UOGWorldConstructionComponent::ProbeEcologyHabitat(const FOGEntityId& Parent,const FVector& Position,
    bool Water,FHitResult& Hit,double& Depth) const
{
    Hit={}; Depth=0;
    if (bRefresh || Residency!=EOGWorldConstructionResidency::Ready || !CoversWorldPosition(Position)) return false;
    const auto* Index=NativeNodeIndices.Find(Parent);
    if (!Index || !Snapshot.Nodes.IsValidIndex(*Index) || !SupportIndices.IsValidIndex(*Index) ||
        !Frames.IsValidIndex(*Index) || !IsValid(Frames[*Index].Get()) || !Frames[*Index]->IsAvailableForWorldPlacement()) return false;
    const auto& Node=Snapshot.Nodes[*Index];
    const auto* A=Definition->Archetypes.FindByPredicate([&](const auto& Entry){return Entry.Key==Node.Archetype;});
    if (!A || Node.LocationId!=Parent || A->bWaterSurface!=Water) return false;
    const auto Slot=SupportIndices[*Index];
    const auto& Limits=Definition->Environment;
    const FVector Start=Position+FVector(0,0,Limits.GroundTraceAboveCentimeters+(Water?A->WaterDepthCentimeters:0.));
    const FVector End=Position-FVector(0,0,Limits.GroundTraceBelowCentimeters);
    if (!Start.IsFinite() || !End.IsFinite()) return false;
    if (A->Surface.Topology!=EOGWorldSurfaceTopology::None)
    {
        auto* Surface=Surfaces.IsValidIndex(Slot)?Surfaces[Slot].Get():nullptr;
        int32 Face=INDEX_NONE; FOGEntityId Location;
        if (!IsValid(Surface) || !Surface->IsPublished() || !Surface->TracePublishedSurface(Start,End,Hit) ||
            !Surface->ResolveHit(Hit,Location,Face) || Location!=Parent) return false;
    }
    else
    {
        const auto* Group=MeshGroups.Find(Node.Archetype);
        if (!Group || !InstanceLocations.IsValidIndex(*Group) || !InstanceLocations[*Group].IsValidIndex(Slot) ||
            InstanceLocations[*Group][Slot]!=Parent || !Meshes.IsValidIndex(*Group)) return false;
        auto* Mesh=Meshes[*Group].Get();
        if (!IsValid(Mesh) || !Mesh->IsRegistered() || !Mesh->K2_IsQueryCollisionEnabled()) return false;
        const auto* Body=Mesh->GetBodyInstance(NAME_None,false,Slot);
        if (!Body || !Body->IsValidBodyInstance() || !Body->LineTrace(Hit,Start,End,true,false) ||
            Hit.GetComponent()!=Mesh || Hit.Item!=Slot) return false;
    }
    Depth=A->WaterDepthCentimeters;
    return Hit.bBlockingHit && Hit.ImpactPoint.IsFinite() && Hit.ImpactNormal.IsFinite() &&
        Hit.ImpactNormal.Z>0 && Hit.GetActor()==GetOwner();
}

bool UOGWorldConstructionComponent::QueryEnvironmentWaterState(const FVector& Position,FOGWorldWaterState& Out) const
{
    Out={};
    if (!CoversWorldPosition(Position) || !HasPublishedEnvironment()) return false;
    const auto& Domain=Definition->Environment;
    const FBox Bounds=FBox(Domain.BoundsMinimum,Domain.BoundsMaximum).TransformBy(ParentFrame->GetComponentTransform());
    // Query the actual source-native footprint, including holes and persisted
    // face removal. Bounds only limit the trace; they never become water geometry.
    const FVector Start(Position.X,Position.Y,Bounds.Max.Z+Domain.GroundTraceAboveCentimeters);
    const FVector End(Position.X,Position.Y,Bounds.Min.Z-Domain.GroundTraceBelowCentimeters);
    if (Start.ContainsNaN() || End.ContainsNaN()) return false;
    FOGEntityId WaterLocation; bool bFound=false,bAmbiguous=false;
    const auto Accept=[&](const FHitResult& Hit,const FOGWorldConstructionArchetype& Archetype)
    {
        FOGEntityId Location;
        if (!FMath::IsFinite(Hit.Time) || Hit.ImpactPoint.ContainsNaN() || Hit.ImpactNormal.ContainsNaN() ||
            Hit.ImpactNormal.Z<=0.0 || FMath::Abs(Hit.ImpactPoint.Z)>MAX_flt ||
            Position.Z<Hit.ImpactPoint.Z-Archetype.WaterDepthCentimeters || !ResolveHitLocation(Hit,Location)) return;
        // Distinct overlapping water bodies require their actual resolution
        // authority. Array order cannot choose a physical medium for the body.
        if (bFound && WaterLocation!=Location) { bAmbiguous=true; return; }
        // A hit on an actual instance resolves to the retained native
        // Location frame. Current is a physical vector, not mesh-scale art.
        const auto* NodeIndex=NativeNodeIndices.Find(Location);
        if (!NodeIndex) return;
        const int32 Index=*NodeIndex;
        if (!Snapshot.Nodes.IsValidIndex(Index) || Snapshot.Nodes[Index].LocationId!=Location) return;
        const auto* Frame=Frames.IsValidIndex(Index)?Frames[Index].Get():nullptr;
        if (!IsValid(Frame) || !Frame->IsRegistered() || !Frame->IsAvailableForWorldPlacement()) return;
        // The source current is local to the water constituent. Catchment
        // flow is measured in construction-root space; never rotate it by
        // decorative instance orientation or apply mesh scale twice.
        const FVector Flow=Frame->GetComponentTransform().TransformVectorNoScale(Archetype.WaterCurrentLocalCentimetersPerSecond)
            +ParentFrame->GetComponentTransform().TransformVectorNoScale(Snapshot.Nodes[Index].CatchmentCurrentRoot);
        if (Flow.ContainsNaN()) return;
        WaterLocation=Location; Out.SurfaceZ=static_cast<float>(Hit.ImpactPoint.Z);
        Out.DepthCentimeters=Archetype.WaterDepthCentimeters;
        Out.CurrentWorldCentimetersPerSecond=Flow;
        Out.CurrentResponsePerSecond=Archetype.WaterCurrentResponsePerSecond;
        bFound=true;
    };
    for (const auto& Pair:MeshGroups)
    {
        const auto* Archetype=Definition->Archetypes.FindByPredicate([&](const auto& A){return A.Key==Pair.Key;});
        auto* Mesh=Meshes.IsValidIndex(Pair.Value)?Meshes[Pair.Value].Get():nullptr;
        if (!Archetype || !Archetype->bWaterSurface || !IsValid(Mesh) || !Mesh->IsRegistered() ||
            !Mesh->K2_IsQueryCollisionEnabled()) continue;
        // The entire instanced component's nearest hit would hide a second
        // overlapping canonical water body of the same source archetype.
        // Ask each actual retained physics body and keep its native Item ID.
        for (int32 Instance=0;Instance<Mesh->GetInstanceCount();++Instance)
        {
            const auto* Body=Mesh->GetBodyInstance(NAME_None,false,Instance); FHitResult Hit;
            if (Body && Body->IsValidBodyInstance() && Body->LineTrace(Hit,Start,End,true,false) &&
                Hit.GetComponent()==Mesh && Hit.Item==Instance) Accept(Hit,*Archetype);
        }
    }
    for (const auto& Surface:Surfaces)
    {
        const auto* Archetype=Definition->Archetypes.FindByPredicate([&](const auto& A){return A.Key==Surface->GetArchetypeKey();});
        if (!Archetype || !Archetype->bWaterSurface) continue;
        FHitResult Hit;
        if (Surface->TracePublishedSurface(Start,End,Hit)) Accept(Hit,*Archetype);
    }
    if (!bFound || bAmbiguous) { Out={}; return false; }
    return true;
}
