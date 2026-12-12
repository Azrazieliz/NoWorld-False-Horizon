#include "Runtime/OGGameCoreSubsystem.h"
#include "Runtime/OGGate12LocalRulerBootstrap.h"
#include "World/OGExistentialContinuity.h"
#include "Persistence/OGRecoveryCatalogService.h"
#include "Dom/JsonObject.h"
#include "HAL/FileManager.h"
#include "Misc/App.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"

bool UOGGameCoreSubsystem::ReadLocalContinuity(FOGExistentialContinuityView& Out,FString& Error) const
{
    Out={};
    if (!IsInGameThread() || !bCoreReady || bReleasingCanonicalRuntime || !WorldStore ||
        !WorldStore->IsOpen() || WorldStore->IsWriteTransactionActive())
    { Error=TEXT("The current life is unavailable while the World changes."); return false; }
    bool Found=false; FOGEntityId Ruler;
    if (!FOGGate12LocalRulerBootstrap::TryLoad(*WorldStore,Found,Ruler,Error) || !Found) return false;
    return FOGExistentialContinuityService(*WorldStore).Read(Ruler,GetCanonicalWorldTick(),Out,Error,OptionalPackageHost.Get());
}

bool UOGGameCoreSubsystem::StartWorldAfterTerminal(const FOGEntityId& ExpectedTerminalReceipt,
    FString& OutArchive,FString& Error,bool* Retired)
{
    OutArchive.Reset(); Error.Reset(); if (Retired) *Retired=false;
    if (bStartingTerminalWorld || !ExpectedTerminalReceipt.IsValid())
    { Error=TEXT("A new World requires the current concluded life."); return false; }
    TGuardValue<bool> Guard(bStartingTerminalWorld,true);
    FOGExistentialContinuityView Continuity;
    if (!ReadLocalContinuity(Continuity,Error) || !Continuity.bMayInitiateNewWorld ||
        Continuity.bWorldMayContinue || Continuity.TerminalReceipt!=ExpectedTerminalReceipt)
    { if (Error.IsEmpty()) Error=TEXT("This life has not reached a confirmed terminal conclusion."); return false; }
    return ClearCanonicalWorldInternal(false,Error,Retired,ExpectedTerminalReceipt,&OutArchive);
}

bool UOGGameCoreSubsystem::PreserveTerminalHistory(const FOGEntityId& Receipt,int64 Tick,
    FString& OutArchive,FString& Error)
{
    OutArchive.Reset();
    if (!WorldStore || !WorldStore->IsOpen() || WorldStore->IsWriteTransactionActive() || Tick<0)
    { Error=TEXT("Concluded history requires its settled World."); return false; }
    bool Found=false; FOGEntityId Ruler; FOGExistentialContinuityView Continuity;
    // Recheck after teardown: callbacks may have committed real consequences.
    if (!FOGGate12LocalRulerBootstrap::TryLoad(*WorldStore,Found,Ruler,Error) || !Found ||
        !FOGExistentialContinuityService(*WorldStore).Read(Ruler,Tick,Continuity,Error) ||
        !Continuity.bMayInitiateNewWorld || Continuity.bWorldMayContinue || Continuity.TerminalReceipt!=Receipt)
    { if (Error.IsEmpty()) Error=TEXT("The concluded life changed before its history could be preserved."); return false; }
    const FString Root=FPaths::Combine(FPaths::ProjectSavedDir(),TEXT("OfflineGame"));
    const FString Directory=FPaths::Combine(Root,TEXT("TerminatedHistories"));
    if (!IFileManager::Get().MakeDirectory(*Directory,true) && !IFileManager::Get().DirectoryExists(*Directory))
    { Error=TEXT("The concluded history could not be preserved. The current World is retained."); return false; }
    const FString Id=FGuid::NewGuid().ToString(EGuidFormats::Digits);
    const FString FileName=TEXT("terminal_")+Id+TEXT(".db");
    const FString Archive=FPaths::Combine(Directory,FileName);
    FString BackupId;
    if (!FOGRecoveryCatalogService::ExportWorldBackup(WorldStore->GetDatabasePath(),Archive,
        FPaths::Combine(Root,TEXT("RecoveryCatalog.json")),TEXT("offlinegame:canonical_world"),FApp::GetBuildVersion(),BackupId,Error)) return false;
    const FString Hash=FOGRecoveryCatalogService::HashFile(Archive);
    const int32 Schema=WorldStore->GetSchemaVersion(Error);
    if (Hash.IsEmpty() || Schema<=0) return false;
    auto Data=MakeShared<FJsonObject>();
    Data->SetStringField(TEXT("schema"),TEXT("noworld.terminated-history.v1"));
    Data->SetStringField(TEXT("archive_id"),Id); Data->SetStringField(TEXT("database_file"),FileName);
    Data->SetStringField(TEXT("ruler_id"),Ruler.ToString()); Data->SetStringField(TEXT("terminal_receipt"),Receipt.ToString());
    Data->SetStringField(TEXT("world_tick"),LexToString(Tick));
    Data->SetStringField(TEXT("created_utc"),FDateTime::UtcNow().ToIso8601());
    Data->SetNumberField(TEXT("database_schema"),Schema); Data->SetStringField(TEXT("content_hash"),Hash);
    Data->SetStringField(TEXT("backup_id"),BackupId); Data->SetBoolField(TEXT("canonical_history"),true);
    Data->SetBoolField(TEXT("noncanonical_replay"),false); Data->SetBoolField(TEXT("automatic_expiry"),false);
    FString Json;
    if (!FJsonSerializer::Serialize(Data.ToSharedRef(),TJsonWriterFactory<>::Create(&Json))) return false;
    const FString Manifest=Archive+TEXT(".history.json"),Temporary=Manifest+TEXT(".pending");
    if (!FFileHelper::SaveStringToFile(Json,*Temporary,FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM) ||
        !IFileManager::Get().Move(*Manifest,*Temporary,false,true,false,true))
    { Error=TEXT("The history copy is preserved, but its history index could not be published. The current World is retained."); return false; }
    // This directory is deliberately outside rotating recovery snapshots.
    // Only after both the protected database and index exist may retirement run.
    OutArchive=Archive; return true;
}
