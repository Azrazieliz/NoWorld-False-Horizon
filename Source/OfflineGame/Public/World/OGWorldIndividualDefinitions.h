#pragma once

#include "Content/OGDefinitionLibrary.h"
#include "World/OGWorldStrategicEventDefinition.h"
#include "OGWorldIndividualDefinitions.generated.h"

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGIndividualComponentBinding
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName BindingSlot;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGDefinitionReference Definition;
};

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGIndividualGenerationChoice
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId ChoiceId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 Weight=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString EligibilityJson=TEXT("{\"constant\":true}");
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString PropertiesJson=TEXT("{}");
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGDefinitionReference> Components;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGIndividualComponentBinding> ComponentBindings;
    /** Used only by the origin's designated composition slot. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId SystemBindingId;
};

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGIndividualGenerationSlot
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName Slot;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGIndividualGenerationChoice> Choices;
};

/** Deterministic assembly from installed authored components. This never
 * creates art, a gacha Identity or an interchangeable population copy. */
UCLASS(BlueprintType)
class OFFLINEGAME_API UOGWorldIndividualOriginDefinition : public UOGReusableDefinition
{
    GENERATED_BODY()
public:
    UOGWorldIndividualOriginDefinition() { System=SystemId(); }
    static FName SystemId() { return TEXT("individual_origin"); }
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString OriginalSourceReference;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FName> AcceptedSourceEventTypes;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString EligibilityJson;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString InitialStateJson=TEXT("{}");
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGIndividualGenerationSlot> Slots;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName CompositionSlot;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId SystemBindingId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId InitialSimulationTierId;
    virtual bool ValidateDefinition_Implementation(FString& Error) const override;
    virtual void CollectRequiredDefinitions(TArray<FOGDefinitionReference>& Out) const override;
};

UENUM(BlueprintType)
enum class EOGIndividualLifeTransition : uint8
{
    History, Promote, Incapacitate, Capture, Missing, Recover, Die, Resurrect, Recruit, Release, Heroify,
    ExistentialDestroy, Regress, Reincarnate, Terminate
};

/** Causal individual history and availability; no rank/skill progression engine
 * or population life simulator is introduced here. */
UCLASS(BlueprintType)
class OFFLINEGAME_API UOGIndividualLifecycleRuleDefinition : public UOGReusableDefinition
{
    GENERATED_BODY()
public:
    UOGIndividualLifecycleRuleDefinition() { System=SystemId(); }
    static FName SystemId() { return TEXT("individual_lifecycle_rule"); }
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString OriginalSourceReference;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FName> AcceptedSourceEventTypes;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FName> SubjectKinds;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString EligibilityJson;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) EOGIndividualLifeTransition Transition=EOGIndividualLifeTransition::History;
    /** Sourced individual metaphysics, retained through death. Exceptional
     * destruction, Regression, reincarnation and termination require this law. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGDefinitionReference ContinuityLaw;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId ContinuityRouteId;
    /** Optional exact mechanism selected by the real causal event. Its entity
     * must be an actual participant and satisfy the retained route. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString ContinuityMechanismBinding;
    /** Bind specific companion roles to actual participants in the same
     * source occurrence. Reusing the root mechanism never supplies a missing role. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TMap<FName,FString> ContinuityCompanionBindings;
    /** A source_primary / subject / payload.<entity-id-field> binding. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString ActorBinding=TEXT("source_primary");
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString ConditionChangesJson=TEXT("{}");
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString BiographyFactJson=TEXT("{}");
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId SimulationTierId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId SystemBindingId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString PresentationPackageStateJson=TEXT("{}");
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGDefinitionReference> PromotionDefinitions;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId HeroicIdentityId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId HeroicPatternId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName HeroicAccessState=FName(TEXT("locked"));
    /** Recovery cannot mint health: any recorded native HP must be restored by
     * the existing authored effect operation before availability is resumed. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGWorldStrategicEventEffect> Effects;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGProjectResourceCost> Costs;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId FollowupRuleId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 FollowupDelayLocalTicks=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 RetryDelayLocalTicks=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 RequestedIrreversibleLossBps=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MaximumOfflineLossBps=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bProtectedCatastrophicCollapse=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString CausallyLockedPredicateJson=TEXT("{\"constant\":false}");
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FText ReportSummary;
    virtual bool ValidateDefinition_Implementation(FString& Error) const override;
    virtual void CollectRequiredDefinitions(TArray<FOGDefinitionReference>& Out) const override;
};

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGRelationshipFactChange
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId FactId;
    /** asserted / withdrawn / fulfilled / broken and other authored fact states. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName State;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString PropertiesJson=TEXT("{}");
};

/** Important bonds and causal facts only. No affection, trust or social scores. */
UCLASS(BlueprintType)
class OFFLINEGAME_API UOGIndividualRelationshipRuleDefinition : public UOGReusableDefinition
{
    GENERATED_BODY()
public:
    UOGIndividualRelationshipRuleDefinition() { System=SystemId(); }
    static FName SystemId() { return TEXT("individual_relationship_rule"); }
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString OriginalSourceReference;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId RelationshipTypeId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FName> AcceptedSourceEventTypes;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString FirstParticipantBinding=TEXT("source_primary");
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString SecondParticipantBinding;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bSymmetric=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString EligibilityJson;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGRelationshipFactChange> Facts;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGWorldStrategicEventEffect> Effects;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGProjectResourceCost> Costs;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGDefinitionReference> MechanicalDefinitions;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 RequestedIrreversibleLossBps=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MaximumOfflineLossBps=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bProtectedCatastrophicCollapse=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString CausallyLockedPredicateJson=TEXT("{\"constant\":false}");
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FText ReportSummary;
    virtual bool ValidateDefinition_Implementation(FString& Error) const override;
    virtual void CollectRequiredDefinitions(TArray<FOGDefinitionReference>& Out) const override;
};

struct OFFLINEGAME_API FOGWorldIndividualView
{
    FOGEntityId EntityId,LifeId,LocationId,ContractRulerId,DeathEventId;
    FName EntityKind,LifeState;
    FOGContentId OriginDefinitionId,SimulationTierId,SystemBindingId;
    bool bAvailable=false,bPromoted=false,bUniqueWorldIndividual=false;
    FString StateJson=TEXT("{}"),LifecycleJson=TEXT("{}");
};
