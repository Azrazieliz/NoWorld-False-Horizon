#pragma once

#include "CoreMinimal.h"
#include "World/OGWorldStateRecords.h"

/** Exact stored ordering key. FName display spelling is not a storage cursor. */
struct OFFLINEGAME_API FOGKnowledgeFactCursor
{
    int64 UpdatedWorldTick=0;
    FString StorageFactKey;
    FOGEntityId SubjectEntityId;
    bool IsValid() const { return !StorageFactKey.IsEmpty(); }
    bool operator==(const FOGKnowledgeFactCursor& Other) const
    { return UpdatedWorldTick==Other.UpdatedWorldTick && StorageFactKey.Equals(Other.StorageFactKey,ESearchCase::CaseSensitive) && SubjectEntityId==Other.SubjectEntityId; }
    /** Same mixed sort directions and byte collation as the SQLite cursor. */
    bool Follows(const FOGKnowledgeFactCursor& Before) const
    {
        if (!IsValid() || !Before.IsValid()) return IsValid();
        if (UpdatedWorldTick!=Before.UpdatedWorldTick) return UpdatedWorldTick<Before.UpdatedWorldTick;
        const FTCHARToUTF8 CurrentKey(*StorageFactKey),PreviousKey(*Before.StorageFactKey);
        const int32 FactOrder=FMemory::Memcmp(CurrentKey.Get(),PreviousKey.Get(),FMath::Min(CurrentKey.Length(),PreviousKey.Length()));
        if (FactOrder!=0) return FactOrder>0;
        if (CurrentKey.Length()!=PreviousKey.Length()) return CurrentKey.Length()>PreviousKey.Length();
        const FString CurrentSubject=SubjectEntityId.IsValid()?SubjectEntityId.ToString():FString();
        const FString PreviousSubject=Before.SubjectEntityId.IsValid()?Before.SubjectEntityId.ToString():FString();
        return CurrentSubject.Compare(PreviousSubject,ESearchCase::CaseSensitive)>0;
    }
};

struct OFFLINEGAME_API FOGKnowledgeFactPageEntry
{
    FOGKnowledgeFactRecord Fact;
    FOGKnowledgeFactCursor Cursor;
};
