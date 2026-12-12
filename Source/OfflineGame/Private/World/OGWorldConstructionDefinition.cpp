#include "World/OGWorldConstruction.h"
#include "OGSovereigntyJson.h"
#include "Random/OGDeterministicRng.h"
#include <cmath>

namespace
{
bool Failure(FString& Error,const TCHAR* Message) { Error=Message; return false; }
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
bool EligibleParent(const FOGWorldConstructionArchetype& Archetype,const TArray<FName>& Tags)
{
    for (const auto Tag:Archetype.RequiredParentTags) if (!Tags.Contains(Tag)) return false;
    for (const auto Tag:Archetype.ExcludedParentTags) if (Tags.Contains(Tag)) return false;
    return true;
}

/** An order-statistic view of the original sorted anchor indices. Removing a
 * rank is exactly the old Candidates.RemoveAt(rank), without copying the
 * remaining anchor array for every node. Rejected trials are restored after
 * the node; only its accepted anchor remains unavailable. */
class FAnchorAvailability
{
public:
    explicit FAnchorAvailability(int32 Count):Remaining(Count)
    {
        Tree.SetNumUninitialized(Count);
        for (int32 Index=0;Index<Count;++Index)
        {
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
        const bool bSurface=Archetype.Surface.Topology!=EOGWorldSurfaceTopology::None;
        if (!FOGWorldSurfaceBuilder::Validate(Archetype.Surface,Archetype.Materials.Num(),Error)) return false;
        if (bSurface && (!Archetype.Mesh.IsNull() || !Archetype.MeshTransform.Equals(FTransform::Identity)))
            return Failure(Error,TEXT("A geographic constituent must choose its actual source mesh or explicit native surface topology."));
        if (bSurface && Archetype.CollisionProfile.IsNone())
            return Failure(Error,TEXT("Native terrain requires its actual source collision profile."));
        if (!FMath::IsFinite(Archetype.WaterDepthCentimeters) ||
            (Archetype.bWaterSurface && (!Environment.bEnabled || (!bSurface && Archetype.Mesh.IsNull()) || Archetype.WaterDepthCentimeters<=0.0)) ||
            (!Archetype.bWaterSurface && Archetype.WaterDepthCentimeters!=0.0))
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
            (Layer.Placement!=EOGWorldPlacement::AuthoredAnchors && Layer.Placement!=EOGWorldPlacement::UniformVolume))
            return Failure(Error,TEXT("Construction layers require distinct dependency keys, authored counts, placement and sampling work."));
        LayerKeys.Add(Layer.Key);
        if (Layer.Placement==EOGWorldPlacement::AuthoredAnchors)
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
    return true;
}
void UOGWorldConstructionDefinition::CollectRequiredDefinitions(TArray<FOGDefinitionReference>& Out) const
{
    Super::CollectRequiredDefinitions(Out);
    for (const auto& Archetype:Archetypes) Out.Append(Archetype.OperationalDefinitions);
}

bool FOGWorldConstructionService::Build(const UOGWorldConstructionDefinition& Definition,
    const FOGWorldConstructionRequest& Request,TArray<FOGConstructedWorldNode>& Out,FString& Error)
{
    Out.Reset();
    if (!Request.RequestId.IsValid() || !Request.ParentLocationId.IsValid() || Request.Seed<0 ||
        Request.DefinitionId!=Definition.DefinitionId || !Definition.ValidateDefinition(Error))
    { if (Error.IsEmpty()) Error=TEXT("Seeded geography requires its exact source, construction identity and real parent."); return false; }
    TArray<FOGConstructedWorldNode> Nodes; TSet<FName> Completed;
    TMap<FName,TArray<int32>> LayerNodes;
    while (Completed.Num()<Definition.Layers.Num())
    {
        bool Progress=false;
        for (const auto& Layer:Definition.Layers)
        {
            if (Completed.Contains(Layer.Key) || (!Layer.ParentLayer.IsNone() && !Completed.Contains(Layer.ParentLayer))) continue;
            TArray<int32> Parents=Layer.ParentLayer.IsNone()?TArray<int32>{INDEX_NONE}:LayerNodes.FindRef(Layer.ParentLayer);
            for (const int32 ParentIndex:Parents)
            {
                const FOGEntityId ParentId=ParentIndex==INDEX_NONE?Request.ParentLocationId:Nodes[ParentIndex].LocationId;
                const FTransform ParentTransform=ParentIndex==INDEX_NONE?FTransform::Identity:Nodes[ParentIndex].RootLocalTransform;
                const auto* ParentArchetype=ParentIndex==INDEX_NONE?nullptr:Definition.Archetypes.FindByPredicate(
                    [&](const auto& A){return A.Key==Nodes[ParentIndex].Archetype;});
                const TArray<FName>& ParentTags=ParentArchetype?ParentArchetype->Tags:Definition.RootTags;
                TArray<const FOGWorldConstructionChoice*> Choices; uint64 Total=0;
                for (const auto& Choice:Layer.Choices)
                {
                    const auto* Archetype=Definition.Archetypes.FindByPredicate([&](const auto& A){return A.Key==Choice.Archetype;});
                    if (Archetype && EligibleParent(*Archetype,ParentTags)) { Choices.Add(&Choice); Total+=static_cast<uint64>(Choice.Weight); }
                }
                const FString ParentKey=Layer.Key.ToString()+TEXT(":")+ParentId.ToString();
                FOGDeterministicRng CountRng(SeedFor(Request,ParentKey+TEXT(":count")));
                const int32 Count=Layer.MinimumCountPerParent+static_cast<int32>(Draw(CountRng,
                    static_cast<uint64>(Layer.MaximumCountPerParent)-Layer.MinimumCountPerParent+1));
                if (Count>0 && Choices.IsEmpty()) return Failure(Error,TEXT("No authored constituent is compatible with this geographic parent."));
                if (Count>MAX_int32-Nodes.Num()) return Failure(Error,TEXT("Geographic plan exceeds this native array representation; partition the construction into dependent regions."));
                FAnchorAvailability Available(Layer.Anchors.Num());
                FPlacementSpacing Spacing(static_cast<double>(Layer.MinimumSeparationCentimeters));
                for (int32 Ordinal=0;Ordinal<Count;++Ordinal)
                {
                    const FString Key=ParentKey+TEXT(":")+LexToString(Ordinal);
                    FOGDeterministicRng Rng(SeedFor(Request,Key)); uint64 Selection=Draw(Rng,Total);
                    FName Archetype;
                    for (const auto* Choice:Choices)
                    { if (Selection<static_cast<uint64>(Choice->Weight)) { Archetype=Choice->Archetype; break; } Selection-=static_cast<uint64>(Choice->Weight); }
                    FTransform Local; bool Placed=false; TArray<int32> AttemptedAnchors;
                    int32 AcceptedAnchor=INDEX_NONE;
                    for (int32 Attempt=0;Attempt<Layer.PlacementAttemptsPerNode && !Placed;++Attempt)
                    {
                        int32 Anchor=INDEX_NONE;
                        if (Layer.Placement==EOGWorldPlacement::AuthoredAnchors)
                        {
                            if (Available.Num()==0) break;
                            Anchor=Available.Take(static_cast<int32>(Draw(Rng,Available.Num())));
                            if (!Layer.Anchors.IsValidIndex(Anchor)) return Failure(Error,TEXT("The native ordered anchor representation is unavailable."));
                            AttemptedAnchors.Add(Anchor); Local=Layer.Anchors[Anchor];
                        }
                        else
                        {
                            const float X=Rng.NextUnitFloat(),Y=Rng.NextUnitFloat(),Z=Rng.NextUnitFloat();
                            const FVector Unit(X,Y,Z);
                            Local=FTransform(Layer.BoundsMinimum+(Layer.BoundsMaximum-Layer.BoundsMinimum)*Unit);
                        }
                        const FVector Position=Local.GetTranslation();
                        Placed=!Spacing.Conflicts(Position);
                        if (Placed) { Spacing.Add(Position); AcceptedAnchor=Anchor; }
                    }
                    for (int32 Anchor:AttemptedAnchors) if (Anchor!=AcceptedAnchor) Available.Restore(Anchor);
                    if (!Placed) return Failure(Error,TEXT("Authored geography cannot satisfy its spatial constraints within its sampling budget; no partial geography was published."));
                    FOGConstructedWorldNode Node; Node.LocationId=OGSovereigntyJson::StableId(TEXT("constructed_location"),Request.RequestId.ToString()+TEXT(":")+Key);
                    Node.ParentLocationId=ParentId; Node.Layer=Layer.Key; Node.Archetype=Archetype; Node.RootLocalTransform=Local*ParentTransform;
                    if (!Node.RootLocalTransform.IsValid() || Node.RootLocalTransform.GetScale3D().GetMin()<=0)
                        return Failure(Error,TEXT("Composed geographic transform cannot be represented natively."));
                    LayerNodes.FindOrAdd(Layer.Key).Add(Nodes.Add(MoveTemp(Node)));
                }
            }
            Completed.Add(Layer.Key); Progress=true;
        }
        if (!Progress) return Failure(Error,TEXT("Geographic construction did not resolve its authored dependency graph."));
    }
    Out=MoveTemp(Nodes); return true;
}
