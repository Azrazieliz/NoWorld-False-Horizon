#pragma once

#include "CoreMinimal.h"
#include "Containers/Ticker.h"
#include "Narrative/OGNarrativeService.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "UI/OGUiViewModels.h"
#include "OGNarrativeSessionSubsystem.generated.h"

class AActor;
class UOGGameCoreSubsystem;
struct FOGAuthoredNarrativeChoiceReview;

enum class EOGNarrativeJournalState : uint8
{
    Available, Reviewed, Active, Closing, Completed, Failed, Missed, Abandoned, WorldResolved, EditionUnavailable
};

struct OFFLINEGAME_API FOGNarrativeJournalObjective
{
    FString Text;
    int32 Recorded=0;
    int32 Required=0;
    bool bOptional=false;
};

// Only the currently disclosed slice crosses this boundary. In particular
// never copy the full catalog, future objectives, predicates, receipt IDs,
// branch conditions, outcome summaries or undetected coordinates to UMG.
struct OFFLINEGAME_API FOGNarrativeJournalEntry
{
    FOGContentId QuestId;
    FString Title;
    FString Description;
    FString Result;
    EOGNarrativeJournalState State=EOGNarrativeJournalState::Available;
    TArray<FOGNarrativeJournalObjective> Objectives;
    TArray<FOGNarrativeQuestAction> Actions;
    bool bTracked=false;
    bool bSubjectHere=false;
    bool bReturnToContact=false;
    bool bAutomaticProgress=false;
    bool bKnownLocation=false;
    FString GuidanceText;
};

struct OFFLINEGAME_API FOGNarrativeMemoryEntry
{
    int64 WorldTick = 0;
    FString Summary;
};

struct OFFLINEGAME_API FOGNarrativeCodexEntry
{
    FOGCodexEntryViewModel Entry;
    FString Summary;
    FOGEntityId SourceEventId;
    int32 ConfidenceBps=0;
};

/** Native journal/conversation command boundary. Stores only transient selection/review.
 * All quest, choice, branch and resource truth remains in the existing WorldStore. */
UCLASS()
class OFFLINEGAME_API UOGNarrativeSessionSubsystem : public UGameInstanceSubsystem
{
    GENERATED_BODY()
public:
    virtual void Initialize(FSubsystemCollectionBase& Collection) override;
    virtual void Deinitialize() override;
    bool CanOpenWorldSubject(const AActor& Subject, const AActor* Interactor, FString& Error) const;
    bool OpenWorldSubject(AActor* Subject, AActor* Interactor, FString& Error);
    void CloseSubject();
    bool HasOpenSubject() const { return SubjectActor.IsValid(); }
    bool ReadJournal(TArray<FOGNarrativeJournalEntry>& Out,FString& Error,const FOGContentId& Focus={}) const;
    bool SetQuestTracking(const FOGEntityId& ExpectedRuler, const FOGContentId& QuestId,
        bool bTrack, FString& Error);
    bool ReadRecentMemories(TArray<FOGNarrativeMemoryEntry>& Out, FString& Error) const;
    bool ReadMemoryPage(const FOGWorldEventCursor& Before, TArray<FOGNarrativeMemoryEntry>& Out,
        FOGWorldEventCursor& Next, FString& Error) const;
    bool ReadCodexDiscoveries(const FString& SearchText, FName CategoryFilter,
        TArray<FOGNarrativeCodexEntry>& Out, FString& Error) const;
    bool ReadSubjectDialogues(TArray<FOGNarrativeDialogueMenuEntry>& Out, FString& Error) const;
    bool ReadConversation(const FOGContentId& DialogueId, FOGNarrativeConversationView& Out, FString& Error) const;
    bool ReviewQuest(const FOGContentId& QuestId, EOGNarrativeCommand Kind,
        FOGNarrativePreview& Out,FString& Error,const FOGContentId& OutcomeId={},
        const FOGNarrativeQuestAction* Expected=nullptr);
    bool ReviewDialogue(const FOGContentId& DialogueId, const FOGContentId& ChoiceId,
        FOGNarrativePreview& Out, FString& Error);
    bool ConfirmReview(const FString& Token, const FOGEntityId& RequestId, FString& Error);
    void ClearReview();
    bool ReviewAuthoredChoice(const FOGEntityId& Document,const FString& LineId,const FString& ChoiceId,
        FOGAuthoredNarrativeChoiceReview& Out,FString& Error);
    bool ConfirmAuthoredChoice(const FOGEntityId& Document,const FString& LineId,const FString& ChoiceId,
        const FString& Token,const FOGEntityId& RequestId,FString& Error);
    void ClearAuthoredChoiceReview();
private:
    friend class UOGNativeNarrativePresenter;
    TWeakObjectPtr<AActor> SubjectActor;
    TWeakObjectPtr<AActor> SubjectInteractor;
    TWeakObjectPtr<UOGGameCoreSubsystem> BoundCore;
    FOGNarrativeCommand ReviewedCommand;
    FString ReviewedToken;
    FOGEntityId ReviewedRuler;
    bool bReviewedRequiresSubject = false;
    FOGEntityId AuthoredReviewDocument;
    FString AuthoredReviewLine,AuthoredReviewChoice,AuthoredReviewToken;
    FOGNarrativeContext AuthoredReviewContext;
    IOGWorldStore* AuthoredReviewStore=nullptr;
    uint64 AuthoredReviewDatabaseEpoch=0;

    FTSTicker::FDelegateHandle QuestLifecycleTicker;
    FDelegateHandle QuestLifecycleForegroundHandle;
    FOGEntityId QuestLifecycleRuler;
    TArray<FOGNarrativeQuestDefinition> ClosingQuestDefinitions;
    TSet<FName> QuestClosingEventTypes;
    TMap<FName, TSet<int64>> PendingQuestClosingTicks;
    int64 QuestLifecycleCatalogRevision = -1;
    double QuestLifecycleRetryAfter = 0.0;
    TAtomic<bool> bQuestLifecycleForegroundRequested{false};
    bool bQuestLifecycleCatalogLoaded = false;
    bool bQuestLifecycleNeedsCatchup = true;

    void QueueQuestClosingEvents(const TArray<FOGWorldEvent>& Events);
    void OnQuestLifecycleForeground();
    void RequestQuestLifecycleCatchup();
    bool TickQuestLifecycle(float DeltaSeconds);
    void ResetQuestLifecycle();
    bool ResolveWorldSubject(const AActor& Subject, const AActor* Interactor,
        FOGNarrativeContext& Out, FString& Error,bool bAllowActionTransaction=false) const;
    bool ResolveAuthoredChoiceContext(const FOGEntityId& Document,const FString& LineId,const FString& ChoiceId,
        FOGNarrativeContext& Out,FString& Error,bool bAllowActionTransaction=false) const;
    bool ResolveRuntime(UOGGameCoreSubsystem*& Core, IOGWorldStore*& Store,
        FOGNarrativeCatalog& Catalog, FOGNarrativeContext& Context, bool bUseSubject, FString& Error) const;
    bool PrepareQuestCommand(IOGWorldStore& Store, const FOGNarrativeCatalog& Catalog,
        FOGNarrativeContext Context, const FOGContentId& QuestId, EOGNarrativeCommand Kind,
        FOGNarrativeCommand& Out, FString& Error) const;
    void HandleRuntimeReleasing();
};
