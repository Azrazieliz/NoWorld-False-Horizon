#pragma once

#include "CoreMinimal.h"
#include "Combat/OGTurnBattle.h"
#include "Combat/OGNativeBattleCommands.h"
#include "Events/OGWorldEvent.h"
#include "OGCombatHistory.generated.h"

UENUM(BlueprintType)
enum class EOGHistoricalTeamMode : uint8 { Historical, CurrentEvolved };

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGCombatHistoryView
{
    GENERATED_BODY()
    UPROPERTY(BlueprintReadOnly) FOGEntityId BattleId;
    UPROPERTY(BlueprintReadOnly) FOGEntityId RulerId;
    UPROPERTY(BlueprintReadOnly) FOGContentId EncounterId;
    UPROPERTY(BlueprintReadOnly) FOGEntityId OpeningReceipt;
    UPROPERTY(BlueprintReadOnly) FOGEntityId CompletionReceipt;
    UPROPERTY(BlueprintReadOnly) int64 StartedWorldTick=0;
    UPROPERTY(BlueprintReadOnly) int64 EndedWorldTick=0;
    UPROPERTY(BlueprintReadOnly) bool bReplayAvailable=false;
    UPROPERTY(BlueprintReadOnly) bool bCompleted=false;
    UPROPERTY(BlueprintReadOnly) FText Availability;
    UPROPERTY(BlueprintReadOnly) TArray<FOGEntityId> OriginalTeam;
    /** Historical seat indices only; totals are fetched a page at a time
     * and checked against the underlying personal and terminal receipts. */
    TArray<int32> ContributionSeats;
};

/** Local, noncanonical exercise progress. It cannot authorize World rewards
 * or stand in for the original encounter's immutable outcome. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGHistoricalExerciseView
{
    GENERATED_BODY()
    UPROPERTY(BlueprintReadOnly) FOGEntityId SessionId;
    UPROPERTY(BlueprintReadOnly) FOGEntityId RulerId;
    UPROPERTY(BlueprintReadOnly) FOGEntityId HistoricalBattleId;
    UPROPERTY(BlueprintReadOnly) FOGContentId EncounterId;
    UPROPERTY(BlueprintReadOnly) EOGHistoricalTeamMode Mode=EOGHistoricalTeamMode::Historical;
    UPROPERTY(BlueprintReadOnly) int64 ActionCount=0;
    UPROPERTY(BlueprintReadOnly) int64 PreparedWorldTick=0;
    UPROPERTY(BlueprintReadOnly) FDateTime SavedAtUtc;
    UPROPERTY(BlueprintReadOnly) bool bCompleted=false;
    /** Local revision witness only. Never interpreted as World authority. */
    FString CheckpointHash;
};

/** Uses directory metadata only for ordering. Contents, identity, team and
 * availability still come from the verified checkpoint and original history. */
struct OFFLINEGAME_API FOGHistoricalExerciseCursor
{
    FDateTime ModifiedUtc;
    FOGEntityId Session;
};

/** Only previously visible, settled facts. A row is neither an executor
 * request nor an omniscient inspection of the original battle snapshot. */
enum class EOGCombatRecordMoment : uint8 { Opening, PersonalTurn, AutomaticTurn, RulerCommand, OtherTurn, WorldConclusion };
enum class EOGCombatRecordOutcome : uint8 { Unspecified, NoSide, OriginalSide, OtherSide, SeveralSides };
struct OFFLINEGAME_API FOGCombatRecordMoment
{
    EOGCombatRecordMoment Kind=EOGCombatRecordMoment::OtherTurn;
    int32 OriginalSeat=INDEX_NONE;
    int64 OrdinaryTurn=INDEX_NONE;
    FOGContentId PersonalSkill;
    bool bPersonalHpChanged=false;
    FOGLargeNumber HpBefore,HpAfter;
    bool bConclusion=false;
};

/** Continuation can only be minted while following the exact predecessor
 * chain from this history's completion. The cursor carries no event payload. */
class OFFLINEGAME_API FOGCombatRecordCursor
{
public:
    bool HasMore() const { return Next.IsValid(); }
private:
    friend class FOGCombatHistoryService;
    FOGEntityId Battle,Ruler,Terminal,Opening,Next,CycleAnchor;
    int64 CeilingTick=0;
    int32 NextContributionSeat=INDEX_NONE;
    uint64 UntilAnchor=1,Span=1;
};

/** The same personal, realized totals visible in the original results.
 * No action IDs, private skill inputs or opponent dossiers leave the reader. */
struct OFFLINEGAME_API FOGCombatRecordContribution
{
    int32 OriginalSeat=INDEX_NONE;
    bool bRuler=false;
    FOGLargeNumber DirectDamage,PeriodicDamage,Healing;
};

struct OFFLINEGAME_API FOGCombatRecordPage
{
    FOGEntityId Battle;
    FOGContentId Encounter;
    EOGCombatRecordOutcome Outcome=EOGCombatRecordOutcome::Unspecified;
    bool bLinked=false;
    TArray<FOGCombatRecordMoment> Moments;
    FOGCombatRecordCursor Older,TeamReview;
    bool bReviewingTeam=false;
    TArray<FOGCombatRecordContribution> Contributions;
};

class IOGWorldStore;
class FOGOptionalPackageHost;
struct FOGWorldEvent;
class FJsonObject;

/** Durable historical opening plus its real canonical completion. Read-only
 * replay produces no victory evidence, inventory, vitality or world events. */
class OFFLINEGAME_API FOGCombatHistoryService
{
public:
    explicit FOGCombatHistoryService(IOGWorldStore& InStore):Store(InStore) {}
    bool Read(const FOGEntityId& Battle,const FOGEntityId& Ruler,FOGCombatHistoryView& Out,FString& Error) const;
    bool List(const FOGEntityId& Ruler,TArray<FOGCombatHistoryView>& Out,FString& Error) const;
    /** Newest first. Traverse immutable capture receipts, never every model in a World. */
    bool ListPage(const FOGEntityId& Ruler,const FOGWorldEventCursor& Before,int32 Limit,
        TArray<FOGCombatHistoryView>& Out,FOGWorldEventCursor& Next,FString& Error) const;
    bool ReadRecordPage(const FOGEntityId& Battle,const FOGEntityId& Ruler,const FOGCombatRecordCursor& Before,
        int32 ReceiptBudget,FOGCombatRecordPage& Out,FString& Error) const;
private:
    friend class UOGGameCoreSubsystem;
    friend class FOGHistoricalCombatReplay;
    friend class FOGCanonicalRematchService;
    bool RecordOpening(const FOGTurnBattle& Battle,const FOGTurnBattleState& Initial,
        const TArray<FOGNativePassiveBinding>& Passives,const FString& Rank,
        const FString& PackageClosure,const FString& SourceClosure,const FOGEntityId& Ruler,
        const FOGWorldEvent& Opening,FOGOptionalPackageHost* Host,FString& Error);
    bool RecordCompletion(const FOGTurnBattle& Battle,const FOGEntityId& Ruler,const FOGWorldEvent& Receipt,FString& Error);
    bool LoadArchive(const FOGEntityId& Battle,const FOGEntityId& Ruler,TSharedPtr<FJsonObject>& Archive,
        FOGCombatHistoryView& View,FString& Error) const;
    IOGWorldStore& Store;
};

/** A proposal against one detached exercise, not a canonical action or a
 * transferable authorization. Submission repeats the same native preflight. */
struct OFFLINEGAME_API FOGHistoricalActionReview
{
    FOGEntityId Session;
    int64 Cursor=INDEX_NONE;
    int64 NextSequence=INDEX_NONE;
    FOGResolvedCombatAction Action;
};

/** A native exercise, completely detached from canonical writes and
 * presentation actors. Saved exercises use their own local checkpoint files. */
class OFFLINEGAME_API FOGHistoricalCombatReplay
{
public:
    FOGHistoricalCombatReplay()=default;
    FOGHistoricalCombatReplay(const FOGHistoricalCombatReplay& Other);
    bool Open(IOGWorldStore& Store,const FOGEntityId& Ruler,const FOGEntityId& HistoricalBattle,
        EOGHistoricalTeamMode Mode,int64 CurrentTick,FOGOptionalPackageHost* Host,FString& Error);
    void Close();
    const FOGTurnBattle* GetBattle() const { return Battle.Get(); }
    const FOGCombatHistoryView& GetHistory() const { return History; }
    EOGHistoricalTeamMode GetMode() const { return TeamMode; }
    FOGEntityId GetSessionId() const { return SessionId; }
    bool ExportCheckpoint(FString& Out,FString& Error) const;
    bool RestoreCheckpoint(IOGWorldStore& Store,const FOGEntityId& Ruler,const FString& Input,int64 CurrentTick,FString& Error);
    static bool DescribeCheckpoint(const FString& Input,FOGHistoricalExerciseView& Out,FString& Error);
    bool ListCommands(const FOGEntityId& Source,TArray<FOGNativeBattleCommand>& Out,FString& Error) const;
    bool Preview(const FOGEntityId& Source,const FOGContentId& Skill,const TArray<FOGEntityId>& Targets,
        FOGHistoricalActionReview& Out,FString& Error) const;
    bool SubmitReviewed(const FOGHistoricalActionReview& Review,FString& Error);
    bool Submit(const FOGEntityId& Source,const FOGContentId& Skill,const TArray<FOGEntityId>& Targets,FString& Error);
    /** One legal native action for the currently acting side. Never grants a
     * canonical trusted clear or automates an actual World engagement. */
    bool AdvanceOpponent(FString& Error);
private:
    bool RestoreModel(const FString& Model,FOGTurnBattle& Out,FString& Error) const;
    bool EvolveTeam(IOGWorldStore& Store,const TSharedPtr<FJsonObject>& Archive,int64 Tick,
        FOGOptionalPackageHost* Host,FOGTurnBattle& InOut,FString& FrozenModel,FString& Error) const;
    bool Prepare(const FOGEntityId& Source,const FOGContentId& Skill,const TArray<FOGEntityId>& Targets,
        FOGHistoricalActionReview& Out,FString& Error) const;
    bool Apply(const FOGHistoricalActionReview& Review,FString& Error);
    TUniquePtr<FOGTurnBattle> Battle;
    FOGCombatHistoryView History;
    EOGHistoricalTeamMode TeamMode=EOGHistoricalTeamMode::Historical;
    FOGEntityId SessionId;
    int64 ActionCursor=0;
    int64 PreparedWorldTick=0;
    FString FrozenModelJson,HistoricalArchiveHash;
};
