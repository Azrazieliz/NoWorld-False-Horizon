#include "World/OGWorldRegionManifest.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Misc/PackageName.h"

bool FOGWorldRegionManifest::Parse(const FString& Json,TArray<FOGPackagedWorldRegion>& Out,FString& Error)
{
    Out.Reset(); Error.Reset();
    TSharedPtr<FJsonObject> Root;
    if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json),Root) || !Root)
    { Error=TEXT("Invalid World package manifest."); return false; }
    if (!Root->HasField(TEXT("world_regions"))) return true;
    const TArray<TSharedPtr<FJsonValue>>* Rows=nullptr;
    if (!Root->TryGetArrayField(TEXT("world_regions"),Rows) || !Rows)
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
    return true;
}
