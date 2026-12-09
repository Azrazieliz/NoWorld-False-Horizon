#include "Characters/OGCharacterSourceDefinition.h"
#include "Characters/OGCharacterGameplayDefinition.h"
#include "Characters/OGCharacterAppearanceDefinition.h"
#include "Content/OGContentManifest.h"
#include "UI/OGGate12CharacterVisualCatalog.h"

namespace
{
bool FailSource(FString& Error,const TCHAR* Message) { Error=Message; return false; }
bool SourceRef(const FOGDefinitionReference& Ref,FName System,const FOGContentId& Version)
{
    if (Ref.Id.IsEmpty()) return Ref.System.IsNone();
    return Ref.Id.IsValid() && Ref.System==System && Ref.Id==Version && Ref.MinimumVersion>=1;
}
bool ValidSourceId(const FOGContentId& Id)
{ return Id.IsValid() && !Id.Value.StartsWith(TEXT("diagnostic:")); }
}

UOGCharacterIdentityAsset::UOGCharacterIdentityAsset() { System=TEXT("character_identity"); }
bool UOGCharacterIdentityAsset::ValidateDefinition_Implementation(FString& Error) const
{
    if (!Super::ValidateDefinition_Implementation(Error)) return false;
    if (System!=TEXT("character_identity") || DefinitionId!=Identity.IdentityId ||
        !ValidSourceId(Identity.IdentityId) || Identity.DisplayNameKey.TrimStartAndEnd().IsEmpty() ||
        Identity.OriginRarity.IsNone() || OriginalSourceReference.TrimStartAndEnd().IsEmpty())
        return FailSource(Error,TEXT("Character Identity requires an exact sourced identity, display key and origin rarity."));
    if (Identity.CanonicalMaturity!=EOGCanonicalMaturity::Unknown &&
        Identity.CanonicalMaturity!=EOGCanonicalMaturity::NonAdult &&
        Identity.CanonicalMaturity!=EOGCanonicalMaturity::Adult)
        return FailSource(Error,TEXT("Invalid canonical Identity maturity."));
    return true;
}
UOGCharacterVersionAsset::UOGCharacterVersionAsset() { System=TEXT("character_version"); }
bool UOGCharacterVersionAsset::ValidateDefinition_Implementation(FString& Error) const
{
    if (!Super::ValidateDefinition_Implementation(Error)) return false;
    if (System!=TEXT("character_version") || DefinitionId!=Version.VersionId ||
        !ValidSourceId(Version.VersionId) || !ValidSourceId(Version.IdentityId) ||
        Version.VersionKind.IsNone() || OriginalSourceReference.TrimStartAndEnd().IsEmpty())
        return FailSource(Error,TEXT("Character Version requires its exact authored source, Identity and kind."));
    if (!SourceRef(GameplayKit,TEXT("character"),DefinitionId) ||
        !SourceRef(Appearance,TEXT("appearance"),DefinitionId) ||
        !SourceRef(VisualCatalog,TEXT("character_visual"),DefinitionId))
        return FailSource(Error,TEXT("Version references must use the exact same Version key and native subsystem."));
    return true;
}
void UOGCharacterVersionAsset::CollectRequiredDefinitions(TArray<FOGDefinitionReference>& Out) const
{
    Super::CollectRequiredDefinitions(Out);
    FOGDefinitionReference IdentityRef; IdentityRef.System=TEXT("character_identity"); IdentityRef.Id=Version.IdentityId;
    Out.Add(IdentityRef);
    for (const auto* Ref:{&GameplayKit,&Appearance,&VisualCatalog}) if (Ref->Id.IsValid()) Out.Add(*Ref);
}
bool UOGCharacterVersionAsset::ValidateResolvedReferences(const FOGDefinitionResolver& Resolve,FString& Error) const
{
    if (!ValidateDefinition(Error) || !Resolve) return false;
    const auto* Identity=Cast<UOGCharacterIdentityAsset>(Resolve(TEXT("character_identity"),Version.IdentityId));
    if (!Identity || Identity->Identity.IdentityId!=Version.IdentityId || !Identity->ValidateDefinition(Error))
        return FailSource(Error,TEXT("Character Version does not resolve its exact canonical Identity."));
    FOGContentPackageManifest Manifest;
    Manifest.PackageId=DefinitionId;
    Manifest.CharacterVersions.Add(Version);
    TMap<FOGContentId,EOGCanonicalMaturity> Known;
    Known.Add(Identity->Identity.IdentityId,Identity->Identity.CanonicalMaturity);
    TArray<FString> Errors;
    if (!FOGContentManifestValidator::Validate(Manifest,Known,Errors))
    { Error=FString::Join(Errors,TEXT("; ")); return false; }
    if (GameplayKit.Id.IsValid())
    {
        const auto* Kit=Cast<UOGCharacterGameplayDefinition>(Resolve(GameplayKit.System,GameplayKit.Id));
        if (!Kit || Kit->IdentityId!=Version.IdentityId || Kit->DefinitionId!=Version.VersionId ||
            !Kit->ValidateDefinition(Error))
            return FailSource(Error,TEXT("Version gameplay source does not match the canonical Identity and Version."));
    }
    if (Appearance.Id.IsValid())
    {
        const auto* Asset=Cast<UOGCharacterAppearanceDefinition>(Resolve(Appearance.System,Appearance.Id));
        if (!Asset || Asset->IdentityId!=Version.IdentityId || Asset->VersionId!=Version.VersionId ||
            !Asset->ValidateContract(Error))
            return FailSource(Error,TEXT("Version appearance source does not match the canonical Identity and Version."));
    }
    if (VisualCatalog.Id.IsValid())
    {
        const auto* Catalog=Cast<UOGGate12CharacterVisualCatalog>(Resolve(VisualCatalog.System,VisualCatalog.Id));
        if (!Catalog || Catalog->Entries.Num()!=1 || Catalog->Entries[0].IdentityId!=Version.IdentityId ||
            Catalog->Entries[0].VersionId!=Version.VersionId)
            return FailSource(Error,TEXT("Version visual source does not match the canonical Identity and Version."));
    }
    return true;
}
