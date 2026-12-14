#pragma once

#include "Content/OGDefinitionLibrary.h"
#include "World/OGTerritoryStateRecords.h"
#include "OGCivilizationDevelopmentDefinition.generated.h"

/** A strategic population need. The predicate expresses the civilization's
 * actual means of meeting it; no household or individual worker simulation. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGCivilizationNeedDefinition
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FName NeedId;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, meta=(MultiLine=true)) FString SatisfiedWhen;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) TArray<FOGProjectResourceCost> ConsumesWhenSatisfied;
    /** Zero keeps a fixed aggregate cost; positive means one authored cost
     * per this many inhabitants (rounding up). No universal consumption rate. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly) int64 CostPopulationUnit=0;
};

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGSettlementDevelopmentDefinition
{
    GENERATED_BODY()
    /** Fixed historical Location, or an explicit source role bound on admission. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FOGEntityId LocationId;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FName LocationRole;
    /** Initial allocation from the existing Territory population, never spawned people. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly) int64 InitialPopulation = 0;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FName InitialState = FName(TEXT("inhabited"));
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FOGContentId InitialSpecialization;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) TArray<FOGCivilizationNeedDefinition> Needs;
};

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGCivilizationDimensionChange
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FOGContentId DimensionId;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FName ResultGrade;
    /** Sparse knowledge/infrastructure/production changes remain independent. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, meta=(MultiLine=true)) FString StatePatchJson = TEXT("{}");
};

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGCivilizationDevelopmentDecision
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FOGContentId DecisionId;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) int32 Priority = 0;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, meta=(MultiLine=true)) FString EligibleWhen;
    /** Omit for a Territory-wide undertaking. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FOGEntityId SettlementLocationId;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FName SettlementRole;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) int64 CooldownWorldTicks = 0;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) bool bOnce = false;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) TArray<FOGProjectResourceCost> Consumes;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) TArray<FOGProjectResourceCost> Produces;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) int64 PopulationChange = 0;
    /** Aggregate relocation within this program, never spawning or deleting
     * named individuals. Eligibility establishes its source-specific means. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly) int64 PopulationTransfer=0;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FOGEntityId DestinationSettlementLocationId;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FName DestinationSettlementRole;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FName ResultSettlementState;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FOGContentId ResultSpecialization;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) TArray<FOGCivilizationDimensionChange> Dimensions;
    /** Construction, reconstruction and research use the existing Project issuer. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FOGContentId ProjectDefinitionId;
    /** Natural development can continue without a manager; commanded work
     * requires the manager's actual retained delegated permission. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FName RequiredManagementPermission;
    /** Authored effective-control consequences, e.g. a causally qualified revolt. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, meta=(MultiLine=true)) FString TerritorialOutcomesJson = TEXT("[]");
};

/** Installed genre-specific development program. All timing, rates and
 * prerequisites are authored; the executor supplies no universal era ladder. */
UCLASS(BlueprintType)
class OFFLINEGAME_API UOGCivilizationDevelopmentDefinition : public UOGReusableDefinition
{
    GENERATED_BODY()
public:
    UOGCivilizationDevelopmentDefinition() { System = DefinitionSystem(); }
    static FName DefinitionSystem() { return TEXT("civilization_development"); }
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FString OriginalSourceReference;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FOGContentId GenreProfileId;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) int64 EvaluationIntervalWorldTicks = 0;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) int32 RequestedIrreversibleLossBps = 0;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) int32 MaximumOfflineLossBps = 0;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) bool bProtectedCatastrophicOutcome = false;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) TArray<FOGSettlementDevelopmentDefinition> Settlements;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) TArray<FOGCivilizationDevelopmentDecision> Decisions;
    virtual bool ValidateDefinition_Implementation(FString& Error) const override;
    virtual void CollectRequiredDefinitions(TArray<FOGDefinitionReference>& Out) const override;
    virtual bool ValidateResolvedReferences(const FOGDefinitionResolver& Resolve,FString& Error) const override;
};
