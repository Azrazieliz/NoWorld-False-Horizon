#pragma once

#include "Content/OGDefinitionLibrary.h"
#include "World/OGTerritoryStateRecords.h"
#include "World/OGWorldStateRecords.h"
#include "OGSovereigntyDefinitions.generated.h"

/** Both halves are authored independently. No Domain count or aggregate power
 * score is substituted for personal capability and actual sovereign structure. */
UCLASS(BlueprintType)
class OFFLINEGAME_API UOGSovereigntyRuleDefinition : public UOGReusableDefinition
{
    GENERATED_BODY()
public:
    UOGSovereigntyRuleDefinition() { System=SystemId(); }
    static FName SystemId() { return TEXT("sovereignty_rule"); }
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString OriginalSourceReference;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString ApplicabilityJson;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString PersonalEligibilityJson;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString SovereigntyEligibilityJson;
    virtual bool ValidateDefinition_Implementation(FString& Error) const override;
};

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGTerritorialLocationDefinition
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGLocationRecord Location;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGEntityId RealityId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGEntityId TimeDomainId;
};

/** Geometry is content-defined (volume, graph, dimensional region, etc.).
 * Explicit membership remains the canonical control query, in both game modes. */
UCLASS(BlueprintType)
class OFFLINEGAME_API UOGTerritorialGeographyDefinition : public UOGReusableDefinition
{
    GENERATED_BODY()
public:
    UOGTerritorialGeographyDefinition() { System=SystemId(); }
    static FName SystemId() { return TEXT("territorial_geography"); }
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString OriginalSourceReference;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGTerritorialLocationDefinition> Locations;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGTerritoryRecord> Territories;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGLocationTerritoryRecord> Memberships;
    /** Per-territory geometry, exact measures, condition and authored scope tags. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString GeometryJson=TEXT("{}");
    virtual bool ValidateDefinition_Implementation(FString& Error) const override;
};

/** An actual occupation, settlement, agreement, succession or personal-Authority
 * resolver. Its canonical predicates establish control; proximity alone does not. */
UCLASS(BlueprintType)
class OFFLINEGAME_API UOGTerritorialAcquisitionDefinition : public UOGReusableDefinition
{
    GENERATED_BODY()
public:
    UOGTerritorialAcquisitionDefinition() { System=SystemId(); }
    static FName SystemId() { return TEXT("territorial_acquisition"); }
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString OriginalSourceReference;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName Mechanism;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString EligibilityJson;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bRequiresPhysicalPresence=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName RequiredOutcomeEventType;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGProjectResourceCost> Costs;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 EstablishedControlStrengthBps=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bDisplacesOpposingControl=false;
    virtual bool ValidateDefinition_Implementation(FString& Error) const override;
};

UENUM(BlueprintType)
enum class EOGDomainOperationKind : uint8
{
    Awaken, Evolve, Repair, Suppress, Seal, Isolate, Corrupt, Destabilize,
    Restore, Destroy, Capture, Reconstitute, TransformConcept, ActivatePower, DeactivatePower
};

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGDomainConceptChange
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId ConceptId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 Grade=0;
    /** active / suppressed / corrupted / lost; a lost Concept retains provenance. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName State=FName(TEXT("active"));
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString PropertiesJson=TEXT("{}");
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGDefinitionReference> Abilities;
};

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGDomainOperationRule
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId OperationId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) EOGDomainOperationKind Kind=EOGDomainOperationKind::Evolve;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString EligibilityJson;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGProjectResourceCost> ActorCosts;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 ReserveCost=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bAllowOverdraw=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGLargeNumber OverdrawDamage;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString OverdrawStateJson=TEXT("{}");
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGLargeNumber DurabilityChange;
    /** Zero leaves the current maximum unchanged. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGLargeNumber NewMaximumDurability;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGDomainConceptChange> Concepts;
    /** Optional actual constructor for a TransformConcept intent. Inputs are
     * independently selected and qualified; ordinary operations remain fixed. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGDefinitionReference ConceptSynthesis;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString StateChangesJson=TEXT("{}");
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGDefinitionReference> Powers;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 LocalCooldownTicks=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bAutonomous=false;
    /** Optional canonical target search (for example a completed exceptional
     * reconstitution Project). Eligibility is checked against each real entity. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName AutonomousTargetEntityKind;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString AutonomousTargetEligibilityJson;
};

UCLASS(BlueprintType)
class OFFLINEGAME_API UOGDomainProfileDefinition : public UOGReusableDefinition
{
    GENERATED_BODY()
public:
    UOGDomainProfileDefinition() { System=SystemId(); }
    static FName SystemId() { return TEXT("domain_profile"); }
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString OriginalSourceReference;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString GenesisEligibilityJson;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGLargeNumber InitialMaximumDurability;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGDomainConceptChange> InnateConcepts;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId ReserveResourceId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 ReservePerInterval=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 ReserveIntervalLocalTicks=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString ReserveEligibilityJson;
    /** Authored ruin condition; empty means no automatic ruin threshold supplied. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString HeartRuinEligibilityJson;
    /** Lost-heart conditions are reconsidered on this authored local recurrence,
     * using the existing canonical Director queue and offline consequence policy. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 HeartRuinEvaluationIntervalLocalTicks=0;
    /** Evaluated at the actual target Location. Authored rules own local/remote
     * projection, infrastructure, overlap and interaction with personal Worlds. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString AuthorityAvailabilityJson;
    /** Policy for one autonomous evaluation's aggregate irreversible consequences.
     * The existing clock/Director owns the cumulative offline budget. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bHasOfflineConsequencePolicy=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 RequestedIrreversibleLossBps=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MaximumOfflineLossBps=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bProtectedCatastrophicCollapse=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString CausallyLockedPredicateJson=TEXT("{\"constant\":false}");
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGDomainOperationRule> Operations;
    virtual bool ValidateDefinition_Implementation(FString& Error) const override;
    virtual void CollectRequiredDefinitions(TArray<FOGDefinitionReference>& Out) const override;
};

UCLASS(BlueprintType)
class OFFLINEGAME_API UOGDomainFusionRuleDefinition : public UOGReusableDefinition
{
    GENERATED_BODY()
public:
    UOGDomainFusionRuleDefinition() { System=SystemId(); }
    static FName SystemId() { return TEXT("domain_fusion_rule"); }
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString OriginalSourceReference;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString EligibilityJson;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGContentId> RequiredAbsorberConcepts;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGContentId> RequiredAbsorbedConcepts;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGProjectResourceCost> Costs;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGDomainConceptChange> ResultConcepts;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString InstabilityStateJson=TEXT("{}");
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName OutcomeKind=FName(TEXT("synthesized"));
    virtual bool ValidateDefinition_Implementation(FString& Error) const override;
    virtual void CollectRequiredDefinitions(TArray<FOGDefinitionReference>& Out) const override;
};

struct OFFLINEGAME_API FOGSovereignDelegationRequest
{
    FOGEntityId RequestId, SuperiorRulerId, SubordinateRulerId, ConsentEventId;
    TArray<FOGEntityId> TerritoryIds;
    TArray<FName> Permissions;
    FString AuthorityTermsJson=TEXT("{}");
    bool bRevoke=false;
};

struct OFFLINEGAME_API FOGDomainPowerProjection
{
    FOGEntityId CoreId, TerritoryId, ControllerRulerId;
    TArray<FOGDefinitionReference> Powers;
    /** Owned earned constructions require the retained-receipt native adapter;
     * these IDs are not advertised as installed reusable definitions. */
    TArray<FOGContentId> ConstructedPowerConcepts;
    bool bContested=false;
    FString ConditionsJson=TEXT("{}");
};
