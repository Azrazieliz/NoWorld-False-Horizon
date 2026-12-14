#include "Combat/OGHistoricalReplayStorage.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformFileManager.h"
#include "GenericPlatform/GenericPlatformFile.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"

namespace
{
FString Directory(const FOGEntityId& Ruler)
{ return FPaths::Combine(FPaths::ProjectSavedDir(),TEXT("OfflineGame"),TEXT("HistoricalExercises"),Ruler.ToString()); }
FString Path(const FOGEntityId& Ruler,const FOGEntityId& Session)
{ return FPaths::Combine(Directory(Ruler),Session.ToString()+TEXT(".exercise.json")); }
bool Scope(const FOGEntityId& Ruler,const FOGEntityId& Session,FString& Error)
{
    if (!IsInGameThread() || !Ruler.IsValid() || !Session.IsValid())
    { Error=TEXT("An exercise file requires its actual Ruler and session identities."); return false; }
    return true;
}
bool ReadFile(const FString& File,const FOGEntityId& Ruler,const FOGEntityId& Session,FString& Out,
    FString& Error,FOGHistoricalExerciseView* Description=nullptr)
{
    Out.Reset();
    if (!FFileHelper::LoadFileToString(Out,*File)) return false;
    FOGHistoricalExerciseView View;
    if (!FOGHistoricalCombatReplay::DescribeCheckpoint(Out,View,Error) || View.RulerId!=Ruler || View.SessionId!=Session)
    { Out.Reset(); if (Error.IsEmpty()) Error=TEXT("The exercise file belongs to another World or session."); return false; }
    if (Description) *Description=MoveTemp(View);
    return true;
}

bool ReadPublished(const FOGEntityId& Ruler,const FOGEntityId& Session,FString& Out,FString& Error,
    FOGHistoricalExerciseView* Description=nullptr)
{
    const FString File=Path(Ruler,Session);
    FString LatestError;
    if (ReadFile(File,Ruler,Session,Out,LatestError,Description)) return true;
    if (ReadFile(File+TEXT(".previous"),Ruler,Session,Out,Error,Description)) return true;
    if (Error.IsEmpty()) Error=LatestError.IsEmpty()?TEXT("This local exercise checkpoint is unavailable."):LatestError;
    return false;
}

bool Newer(const FOGHistoricalExerciseCursor& A,const FOGHistoricalExerciseCursor& B)
{
    return A.ModifiedUtc!=B.ModifiedUtc?A.ModifiedUtc>B.ModifiedUtc:
        A.Session.ToString().Compare(B.Session.ToString(),ESearchCase::CaseSensitive)<0;
}

/** Unordered local directory: retain the newest eligible page plus one
 * lookahead, not every name, payload, checkpoint or historical battle. */
struct FExerciseWindow final : IPlatformFile::FDirectoryVisitor
{
    explicit FExerciseWindow(const FOGHistoricalExerciseCursor& Cursor,int32 InLimit)
        : Before(Cursor),Limit(InLimit) {}
    FOGHistoricalExerciseCursor Before;
    int32 Limit;
    TArray<FOGHistoricalExerciseCursor> Rows;
    virtual bool Visit(const TCHAR* FilenameOrDirectory,bool bIsDirectory) override
    {
        if (bIsDirectory) return true;
        const FString File(FilenameOrDirectory);
        FString Stem=FPaths::GetCleanFilename(File);
        const bool Spare=Stem.RemoveFromEnd(TEXT(".previous"),ESearchCase::CaseSensitive);
        if (!Stem.RemoveFromEnd(TEXT(".exercise.json"),ESearchCase::CaseSensitive)) return true;
        FGuid Guid;
        if (!FGuid::Parse(Stem,Guid) || !Guid.IsValid()) return true;
        FOGHistoricalExerciseCursor Row; Row.Session=FOGEntityId(Guid);
        if (!Row.Session.ToString().Equals(Stem,ESearchCase::CaseSensitive)) return true;
        // A spare with no visible final file remains recoverable after an
        // interrupted publication. A pending file never supplies a session.
        auto& Files=IFileManager::Get();
        if (Spare && Files.FileExists(*File.LeftChop(FCString::Strlen(TEXT(".previous"))))) return true;
        Row.ModifiedUtc=Files.GetTimeStamp(*File);
        if (Before.Session.IsValid() && !Newer(Before,Row)) return true;
        if (Rows.Num()>Limit && !Newer(Row,Rows.Last())) return true;
        int32 Index=0;
        while (Index<Rows.Num() && Newer(Rows[Index],Row)) ++Index;
        if (Rows.IsValidIndex(Index) && Rows[Index].Session==Row.Session) return true;
        if (Rows.Num()>Limit) Rows.Pop(EAllowShrinking::No);
        Rows.Insert(MoveTemp(Row),Index); return true;
    }
};
}

bool FOGHistoricalReplayStorage::Save(const FOGHistoricalCombatReplay& Replay,FString& Error)
{
    const auto Ruler=Replay.GetHistory().RulerId,Session=Replay.GetSessionId(); FString Data;
    if (!Scope(Ruler,Session,Error) || !Replay.ExportCheckpoint(Data,Error)) return false;
    auto& Files=IFileManager::Get(); const FString Root=Directory(Ruler);
    if (!Files.DirectoryExists(*Root) && !Files.MakeDirectory(*Root,true))
    { Error=TEXT("The local historical exercise directory could not be created."); return false; }
    const FString Final=Path(Ruler,Session),Pending=Final+TEXT(".pending");
    FString Previous,Problem;
    // Keep the preceding verified exercise checkpoint until the replacement
    // has been published. A damaged latest file never overwrites that copy.
    if (ReadFile(Final,Ruler,Session,Previous,Problem) &&
        Files.Copy(*(Final+TEXT(".previous")),*Final,true,true)!=COPY_OK)
    { Error=TEXT("The previous exercise checkpoint could not be preserved."); return false; }
    if (!FFileHelper::SaveStringToFile(Data,*Pending,FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM) ||
        !Files.Move(*Final,*Pending,true,true,false,true))
    { Error=TEXT("The exercise checkpoint could not be published. Its displayed progress was not advanced."); return false; }
    return true;
}
bool FOGHistoricalReplayStorage::Load(const FOGEntityId& Ruler,const FOGEntityId& Session,FString& Out,FString& Error)
{
    Out.Reset(); if (!Scope(Ruler,Session,Error)) return false;
    return ReadPublished(Ruler,Session,Out,Error);
}
bool FOGHistoricalReplayStorage::ListPage(const FOGEntityId& Ruler,const FOGHistoricalExerciseCursor& Before,
    int32 Limit,TArray<FOGHistoricalExerciseView>& Out,FOGHistoricalExerciseCursor& Next,FString& Error)
{
    Out.Reset(); Next={}; Error.Reset();
    if (!IsInGameThread() || !Ruler.IsValid() || Limit<=0 || Limit==MAX_int32)
    { Error=TEXT("Saved exercises require a current Ruler and a positive page size with one lookahead."); return false; }
    const FString Root=Directory(Ruler);
    if (!IFileManager::Get().DirectoryExists(*Root)) return true;
    FExerciseWindow Window(Before,Limit);
    if (!FPlatformFileManager::Get().GetPlatformFile().IterateDirectory(*Root,Window))
    { Error=TEXT("This device could not read the exercise directory."); return false; }
    for (int32 I=0;I<FMath::Min(Limit,Window.Rows.Num());++I)
    {
        FOGHistoricalExerciseView View; FString Input,Problem;
        if (ReadPublished(Ruler,Window.Rows[I].Session,Input,Problem,&View)) Out.Add(MoveTemp(View));
        else UE_LOG(LogTemp,Warning,TEXT("Saved historical exercise unavailable: %s"),*Problem);
    }
    // Traverse unreadable files too. A damaged page must not hide an older one.
    if (Window.Rows.Num()>Limit) Next=Window.Rows[Limit-1];
    return true;
}
bool FOGHistoricalReplayStorage::List(const FOGEntityId& Ruler,TArray<FOGHistoricalExerciseView>& Out,FString& Error)
{
    Out.Reset();
    if (!IsInGameThread() || !Ruler.IsValid()) { Error=TEXT("Saved exercises require the current Ruler."); return false; }
    TArray<FString> Names; TSet<FOGEntityId> Seen;
    IFileManager::Get().FindFiles(Names,*FPaths::Combine(Directory(Ruler),TEXT("*.exercise.json*")),true,false);
    for (const auto& Name:Names)
    {
        FString Stem=Name; Stem.RemoveFromEnd(TEXT(".previous"));
        if (!Stem.RemoveFromEnd(TEXT(".exercise.json"))) continue; FGuid Guid;
        if (!FGuid::Parse(Stem,Guid) || !Guid.IsValid()) continue;
        const FOGEntityId Session(Guid); if (Seen.Contains(Session)) continue; Seen.Add(Session);
        FString Input,Problem; FOGHistoricalExerciseView View;
        if (!Load(Ruler,Session,Input,Problem) || !FOGHistoricalCombatReplay::DescribeCheckpoint(Input,View,Problem))
        {
            // Preserve a damaged or interrupted local file for recovery;
            // one unavailable exercise does not hide every other session.
            UE_LOG(LogTemp,Warning,TEXT("Saved historical exercise unavailable: %s"),*Problem); continue;
        }
        Out.Add(MoveTemp(View));
    }
    Out.Sort([](const auto& A,const auto& B){return A.SavedAtUtc!=B.SavedAtUtc?A.SavedAtUtc>B.SavedAtUtc:A.SessionId.ToString()<B.SessionId.ToString();});
    return true;
}
bool FOGHistoricalReplayStorage::Remove(const FOGEntityId& Ruler,const FOGEntityId& Session,FString& Error,const FString& ExpectedHash)
{
    if (!Scope(Ruler,Session,Error)) return false;
    FString Input; FOGHistoricalExerciseView View;
    if (!ReadPublished(Ruler,Session,Input,Error,&View)) return false;
    if (!ExpectedHash.IsEmpty() && !View.CheckpointHash.Equals(ExpectedHash,ESearchCase::CaseSensitive))
    { Error=TEXT("The saved exercise changed. Review the current save before removing it."); return false; }
    const FString File=Path(Ruler,Session);
    if (!IFileManager::Get().Delete(*File,false,true,true) ||
        !IFileManager::Get().Delete(*(File+TEXT(".previous")),false,true,true))
    { Error=TEXT("The selected local exercise checkpoint could not be removed."); return false; }
    // A staged file cannot be resumed and has never been canonical history.
    IFileManager::Get().Delete(*(File+TEXT(".pending")),false,true,true); return true;
}
