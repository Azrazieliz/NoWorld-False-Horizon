#pragma once

#include "CoreMinimal.h"
#include "Content/OGContentId.h"
#include "Core/OGEntityId.h"
#include "World/OGTerritoryStateRecords.h"
#include "World/OGWorldStrategicEventDefinition.h"
#include "Runtime/OGCanonicalClockRuntime.h"
#include "Progression/OGCharacterAdvancementService.h"
#include "OGWorldStrategicRuntime.generated.h"

UENUM(BlueprintType)
enum class EOGWorldStrategicAction : uint8
{
    CrystallizeCore, CoreOperation, FuseCores, SetMainTerritory, SetDelegation,
    ConstituteArmy, DeclareWar, LeaveWar, CreateFront, MilitaryOperation,
    SaveTransportRoute, StartShipment, BeginCivilizationDevelopment,
    AcquireTerritory, SetCivilizationManager, RerouteShipment,
    BeginIndividualAutonomy, BeginKnowledgeProfile, CommunicateKnowledge, ApplyMemoryOperation,
    BeginExploration, CancelObjectWork, CollectObjectWorkEscrow, CharacterAdvancement, CharacterSkillSelection,
    ResumeShipment, ReconsiderMilitaryOrder
};

/** Native intent; owner and observation time are supplied by the actual player session. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGWorldStrategicCommand
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadWrite) EOGWorldStrategicAction Action=EOGWorldStrategicAction::CoreOperation;
    UPROPERTY(EditAnywhere,BlueprintReadWrite) FOGEntityId RequestId;
    UPROPERTY(EditAnywhere,BlueprintReadWrite) FOGEntityId SubjectId;
    UPROPERTY(EditAnywhere,BlueprintReadWrite) FOGEntityId TargetId;
    UPROPERTY(EditAnywhere,BlueprintReadWrite) FOGEntityId TerritoryId;
    UPROPERTY(EditAnywhere,BlueprintReadWrite) FOGEntityId LocationId;
    UPROPERTY(EditAnywhere,BlueprintReadWrite) FOGContentId DefinitionId;
    UPROPERTY(EditAnywhere,BlueprintReadWrite) FName Operation;
    UPROPERTY(EditAnywhere,BlueprintReadWrite) int64 Amount=0;
    UPROPERTY(EditAnywhere,BlueprintReadWrite) TArray<FOGEntityId> Participants;
    UPROPERTY(EditAnywhere,BlueprintReadWrite) TArray<FOGEntityId> Opponents;
    UPROPERTY(EditAnywhere,BlueprintReadWrite) TArray<FOGProjectResourceCost> Resources;
    UPROPERTY(EditAnywhere,BlueprintReadWrite,meta=(MultiLine=true)) FString PayloadJson=TEXT("{}");
};
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGWorldStrategicCommandResult
{
    GENERATED_BODY()
    UPROPERTY(BlueprintReadOnly) FOGEntityId EntityId;
    UPROPERTY(BlueprintReadOnly) FOGEntityId ReceiptId;
    UPROPERTY(BlueprintReadOnly) int64 NextDueWorldTick=-1;
    UPROPERTY(BlueprintReadOnly) FString StateJson=TEXT("{}");
};

/** Integrates existing strategic services with the one Director/clock and WorldStore.
 * Owns no simulation state, balances, ownership map or independent event queue. */
class OFFLINEGAME_API FOGWorldStrategicRuntime
{
public:
    FOGWorldStrategicRuntime(IOGWorldStore& InStore,FOGCanonicalClockRuntime& InClock,FOGOptionalPackageHost* InHost,
        FOGCharacterKitMutationBoundary InKitBoundary={})
        :Store(InStore),Clock(InClock),Host(InHost),KitBoundary(MoveTemp(InKitBoundary)) {}
    ~FOGWorldStrategicRuntime();
    bool Attach(FString& Error);
    bool Refresh(FString& Error);
    bool Execute(const FOGEntityId& Ruler,const FOGWorldStrategicCommand& Command,
        FOGWorldStrategicCommandResult& Out,FString& Error);
    /** Existing gameplay services may share one active native command and its clock registrations. */
    bool ExecuteGameplayAction(const TFunction<bool(int64,const FOGWorldStrategicEffectExecutor&,FString&)>& Action,FString& Error);
    static FName ResolverKey() { return TEXT("world.strategic_execution.v1"); }
private:
    bool Synchronize(int64 Tick,bool bOffline,FString& Error);
    bool Schedule(const FOGStrategicScheduleSpec& Spec,FOGWorldDirectorScheduleRecord& Out,FString& Error);
    bool Resolve(IOGWorldStore&,const FOGWorldDirectorScheduleRecord&,int64 ObservedTick,
        bool bOffline,FString& Outcome,FString& Error);
    bool ApplyEffect(const FOGWorldStrategicEventEffect& Effect,const FOGStrategicRuleContext& Context,
        const FOGEntityId& Cause,TArray<FOGEntityId>& OutCreatedEntities,FString& Error);
    bool ApplyEffects(const TArray<FOGWorldStrategicEventEffect>& Effects,const FOGStrategicRuleContext& Context,
        const FOGEntityId& Cause,bool& Succeeded,FString& FailureReason,FString& Error);
    bool RecoverRegistrations(FString& Error);
    bool IngestCanonicalReceipts(int64 Tick,FString& Error);
    bool ObserveCanonicalReceipt(const FOGEntityId& Source,int64 Tick,FString& Outcome,FString& Error);
    bool ObserveCharacterAdvancement(const FOGEntityId& Source,int64 Tick,FString& Outcome,FString& Error);
    bool RegisterSchedule(const FOGWorldDirectorScheduleRecord& Schedule,FString& Error);
    void ResetRootRegistrations() { RootRegistrations.Reset(); RootRegistrationIds.Reset(); }
    IOGWorldStore& Store;
    FOGCanonicalClockRuntime& Clock;
    FOGOptionalPackageHost* Host=nullptr;
    FOGCharacterKitMutationBoundary KitBoundary;
    TArray<FOGCanonicalDueActionRegistration> RootRegistrations;
    TSet<FOGEntityId> RootRegistrationIds;
    bool bAttached=false;
};
