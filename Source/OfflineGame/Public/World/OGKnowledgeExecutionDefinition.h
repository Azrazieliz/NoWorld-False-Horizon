#pragma once

#include "Content/OGDefinitionLibrary.h"
#include "World/OGStrategicRuleExecution.h"
#include "World/OGTerritoryStateRecords.h"
#include "OGKnowledgeExecutionDefinition.generated.h"

UENUM(BlueprintType)
enum class EOGBeliefSelection : uint8 { EvidencePriority, MostRecent, HighestConfidence };
UENUM(BlueprintType)
enum class EOGBeliefConflict : uint8 { PreferSelectedEvidence, RetainPreviousBelief, MarkDisputed };
UENUM(BlueprintType)
enum class EOGMemoryOperation : uint8 { Seal, Restore, Destroy, Revise, Consolidate };

/** Reconciles received evidence. It never writes physical World truth. */
UCLASS(BlueprintType)
class OFFLINEGAME_API UOGKnowledgeBeliefPolicyDefinition : public UOGReusableDefinition
{
    GENERATED_BODY()
public:
    UOGKnowledgeBeliefPolicyDefinition() { System=SystemId(); }
    static FName SystemId() { return TEXT("knowledge_belief_policy"); }
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString OriginalSourceReference;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) EOGBeliefSelection Selection=EOGBeliefSelection::EvidencePriority;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) EOGBeliefConflict Conflict=EOGBeliefConflict::MarkDisputed;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MinimumEvidenceConfidenceBps=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 DisputedConfidenceBps=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName DisputedBeliefState=FName(TEXT("disputed"));
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName OutdatedBeliefState=FName(TEXT("outdated"));
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bPreferCurrentEvidence=true;
    virtual bool ValidateDefinition_Implementation(FString& Error) const override;
};

/** A sourced perception/observation contract, not an arbitrary fact insertion. */
UCLASS(BlueprintType)
class OFFLINEGAME_API UOGKnowledgeObservationDefinition : public UOGReusableDefinition
{
    GENERATED_BODY()
public:
    UOGKnowledgeObservationDefinition() { System=SystemId(); }
    static FName SystemId() { return TEXT("knowledge_observation"); }
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString OriginalSourceReference;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FName> SourceEventTypes;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName FactKey;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId BeliefPolicyId;
    /** Optional exceptional perception. Requires an actual positive personal
     * capability and this enrolled profile's perception predicate at the
     * individual's own current decision. Never grants a historical replay. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName CompleteTurnPerceptionCapability;
    /** Zero uses the ordinary detached computation grant. These are not limits
     * on how many combatants or mechanics a live encounter may contain. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 TurnObservationBytes=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 TurnObservationExpansionUnits=0;
    /** Empty selects the real producer's primary entity. Otherwise an exact payload identity field. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString SubjectField;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString SourceValuePath;
    /** Authored misperception/interpretation is still a belief, never a truth mutation.
     * noworld.observed-semantic-content.v1 instead binds a descriptor_id and
     * definition_system to the actual definition at SourceValuePath. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bUseAuthoredPerception=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly,meta=(MultiLine=true)) FString PerceivedValueJson=TEXT("{}");
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bRequireDirectWitness=true;
    /** Optional producer-authored witness/participant field; perception still has its own actual conditions. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString WitnessEntityPath;
    UPROPERTY(EditAnywhere,BlueprintReadOnly,meta=(MultiLine=true)) FString PerceptionEligibilityJson=TEXT("{\"constant\":false}");
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName BeliefState;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 ConfidenceBps=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 EvidencePriority=0;
    /** Zero has no age limit. Old evidence remains historical and is never silently erased. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 CurrentEvidenceWorldTicks=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId MemoryTypeId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MemorySalienceBps=0;
    virtual bool ValidateDefinition_Implementation(FString& Error) const override;
    virtual void CollectRequiredDefinitions(TArray<FOGDefinitionReference>& Out) const override;
    virtual bool ValidateResolvedReferences(const FOGDefinitionResolver& Resolve,FString& Error) const override;
};

/** Physical, institutional, technological and exceptional channels supply their own law. */
UCLASS(BlueprintType)
class OFFLINEGAME_API UOGKnowledgeCommunicationDefinition : public UOGReusableDefinition
{
    GENERATED_BODY()
public:
    UOGKnowledgeCommunicationDefinition() { System=SystemId(); }
    static FName SystemId() { return TEXT("knowledge_communication"); }
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString OriginalSourceReference;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName Channel;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bRequireSameLocation=true;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName RequiredDeliveryReceiptType;
    UPROPERTY(EditAnywhere,BlueprintReadOnly,meta=(MultiLine=true)) FString EligibilityJson=TEXT("{\"constant\":false}");
    UPROPERTY(EditAnywhere,BlueprintReadOnly,meta=(MultiLine=true)) FString DeliveryEligibilityJson=TEXT("{\"constant\":false}");
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 DeliveryWorldTicks=0;
    /** Zero has no deadline; authored carrier/channel failures can still interrupt delivery. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 DeliveryDeadlineWorldTicks=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FName> InterruptionEventTypes;
    UPROPERTY(EditAnywhere,BlueprintReadOnly,meta=(MultiLine=true)) FString InterruptionEligibilityJson=TEXT("{\"constant\":false}");
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bRequiresLanguage=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId SourceLanguageId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId RecipientLanguageId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bWritten=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MinimumSpeakerProficiencyBps=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MinimumRecipientProficiencyBps=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly,meta=(MultiLine=true)) FString TranslationEligibilityJson=TEXT("{\"constant\":false}");
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId RecipientBeliefPolicyId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName ReceivedBeliefState;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 ReceivedConfidenceBps=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 EvidencePriority=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 CurrentEvidenceWorldTicks=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId MemoryTypeId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MemorySalienceBps=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bAuthorDistortedAssertion=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly,meta=(MultiLine=true)) FString DistortedAssertionJson=TEXT("{}");
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGProjectResourceCost> Costs;
    virtual bool ValidateDefinition_Implementation(FString& Error) const override;
    virtual void CollectRequiredDefinitions(TArray<FOGDefinitionReference>& Out) const override;
};

/** Meaningful semantic consolidation or a real authored memory-changing mechanic. */
UCLASS(BlueprintType)
class OFFLINEGAME_API UOGSemanticMemoryOperationDefinition : public UOGReusableDefinition
{
    GENERATED_BODY()
public:
    UOGSemanticMemoryOperationDefinition() { System=SystemId(); }
    static FName SystemId() { return TEXT("semantic_memory_operation"); }
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString OriginalSourceReference;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) EOGMemoryOperation Operation=EOGMemoryOperation::Consolidate;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FName> SourceEventTypes;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGContentId> InputMemoryTypes;
    UPROPERTY(EditAnywhere,BlueprintReadOnly,meta=(MultiLine=true)) FString EligibilityJson=TEXT("{\"constant\":false}");
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId OutputMemoryTypeId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 OutputSalienceBps=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly,meta=(MultiLine=true)) FString SemanticStateJson=TEXT("{}");
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bConsolidateInputProjection=true;
    virtual bool ValidateDefinition_Implementation(FString& Error) const override;
};

UCLASS(BlueprintType)
class OFFLINEGAME_API UOGKnowledgeProfileDefinition : public UOGReusableDefinition
{
    GENERATED_BODY()
public:
    UOGKnowledgeProfileDefinition() { System=SystemId(); }
    static FName SystemId() { return TEXT("knowledge_profile"); }
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString OriginalSourceReference;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGContentId> ObservationRules;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGContentId> ConsolidationRules;
    /** Meaningful review cadence, not a global NPC daily-life simulation. Zero is event-driven. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 ReviewWorldTicks=0;
    virtual bool ValidateDefinition_Implementation(FString& Error) const override;
    virtual void CollectRequiredDefinitions(TArray<FOGDefinitionReference>& Out) const override;
    virtual bool ValidateResolvedReferences(const FOGDefinitionResolver& Resolve,FString& Error) const override;
};

struct OFFLINEGAME_API FOGKnowledgeCommunicationRequest
{
    FOGEntityId RequestId,SenderId,RecipientId,SubjectId,InterpreterId,DeliveryReceiptId,CarrierEntityId;
    FName FactKey;
    FOGContentId DefinitionId;
};
