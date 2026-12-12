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
};

struct OFFLINEGAME_API FOGKnowledgeFactPageEntry
{
    FOGKnowledgeFactRecord Fact;
    FOGKnowledgeFactCursor Cursor;
};
