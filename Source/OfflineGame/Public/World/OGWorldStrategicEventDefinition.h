#pragma once

#include "Content/OGDefinitionLibrary.h"
#include "World/OGStrategicRuleExecution.h"
#include "OGWorldStrategicEventDefinition.generated.h"

/** Effects name existing gameplay executors. The payload carries their authored operands. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGWorldStrategicEventEffect
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName Kind;
    UPROPERTY(EditAnywhere,BlueprintReadOnly,meta=(MultiLine=true)) FString PayloadJson=TEXT("{}");
};

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGWorldStrategicEventPhase
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName PhaseId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 DelayWorldTicks=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly,meta=(MultiLine=true)) FString EligibilityJson=TEXT("{\"constant\":true}");
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bWaitForEligibility=false;
    /** Unavailable production prerequisites can block this phase and retry;
     * otherwise its actual failed attempt ends this event instance. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bWaitForEffects=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 RetryWorldTicks=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGWorldStrategicEventEffect> Effects;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FText Summary;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 ReportPriority=0;
    /** Authored assessment of the actual sovereign weight put at irreversible risk. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 RequestedIrreversibleLossBps=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MaximumOfflineLossBps=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bProtectedCatastrophicCollapse=false;
    /** Exact canonical fact predicate; absent means the outcome was not locked before absence. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly,meta=(MultiLine=true)) FString CausallyLockedPredicateJson=TEXT("{\"constant\":false}");
};

/** Installed approved event template executed by the existing World Director. */
UCLASS(BlueprintType)
class OFFLINEGAME_API UOGWorldStrategicEventDefinition : public UOGReusableDefinition
{
    GENERATED_BODY()
public:
    UOGWorldStrategicEventDefinition() { System=DefinitionSystem(); }
    static FName DefinitionSystem() { return TEXT("world_director_event"); }
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString OriginalSourceReference;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName ScopeEntityKind;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGEntityId> ScopeEntityIds;
    /** A normal predicate, or for a systemic TemplateId with no ReleaseContentId:
     * {scope_eligible: predicate, roles:[{binding:"role_<name>", system,
     * content_id, eligible:predicate}]}. Each role names an exact Participants
     * reference (individual_origin or character_version). Its predicate tests
     * a present, available target. Phase rules see all bound roles; the resolved
     * receipt identifies them under participants. No actor is created or owned. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly,meta=(MultiLine=true)) FString EligibilityJson=TEXT("{\"constant\":false}");
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 EarliestStartDelay=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 PreferredStartDelay=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 PreferredEndDelay=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 LatestStartDelay=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 EligibilityRecheckWorldTicks=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bRepeatable=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 CooldownWorldTicks=0;
    /** Content release remains a first-activation receipt in the existing Director. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId ReleaseContentId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId TemplateId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGDefinitionReference> Participants;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGWorldStrategicEventPhase> Phases;
    virtual bool ValidateDefinition_Implementation(FString& Error) const override;
    virtual void CollectRequiredDefinitions(TArray<FOGDefinitionReference>& Out) const override;
};

/** A request to the existing Director/clock, not an additional pending queue. */
struct OFFLINEGAME_API FOGStrategicScheduleSpec
{
    FOGEntityId SubjectId,OwnerId;
    FName Kind;
    FOGContentId ContentId,TemplateId;
    int64 Tick=0,Earliest=0,PreferredStart=0,PreferredEnd=0,Latest=0,Seed=0;
    FString ProvenanceJson=TEXT("{}");
    int32 RequestedLossBps=0,MaximumLossBps=0;
    bool bProtectedCollapse=false,bCausallyLocked=false;
};
using FOGStrategicScheduleSink=TFunction<bool(const FOGStrategicScheduleSpec&,FOGWorldDirectorScheduleRecord&,FString&)>;
/** Execute one atomic phase batch. False reports an infrastructure error;
 * a true return with bSucceeded=false is an actual blocked/failed attempt. */
using FOGWorldStrategicEffectExecutor=TFunction<bool(const TArray<FOGWorldStrategicEventEffect>&,
    const FOGStrategicRuleContext&,const FOGEntityId&,bool& bSucceeded,FString& FailureReason,FString& Error)>;
