#include "World/OGWorldEntityPresentation.h"
#include "World/OGCivilizationDevelopmentDefinition.h"
#include "World/OGOperationalFacilityDefinition.h"
#include "World/OGEcologyHarvest.h"
#include "World/OGStrategicRuleExecution.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

namespace
{
FName CanonicalSystem(EOGWorldEntityPresentationSource Source)
{
    switch (Source)
    {
    case EOGWorldEntityPresentationSource::Settlement: return UOGCivilizationDevelopmentDefinition::DefinitionSystem();
    case EOGWorldEntityPresentationSource::Facility: return UOGOperationalFacilityDefinition::DefinitionSystem();
    case EOGWorldEntityPresentationSource::Ecology: return UOGEcologyHarvestDefinition::SystemId();
    default: return NAME_None;
    }
}
bool SnapshotOnly(const TSharedPtr<FJsonValue>& Value)
{
    if (!Value) return false;
    if (Value->Type==EJson::Object)
    {
        const auto Object=Value->AsObject(); FString Source;
        if (!Object || (Object->HasField(TEXT("source")) &&
            (!Object->TryGetStringField(TEXT("source"),Source) || Source!=TEXT("fact")))) return false;
        for (const auto& Entry:Object->Values) if (!SnapshotOnly(Entry.Value)) return false;
    }
    else if (Value->Type==EJson::Array)
        for (const auto& Child:Value->AsArray()) if (!SnapshotOnly(Child)) return false;
    return true;
}
}

bool UOGWorldEntityPresentationDefinition::ValidateDefinition_Implementation(FString& Error) const
{
    if (!Super::ValidateDefinition_Implementation(Error) || System!=SystemId() ||
        OriginalSourceReference.TrimStartAndEnd().IsEmpty() || CanonicalSystem(Source).IsNone() ||
        CanonicalDefinition.System!=CanonicalSystem(Source) || !CanonicalDefinition.Id.IsValid() ||
        CanonicalDefinition.MinimumVersion<1 || Variants.IsEmpty())
    { if (Error.IsEmpty()) Error=TEXT("Native World appearance requires its original source, exact canonical definition and authored variants."); return false; }
    TSet<FName> Keys;
    for (const auto& Variant:Variants)
    {
        TSharedPtr<FJsonObject> Predicate;
        if (Variant.Key.IsNone() || Keys.Contains(Variant.Key) || Variant.Mesh.IsNull() ||
            !Variant.Mesh.ToSoftObjectPath().GetAssetPathString().StartsWith(TEXT("/Game/")) ||
            !Variant.LocalTransform.IsValid() || Variant.LocalTransform.GetScale3D().GetMin()<=0.0 ||
            Variant.CollisionProfile.IsNone() ||
            !UOGDefinitionLibrary::ValidateUnambiguousJson(Variant.VisibleWhen,Error) ||
            !FOGStrategicRuleExecution::ValidatePredicate(Variant.VisibleWhen,Error) ||
            !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Variant.VisibleWhen),Predicate) ||
            !SnapshotOnly(MakeShared<FJsonValueObject>(Predicate)))
        { if (Error.IsEmpty()) Error=TEXT("Appearance variants require unique keys, original native assets, finite positive transforms, collision and predicates over captured facts only."); return false; }
        Keys.Add(Variant.Key);
        for (const auto& Material:Variant.Materials)
            if (Material.IsNull() || !Material.ToSoftObjectPath().GetAssetPathString().StartsWith(TEXT("/Game/")))
            { Error=TEXT("Appearance materials must name their actual installed source assets."); return false; }
    }
    return true;
}
void UOGWorldEntityPresentationDefinition::CollectRequiredDefinitions(TArray<FOGDefinitionReference>& Out) const
{
    Super::CollectRequiredDefinitions(Out); Out.Add(CanonicalDefinition);
}
bool UOGWorldEntityPresentationDefinition::ValidateResolvedReferences(const FOGDefinitionResolver& Resolve,FString& Error) const
{
    auto* Canonical=Resolve(CanonicalDefinition.System,CanonicalDefinition.Id);
    const bool Matches=Source==EOGWorldEntityPresentationSource::Settlement ? !!Cast<UOGCivilizationDevelopmentDefinition>(Canonical) :
        Source==EOGWorldEntityPresentationSource::Facility ? !!Cast<UOGOperationalFacilityDefinition>(Canonical) :
        Source==EOGWorldEntityPresentationSource::Ecology && !!Cast<UOGEcologyHarvestDefinition>(Canonical);
    if (!Matches) Error=TEXT("World appearance must retain its actual canonical source class.");
    return Matches;
}
