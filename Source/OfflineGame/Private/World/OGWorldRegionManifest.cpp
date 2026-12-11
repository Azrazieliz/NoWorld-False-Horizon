#include "World/OGWorldRegionManifest.h"
#include "World/OGWorldDirectorService.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Misc/PackageName.h"
#include "Persistence/OGWorldStore.h"
#include "Runtime/OGOptionalPackageHost.h"

namespace
{
// Keep the authenticated manifest field identical to the portable ID grammar.
// FOGContentId also admits platform-classified alphanumeric characters; do not
// let a native install accept a binding the production validator cannot ship.
bool IsDirectorBindingToken(const FString& Value)
{
    for (const TCHAR C:Value)
        if (!((C>=TEXT('a') && C<=TEXT('z')) || (C>=TEXT('0') && C<=TEXT('9')) ||
              C==TEXT('_') || C==TEXT('.') || C==TEXT('/') || C==TEXT('-') || C==TEXT(':')))
            return false;
    return true; // FOGContentId enforces one interior separator and nonempty sides.
}
}

bool FOGWorldRegionManifest::Parse(const FString& Json,TArray<FOGPackagedWorldRegion>& Out,FString& Error,
    FOGContentId* OutDirectorFirstRelease)
{
    Out.Reset(); Error.Reset();
    if (OutDirectorFirstRelease) *OutDirectorFirstRelease=FOGContentId();
    TSharedPtr<FJsonObject> Root;
    if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json),Root) || !Root)
    { Error=TEXT("Invalid World package manifest."); return false; }
    FOGContentId DirectorFirstRelease;
    bool bHasBundleRoots=false;
    if (Root->HasField(TEXT("director_first_release_content_id")))
    {
        FString Id;
        const TArray<TSharedPtr<FJsonValue>>* Bundles=nullptr;
        if (!Root->TryGetStringField(TEXT("director_first_release_content_id"),Id) || !IsDirectorBindingToken(Id) ||
            !(DirectorFirstRelease=FOGContentId(MoveTemp(Id))).IsValid() ||
            (Root->HasField(TEXT("definition_bundles")) &&
                (!Root->TryGetArrayField(TEXT("definition_bundles"),Bundles) || !Bundles)))
        { Error=TEXT("Director first release requires one exact content ID and valid content roots."); return false; }
        bHasBundleRoots=Bundles && !Bundles->IsEmpty();
        // Full authenticated bundle path/index validation remains with the
        // existing provider. Here only admit well-shaped declared roots.
        if (Bundles)
            for (const auto& Value:*Bundles)
                if (!Value.IsValid() || Value->Type!=EJson::String || Value->AsString().IsEmpty())
                { Error=TEXT("Director first release contains an invalid definition root."); return false; }
    }
    const TArray<TSharedPtr<FJsonValue>> EmptyRows;
    const TArray<TSharedPtr<FJsonValue>>* Rows=&EmptyRows;
    if (Root->HasField(TEXT("world_regions")) &&
        (!Root->TryGetArrayField(TEXT("world_regions"),Rows) || !Rows))
    { Error=TEXT("world_regions must contain canonical Location IDs and cooked level paths."); return false; }
    TSet<FOGEntityId> Seen;
    for (const auto& Value:*Rows)
    {
        const TSharedPtr<FJsonObject>* Row=nullptr;
        FString Id,Level;
        FGuid Guid;
        if (!Value || !Value->TryGetObject(Row) || !Row || !*Row ||
            !(*Row)->TryGetStringField(TEXT("location_id"),Id) ||
            !FGuid::ParseExact(Id,EGuidFormats::DigitsWithHyphens,Guid) || !Guid.IsValid() ||
            !(*Row)->TryGetStringField(TEXT("level"),Level) ||
            !Level.StartsWith(TEXT("/Game/NoWorld/Packages/"),ESearchCase::CaseSensitive))
        { Error=TEXT("Invalid canonical location or optional cooked level path."); return false; }
        FOGPackagedWorldRegion Region;
        Region.LocationId=FOGEntityId(Guid); Region.Level=FSoftObjectPath(Level);
        if (Seen.Contains(Region.LocationId) || !Region.Level.IsValid() ||
            !Region.Level.GetSubPathString().IsEmpty() ||
            !FPackageName::IsValidLongPackageName(Region.Level.GetLongPackageName()) ||
            Region.Level.GetAssetName()!=FPackageName::GetShortName(Region.Level.GetLongPackageName()))
        { Error=TEXT("Ambiguous location mapping or invalid cooked map identity."); return false; }
        Seen.Add(Region.LocationId); Out.Add(MoveTemp(Region));
    }
    if (DirectorFirstRelease.IsValid() && Out.IsEmpty() && !bHasBundleRoots)
    { Error=TEXT("Director first release requires at least one World region or definition bundle."); return false; }
    if (OutDirectorFirstRelease) *OutDirectorFirstRelease=DirectorFirstRelease;
    return true;
}

bool FOGWorldRegionManifest::HasCommittedFirstRelease(IOGWorldStore& Store,const FOGContentId& Id,
    int64 WorldTick,FString& Error)
{
    if (!Id.IsValid()) return true; // An unbound package retains its historical behavior.
    bool bFound=false;
    FOGContentUnlockStateRecord Release;
    if (Store.IsWriteTransactionActive() || WorldTick<0)
    { Error=TEXT("Director first release requires committed canonical World state."); return false; }
    if (!Store.TryReadContentUnlockState(Id,bFound,Release,Error)) return false;
    if (!bFound || !Release.bHasReleasedWorldTick || Release.ReleasedWorldTick<0 ||
        Release.ReleasedWorldTick>WorldTick)
    { Error=TEXT("The authored World region has not reached its Director first release."); return false; }
    return FOGWorldDirectorService(Store).HasCanonicalFirstReleaseWitness(Id,Release.ReleasedWorldTick,WorldTick,Error);
}

bool FOGWorldRegionManifest::IsPlayerVisible(const FOGContentPackageRecord& Record,IOGWorldStore& Store,
    const FOGOptionalPackageHost* Host,int64 WorldTick)
{
    if (Record.SealedState==FName(TEXT("sealed"))) return false;
    TSharedPtr<FJsonObject> Root;
    const TCHAR* Field=TEXT("director_first_release_content_id");
    const bool bParsed=FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Record.ManifestJson),Root) && Root.IsValid();
    if (!bParsed || !Root->HasField(Field))
    {
        // Imported catalog metadata can omit a field, but cannot declassify a
        // previously receipted native package. Only the exact normal release
        // check below can disclose an opted-in package.
        const bool bReceiptBound=Host && Host->HasReceiptAuthoredFirstReleaseBinding(Record);
        return !bReceiptBound && (bParsed || !Record.ManifestJson.Contains(Field,ESearchCase::CaseSensitive));
    }

    TArray<FOGPackagedWorldRegion> Regions;
    FOGContentId ReleaseId;
    FString Error;
    return Host && Parse(Record.ManifestJson,Regions,Error,&ReleaseId) && ReleaseId.IsValid() &&
        Host->AuthenticateExternalDeclaration(Record,Error) &&
        HasCommittedFirstRelease(Store,ReleaseId,WorldTick,Error);
}
