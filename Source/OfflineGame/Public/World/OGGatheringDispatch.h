#pragma once

#include "CoreMinimal.h"
#include "Content/OGDefinitionLibrary.h"
#include "World/OGDispatchFactionWarRecords.h"
#include "World/OGStrategyExpansionRecords.h"
#include "World/OGWorldStateRecords.h"
#include "OGGatheringDispatch.generated.h"

class IOGWorldStore;
class FOGCanonicalClockRuntime;
struct FOGWorldDirectorScheduleRecord;
struct FOGWorldEvent;
struct FOGDispatchFare
{
    FOGEntityId Participant;
    FOGContentId Resource;
    int64 Amount=0;
    bool bSupply=false,bHomeward=false;
};

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGAuthoredDispatchObjective
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, BlueprintReadOnly) FOGContentId ObjectiveId;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FText DisplayName;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) bool bMandatory = true;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) int32 Priority = 0;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) bool bRequireAccessibleTarget = false;
    /** Exact event on the target. By default only evidence after launch and through the deadline counts. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FName TargetEventType;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) bool bAllowPriorEvidence = false;
    /** Optional exact canonical condition and an actual executed mission stage. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, meta=(MultiLine=true)) FString CompletionPredicateJson;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FOGContentId CompletionStageId;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, meta=(MultiLine=true)) FString ParticipantRequirementJson;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) int32 MinimumQualifiedParticipants = 0;
};

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGDispatchResourceTransfer
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FName SourceBinding = FName(TEXT("origin"));
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FName DestinationBinding = FName(TEXT("actor"));
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FOGContentId ResourceId;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) int64 Amount = 0;
};

/** Meaningful autonomous milestone; its offset uses the existing canonical
 * Director, never per-participant ticks or a separate mission clock. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGDispatchMissionStage
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FOGContentId StageId;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FOGContentId ObjectiveId;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) int64 OffsetWorldTicks = 0;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, meta=(MultiLine=true)) FString RequirementsJson;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, meta=(MultiLine=true)) FString AbortWhenJson;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, meta=(MultiLine=true)) FString CompatibleWithPrimaryWhenJson;
    /** Unset retains the issued risk; a stage may author its own actual situation risk. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly) int32 RiskBps = -1;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) bool bAbortOnFailure = false;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) int32 RequestedIrreversibleLossBps = 0;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) int32 MaximumOfflineLossBps = 0;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) bool bProtectedCatastrophicOutcome = false;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FName ExceptionalEventKind;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) TArray<FOGDispatchResourceTransfer> ResourceTransfers;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, meta=(MultiLine=true)) FString TerritorialOutcomesJson = TEXT("[]");
    UPROPERTY(EditAnywhere, BlueprintReadOnly, meta=(MultiLine=true)) FString FacilityOutcomesJson = TEXT("[]");
};

UCLASS(BlueprintType)
class OFFLINEGAME_API UOGGatheringDispatchDefinition : public UOGReusableDefinition
{
    GENERATED_BODY()
public:
    UOGGatheringDispatchDefinition() { System=TEXT("gathering_dispatch"); }
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString OriginalSourceReference;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FText DisplayName;
    /** The existing production holding location and its actual resource balance. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGEntityId LocationId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId ResourceId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FText ResourceName;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 Amount=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 DurationTicks=0;
    /** LocationId remains the issuing holding. Gathering retains its existing stock collection path. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly) EOGDispatchType DispatchType = EOGDispatchType::Gathering;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FOGEntityId TargetLocationId;
    /** For physical Gathering, identifies an exact surveyed population member at LocationId. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FString EcologySourceId;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FText Briefing;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FText RiskDescription;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) int32 RiskBps = -1;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) int32 RiskToleranceBps = -1;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) bool bRequireKnownTarget = false;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FOGContentId RequiredParticipantSkillId;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FName RequiredParticipantSkillState;
    /** These limits count independently owned Manifestation IDs. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly) int32 MinimumPartySize = 1;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) int32 MaximumPartySize = 1;
    /** When a skill is required, at least this many available members must have it. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly) int32 MinimumQualifiedParticipants = 1;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) TArray<FOGAuthoredDispatchObjective> Objectives;
    /** Explicit success effects. Support can transfer existing stock from the holding to the target. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly) bool bTransferHoldingStock = false;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) bool bRevealLocation = false;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) EOGLocationKnowledgeLevel RevealedLocationLevel = EOGLocationKnowledgeLevel::Rumored;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FName KnowledgeFactKey;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FText KnowledgeSummary;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FName KnowledgeBeliefState;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) int32 KnowledgeConfidenceBps = -1;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FText SuccessSummary;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, meta=(MultiLine=true)) FString HardConstraintsJson;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, meta=(MultiLine=true)) FString AbortWhenJson;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) TArray<FOGDispatchMissionStage> MissionStages;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) int64 ParticipantRecoveryWorldTicks = 0;
    virtual bool ValidateDefinition_Implementation(FString& Error) const override;
};

struct FOGDispatchEcologySource
{
    FString OriginalId;
    FOGContentId HarvestRule, RewardItem, CompartmentType;
};

struct OFFLINEGAME_API FOGGatheringDispatchQuote
{
    FOGContentId DefinitionId,ResourceId;
    FOGEntityId RulerId,ParticipantId,TerritoryId,LocationId;
    TArray<FOGEntityId> ParticipantIds;
    FString Name,ResourceName,Token,Reason;
    FOGDispatchEcologySource Ecology;
    int64 Amount=0,Duration=0,Available=0;
    bool bCanStart=false;
    bool bVisible=true;
    EOGDispatchType Type=EOGDispatchType::Gathering;
    FOGEntityId TargetLocationId;
    FString Briefing,RiskDescription,AuthoredPlanJson;
    TArray<FString> ObjectiveNames;
    TArray<FOGDispatchObjectiveRecord> Objectives;
    TArray<FOGDispatchConstraintRecord> Constraints;
    TArray<FOGDispatchFare> JourneyTerms;
    bool bHasJourney=false,bNeedsArrivalWitness=false;
    int32 Risk=0,RiskTolerance=0;
    int32 MinimumPartySize=1,MaximumPartySize=1;
};

/** An actual command relationship, not acquisition or transfer of ownership.
 * Mission-specific obligations are still examined by PreviewParty at issue. */
struct OFFLINEGAME_API FOGDispatchMember
{
    FOGEntityId EntityId;
    bool bAssigned=false, bLocked=false;
};

/** Owner-only projection. A return ends future work, not the existing
 * journey, recovery interval, or any already committed World consequences. */
struct OFFLINEGAME_API FOGDispatchReview
{
    FOGEntityId OwnerId, DispatchId, RecallEventId;
    TArray<FOGEntityId> ParticipantIds;
    FString Name, Outcome;
    TArray<FString> Milestones;
    int64 Revision=-1, Deadline=-1, NextMilestone=-1, RecoveryDuration=0, RecoveryUntil=-1;
    bool bReturning=false, bCanRecall=false;
};

class OFFLINEGAME_API FOGGatheringDispatch
{
public:
    explicit FOGGatheringDispatch(IOGWorldStore& InStore):Store(InStore) {}
    bool Preview(const UOGGatheringDispatchDefinition& Definition,const FOGEntityId& Ruler,
        const FOGEntityId& Territory,const FOGEntityId& Participant,int64 Tick,FOGGatheringDispatchQuote& Out,FString& Error) const;
    bool PreviewParty(const UOGGatheringDispatchDefinition& Definition,const FOGEntityId& Ruler,
        const FOGEntityId& Territory,const TArray<FOGEntityId>& Participants,int64 Tick,
        FOGGatheringDispatchQuote& Out,FString& Error) const;
    static bool CanCommandMember(IOGWorldStore& Store,const FOGEntityId& Ruler,
        const FOGEntityId& Participant,int64 Tick,bool& Allowed,FString& Error);
    static bool ReadCommandRoster(IOGWorldStore& Store,const FOGEntityId& Ruler,int64 Tick,
        TArray<FOGDispatchMember>& Out,FString& Error);
    /** Select a minimum feasible party from the actual available roster using
     * authored capability counts and party bounds, then quote the same mission. */
    bool SelectParty(const UOGGatheringDispatchDefinition& Definition,const FOGEntityId& Ruler,
        const FOGEntityId& Territory,int64 Tick,FOGGatheringDispatchQuote& Out,FString& Error,
        const FOGEntityId& ExcludedParticipant={}) const;
    bool Start(const FOGGatheringDispatchQuote& Quote,const FOGEntityId& Request,
        FOGCanonicalClockRuntime& Clock,FString& Error);
    bool ReadOrders(const FOGEntityId& Ruler,TArray<FOGDispatchRecord>& Out,FString& Error) const;
    bool ReviewOrder(const FOGEntityId& Ruler,const FOGEntityId& DispatchId,int64 Tick,
        FOGDispatchReview& Out,FString& Error) const;
    bool Recall(const FOGEntityId& Ruler,const FOGEntityId& DispatchId,int64 ReviewedRevision,
        const FOGEntityId& Request,FOGCanonicalClockRuntime& Clock,FString& Error);
    static bool ReadSummary(const FOGDispatchRecord& Order,FString& Name,FString& Outcome);
    static const UOGGatheringDispatchDefinition* FindDefinition(const FOGContentId& Id);
    static bool VerifyIssuedDeadline(IOGWorldStore& Store, const FOGDispatchRecord& Order,
        const FOGWorldDirectorScheduleRecord& Schedule, FString& Error, FOGWorldEvent* Issuance = nullptr);
    /** Exact consequence floor, read inside the owning clock transaction after settlement. */
    static bool ReadClockSettlementTick(IOGWorldStore& Store, const FOGWorldDirectorScheduleRecord& Schedule,
        const FOGEntityId& Scope, int64 ActivationTick, int64 ObservedTick, const FString& Outcome,
        int64& OutTick, FString& Error);
    static bool AttachClock(IOGWorldStore& Store,FOGCanonicalClockRuntime& Clock,FString& Error);
    static bool ReadAssignedParticipants(IOGWorldStore& Store,TSet<FOGEntityId>& Out,FString& Error);
    static bool IsAssigned(IOGWorldStore& Store,const FOGEntityId& Ruler,const FOGEntityId& Participant,
        bool& Assigned,FString& Error);
private:
    friend class FOGProjectService;
    friend class FOGWorldExplorationService;
    static bool ReadAssignedExceptProject(IOGWorldStore& Store,const FOGEntityId& CurrentProject,
        TSet<FOGEntityId>& Out,FString& Error,const FOGEntityId& CurrentDispatch={});
    static bool Resolve(IOGWorldStore& Store,const FOGWorldDirectorScheduleRecord& Schedule,int64 Tick,
        bool bOffline,FString& Outcome,FString& Error);
    IOGWorldStore& Store;
};
