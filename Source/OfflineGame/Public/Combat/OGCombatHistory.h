#pragma once

#include "CoreMinimal.h"
#include "Combat/OGTurnBattle.h"
#include "Combat/OGNativeBattleCommands.h"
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
    bool Submit(const FOGEntityId& Source,const FOGContentId& Skill,const TArray<FOGEntityId>& Targets,FString& Error);
    /** One legal native action for the currently acting side. Never grants a
     * canonical trusted clear or automates an actual World engagement. */
    bool AdvanceOpponent(FString& Error);
private:
    bool RestoreModel(const FString& Model,FOGTurnBattle& Out,FString& Error) const;
    bool EvolveTeam(IOGWorldStore& Store,const TSharedPtr<FJsonObject>& Archive,int64 Tick,
        FOGOptionalPackageHost* Host,FOGTurnBattle& InOut,FString& FrozenModel,FString& Error) const;
    bool Apply(const FOGEntityId& Source,const FOGContentId& Skill,const TArray<FOGEntityId>& Targets,FString& Error);
    TUniquePtr<FOGTurnBattle> Battle;
    FOGCombatHistoryView History;
    EOGHistoricalTeamMode TeamMode=EOGHistoricalTeamMode::Historical;
    FOGEntityId SessionId;
    int64 ActionCursor=0;
    int64 PreparedWorldTick=0;
    FString FrozenModelJson,HistoricalArchiveHash;
};
