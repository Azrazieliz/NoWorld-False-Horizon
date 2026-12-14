#pragma once

#include "World/OGWorldStrategicEventDefinition.h"
#include "OGIndividualAutonomyService.generated.h"

class UOGInteractionDefinition;

/** An authored meaningful result resolved by the existing gameplay executors. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGIndividualActionConsequences
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGWorldStrategicEventEffect> Effects;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 RequestedIrreversibleLossBps=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MaximumOfflineLossBps=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bProtectedCollapse=false;
    /** Additional actual affected owners; territorial/facility owners are discovered canonically. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FName> ConsequenceScopeBindings;
};

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGIndividualInteractionRole
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName Role;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName EntityBinding;
};

/** Contextual choices are source-authored, not a population/day-planner simulation. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGIndividualActionChoice
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName ActionId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 Priority=0;
    /** self / binding / known / nearby. Nearby still requires actual authored perception. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName TargetSelection=FName(TEXT("self"));
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName TargetBinding=FName(TEXT("target"));
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName TargetEntityKind;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FName> KnowledgeFactKeys;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString PerceptionRequirementsJson=TEXT("{\"constant\":false}");
    /** A strategic eligibility predicate, or {eligible: predicate, priorities:
     * [{when: personal predicate, priority: integer}, ...]}. First match
     * overrides only this action/target priority, never an eligibility gate. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString RequirementsJson=TEXT("{\"constant\":false}");
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString ContinuationRequirementsJson=TEXT("{\"constant\":true}");
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString CompletionRequirementsJson=TEXT("{\"constant\":false}");
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString AbortRequirementsJson=TEXT("{\"constant\":false}");
    /** Explicit authority for actions performed on another canonical entity's behalf. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName EffectAuthorityBinding=FName(TEXT("actor"));
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString AuthorityRequirementsJson=TEXT("{\"constant\":false}");
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bRequiresUnassignedActor=true;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bReservesActor=true;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 MinimumDurationTicks=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 DeadlineDurationTicks=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bLocalDuration=false;
    /** Zero waits for a relevant real receipt instead of creating ambient periodic work. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 ReconsiderationTicks=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bRepeatable=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 RepeatCooldownTicks=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGDefinitionReference Interaction;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGIndividualInteractionRole> InteractionRoles;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FName> InteractionCompletionNodes;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGIndividualActionConsequences Start;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGIndividualActionConsequences Success;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGIndividualActionConsequences Failure;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGIndividualActionConsequences Abort;
};

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGIndividualObjective
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName ObjectiveId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 Priority=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString ActivationRequirementsJson=TEXT("{\"constant\":false}");
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString FulfillmentRequirementsJson=TEXT("{\"constant\":false}");
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString AbandonRequirementsJson=TEXT("{\"constant\":false}");
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGIndividualActionChoice> Actions;
};

UCLASS(BlueprintType)
class OFFLINEGAME_API UOGIndividualAutonomyDefinition : public UOGReusableDefinition
{
    GENERATED_BODY()
public:
    UOGIndividualAutonomyDefinition() { System=DefinitionSystem(); }
    static FName DefinitionSystem() { return TEXT("living_world.autonomy"); }
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString EnrollmentRequirementsJson=TEXT("{\"constant\":false}");
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString ReadinessRequirementsJson=TEXT("{\"constant\":false}");
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bRequiresPhysicalPresence=true;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 BlockedReconsiderationTicks=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FName> ObservedEventTypes;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString ObservedEventRequirementsJson=TEXT("{\"constant\":false}");
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGIndividualObjective> Objectives;
    virtual bool ValidateDefinition_Implementation(FString& Error) const override;
    virtual void CollectRequiredDefinitions(TArray<FOGDefinitionReference>& Out) const override;
    virtual bool ValidateResolvedReferences(const FOGDefinitionResolver& Resolve,FString& Error) const override;
};

struct OFFLINEGAME_API FOGIndividualInteractionRequest
{
    FOGEntityId RuntimeId,IndividualId,CauseEventId,LocationId;
    FOGContentId GraphId;
    TMap<FName,FOGEntityId> Roles;
};

/** One current consequential action per opted-in character, driven by the existing clock. */
class OFFLINEGAME_API FOGIndividualAutonomyService
{
public:
    explicit FOGIndividualAutonomyService(IOGWorldStore& InStore):Store(InStore) {}
    static FOGEntityId RuntimeIdFor(const FOGEntityId& Individual);
    bool BeginProfile(const FOGEntityId& Individual,const FOGEntityId& Initiator,const FOGContentId& Definition,
        const FString& BindingsJson,const FOGEntityId& CauseEvent,int64 Tick,FOGEntityId& OutRuntimeId,
        FString& Error,FOGOptionalPackageHost* Host=nullptr);
    bool Advance(const FOGEntityId& RuntimeId,int64 Tick,bool bOffline,const FOGWorldStrategicEffectExecutor& Execute,
        int64& OutNextDue,FString& OutOutcomeJson,FString& Error,FOGOptionalPackageHost* Host=nullptr);
    bool ObserveReceipt(const FOGEntityId& ReceiptId,int64 Tick,FString& Error,FOGOptionalPackageHost* Host=nullptr);
    bool WatchesEventType(FName EventType,bool& OutWatches,FString& Error) const;
    bool DescribeConsequences(const FOGEntityId& RuntimeId,int64 Tick,bool bOffline,TSharedPtr<FJsonObject>& Out,
        FString& Error,FOGOptionalPackageHost* Host=nullptr);
    bool RefreshDeadline(const FOGEntityId& RuntimeId,int64 Tick,FString& Error);
    bool ReadInteractionRequest(const FOGEntityId& Individual,const FOGEntityId& PlayerRuler,int64 Tick,
        FOGIndividualInteractionRequest& Out,FString& Error,FOGOptionalPackageHost* Host=nullptr);
private:
    IOGWorldStore& Store;
};
