#include "World/OGWorldConstructionComponent.h"
#include "World/OGWorldExplorationPoint.h"
#include "World/OGWorldSimulationReceiver.h"
#include "World/OGWorldSurfaceComponent.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "OGWorldLandmark.h"

bool UOGWorldConstructionComponent::PrepareLandmarkStep(FString& Error)
{
    const uint64 Generation=LoadGeneration;
    if (!NativeLandmarkNodes.IsValidIndex(NextLandmarkNode)) return false;
    const int32 Index=NativeLandmarkNodes[NextLandmarkNode];
    auto* Owner=GetOwner();
    auto* Store=Core.IsValid()?Core->GetWorldStore():nullptr;
    if (!IsValid(Owner) || !Store || !Definition || !Snapshot.Nodes.IsValidIndex(Index) ||
        !Frames.IsValidIndex(Index) || !IsValid(Frames[Index].Get()) || !Frames[Index]->IsRegistered()) return false;
    const auto& Node=Snapshot.Nodes[Index];
    const auto* Actions=LandmarkDefinitions.Find(Node.Archetype);
    if (!Actions || !Actions->IsValidIndex(NextLandmarkReference)) return false;
    // At most one referenced interaction per preparation step. An
    // archetype with many authored choices cannot monopolize one frame.
    const auto Id=(*Actions)[NextLandmarkReference++];
    if (NextLandmarkReference==Actions->Num()) { ++NextLandmarkNode; NextLandmarkReference=0; }
    auto* Library=UOGDefinitionLibrary::Get();
    auto* Action=Library?Cast<UOGWorldLandmarkDefinition>(Library->Resolve(UOGWorldExplorationDefinition::SystemId(),Id)):nullptr;
    if (Generation!=LoadGeneration || !Action)
    { Error=TEXT("The retained exploration dependency did not resolve."); return false; }
    FOGLandmarkBinding Binding;
    if (!Action->ValidateDefinition(Error) || Generation!=LoadGeneration ||
        !OGWorldLandmark::ReadBinding(*Store,*Action,Node.LocationId,Core->GetCanonicalWorldTick(),Binding,Error) ||
        Generation!=LoadGeneration || Binding.Construction!=ConstructionId || Binding.Receipt!=Snapshot.ReceiptId ||
        Binding.Anchor!=Snapshot.Request.ParentLocationId || Binding.Parent!=Node.ParentLocationId ||
        Binding.Ground!=Node.GroundReceipt || Action->SiteArchetype!=Node.Archetype) return false;
    if (!Binding.bSupported) return true;
    auto* Point=NewObject<UOGWorldExplorationPoint>(Owner,NAME_None,RF_Transient);
    if (!Point) { Error=TEXT("The native landmark contact could not be allocated."); return false; }
    Point->Construction=this; Point->ConstructionGeneration=Generation;
    Point->Landmark=Binding; Point->LandmarkAction=Action; Point->LandmarkSlot=Landmarks.Add(Point);
    if (const auto* Group=MeshGroups.Find(Node.Archetype))
    {
        if (!PreparedInstanceTransforms.IsValidIndex(*Group) || !SupportIndices.IsValidIndex(Index) ||
            !PreparedInstanceTransforms[*Group].IsValidIndex(SupportIndices[Index])) return false;
        Point->LandmarkInstance=PreparedInstanceTransforms[*Group][SupportIndices[Index]];
    }
    Point->DefinitionId=Action->DefinitionId; Point->FocusPriority=Action->FocusPriority;
    Point->ManualPrompt=Action->ActionPrompt; Point->bActivateOnOverlap=Action->bActivateOnEntry;
    Point->SetMobility(EComponentMobility::Movable);
    Point->SetGenerateOverlapEvents(false); Point->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    Point->SetCanEverAffectNavigation(false); Point->SetupAttachment(Frames[Index].Get());
    Point->SetRelativeTransform(FTransform(Action->InteractionRotation,Action->InteractionPivotCm,FVector::OneVector));
    Point->SetBoxExtent(Action->ContactHalfExtentCm,false);
    Owner->AddInstanceComponent(Point);
    if (Generation!=LoadGeneration || !IsValid(Point)) return false;
    Point->RegisterComponent();
    return Generation==LoadGeneration && IsValid(Point) && OwnsLandmark(*Point,false);
}

bool UOGWorldConstructionComponent::OwnsLandmark(const UOGWorldExplorationPoint& Point,bool Published) const
{
    const auto& Binding=Point.Landmark;
    const auto* Action=Point.LandmarkAction.Get();
    const auto* Index=NativeNodeIndices.Find(Binding.Site);
    if (!IsInGameThread() || bClearing || !Source || !Definition || !IsValid(GetOwner()) ||
        GetOwner()->IsActorBeingDestroyed() || !ParentFrame.IsValid() || !ParentFrame->IsAvailableForWorldPlacement() ||
        !Action || Point.ConstructionGeneration!=LoadGeneration || Point.Construction.Get()!=this ||
        !Landmarks.IsValidIndex(Point.LandmarkSlot) || Landmarks[Point.LandmarkSlot].Get()!=&Point ||
        !Index || !Snapshot.Nodes.IsValidIndex(*Index) || !Frames.IsValidIndex(*Index) || !SupportIndices.IsValidIndex(*Index) ||
        !Binding.bSupported || Binding.Construction!=ConstructionId || Binding.Receipt!=Snapshot.ReceiptId ||
        Binding.Anchor!=Snapshot.Request.ParentLocationId || Binding.Anchor!=ParentFrame->LocationId ||
        !Point.IsRegistered() || Point.GetOwner()!=GetOwner() || Point.DefinitionId!=Action->DefinitionId ||
        Point.bArrivalPoint || Point.bActivateOnOverlap!=Action->bActivateOnEntry ||
        Point.FocusPriority!=Action->FocusPriority || !Point.ManualPrompt.EqualTo(Action->ActionPrompt) ||
        Point.GetCollisionResponseToChannel(ECC_Pawn)!=ECR_Overlap || Point.GetGenerateOverlapEvents()!=Published ||
        Point.GetCollisionEnabled()!=(Published?ECollisionEnabled::QueryOnly:ECollisionEnabled::NoCollision) ||
        !Point.GetUnscaledBoxExtent().Equals(Action->ContactHalfExtentCm) ||
        !Point.GetRelativeTransform().Equals(FTransform(Action->InteractionRotation,Action->InteractionPivotCm,FVector::OneVector)))
        return false;
    const auto* Frame=Frames[*Index].Get();
    const auto& Node=Snapshot.Nodes[*Index];
    if (!IsValid(Frame) || !Frame->IsRegistered() || Frame->IsAvailableForWorldPlacement()!=Published ||
        Frame->GetAttachParent()!=ParentFrame.Get() || Point.GetAttachParent()!=Frame ||
        Frame->LocationId!=Binding.Site || Frame->GetOwner()!=GetOwner() || Node.LocationId!=Binding.Site ||
        Node.ParentLocationId!=Binding.Parent || Node.GroundReceipt!=Binding.Ground || Node.Archetype!=Action->SiteArchetype ||
        !Frame->GetRelativeTransform().Equals(FTransform(Node.RootLocalTransform.GetRotation(),
            Node.PhysicalFrame().GetTranslation(),FVector::OneVector)) ||
        !Point.GetComponentScale().Equals(FVector::OneVector)) return false;
    if (!Published) return true;
    if (bRefresh || Residency!=EOGWorldConstructionResidency::Ready) return false;
    const auto* Group=MeshGroups.Find(Node.Archetype);
    const int32 Slot=SupportIndices[*Index];
    if (!Group)
        return Surfaces.IsValidIndex(Slot) && IsValid(Surfaces[Slot].Get()) && Surfaces[Slot]->IsPublished() &&
            Surfaces[Slot]->GetArchetypeKey()==Node.Archetype;
    if (!Meshes.IsValidIndex(*Group) || !InstanceLocations.IsValidIndex(*Group) ||
        !InstanceLocations[*Group].IsValidIndex(Slot) || InstanceLocations[*Group][Slot]!=Binding.Site) return false;
    const auto* Mesh=Meshes[*Group].Get();
    const auto* Archetype=Definition->Archetypes.FindByPredicate([&](const auto& Entry){return Entry.Key==Node.Archetype;});
    FTransform Instance;
    return Archetype && IsValid(Mesh) && Mesh->IsRegistered() && Mesh->GetAttachParent()==ParentFrame.Get() &&
        Mesh->IsVisible() && Mesh->GetStaticMesh()==Archetype->Mesh.Get() &&
        Mesh->GetRelativeTransform().Equals(FTransform::Identity) &&
        Mesh->GetInstanceCount()==InstanceLocations[*Group].Num() && Mesh->GetInstanceTransform(Slot,Instance) &&
        Instance.Equals(Point.LandmarkInstance);
}
