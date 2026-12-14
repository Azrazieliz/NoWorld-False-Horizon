#pragma once

#include "World/OGWorldStrategicEventDefinition.h"
#include "World/OGWorldStateRecords.h"
#include "OGWorldExplorationService.generated.h"

class UOGWorldExplorationPoint;
struct FOGLandmarkBinding;
struct FOGDispatchPassage;

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGWorldExplorationOutcome
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName OutcomeId;
    /** completed / failed / interrupted / repeat / wait. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName State=FName(TEXT("completed"));
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString RequirementsJson=TEXT("{\"constant\":false}");
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bMoveToDestination=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bDiscoverLocation=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) EOGLocationKnowledgeLevel DiscoveryLevel=EOGLocationKnowledgeLevel::Observed;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName InjuryState;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 InjurySeverityBps=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGWorldStrategicEventEffect> Effects;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 RequestedIrreversibleLossBps=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MaximumOfflineLossBps=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bProtectedCollapse=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FName> ConsequenceScopeBindings;
};

/** An authored interaction with existing geography. This defines neither a
 * replacement map nor a universal travel speed, stamina cost or hazard model. */
UCLASS(BlueprintType)
class OFFLINEGAME_API UOGWorldExplorationDefinition : public UOGReusableDefinition
{
    GENERATED_BODY()
public:
    UOGWorldExplorationDefinition() { System=SystemId(); }
    static FName SystemId() { return TEXT("world.exploration_action"); }
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName ActionKind=FName(TEXT("interact"));
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName Mechanism;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGEntityId OriginLocationId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGEntityId DestinationLocationId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGEntityId TargetEntityId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FVector ArrivalLocalPosition=FVector::ZeroVector;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName ArrivalMovementContext;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGEntityId RealityJunctionId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString ExceptionalCrossingRequirementsJson=TEXT("{\"constant\":false}");
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString SourceRequirementsJson=TEXT("{\"constant\":false}");
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString AdmissionRequirementsJson=TEXT("{\"constant\":false}");
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString ContinuationRequirementsJson=TEXT("{\"constant\":true}");
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bRequiresNativeWitness=true;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bRequiresContinuousNativeContact=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bReserveActor=true;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bRequiresUnassignedActor=true;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 DurationTicks=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bLocalDuration=true;
    /** Zero keeps a meaningful blocked action suspended until actual evidence. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 ReconsiderationTicks=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 DeadlineTicks=0;
    /** Only exposure actions repeat, while actual presence remains in their habitat. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 RepeatLocalTicks=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGProjectResourceCost> Costs;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 AdmissionRequestedIrreversibleLossBps=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 AdmissionMaximumOfflineLossBps=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGWorldExplorationOutcome> Outcomes;
    virtual bool ValidateDefinition_Implementation(FString& Error) const override;
};

UENUM(BlueprintType)
enum class EOGWorldLandmarkApproach : uint8
{
    AtSite,FromParent,FromConstructionRoot,ReturnToParent,ReturnToConstructionRoot
};

/** Reusable physical verb on a real construction constituent. This is a
 * world.exploration_action, not a second order or a destination generator.
 * The construction archetype lists this definition in OperationalDefinitions.
 * Placement and contact use the unscaled centimetre Location frame. */
UCLASS(BlueprintType)
class OFFLINEGAME_API UOGWorldLandmarkDefinition : public UOGWorldExplorationDefinition
{
    GENERATED_BODY()
public:
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName SiteArchetype;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) EOGWorldLandmarkApproach Approach=EOGWorldLandmarkApproach::AtSite;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FVector InteractionPivotCm=FVector::ZeroVector;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FRotator InteractionRotation=FRotator::ZeroRotator;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FVector ContactHalfExtentCm=FVector::ZeroVector;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FText ActionPrompt;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 FocusPriority=0;
    /** Passive exposure only. Intentional payments and travel remain manual. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bActivateOnEntry=false;
    virtual bool ValidateDefinition_Implementation(FString& Error) const override;
};

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGWorldExplorationRequest
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadWrite) FOGEntityId RequestId,OwnerId,ActorId,TargetId,CauseEventId;
    UPROPERTY(EditAnywhere,BlueprintReadWrite) FOGContentId DefinitionId;
};

/** Source-authored natural regrowth, reproduction or abstract migration into
 * an exact vacant ecological site. Directed reintroduction/construction retain
 * the existing Project path. Migration transfers occupancy rather than copying
 * a population; authored donor/habitat predicates establish its viability. */
UCLASS(BlueprintType)
class OFFLINEGAME_API UOGEcologyRecoveryDefinition : public UOGReusableDefinition
{
    GENERATED_BODY()
public:
    UOGEcologyRecoveryDefinition() { System=SystemId(); }
    static FName SystemId() { return TEXT("world.ecology_recovery"); }
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName Mechanism;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString AdmissionRequirementsJson=TEXT("{\"constant\":false}");
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString RecoveryRequirementsJson=TEXT("{\"constant\":false}");
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 RecoveryLocalTicks=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 RetryLocalTicks=0;
    /** Reproduction needs a real surviving source of the same installed population. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bRequiresLivingDonor=false;
    /** Use actual population members of the same admitted construction
     * group, in addition to expressly listed donor source identities. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bUseConstructedGroupDonors=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FString> DonorSourceIds;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString DonorRequirementsJson=TEXT("{\"constant\":false}");
    virtual bool ValidateDefinition_Implementation(FString& Error) const override;
};

/** Root clock/Director remains the only scheduler. Native witnesses are issued
 * only by the admitted physical point adapter and never accepted as a Boolean. */
class OFFLINEGAME_API FOGWorldExplorationService
{
public:
    explicit FOGWorldExplorationService(IOGWorldStore& InStore):Store(InStore) {}
    bool Begin(const FOGWorldExplorationRequest&,int64 Tick,FOGEntityId& OutOperation,int64& OutNextDue,
        FString& Error,FOGOptionalPackageHost* Host=nullptr);
    bool Advance(const FOGEntityId& Operation,int64 Tick,bool bOffline,const FOGWorldStrategicEffectExecutor& Execute,
        int64& OutNextDue,FString& OutcomeJson,FString& Error,FOGOptionalPackageHost* Host=nullptr);
    bool DescribeConsequences(const FOGEntityId& Operation,int64 Tick,bool bOffline,TSharedPtr<FJsonObject>& Out,
        FString& Error,FOGOptionalPackageHost* Host=nullptr);
    bool RefreshDeadline(const FOGEntityId& Operation,int64 Tick,FString& Error);
    bool ObserveEcologyReceipt(const FOGEntityId& Receipt,int64 Tick,FString& Error,FOGOptionalPackageHost* Host=nullptr);
    bool AdvanceEcologyRecovery(const FOGEntityId& Recovery,int64 Tick,int64& OutNextDue,FString& OutcomeJson,
        FString& Error,FOGOptionalPackageHost* Host=nullptr);
    bool RefreshEcologyDeadline(const FOGEntityId& Recovery,int64 Tick,FString& Error);
    static bool WatchesEcologyEventType(FName Type);
private:
    friend class UOGWorldExplorationPoint;
    friend class FOGDispatchJourney;
    friend class FOGWorldStrategicRuntime;
    bool ApplyPopulationEffect(const TSharedPtr<FJsonObject>& Payload,const FOGStrategicRuleContext& Context,
        const FOGEntityId& Cause,TArray<FOGEntityId>& Results,FString& Error,FOGOptionalPackageHost* Host);
    friend class UOGWorldSimulationReceiver;
    bool FindNativeHandoff(const FOGEntityId& Actor,const FOGWorldPresenceRecord& Presence,
        FOGEntityId& OutOperation,FString& Error,bool bDispatchOnly=false) const;
    bool RecordNativeHandoff(const FOGEntityId& Operation,const FOGEntityId& Actor,
        bool bPlaced,const FString& BlockedReason,int64 Tick,FString& Error);
    bool BeginAt(const FOGWorldExplorationRequest&,int64 Tick,FOGEntityId& OutOperation,int64& OutNextDue,
        FString& Error,FOGOptionalPackageHost* Host,const FOGLandmarkBinding* Landmark,
        FOGDispatchPassage* Passage=nullptr);
    bool FindNativeAction(const FOGEntityId& Owner,const FOGEntityId& Actor,const FOGContentId& Definition,
        const FOGEntityId& Site,FOGEntityId& OutOperation,TSharedPtr<FJsonObject>& State,int64& Created,FString& Error) const;
    bool AdmitNativeContact(const FOGEntityId& Owner,const FOGEntityId& Actor,const FOGContentId& Definition,
        const FOGEntityId& ContactLocation,const FVector& MeasuredPosition,bool bArrival,int64 Tick,
        FOGEntityId& OutOperation,FString& Error,FOGOptionalPackageHost* Host,
        const FOGLandmarkBinding* Landmark=nullptr,const FOGEntityId* PresentedOperation=nullptr);
    bool DepartNativeContact(const FOGEntityId& Actor,const FOGContentId& Definition,const FOGEntityId& Location,
        int64 Tick,FString& Error,const FOGEntityId& Site=FOGEntityId());
    IOGWorldStore& Store;
};
