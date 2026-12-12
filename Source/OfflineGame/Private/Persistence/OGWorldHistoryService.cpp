#include "Persistence/OGWorldHistoryService.h"
#include "Persistence/OGSQLiteWorldStore.h"
#include "Persistence/OGRecoveryCatalogService.h"
#include "Runtime/OGGate12LocalRulerBootstrap.h"
#include "World/OGExistentialContinuity.h"
#include "Dom/JsonObject.h"
#include "HAL/FileManager.h"
#include "Misc/FileHelper.h"
#include "Misc/LexFromString.h"
#include "Misc/Paths.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonReader.h"

namespace
{
FString Directory() { return FPaths::Combine(FPaths::ProjectSavedDir(),TEXT("OfflineGame"),TEXT("TerminatedHistories")); }
bool ExactId(const FString& Value)
{ FGuid Id; return FGuid::ParseExact(Value,EGuidFormats::Digits,Id) && Id.IsValid() && Id.ToString(EGuidFormats::Digits)==Value; }
bool Load(const FString& Id,FOGTerminatedWorldHistory& Out,FString& Error)
{
    Out={}; if (!ExactId(Id)) return false;
    const FString FileName=TEXT("terminal_")+Id+TEXT(".db");
    const FString Manifest=FPaths::Combine(Directory(),FileName+TEXT(".history.json"));
    const int64 Size=IFileManager::Get().FileSize(*Manifest);
    FString Json,Schema,Text; TSharedPtr<FJsonObject> Data; bool Canonical=false,Replay=true;
    if (Size<1 || Size>65536 || !FFileHelper::LoadFileToString(Json,*Manifest) ||
        !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json),Data) || !Data ||
        !Data->TryGetStringField(TEXT("schema"),Schema) || Schema!=TEXT("noworld.terminated-history.v1") ||
        !Data->TryGetStringField(TEXT("archive_id"),Out.ArchiveId) || Out.ArchiveId!=Id ||
        !Data->TryGetStringField(TEXT("database_file"),Out.DatabaseFile) || Out.DatabaseFile!=FileName ||
        !Data->TryGetStringField(TEXT("content_hash"),Out.ContentHash) || Out.ContentHash.IsEmpty() ||
        !Data->TryGetStringField(TEXT("created_utc"),Out.CreatedUtc) ||
        !Data->TryGetStringField(TEXT("backup_id"),Out.BackupId) || Out.BackupId.IsEmpty() ||
        !Data->TryGetNumberField(TEXT("database_schema"),Out.SchemaVersion) || Out.SchemaVersion<1 ||
        !Data->TryGetBoolField(TEXT("canonical_history"),Canonical) || !Canonical ||
        !Data->TryGetBoolField(TEXT("noncanonical_replay"),Replay) || Replay ||
        !Data->TryGetStringField(TEXT("world_tick"),Text) || !LexTryParseString(Out.WorldTick,*Text) ||
        Out.WorldTick<0 || LexToString(Out.WorldTick)!=Text)
    { Error=TEXT("A concluded history index is unavailable or incomplete."); return false; }
    FGuid Entity;
    if (!Data->TryGetStringField(TEXT("ruler_id"),Text) || !FGuid::Parse(Text,Entity) || !Entity.IsValid()) return false;
    Out.RulerId=FOGEntityId(Entity);
    if (!Data->TryGetStringField(TEXT("terminal_receipt"),Text) || !FGuid::Parse(Text,Entity) || !Entity.IsValid()) return false;
    Out.TerminalReceipt=FOGEntityId(Entity);
    FDateTime Created;
    if (!FDateTime::ParseIso8601(*Out.CreatedUtc,Created)) return false;
    return IFileManager::Get().FileExists(*FPaths::Combine(Directory(),FileName));
}
}
bool FOGWorldHistoryService::List(TArray<FOGTerminatedWorldHistory>& Out,FString& Error)
{
    Out.Reset(); Error.Reset(); TArray<FString> Files;
    IFileManager::Get().FindFiles(Files,*(Directory()/TEXT("terminal_*.db.history.json")),true,false);
    for (const FString& File:Files)
    {
        if (!File.StartsWith(TEXT("terminal_")) || !File.EndsWith(TEXT(".db.history.json"))) continue;
        const FString Id=File.Mid(9,File.Len()-9-16); FOGTerminatedWorldHistory Record; FString RowError;
        if (Load(Id,Record,RowError)) Out.Add(MoveTemp(Record));
        else UE_LOG(LogTemp,Warning,TEXT("Concluded history index unavailable: %s"),*File);
    }
    Out.Sort([](const auto& A,const auto& B)
    { return A.CreatedUtc!=B.CreatedUtc?A.CreatedUtc>B.CreatedUtc:A.ArchiveId<B.ArchiveId; });
    return true;
}
bool FOGWorldHistoryService::Open(const FString& Id,FOGTerminatedWorldHistory& Out,
    TUniquePtr<IOGWorldStore>& Reader,FString& Error)
{
    Reader.Reset(); Error.Reset(); if (!Load(Id,Out,Error)) return false;
    const FString Path=FPaths::Combine(Directory(),Out.DatabaseFile);
    if (FOGRecoveryCatalogService::HashFile(Path)!=Out.ContentHash)
    { Error=TEXT("The concluded World no longer matches its preserved history."); return false; }
    auto ReadOnly=MakeUnique<FOGSQLiteWorldStore>();
    if (!ReadOnly->OpenReadOnlyExisting(Path,Error) || ReadOnly->GetSchemaVersion(Error)!=Out.SchemaVersion) return false;
    bool Found=false; FOGEntityId Ruler; FOGExistentialContinuityView Continuity;
    if (!FOGGate12LocalRulerBootstrap::TryLoad(*ReadOnly,Found,Ruler,Error) || !Found || Ruler!=Out.RulerId ||
        !FOGExistentialContinuityService(*ReadOnly).Read(Ruler,Out.WorldTick,Continuity,Error) ||
        !Continuity.bMayInitiateNewWorld || Continuity.TerminalReceipt!=Out.TerminalReceipt)
    { if (Error.IsEmpty()) Error=TEXT("This archive does not retain its concluded life."); return false; }
    Reader=MoveTemp(ReadOnly); return true;
}
