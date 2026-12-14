#include "UI/OGGate12CharacterVisualCatalog.h"

#include "Engine/Texture2D.h"
#include "UObject/Package.h"
#include "ImageUtils.h"
#include "Misc/Paths.h"
#include "Misc/FileHelper.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Characters/OGCharacterAppearanceDefinition.h"
#include "Characters/OGContentCharacterActors.h"
#include "Content/OGDefinitionLibrary.h"

namespace
{
// Compatibility data is local authored content; no particular identity is a
// required member of the native catalog. Ambiguous source keys fail closed.
TSharedPtr<FJsonObject> ReadExactRow(const TCHAR* Filename,const TCHAR* SchemaName,
    const FOGContentId& Identity,const FOGContentId& Version,FOGOptionalPackageHost* Host)
{
    FString Manifest,Error;
    const FString File=FPaths::Combine(FPaths::ProjectContentDir(),Filename);
    const auto Lease=FOGDefinitionConsumerLease::ForCatalogSource(Host,FOGContentId(),Error);
    if (!Lease || !Lease->ValidateContentFile(File,false,Error) ||
        !FFileHelper::LoadFileToString(Manifest,*File)) return nullptr;
    TSharedPtr<FJsonObject> Root;
    if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Manifest),Root) || !Root) return nullptr;
    FString Schema; const TArray<TSharedPtr<FJsonValue>>* Rows=nullptr;
    if (!Root->TryGetStringField(TEXT("schema"),Schema) || Schema!=SchemaName ||
        !Root->TryGetArrayField(TEXT("characters"),Rows) || !Rows) return nullptr;
    TSharedPtr<FJsonObject> Exact;
    for (const auto& Value:*Rows)
    {
        const auto Row=Value.IsValid()?Value->AsObject():nullptr; FString Id,V;
        if (!Row || !Row->TryGetStringField(TEXT("identity"),Id) ||
            !Row->TryGetStringField(TEXT("version"),V) ||
            Id!=Identity.ToString() || V!=Version.ToString()) continue;
        if (Exact) return nullptr;
        Exact=Row;
    }
    return Exact;
}
void ApplyAppearance(FOGGate12CharacterVisualEntry& Entry,const UOGCharacterAppearanceDefinition& Native)
{
    Entry.WardrobeStateJsonField=Native.WardrobeStateJsonField;
    Entry.ApprovedWardrobeChoices.Reset();
    for (const auto& Row:Native.Wardrobes) Entry.ApprovedWardrobeChoices.Add(Row.WardrobeId);
    Entry.ApprovedWorldPlayableClass=TSoftClassPtr<AOGWorldPrototypeCharacter>(AOGContentPlayableCharacter::StaticClass());
}
bool ApplyLegacyVisual(const FOGContentId& Identity,const FOGContentId& Version,
    FOGGate12CharacterVisualEntry& Entry,bool HasDeclared,FOGOptionalPackageHost* Host)
{
    const auto Row=ReadExactRow(TEXT("NoWorld/ContentFactory/LegacyCharacterVisuals.json"),
        TEXT("noworld.character_visual_compatibility.v1"),Identity,Version,Host);
    if (!Row) return false;
    FString Source;
    if (!Row->TryGetStringField(TEXT("artwork_source"),Source) ||
        !Source.StartsWith(TEXT("NoWorld/"),ESearchCase::CaseSensitive) ||
        Source.Contains(TEXT("..")) || Source.Contains(TEXT(":")) || Source.Contains(TEXT("\\"))) return false;
    const FString File=FPaths::Combine(FPaths::ProjectContentDir(),Source);
    FString Error;
    const auto Lease=FOGDefinitionConsumerLease::ForCatalogSource(Host,FOGContentId(),Error);
    if (!Lease || !Lease->ValidateContentFile(File,false,Error)) return false;
    // An absent compatibility payload cannot invent a new roster presentation.
    if (!HasDeclared && !FPaths::FileExists(File)) return false;
    FString Preview,World;
    Row->TryGetStringField(TEXT("native_preview_class"),Preview);
    Row->TryGetStringField(TEXT("native_world_class"),World);
    if (!World.IsEmpty())
    {
        Entry.ApprovedWorldPlayableClass=TSoftClassPtr<AOGWorldPrototypeCharacter>(FSoftObjectPath(World));
        if (!Preview.IsEmpty()) Entry.GenuineCharacterPreviewClass=TSoftClassPtr<AActor>(FSoftObjectPath(Preview));
    }
    else if (!Preview.IsEmpty() && Entry.GenuineCharacterPreviewClass.IsNull())
        Entry.GenuineCharacterPreviewClass=TSoftClassPtr<AActor>(FSoftObjectPath(Preview));
    Entry.OriginalArtwork2D.Reset(); Entry.ApprovedSfwArtwork2D.Reset();
    // Base-embedded compatibility originals only. Independent packages use
    // typed soft asset references and their own residency leases.
    static TMap<FString,TWeakObjectPtr<UTexture2D>> Imported;
    UTexture2D* Texture=Imported.FindRef(File).Get();
    if (!Texture && FPaths::FileExists(File))
    {
        Texture=FImageUtils::ImportFileAsTexture2D(File);
        if (Texture) { Texture->AddToRoot(); Imported.Add(File,Texture); }
    }
    if (Texture)
    {
        Entry.OriginalArtwork2D=TSoftObjectPtr<UTexture2D>(Texture);
        bool bPrivacySafe=false;
        if (Row->TryGetBoolField(TEXT("privacy_safe_artwork"),bPrivacySafe) && bPrivacySafe)
            Entry.ApprovedSfwArtwork2D=TSoftObjectPtr<UTexture2D>(Texture);
    }
    return true;
}
}

UOGGate12CharacterVisualCatalog* UOGGate12CharacterVisualCatalog::GetRuntimeCatalog(FOGOptionalPackageHost* Host)
{
    // Do not require the historical character catalog merely to consult the
    // installed definition registry. Preserve optional authored legacy data.
    const FSoftObjectPath LegacyPath(TEXT("/Game/NoWorld/UI/DA_NoWorld_CharacterVisuals.DA_NoWorld_CharacterVisuals"));
    FString Error;
    if (FOGDefinitionConsumerLease::ForBase(Host,LegacyPath,Error))
        if (auto* Legacy=LoadObject<UOGGate12CharacterVisualCatalog>(nullptr,*LegacyPath.ToString(),nullptr,LOAD_NoWarn);
            Legacy && FSoftObjectPath(Legacy)==LegacyPath) return Legacy;
    return GetMutableDefault<UOGGate12CharacterVisualCatalog>();
}

const FOGGate12CharacterVisualEntry* UOGGate12CharacterVisualCatalog::FindExact(
    const FOGContentId& IdentityId,const FOGContentId& VersionId,FOGOptionalPackageHost* Host) const
{
    if (!IdentityId.IsValid() || !VersionId.IsValid()) return nullptr;
    auto* Library=UOGDefinitionLibrary::Get();
    if (Library)
        if (auto* PackageCatalog=Cast<UOGGate12CharacterVisualCatalog>(Library->Resolve(TEXT("character_visual"),VersionId)))
        {
            // Definition admission validates a single exact entry for its Version.
            if (PackageCatalog->Entries.Num()!=1 || PackageCatalog->Entries[0].IdentityId!=IdentityId ||
                PackageCatalog->Entries[0].VersionId!=VersionId) return nullptr;
            return &PackageCatalog->Entries[0];
        }

    const FOGGate12CharacterVisualEntry* Declared=nullptr;
    for (const auto& Candidate:Entries)
        if (Candidate.IdentityId==IdentityId && Candidate.VersionId==VersionId)
        { if (Declared) return nullptr; Declared=&Candidate; }

    FOGGate12CharacterVisualEntry Entry=Declared?*Declared:FOGGate12CharacterVisualEntry();
    Entry.IdentityId=IdentityId; Entry.VersionId=VersionId;
    bool Resolved=false;
    if (Library)
        if (auto* Appearance=Cast<UOGCharacterAppearanceDefinition>(Library->Resolve(TEXT("appearance"),VersionId)))
        {
            FString Error;
            if (Appearance->IdentityId!=IdentityId || Appearance->VersionId!=VersionId ||
                !Appearance->ValidateContract(Error)) return nullptr;
            ApplyAppearance(Entry,*Appearance);
            Resolved=true;
        }
    if (!Resolved)
        Resolved=ApplyLegacyVisual(IdentityId,VersionId,Entry,Declared!=nullptr,Host);
    if (!Resolved && Declared) return Declared;
    if (!Resolved)
    {
        const auto Exact=ReadExactRow(TEXT("NoWorld/ContentFactory/Characters.json"),
            TEXT("noworld.content_factory.index.v1"),IdentityId,VersionId,Host);
        FString Asset;
        if (!Exact || !Exact->TryGetStringField(TEXT("appearance"),Asset) ||
            !Asset.StartsWith(TEXT("/Game/NoWorld/ContentFactory/Appearances/"))) return nullptr;
        FString Error;
        if (!FOGDefinitionConsumerLease::ForBase(Host,FSoftObjectPath(Asset),Error)) return nullptr;
        auto* Native=LoadObject<UOGCharacterAppearanceDefinition>(nullptr,*Asset);
        if (!Native || Native->GetPathName()!=Asset || Native->IdentityId!=IdentityId ||
            Native->VersionId!=VersionId || !Native->ValidateContract(Error)) return nullptr;
        ApplyAppearance(Entry,*Native);
        FString Artwork;
        if (Exact->TryGetStringField(TEXT("artwork"),Artwork) &&
            Artwork.StartsWith(TEXT("/Game/NoWorld/ContentFactory/Art/")))
            Entry.OriginalArtwork2D=TSoftObjectPtr<UTexture2D>(FSoftObjectPath(Artwork));
    }

    // Only soft references are cached. A new publication revision rebuilds
    // derived entries rather than keeping stale definitions after withdrawal.
    static int64 Revision=-1;
    static TWeakObjectPtr<UOGDefinitionLibrary> Owner;
    static TMap<FString,FOGGate12CharacterVisualEntry> Cache;
    if (Owner.Get()!=Library || Revision!=(Library?Library->GetRevision():0))
    {
        Cache.Reset(); Owner=Library; Revision=Library?Library->GetRevision():0;
    }
    const FString Key=GetPathName()+TEXT("|")+IdentityId.ToString()+TEXT("|")+VersionId.ToString();
    return &Cache.Add(Key,MoveTemp(Entry));
}

UTexture2D* UOGGate12CharacterVisualCatalog::LoadExactArtwork(const FOGGate12CharacterVisualEntry& Entry,
    const FOGContentId& Identity,const FOGContentId& Version,bool bSafePresentation,
    FOGOptionalPackageHost* Host,TUniquePtr<FOGDefinitionConsumerLease>& OutLease)
{
    OutLease.Reset();
    if (Entry.IdentityId!=Identity || Entry.VersionId!=Version) return nullptr;
    const auto Artwork=bSafePresentation?Entry.ApprovedSfwArtwork2D:Entry.OriginalArtwork2D;
    if (Artwork.IsNull()) return nullptr;
    const FSoftObjectPath TexturePath=Artwork.ToSoftObjectPath();
    TUniquePtr<FOGDefinitionConsumerLease> Lease;
    if (auto* Library=UOGDefinitionLibrary::Get())
        if (auto* Published=Cast<UOGGate12CharacterVisualCatalog>(
                Library->Resolve(TEXT("character_visual"),Version)))
        {
            if (Published->Entries.Num()!=1 || &Published->Entries[0]!=&Entry) return nullptr;
            FString Error;
            Lease=Library->AcquireConsumer(TEXT("character_visual"),Version,Published,Host,Error);
            if (!Lease || !Lease->ValidateAsset(TexturePath,Error)) return nullptr;
        }
    if (!Lease)
    {
        // Legacy imports are already-created transient textures, not packages
        // to resolve. All synchronous loads must prove base ownership instead.
        if (auto* Local=Artwork.Get(); Local && Local->GetOutermost()==GetTransientPackage() &&
            FSoftObjectPath(Local)==TexturePath) return Local;
        FString Error;
        Lease=FOGDefinitionConsumerLease::ForBase(Host,TexturePath,Error);
        if (!Lease) return nullptr;
    }
    auto* Texture=Artwork.LoadSynchronous();
    FString Residency;
    if (!Texture || FSoftObjectPath(Texture)!=TexturePath || !Lease ||
        !Lease->ValidateResidency(Residency) || !Lease->ValidateAsset(TexturePath,Residency)) return nullptr;
    OutLease=MoveTemp(Lease);
    return Texture;
}
