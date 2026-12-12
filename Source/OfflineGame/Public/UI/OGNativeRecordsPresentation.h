#pragma once

#include "CoreMinimal.h"
#include "Events/OGWorldEvent.h"
#include "Persistence/OGKnowledgeFactPage.h"
#include "UI/OGUiViewModels.h"

class IOGWorldStore;

struct OFFLINEGAME_API FOGNativeRecordsQuery
{
    FString Search;
    FName Category;
    /** Zero means all; otherwise the actual EOGUiKnowledgeState value. */
    int32 KnowledgeState=0;
};

/** Player-readable projection only. Neither raw payload JSON nor truth read
 * from an unrelated subject is carried into a normal Records widget. */
struct OFFLINEGAME_API FOGNativeRecordRow
{
    FString Key;
    FOGEntityId EventId,SubjectId,SourceEventId;
    int64 WorldTick=0;
    FName Category,Importance;
    FString Title,Body,Subject,Source;
    EOGUiKnowledgeState KnowledgeState=EOGUiKnowledgeState::Unknown;
    int32 ConfidenceBps=0;
    bool bHasAccessibleSource=false;
};

/** Existing owner-scoped ledger and verified KnowledgeFact readers, with
 * explicit bounded continuation instead of a fixed newest-history window. */
struct OFFLINEGAME_API FOGNativeRecordsPresentation
{
    static TArray<TPair<FName,FString>> Categories();
    static FName Classify(FName SourceKey);
    static FString CategoryTitle(FName Category);
    static bool ReadChroniclePage(IOGWorldStore& Store,const FOGEntityId& Ruler,int64 Tick,
        const FOGWorldEventCursor& Before,const FOGNativeRecordsQuery& Query,
        TArray<FOGNativeRecordRow>& Out,FOGWorldEventCursor& Next,FString& Error);
    static bool ReadIntelligencePage(IOGWorldStore& Store,const FOGEntityId& Ruler,int64 Tick,
        const FOGKnowledgeFactCursor& Before,const FOGNativeRecordsQuery& Query,
        TArray<FOGNativeRecordRow>& Out,FOGKnowledgeFactCursor& Next,FString& Error);
    /** This rechecks current owner, history visibility and causal time. A
     * knowledge source ID by itself never grants access to the source truth. */
    static bool ReadEvent(IOGWorldStore& Store,const FOGEntityId& Ruler,int64 Tick,
        const FOGEntityId& EventId,bool& Visible,FOGNativeRecordRow& Out,FString& Error);
};
