#include "OGCharacterLineage.h"
#include "Characters/OGCharacterSourceDefinition.h"

namespace OGCharacterLineage
{
namespace
{
bool Invalid(FString& Error)
{
    if (Error.IsEmpty()) Error=TEXT("Character design lineage must match the exact declared source, Identity and Version references.");
    return false;
}
bool Character(FName System) { return System==TEXT("character_identity") || System==TEXT("character_version"); }

bool Asset(const FOGDefinitionReference& Key,const FString& Source,const FOGDefinitionResolver& Lookup,FOGContentId& Out)
{
    auto* Found=Cast<UOGReusableDefinition>(Lookup(Key.System,Key.Id));
    if (!Found || Found->System!=Key.System || Found->DefinitionId!=Key.Id || !Key.Id.IsValid()) return false;
    if (Key.System==TEXT("character_identity"))
    {
        const auto* Definition=Cast<UOGCharacterIdentityAsset>(Found);
        if (!Definition || Definition->Identity.IdentityId!=Key.Id ||
            !Definition->OriginalSourceReference.Equals(Source,ESearchCase::CaseSensitive)) return false;
        Out=Key.Id;
        return true;
    }
    if (Key.System!=TEXT("character_version")) return false;
    const auto* Version=Cast<UOGCharacterVersionAsset>(Found);
    if (!Version || Version->Version.VersionId!=Key.Id || !Version->Version.IdentityId.IsValid() ||
        Version->Version.VersionKind.IsNone() ||
        !Version->OriginalSourceReference.Equals(Source,ESearchCase::CaseSensitive)) return false;
    Out=Version->Version.IdentityId;
    const auto* Parent=Cast<UOGCharacterIdentityAsset>(Lookup(TEXT("character_identity"),Out));
    return Parent && Parent->System==TEXT("character_identity") && Parent->DefinitionId==Out &&
        Parent->Identity.IdentityId==Out && !Parent->OriginalSourceReference.TrimStartAndEnd().IsEmpty();
}
}

bool Read(const TSharedPtr<FJsonObject>& Meaning,const FOGDefinitionReference& Subject,FDesign& Out,FString& Error)
{
    Out=FDesign{};
    if (!Meaning) return Invalid(Error);
    if (!Meaning->HasField(TEXT("character_lineage"))) return true;
    const TSharedPtr<FJsonObject>* Value=nullptr;
    FString Schema;
    if (!Character(Subject.System) || !Subject.Id.IsValid() ||
        !Meaning->TryGetObjectField(TEXT("character_lineage"),Value) || !Value || !*Value ||
        !(*Value)->TryGetStringField(TEXT("schema"),Schema) || Schema!=TEXT("noworld.character-lineage.v1") ||
        !(*Value)->TryGetStringField(TEXT("relation"),Out.Relation) ||
        !(*Value)->TryGetStringField(TEXT("source_reference"),Out.Source) || Out.Source.TrimStartAndEnd().IsEmpty())
        return Invalid(Error);

    // An original design and a newly introduced identity are explicit source
    // assertions, never deductions from absent mappings, names or costumes.
    if (Out.Relation==TEXT("noworld_original") || Out.Relation==TEXT("new_identity"))
    {
        if (Subject.System!=TEXT("character_identity") || (*Value)->Values.Num()!=3) return Invalid(Error);
        return true;
    }
    const bool Counterpart=Out.Relation==TEXT("independent_counterpart");
    const bool Faithful=Out.Relation==TEXT("faithful_version");
    const bool Variant=Out.Relation==TEXT("divergent_version") || Out.Relation==TEXT("historical_representation");
    if ((!Counterpart && !Faithful && !Variant) || (Counterpart!=(Subject.System==TEXT("character_identity"))))
        return Invalid(Error);
    const TSharedPtr<FJsonObject>* Ref=nullptr;
    FString System,Id; double Version=0;
    if ((*Value)->Values.Num()!=4 || !(*Value)->TryGetObjectField(TEXT("reference"),Ref) || !Ref || !*Ref ||
        (*Ref)->Values.Num()!=4 || !(*Ref)->TryGetStringField(TEXT("system"),System) ||
        (System!=TEXT("character_identity") && System!=TEXT("character_version")) ||
        (Variant && System!=TEXT("character_version")) ||
        !(*Ref)->TryGetStringField(TEXT("id"),Id) || !FOGContentId(Id).IsValid() ||
        !(*Ref)->HasTypedField<EJson::Number>(TEXT("minimum_version")) ||
        !(*Ref)->TryGetNumberField(TEXT("minimum_version"),Version) || !FMath::IsFinite(Version) ||
        Version<1 || Version>MAX_int32 || static_cast<int32>(Version)!=Version ||
        !(*Ref)->TryGetStringField(TEXT("source_reference"),Out.ReferenceSource) || Out.ReferenceSource.TrimStartAndEnd().IsEmpty())
        return Invalid(Error);
    Out.Reference.System=FName(*System); Out.Reference.Id=FOGContentId(Id);
    Out.Reference.MinimumVersion=static_cast<int32>(Version);
    if (Out.Reference.System==Subject.System && Out.Reference.Id==Subject.Id) return Invalid(Error);
    return true;
}

bool Resolve(const FDesign& Design,const FOGDefinitionReference& Subject,const FOGDefinitionResolver& Lookup,
    FOGContentId& Identity,FOGContentId& ReferenceIdentity,FString& Error)
{
    Identity=FOGContentId(); ReferenceIdentity=FOGContentId();
    if (!Design.IsDeclared()) return true;
    if (!Asset(Subject,Design.Source,Lookup,Identity)) return Invalid(Error);
    if (!Design.Reference.Id.IsValid()) return true;
    if (!Asset(Design.Reference,Design.ReferenceSource,Lookup,ReferenceIdentity)) return Invalid(Error);
    // Local Version ancestry is immutable. No alias migration authorizes
    // attaching a Version to a different original identity.
    if ((Design.Relation==TEXT("independent_counterpart"))!=(Identity!=ReferenceIdentity)) return Invalid(Error);
    return true;
}
}
