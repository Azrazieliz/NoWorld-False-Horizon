#include "World/OGWorldConstruction.h"
#include "OGSovereigntyJson.h"
#include "Random/OGDeterministicRng.h"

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
}

bool UOGWorldConstructionDefinition::ValidateDefinition_Implementation(FString& Error) const
{
    if (!Super::ValidateDefinition_Implementation(Error) || System!=SystemId() ||
        OriginalSourceReference.TrimStartAndEnd().IsEmpty() || AllowedCauseEventTypes.IsEmpty() ||
        Archetypes.IsEmpty() || Layers.IsEmpty() || !FOGStrategicRuleExecution::ValidatePredicate(EligibilityJson,Error))
    { if (Error.IsEmpty()) Error=TEXT("World construction requires its sourced grammar, explicit causal admission and executable eligibility."); return false; }
    for (const auto Kind:AllowedCauseEventTypes) if (Kind.IsNone()) return Failure(Error,TEXT("Construction cause types must be explicit canonical event types."));
    TSet<FName> ArchetypeKeys,LayerKeys;
    for (const auto& Archetype:Archetypes)
    {
        TSharedPtr<FJsonObject> Properties;
        if (Archetype.Key.IsNone() || Archetype.LocationKind.IsNone() || ArchetypeKeys.Contains(Archetype.Key) ||
            !UOGDefinitionLibrary::ValidateUnambiguousJson(Archetype.PropertiesJson,Error) ||
            !OGSovereigntyJson::Read(Archetype.PropertiesJson,Properties,Error) || !Archetype.MeshTransform.IsValid())
            return Failure(Error,TEXT("Geographic constituents require distinct identities, finite native transforms and unambiguous properties."));
        ArchetypeKeys.Add(Archetype.Key);
        if (Archetype.Mesh.IsNull() && (!Archetype.Materials.IsEmpty() || !Archetype.CollisionProfile.IsNone() || Archetype.bAffectsNavigation))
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
                TArray<int32> Available; for (int32 I=0;I<Layer.Anchors.Num();++I) Available.Add(I);
                TArray<FVector> Positions;
                for (int32 Ordinal=0;Ordinal<Count;++Ordinal)
                {
                    const FString Key=ParentKey+TEXT(":")+LexToString(Ordinal);
                    FOGDeterministicRng Rng(SeedFor(Request,Key)); uint64 Selection=Draw(Rng,Total);
                    FName Archetype;
                    for (const auto* Choice:Choices)
                    { if (Selection<static_cast<uint64>(Choice->Weight)) { Archetype=Choice->Archetype; break; } Selection-=static_cast<uint64>(Choice->Weight); }
                    FTransform Local; bool Placed=false; TArray<int32> Candidates=Available;
                    for (int32 Attempt=0;Attempt<Layer.PlacementAttemptsPerNode && !Placed;++Attempt)
                    {
                        int32 Anchor=INDEX_NONE;
                        if (Layer.Placement==EOGWorldPlacement::AuthoredAnchors)
                        {
                            if (Candidates.IsEmpty()) break;
                            const int32 Candidate=static_cast<int32>(Draw(Rng,Candidates.Num())); Anchor=Candidates[Candidate];
                            Candidates.RemoveAt(Candidate); Local=Layer.Anchors[Anchor];
                        }
                        else
                        {
                            const float X=Rng.NextUnitFloat(),Y=Rng.NextUnitFloat(),Z=Rng.NextUnitFloat();
                            const FVector Unit(X,Y,Z);
                            Local=FTransform(Layer.BoundsMinimum+(Layer.BoundsMaximum-Layer.BoundsMinimum)*Unit);
                        }
                        const FVector Position=Local.GetTranslation();
                        const double Distance2=FMath::Square(static_cast<double>(Layer.MinimumSeparationCentimeters));
                        Placed=!Positions.ContainsByPredicate([&](const auto& Previous){return FVector::DistSquared(Previous,Position)<Distance2;});
                        if (Placed) { Positions.Add(Position); if (Anchor!=INDEX_NONE) Available.RemoveSingle(Anchor); }
                    }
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
