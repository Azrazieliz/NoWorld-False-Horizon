#pragma once

#include "Content/OGDefinitionLibrary.h"
#include "World/OGTerritoryStateRecords.h"
#include "World/OGProjectPhasePlan.h"
#include "OGTerritoryProjectDefinition.generated.h"

class FOGFoundationStrategicRuntime;
class FOGCanonicalClockRuntime;
class IOGWorldStore;
class FOGCivilizationLogisticsService;
struct FOGSettlementEnrollment;

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGTerritoryProjectPhaseDefinition
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    FOGContentId PhaseId;

    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    FText DisplayName;

    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    int64 StartOffsetWorldTicks = 0;

    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    int64 ResolveOffsetWorldTicks = 0;

    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    FOGProjectPhasePlan Plan;
};

/** A source-backed order for an exact canonical location. The shared definition
 * library installs the specification, while WorldStore owns each issued order. */
UCLASS(BlueprintType)
class OFFLINEGAME_API UOGTerritoryProjectDefinition : public UOGReusableDefinition
{
    GENERATED_BODY()

public:
    UOGTerritoryProjectDefinition() { System = DefinitionSystem(); }
    static FName DefinitionSystem() { return FName(TEXT("territory_project")); }

    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    FText DisplayName;

    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    FString OriginalSourceReference;

    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    FOGEntityId LocationId;

    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    int64 DurationWorldTicks = -1;

    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    bool bExplicitNoCost = false;

    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    TArray<FOGProjectResourceCost> ResourceCosts;

    /** Array order is the saved display sequence. Dates are authored independently. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    TArray<FOGTerritoryProjectPhaseDefinition> Phases;

    virtual bool ValidateDefinition_Implementation(FString& Error) const override;

    /** Atomically spend, issue, save phases and persist the Director schedule.
     * The same loaded canonical clock registers every deadline in the root transaction. */
    bool Issue(IOGWorldStore& Store, FOGFoundationStrategicRuntime& Runtime,
        const FOGEntityId& RulerId, const FOGEntityId& TerritoryId, int64 WorldTick,
        FOGEntityId& OutProjectId, FOGEntityId& OutScheduleId, FString& Error,
        FOGCanonicalClockRuntime* Clock) const;
private:
    friend class FOGCivilizationLogisticsService;
    bool IssueAt(IOGWorldStore& Store, FOGFoundationStrategicRuntime& Runtime,
        const FOGEntityId& RulerId, const FOGEntityId& TerritoryId, int64 WorldTick,
        FOGEntityId& OutProjectId, FOGEntityId& OutScheduleId, FString& Error,
        FOGCanonicalClockRuntime* Clock, const FOGSettlementEnrollment* Enrollment) const;
};

/** Reusable, never freely relocatable. Only an authorized development decision
 * at this admitted settlement role can bind the otherwise empty LocationId.
 * Phase facility IDs here name charter-local slots, including prerequisites.
 * Each is lowered to a real canonical entity ID once, when the order is issued. */
UCLASS(BlueprintType)
class OFFLINEGAME_API UOGSettlementProjectDefinition : public UOGTerritoryProjectDefinition
{
    GENERATED_BODY()
public:
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FName SettlementRole;
    virtual void CollectRequiredDefinitions(TArray<FOGDefinitionReference>& Out) const override;
    virtual bool ValidateResolvedReferences(const FOGDefinitionResolver& Resolve,FString& Error) const override;
};
