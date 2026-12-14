#include "World/OGWorldConstruction.h"
#include "World/OGEcologyActivity.h"
#include "World/OGSettlementCharter.h"
#include "OGWorldLandmark.h"
#include "OGWorldCatchment.h"
#include "World/OGEcologyHarvest.h"
#include "World/OGEcologyPopulation.h"
#include "OGSovereigntyJson.h"
#include "Random/OGDeterministicRng.h"
#include <cmath>

namespace
{
bool Failure(FString& Error,const TCHAR* Message) { Error=Message; return false; }
bool UsesAnchors(EOGWorldPlacement Placement)
{ return Placement==EOGWorldPlacement::AuthoredAnchors || Placement==EOGWorldPlacement::ParentHeightFieldAnchors; }
bool UsesParentSurface(EOGWorldPlacement Placement)
{ return Placement==EOGWorldPlacement::ParentHeightFieldAnchors || Placement==EOGWorldPlacement::ParentHeightFieldVolume; }
uint64 Draw(FOGDeterministicRng& Rng,uint64 Bound)
{
    // Rejection removes modulo bias without a platform-dependent distribution.
    const uint64 Threshold=(uint64(0)-Bound)%Bound;
    uint64 Value; do { Value=Rng.NextUInt64(); } while (Value<Threshold);
    return Value%Bound;
}
uint64 SeedFor(const FOGWorldConstructionRequest& Request,const FString& Key)
{
    const FString Digest=FMD5::HashAnsiString(*(Request.RequestId.ToString()+TEXT(":")+LexToString(Request.Seed)+TEXT(":")+Key));
    return FCString::Strtoui64(*Digest.Left(16),nullptr,16);
}

/** An order-statistic view of the original sorted anchor indices. Removing a
 * rank is exactly the old Candidates.RemoveAt(rank), without copying the
 * remaining anchor array for every node. Rejected trials are restored after
 * the node; only its accepted anchor remains unavailable. */
class FAnchorAvailability
{
public:
    explicit FAnchorAvailability(int32 Count,const FThreadSafeBool* Cancellation=nullptr):Remaining(Count)
    {
        Tree.SetNumUninitialized(Count);
        for (int32 Index=0;Index<Count;++Index)
        {
            if (Cancellation && *Cancellation) return;
            const uint32 OneBased=static_cast<uint32>(Index)+1u;
            Tree[Index]=static_cast<int32>(OneBased & (~OneBased+1u));
        }
        if (Count>0) { HighestStep=1; while (HighestStep<=Count/2) HighestStep*=2; }
    }
    int32 Num() const { return Remaining; }
    int32 Take(int32 Rank)
    {
        if (Rank<0 || Rank>=Remaining) return INDEX_NONE;
        int32 Index=-1,Prefix=Rank+1;
        for (int32 Step=HighestStep;Step>0;Step/=2)
        {
            const int64 Next=static_cast<int64>(Index)+Step;
            if (Next<Tree.Num() && Tree[static_cast<int32>(Next)]<Prefix)
            { Index=static_cast<int32>(Next); Prefix-=Tree[Index]; }
        }
        const int32 Anchor=Index+1;
        Add(Anchor,-1); return Anchor;
    }
    void Restore(int32 Anchor) { Add(Anchor,1); }
private:
    TArray<int32> Tree;
    int32 Remaining=0,HighestStep=0;
    void Add(int32 Anchor,int32 Delta)
    {
        Remaining+=Delta;
        for (int32 Index=Anchor;Index<Tree.Num();)
        {
            Tree[Index]+=Delta;
            const int64 Next=static_cast<int64>(Index)|(static_cast<int64>(Index)+1);
            if (Next>=Tree.Num()) break;
            Index=static_cast<int32>(Next);
        }
    }
};

struct FPlacementCell
{
    int64 X=0,Y=0,Z=0;
    bool operator==(const FPlacementCell& Other) const
    { return X==Other.X && Y==Other.Y && Z==Other.Z; }
    friend uint32 GetTypeHash(const FPlacementCell& Cell)
    { return HashCombine(HashCombine(::GetTypeHash(Cell.X),::GetTypeHash(Cell.Y)),::GetTypeHash(Cell.Z)); }
};

/** Conservative candidate indexing only. The final acceptance predicate is
 * the unchanged exact FVector squared-distance comparison. Unrepresentable
 * cells fall back to the original scan, never a different placement policy. */
class FPlacementSpacing
{
public:
    explicit FPlacementSpacing(double Distance):DistanceSquared(FMath::Square(Distance)),CellWidth(2.0*Distance) {}
    bool Conflicts(const FVector& Position) const
    {
        if (DistanceSquared==0.0) return false;
        const auto Near=[&](int32 Index){return FVector::DistSquared(Positions[Index],Position)<DistanceSquared;};
        FPlacementCell Cell;
        if (!TryCell(Position,Cell))
            return Positions.ContainsByPredicate([&](const FVector& Previous){return FVector::DistSquared(Previous,Position)<DistanceSquared;});
        for (int32 Index:Unindexed) if (Near(Index)) return true;
        // A cell is twice the separation. An additional one-cell halo covers
        // floating division at cell edges; it cannot change the final check.
        for (int32 X=-2;X<=2;++X) for (int32 Y=-2;Y<=2;++Y) for (int32 Z=-2;Z<=2;++Z)
            if (const auto* Candidates=Cells.Find({Cell.X+X,Cell.Y+Y,Cell.Z+Z}))
                for (int32 Index:*Candidates) if (Near(Index)) return true;
        return false;
    }
    void Add(const FVector& Position)
    {
        if (DistanceSquared==0.0) return;
        const int32 Index=Positions.Add(Position); FPlacementCell Cell;
        if (TryCell(Position,Cell)) Cells.FindOrAdd(Cell).Add(Index);
        else Unindexed.Add(Index);
    }
private:
    double DistanceSquared=0.0,CellWidth=0.0;
    TArray<FVector> Positions;
    TArray<int32> Unindexed;
    TMap<FPlacementCell,TArray<int32>> Cells;
    bool TryCell(const FVector& Position,FPlacementCell& Out) const
    {
        if (CellWidth<=0.0 || !FMath::IsFinite(CellWidth) || Position.ContainsNaN()) return false;
        const double X=Position.X/CellWidth,Y=Position.Y/CellWidth,Z=Position.Z/CellWidth;
        // Far below int64 and double's adjacent-integer boundary. Extreme
        // source coordinates remain supported by the exact linear fallback.
        constexpr double Limit=281474976710656.0; // 2^48, numerical indexing only.
        if (!FMath::IsFinite(X) || !FMath::IsFinite(Y) || !FMath::IsFinite(Z) ||
            FMath::Abs(X)>Limit || FMath::Abs(Y)>Limit || FMath::Abs(Z)>Limit) return false;
        Out={static_cast<int64>(std::floor(X)),static_cast<int64>(std::floor(Y)),static_cast<int64>(std::floor(Z))};
        return true;
    }
};
}

bool UOGWorldConstructionDefinition::ValidateDefinition_Implementation(FString& Error) const
{
    if (!Super::ValidateDefinition_Implementation(Error) || System!=SystemId() ||
        OriginalSourceReference.TrimStartAndEnd().IsEmpty() || AllowedCauseEventTypes.IsEmpty() ||
        Archetypes.IsEmpty() || Layers.IsEmpty() || !FOGStrategicRuleExecution::ValidatePredicate(EligibilityJson,Error))
    { if (Error.IsEmpty()) Error=TEXT("World construction requires its sourced grammar, explicit causal admission and executable eligibility."); return false; }
    for (const auto Kind:AllowedCauseEventTypes) if (Kind.IsNone()) return Failure(Error,TEXT("Construction cause types must be explicit canonical event types."));
    if (Environment.bEnabled)
    {
        if (Environment.BoundsMinimum.ContainsNaN() || Environment.BoundsMaximum.ContainsNaN() ||
            Environment.BoundsMinimum.X>=Environment.BoundsMaximum.X ||
            Environment.BoundsMinimum.Y>=Environment.BoundsMaximum.Y ||
            Environment.BoundsMinimum.Z>=Environment.BoundsMaximum.Z ||
            !FMath::IsFinite(Environment.GroundTraceAboveCentimeters) || Environment.GroundTraceAboveCentimeters<=0.0 ||
            !FMath::IsFinite(Environment.GroundTraceBelowCentimeters) || Environment.GroundTraceBelowCentimeters<=0.0)
            return Failure(Error,TEXT("Native environment coverage requires explicit finite parent-local bounds and positive physical ground query distances."));
    }
    else if (Environment.bProvidesWorldEntry)
        return Failure(Error,TEXT("World entry cannot be supplied by a disabled geographic environment."));
    TSet<FName> ArchetypeKeys,LayerKeys;
    for (const auto& Archetype:Archetypes)
    {
        TSharedPtr<FJsonObject> Properties;
        if (Archetype.Key.IsNone() || Archetype.LocationKind.IsNone() || ArchetypeKeys.Contains(Archetype.Key) ||
            !UOGDefinitionLibrary::ValidateUnambiguousJson(Archetype.PropertiesJson,Error) ||
            !OGSovereigntyJson::Read(Archetype.PropertiesJson,Properties,Error) || !Archetype.MeshTransform.IsValid())
            return Failure(Error,TEXT("Geographic constituents require distinct identities, finite native transforms and unambiguous properties."));
        ArchetypeKeys.Add(Archetype.Key);
        if (!FOGEcologyPopulation::Validate(Archetype,Properties,nullptr,Error) ||
            !OGSettlementCharter::Validate(Archetype,Properties,nullptr,Error) ||
            !FOGEcologyActivity::Validate(*this,Archetype,Properties,Error)) return false;
        const bool bSurface=Archetype.Surface.Topology!=EOGWorldSurfaceTopology::None;
        if (!FOGWorldSurfaceBuilder::Validate(Archetype.Surface,Archetype.Materials.Num(),Error)) return false;
        if (bSurface && (!Archetype.Mesh.IsNull() || !Archetype.MeshTransform.Equals(FTransform::Identity)))
            return Failure(Error,TEXT("A geographic constituent must choose its actual source mesh or explicit native surface topology."));
        if (!Archetype.EcologyDefinitionId.IsEmpty() && (!Archetype.EcologyDefinitionId.IsValid() ||
            bSurface || Archetype.Mesh.IsNull() || Archetype.bWaterSurface))
            return Failure(Error,TEXT("An ecological constituent requires its exact source mesh and population definition."));
        if (bSurface && Archetype.CollisionProfile.IsNone())
            return Failure(Error,TEXT("Native terrain requires its actual source collision profile."));
        if (!FMath::IsFinite(Archetype.WaterDepthCentimeters) ||
            Archetype.WaterCurrentLocalCentimetersPerSecond.ContainsNaN() ||
            !FMath::IsFinite(Archetype.WaterCurrentResponsePerSecond) || Archetype.WaterCurrentResponsePerSecond<0.0 ||
            (Archetype.bWaterSurface && (!Environment.bEnabled || (!bSurface && Archetype.Mesh.IsNull()) || Archetype.WaterDepthCentimeters<=0.0)) ||
            (!Archetype.bWaterSurface && (Archetype.WaterDepthCentimeters!=0.0 ||
                Archetype.WaterCurrentResponsePerSecond!=0.0 ||
                !Archetype.WaterCurrentLocalCentimetersPerSecond.IsZero())))
            return Failure(Error,TEXT("Water traversal requires an enabled environment, an actual source-native surface and its explicit positive physical depth."));
        if (Archetype.Mesh.IsNull() && !bSurface && (!Archetype.Materials.IsEmpty() || !Archetype.CollisionProfile.IsNone() || Archetype.bAffectsNavigation))
            return Failure(Error,TEXT("Semantic-only geography cannot claim native materials, collision or navigation."));
        if (!Archetype.Mesh.IsNull() && (!Archetype.Mesh.ToSoftObjectPath().GetAssetPathString().StartsWith(TEXT("/Game/")) ||
            Archetype.CollisionProfile.IsNone())) return Failure(Error,TEXT("Physical geography requires an actual source mesh and explicit collision profile."));
        for (const auto& Material:Archetype.Materials)
            if (Material.IsNull() || !Material.ToSoftObjectPath().GetAssetPathString().StartsWith(TEXT("/Game/")))
                return Failure(Error,TEXT("Geography materials must name their actual installed source assets."));
        for (const auto& Ref:Archetype.OperationalDefinitions)
            if (Ref.System.IsNone() || !Ref.Id.IsValid()) return Failure(Error,TEXT("Geographic operational dependencies require exact definition identities."));
    }
    for (const auto& Layer:Layers)
    {
        if (Layer.Key.IsNone() || LayerKeys.Contains(Layer.Key) || Layer.ParentLayer==Layer.Key ||
            Layer.MinimumCountPerParent<0 || Layer.MaximumCountPerParent<Layer.MinimumCountPerParent ||
            Layer.PlacementAttemptsPerNode<=0 || Layer.Choices.IsEmpty() ||
            !FMath::IsFinite(Layer.MinimumSeparationCentimeters) || Layer.MinimumSeparationCentimeters<0 ||
            Layer.BoundsMinimum.ContainsNaN() || Layer.BoundsMaximum.ContainsNaN() ||
            (!UsesAnchors(Layer.Placement) && Layer.Placement!=EOGWorldPlacement::UniformVolume &&
                Layer.Placement!=EOGWorldPlacement::ParentHeightFieldVolume))
            return Failure(Error,TEXT("Construction layers require distinct dependency keys, authored counts, placement and sampling work."));
        LayerKeys.Add(Layer.Key);
        if (Layer.bRequireParentSurfaceSuitability && (!UsesParentSurface(Layer.Placement) ||
            !FMath::IsFinite(Layer.MinimumParentSurfaceElevationCentimeters) || !FMath::IsFinite(Layer.MaximumParentSurfaceElevationCentimeters) ||
            Layer.MinimumParentSurfaceElevationCentimeters>Layer.MaximumParentSurfaceElevationCentimeters ||
            !FMath::IsFinite(Layer.MinimumParentSurfaceSlopeDegrees) || !FMath::IsFinite(Layer.MaximumParentSurfaceSlopeDegrees) ||
            Layer.MinimumParentSurfaceSlopeDegrees<0.0 || Layer.MaximumParentSurfaceSlopeDegrees>180.0 ||
            Layer.MinimumParentSurfaceSlopeDegrees>Layer.MaximumParentSurfaceSlopeDegrees))
            return Failure(Error,TEXT("Surface suitability requires source-relative placement and finite ordered terrain measurements."));
        if (UsesParentSurface(Layer.Placement))
        {
            const auto* Parent=Layers.FindByPredicate([&](const auto& Candidate){return Candidate.Key==Layer.ParentLayer;});
            if (Layer.ParentLayer.IsNone() || !Parent)
                return Failure(Error,TEXT("Surface-relative placement requires a parent height-field layer in this construction."));
            for (const auto& Choice:Parent->Choices)
            {
                const auto* Source=Archetypes.FindByPredicate([&](const auto& A){return A.Key==Choice.Archetype;});
                if (!Source || Source->Surface.Topology!=EOGWorldSurfaceTopology::HeightField)
                    return Failure(Error,TEXT("Surface-relative placement cannot sample a parent without original height-field topology."));
            }
        }
        if (UsesAnchors(Layer.Placement))
        {
            if (Layer.Anchors.Num()<Layer.MaximumCountPerParent) return Failure(Error,TEXT("Authored placement does not contain enough distinct anchors."));
            for (const auto& Anchor:Layer.Anchors) if (!Anchor.IsValid() || Anchor.GetScale3D().GetMin()<=0)
                return Failure(Error,TEXT("Geographical anchors require finite nondegenerate transforms."));
        }
        else if (!Layer.Anchors.IsEmpty() || Layer.BoundsMinimum.X>Layer.BoundsMaximum.X ||
            Layer.BoundsMinimum.Y>Layer.BoundsMaximum.Y || Layer.BoundsMinimum.Z>Layer.BoundsMaximum.Z)
            return Failure(Error,TEXT("Uniform placement requires authored ordered bounds and no unused anchor list."));
        uint64 Total=0; TSet<FName> Choices;
        for (const auto& Choice:Layer.Choices)
        {
            if (!ArchetypeKeys.Contains(Choice.Archetype) || Choices.Contains(Choice.Archetype) || Choice.Weight<=0 ||
                Total>static_cast<uint64>(MAX_int64)-static_cast<uint64>(Choice.Weight))
                return Failure(Error,TEXT("Geographic selection requires distinct source archetypes and representable positive weights."));
            Total+=static_cast<uint64>(Choice.Weight); Choices.Add(Choice.Archetype);
        }
    }
    TSet<FName> Resolved;
    while (Resolved.Num()<Layers.Num())
    {
        bool Progress=false;
        for (const auto& Layer:Layers) if (!Resolved.Contains(Layer.Key) &&
            (Layer.ParentLayer.IsNone() || Resolved.Contains(Layer.ParentLayer)))
        { Resolved.Add(Layer.Key); Progress=true; }
        if (!Progress) return Failure(Error,TEXT("World construction has a missing or cyclic geographic dependency."));
    }
    return OGWorldCatchment::Validate(*this,Error);
}
void UOGWorldConstructionDefinition::CollectRequiredDefinitions(TArray<FOGDefinitionReference>& Out) const
{
    Super::CollectRequiredDefinitions(Out);
    for (const auto& Archetype:Archetypes)
    {
        Out.Append(Archetype.OperationalDefinitions);
        if (Archetype.EcologyDefinitionId.IsValid())
        { FOGDefinitionReference Ref; Ref.System=UOGEcologyHarvestDefinition::SystemId(); Ref.Id=Archetype.EcologyDefinitionId; Out.Add(Ref); }
    }
}
bool UOGWorldConstructionDefinition::ValidateResolvedReferences(const FOGDefinitionResolver& Resolve,FString& Error) const
{
    if (!Super::ValidateResolvedReferences(Resolve,Error)) return false;
    for (const auto& Archetype:Archetypes)
    {
        TSharedPtr<FJsonObject> Properties;
        if (!OGSovereigntyJson::Read(Archetype.PropertiesJson,Properties,Error) ||
            !OGSettlementCharter::Validate(Archetype,Properties,&Resolve,Error) ||
            !OGWorldLandmark::Validate(Archetype,Resolve,Error)) return false;
        if (!Archetype.EcologyDefinitionId.IsValid()) continue;
        const auto* Rule=Cast<UOGEcologyHarvestDefinition>(Resolve(UOGEcologyHarvestDefinition::SystemId(),Archetype.EcologyDefinitionId));
        if (!Rule || !Rule->bAllowConstructedSites || Rule->SourceMesh.ToSoftObjectPath()!=Archetype.Mesh.ToSoftObjectPath())
            return Failure(Error,TEXT("Generated ecology requires explicit source permission and the original contact mesh."));
        if (!FOGEcologyPopulation::Validate(Archetype,Properties,Rule,Error)) return false;
    }
    return true;
}

struct FOGWorldConstructionPlannerCache
{
    TMap<FName,TArray<int32>> LayerNodes;
    int32 Layer=INDEX_NONE,Parent=INDEX_NONE,Count=0;
    TArray<int32> Parents;
    TArray<int32> Choices;
    uint64 Total=0;
    TUniquePtr<FAnchorAvailability> Available;
    TUniquePtr<FPlacementSpacing> Spacing;
    FName DrainageLayer;
    TSharedPtr<const FOGWorldDrainageGraph> Drainage;
};

bool FOGWorldConstructionService::CapturePlanInput(const UOGWorldConstructionDefinition& Definition,
    const FOGWorldConstructionRequest& Request,FOGWorldConstructionPlanInput& Out,FString& Error)
{
    Out={};
    if (!IsInGameThread() || !Request.RequestId.IsValid() || !Request.ParentLocationId.IsValid() || Request.Seed<0 ||
        Request.DefinitionId!=Definition.DefinitionId || !Definition.ValidateDefinition(Error))
    { if (Error.IsEmpty()) Error=TEXT("Seeded geography requires its exact source, construction identity and real parent."); return false; }
    Out.Request=Request; Out.RootTags=Definition.RootTags;
    for (const auto& Source:Definition.Archetypes)
    {
        FOGWorldConstructionPlanningArchetype A;
        A.Key=Source.Key; A.Tags=Source.Tags; A.RequiredParentTags=Source.RequiredParentTags; A.ExcludedParentTags=Source.ExcludedParentTags;
        if (!OGWorldCatchment::Capture(Source,A.Terrain,Error)) return false;
        // The worker needs only terrain used for placement or a declared
        // network. No material, mesh or live content pointer enters it.
        if (((A.Terrain && A.Terrain->IsSurface()) ||
            Definition.Layers.ContainsByPredicate([&](const auto& Layer){return UsesParentSurface(Layer.Placement);})) &&
            Source.Surface.Topology==EOGWorldSurfaceTopology::HeightField) A.Surface=Source.Surface;
        Out.Archetypes.Add(MoveTemp(A));
    }
    // Preserve the established pass/source order, including forward references.
    TSet<FName> Complete;
    while (Complete.Num()<Definition.Layers.Num())
    {
        bool Advanced=false;
        for (const auto& Layer:Definition.Layers)
            if (!Complete.Contains(Layer.Key) && (Layer.ParentLayer.IsNone() || Complete.Contains(Layer.ParentLayer)))
            { Out.Layers.Add(Layer); Complete.Add(Layer.Key); Advanced=true; }
        if (!Advanced) { Error=TEXT("The geographic source has unresolved layer dependencies."); Out={}; return false; }
    }
    return true;
}

bool FOGWorldConstructionService::BuildSlice(const FOGWorldConstructionPlanInput& Input,
    FOGWorldConstructionPlanProgress& Progress,int32 MaximumNodes,FString& Error,const FThreadSafeBool* Cancellation)
{
    Error.Reset();
    if (MaximumNodes<=0 || !Input.Request.RequestId.IsValid() || Input.Layers.IsEmpty() ||
        Progress.Nodes.Num()!=Progress.Anchors.Num() || Progress.Nodes.Num()!=Progress.ParentLocalPositions.Num() || Progress.Layer<0 || Progress.Layer>Input.Layers.Num() ||
        Progress.Parent<0 || Progress.Ordinal<0 || Progress.ParentStart<0 || Progress.ParentStart>Progress.Nodes.Num())
        return Failure(Error,TEXT("Geographic planning lost its immutable source, work budget or durable cursor."));
    if (Progress.bComplete) return Progress.Layer==Input.Layers.Num();
    if (!Progress.Cache)
    {
        auto Restored=MakeShared<FOGWorldConstructionPlannerCache>();
        for (int32 I=0;I<Progress.Nodes.Num();++I)
        {
            if (Cancellation && *Cancellation) return true;
            Restored->LayerNodes.FindOrAdd(Progress.Nodes[I].Layer).Add(I);
        }
        Progress.Cache=Restored;
    }
    auto& Cache=*Progress.Cache;
    const auto SolveLayer=[&](FName Key)
    {
        if (Cache.Drainage && Cache.DrainageLayer==Key) return true;
        Cache.Drainage.Reset(); Cache.DrainageLayer=NAME_None;
        if (!OGWorldCatchment::Solve(Input,Progress.Nodes,Key,nullptr,Cache.Drainage,Error,Cancellation)) return false;
        Cache.DrainageLayer=Key; return true;
    };
    int32 Produced=0,Transitions=0;
    while (Progress.Layer<Input.Layers.Num() && Produced<MaximumNodes && Transitions<MaximumNodes)
    {
        if (Cancellation && *Cancellation) return true;
        const auto& Layer=Input.Layers[Progress.Layer];
        if (Cache.Layer!=Progress.Layer)
        {
            Cache.Layer=Progress.Layer; Cache.Parent=INDEX_NONE;
            Cache.Parents=Layer.ParentLayer.IsNone()?TArray<int32>{INDEX_NONE}:Cache.LayerNodes.FindRef(Layer.ParentLayer);
        }
        if (Progress.Parent==Cache.Parents.Num())
        {
            // Validate seams only after every parent tile exists. A worker
            // resumed at a child can recreate this value-only cache exactly.
            if (Layer.Choices.ContainsByPredicate([&](const auto& Choice)
                {
                    const auto* A=Input.Archetypes.FindByPredicate([&](const auto& Type){return Type.Key==Choice.Archetype;});
                    return A && A->Terrain && A->Terrain->IsSurface();
                }) && !SolveLayer(Layer.Key)) return false;
            ++Transitions; ++Progress.Layer; Progress.Parent=Progress.Ordinal=0; Progress.ParentStart=Progress.Nodes.Num(); continue;
        }
        if (!Cache.Parents.IsValidIndex(Progress.Parent)) return Failure(Error,TEXT("Geographic planning lost its exact parent order."));
        const int32 ParentIndex=Cache.Parents[Progress.Parent];
        if (ParentIndex!=INDEX_NONE && !Progress.Nodes.IsValidIndex(ParentIndex))
            return Failure(Error,TEXT("Geographic planning has an unavailable retained parent."));
        const FOGEntityId ParentId=ParentIndex==INDEX_NONE?Input.Request.ParentLocationId:Progress.Nodes[ParentIndex].LocationId;
        const FTransform ParentTransform=ParentIndex==INDEX_NONE?FTransform::Identity:Progress.Nodes[ParentIndex].RootLocalTransform;
        const FString ParentKey=Layer.Key.ToString()+TEXT(":")+ParentId.ToString();
        const FOGWorldConstructionPlanningArchetype* SurfaceParent=nullptr;
        if (UsesParentSurface(Layer.Placement))
        {
            if (ParentIndex==INDEX_NONE) return Failure(Error,TEXT("Surface-relative placement lost its actual parent."));
            SurfaceParent=Input.Archetypes.FindByPredicate([&](const auto& A){return A.Key==Progress.Nodes[ParentIndex].Archetype;});
            if (!SurfaceParent || SurfaceParent->Surface.Topology!=EOGWorldSurfaceTopology::HeightField)
                return Failure(Error,TEXT("Surface-relative placement lost its original parent topology."));
        }
        if (Cache.Parent!=Progress.Parent)
        {
            Cache.Parent=Progress.Parent; Cache.Choices.Reset(); Cache.Total=0;
            const auto* ParentArchetype=ParentIndex==INDEX_NONE?nullptr:Input.Archetypes.FindByPredicate(
                [&](const auto& A){return A.Key==Progress.Nodes[ParentIndex].Archetype;});
            const auto& Tags=ParentArchetype?ParentArchetype->Tags:Input.RootTags;
            for (int32 ChoiceIndex=0;ChoiceIndex<Layer.Choices.Num();++ChoiceIndex)
            {
                if (Cancellation && *Cancellation) { Progress.Cache.Reset(); return true; }
                const auto& Choice=Layer.Choices[ChoiceIndex];
                const auto* A=Input.Archetypes.FindByPredicate([&](const auto& Candidate){return Candidate.Key==Choice.Archetype;});
                if (!A) return Failure(Error,TEXT("The copied geographic grammar lost a constituent."));
                bool Eligible=!A->Terrain || A->Terrain->IsSurface() ||
                    (SurfaceParent && SurfaceParent->Terrain && SurfaceParent->Terrain->IsSurface());
                for (const auto Tag:A->RequiredParentTags) if (!Tags.Contains(Tag)) Eligible=false;
                for (const auto Tag:A->ExcludedParentTags) if (Tags.Contains(Tag)) Eligible=false;
                if (Eligible) { Cache.Choices.Add(ChoiceIndex); Cache.Total+=static_cast<uint64>(Choice.Weight); }
            }
            FOGDeterministicRng CountRng(SeedFor(Input.Request,ParentKey+TEXT(":count")));
            Cache.Count=Layer.MinimumCountPerParent+static_cast<int32>(Draw(CountRng,
                static_cast<uint64>(Layer.MaximumCountPerParent)-Layer.MinimumCountPerParent+1));
            if (Cache.Count>0 && Cache.Choices.IsEmpty()) return Failure(Error,TEXT("No authored constituent is compatible with this geographic parent."));
            if (Progress.Ordinal>Cache.Count || Progress.Nodes.Num()-Progress.ParentStart!=Progress.Ordinal)
                return Failure(Error,TEXT("Geographic cursor no longer matches its retained parent placements."));
            Cache.Available=MakeUnique<FAnchorAvailability>(Layer.Anchors.Num(),Cancellation);
            if (Cancellation && *Cancellation) { Progress.Cache.Reset(); return true; }
            Cache.Spacing=MakeUnique<FPlacementSpacing>(static_cast<double>(Layer.MinimumSeparationCentimeters));
            for (int32 I=Progress.ParentStart;I<Progress.Nodes.Num();++I)
            {
                if (Cancellation && *Cancellation) { Progress.Cache.Reset(); return true; }
                if (Progress.Nodes[I].Layer!=Layer.Key || Progress.Nodes[I].ParentLocationId!=ParentId)
                    return Failure(Error,TEXT("Retained geographic parent placements have changed identity."));
                Cache.Spacing->Add(Progress.ParentLocalPositions[I]);
            }
            // Restore exact availability without searching for an anchor by
            // floating transform equality. Duplicate authored anchors remain distinct.
            TArray<int32> Used;
            for (int32 I=Progress.ParentStart;I<Progress.Nodes.Num();++I)
            {
                if (Cancellation && *Cancellation) { Progress.Cache.Reset(); return true; }
                if (Progress.Anchors[I]!=INDEX_NONE) Used.Add(Progress.Anchors[I]);
            }
            Used.Sort();
            for (int32 I=Used.Num()-1;I>=0;--I)
            {
                if (Cancellation && *Cancellation) { Progress.Cache.Reset(); return true; }
                if (!Layer.Anchors.IsValidIndex(Used[I]) || (I>0 && Used[I]==Used[I-1]) || Cache.Available->Take(Used[I])!=Used[I])
                    return Failure(Error,TEXT("Retained geographic anchors no longer match their source order."));
            }
        }
        if (Progress.Ordinal==Cache.Count)
        { ++Transitions; ++Progress.Parent; Progress.Ordinal=0; Progress.ParentStart=Progress.Nodes.Num(); continue; }
        if (Progress.Nodes.Num()==MAX_int32)
            return Failure(Error,TEXT("Geographic plan exceeds this native array representation; partition the construction into dependent regions."));
        const FString Key=ParentKey+TEXT(":")+LexToString(Progress.Ordinal);
        FOGDeterministicRng Rng(SeedFor(Input.Request,Key)); uint64 Selection=Draw(Rng,Cache.Total);
        FName Archetype;
        for (const int32 ChoiceIndex:Cache.Choices)
        { const auto& Choice=Layer.Choices[ChoiceIndex]; if (Selection<static_cast<uint64>(Choice.Weight)) { Archetype=Choice.Archetype; break; } Selection-=static_cast<uint64>(Choice.Weight); }
        const auto* Selected=Input.Archetypes.FindByPredicate([&](const auto& A){return A.Key==Archetype;});
        if (!Selected) return Failure(Error,TEXT("The selected geographic constituent no longer exists."));
        const bool SampleTerrain=Selected->Terrain && !Selected->Terrain->IsSurface();
        if (SampleTerrain && (!SurfaceParent || !SolveLayer(Layer.ParentLayer))) return false;
        FString TerrainObservation;
        FTransform Local; bool Placed=false; TArray<int32> AttemptedAnchors;
        int32 AcceptedAnchor=INDEX_NONE;
        for (int32 Attempt=0;Attempt<Layer.PlacementAttemptsPerNode && !Placed;++Attempt)
        {
            if (Cancellation && *Cancellation)
            { for (int32 Anchor:AttemptedAnchors) Cache.Available->Restore(Anchor); return true; }
            int32 Anchor=INDEX_NONE;
            if (UsesAnchors(Layer.Placement))
            {
                if (Cache.Available->Num()==0) break;
                Anchor=Cache.Available->Take(static_cast<int32>(Draw(Rng,Cache.Available->Num())));
                if (!Layer.Anchors.IsValidIndex(Anchor)) return Failure(Error,TEXT("The native ordered anchor representation is unavailable."));
                AttemptedAnchors.Add(Anchor); Local=Layer.Anchors[Anchor];
            }
            else
            {
                const float X=Rng.NextUnitFloat(),Y=Rng.NextUnitFloat(),Z=Rng.NextUnitFloat();
                Local=FTransform(Layer.BoundsMinimum+(Layer.BoundsMaximum-Layer.BoundsMinimum)*FVector(X,Y,Z));
            }
            if (SurfaceParent)
            {
                FVector Position=Local.GetTranslation(); double Ground=0;
                // The initial geography is constructed against its own source
                // triangles; no live terrain mutation or imagined native hit.
                double Slope=0;
                if (!FOGWorldSurfaceBuilder::SampleHeightField(SurfaceParent->Surface,Input.Request.Seed,
                    ParentTransform,FVector2D(Position.X,Position.Y),Ground,
                    Layer.bRequireParentSurfaceSuitability?&Slope:nullptr)) continue;
                if (Layer.bRequireParentSurfaceSuitability)
                {
                    const double Elevation=ParentTransform.TransformPosition(FVector(Position.X,Position.Y,Ground)).Z;
                    if (!FMath::IsFinite(Elevation) ||
                        Elevation<Layer.MinimumParentSurfaceElevationCentimeters || Elevation>Layer.MaximumParentSurfaceElevationCentimeters ||
                        Slope<Layer.MinimumParentSurfaceSlopeDegrees || Slope>Layer.MaximumParentSurfaceSlopeDegrees) continue;
                }
                if (SampleTerrain)
                {
                    bool Suitable=false;
                    if (!OGWorldCatchment::Sample(*Cache.Drainage,ParentId,FVector2D(Position.X,Position.Y),
                        *Selected->Terrain,TerrainObservation,Suitable,Error)) return false;
                    if (!Suitable) continue;
                }
                Position.Z+=Ground;
                if (Position.ContainsNaN()) continue;
                Local.SetTranslation(Position);
            }
            Placed=!Cache.Spacing->Conflicts(Local.GetTranslation());
            if (Placed) { Cache.Spacing->Add(Local.GetTranslation()); AcceptedAnchor=Anchor; }
        }
        for (int32 Anchor:AttemptedAnchors) if (Anchor!=AcceptedAnchor) Cache.Available->Restore(Anchor);
        if (!Placed) return Failure(Error,TEXT("Authored geography cannot satisfy its spatial constraints within its sampling budget; no partial geography was published."));
        FOGConstructedWorldNode Node;
        Node.LocationId=OGSovereigntyJson::StableId(TEXT("constructed_location"),Input.Request.RequestId.ToString()+TEXT(":")+Key);
        Node.ParentLocationId=ParentId; Node.Layer=Layer.Key; Node.Archetype=Archetype; Node.RootLocalTransform=Local*ParentTransform;
        Node.TerrainObservationJson=MoveTemp(TerrainObservation);
        if (!Node.RootLocalTransform.IsValid() || Node.RootLocalTransform.GetScale3D().GetMin()<=0)
            return Failure(Error,TEXT("Composed geographic transform cannot be represented natively."));
        Cache.LayerNodes.FindOrAdd(Layer.Key).Add(Progress.Nodes.Add(MoveTemp(Node)));
        Progress.Anchors.Add(AcceptedAnchor); Progress.ParentLocalPositions.Add(Local.GetTranslation()); ++Progress.Ordinal; ++Produced;
    }
    Progress.bComplete=Progress.Layer==Input.Layers.Num();
    return true;
}

bool FOGWorldConstructionService::Build(const UOGWorldConstructionDefinition& Definition,
    const FOGWorldConstructionRequest& Request,TArray<FOGConstructedWorldNode>& Out,FString& Error)
{
    Out.Reset(); FOGWorldConstructionPlanInput Input; FOGWorldConstructionPlanProgress Progress;
    if (!CapturePlanInput(Definition,Request,Input,Error)) return false;
    while (!Progress.bComplete) if (!BuildSlice(Input,Progress,MAX_int32,Error)) return false;
    Out=MoveTemp(Progress.Nodes); return true;
}
