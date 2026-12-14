#pragma once

#include "CoreMinimal.h"
#include "Persistence/OGWorldStore.h"
#include "World/OGTerritoryStateRecords.h"
#include "World/OGSovereigntyDefinitions.h"

class FOGOptionalPackageHost;
struct FOGDomainConceptConstructionRequest;
struct FOGStrategicRuleContext;

/** References observed while resolving the current Core's next deadline.
 * RevisitWorldTick only makes a fresh read necessary; it grants no operation. */
struct FOGDomainDeadlineObservation
{
    FOGEntityId RuntimeId;
    FOGEntityId TerritoryId;
    FOGEntityId ControllerId;
    int64 RevisitWorldTick=INDEX_NONE;
};

/**
 * Domain Core / Territory-heart authority.
 *
 * Broken-versus-captured is a hard invariant. Physical Territory devastation
 * is deliberately not stored here: an intact protected Core keeps the Domain
 * metaphysically functional while ordinary reconstruction happens elsewhere.
 *
 * Concept synthesis is bounded/data-driven. The caller supplies a validated
 * synthesis rule and any resulting Concepts; this service persists the
 * asymmetric resolution, seed, instability and lineage without inventing
 * executable abilities from arbitrary names.
 */
class OFFLINEGAME_API FOGDomainCoreService
{
public:
    explicit FOGDomainCoreService(IOGWorldStore& InStore)
        : Store(InStore)
    {
    }

    bool ActivateAwakenedCoreAsHeart(
        const FOGEntityId& CoreId,
        int64 WorldTick,
        FString& OutError,
        bool* bOutChanged = nullptr);

    bool ApplyCoreDurabilityDamage(
        const FOGEntityId& CoreId,
        const FOGLargeNumber& Damage,
        int64 WorldTick,
        FString& OutError);

    bool Crystallize(const FOGEntityId& RulerId,const FOGEntityId& TerritoryId,
        const FOGContentId& ProfileId,const FOGEntityId& RequestId,int64 WorldTick,
        FOGEntityId& OutCoreId,FString& OutError,FOGOptionalPackageHost* Host=nullptr);
    bool ExecuteOperation(const FOGEntityId& RulerId,const FOGEntityId& CoreId,
        const FOGContentId& OperationId,const FOGEntityId& TargetId,const FOGEntityId& RequestId,
        int64 WorldTick,FString& OutError,FOGOptionalPackageHost* Host=nullptr);
    /** An explicit source-owned construction intent uses the same actual
     * authority, Reserve, actor costs, local recovery and atomic operation. */
    bool ExecuteConceptConstruction(const FOGDomainConceptConstructionRequest& Request,
        int64 WorldTick,FOGContentId& OutConcept,FString& OutError,FOGOptionalPackageHost* Host=nullptr);
    bool ResolveFusion(const FOGEntityId& RulerId,const FOGEntityId& AbsorberId,
        const FOGEntityId& AbsorbedId,const FOGContentId& RuleId,const FOGEntityId& RequestId,
        int64 WorldTick,FOGDomainCoreFusionRecord& OutFusion,FString& OutError,FOGOptionalPackageHost* Host=nullptr);
    bool AdvanceCore(const FOGEntityId& CoreId,int64 WorldTick,FString& OutError,FOGOptionalPackageHost* Host=nullptr);
    /** Settle Reserve at an actual state transition without firing autonomous
     * behavior outside the authoritative Director consequence budget. */
    bool RefreshOperationalState(const FOGEntityId& CoreId,int64 WorldTick,FString& OutError,FOGOptionalPackageHost* Host=nullptr);
    bool NextAdvanceDeadline(const FOGEntityId& CoreId,int64 WorldTick,
        TOptional<int64>& OutDeadline,FString& OutError,FOGDomainDeadlineObservation* Observation=nullptr) const;
    bool ReadAvailablePowers(const FOGEntityId& CoreId,const FOGEntityId& LocationId,
        int64 WorldTick,FOGDomainPowerProjection& Out,FString& OutError,FOGOptionalPackageHost* Host=nullptr) const;
    static bool AdvanceAll(IOGWorldStore& Store,int64 WorldTick,FString& OutError,FOGOptionalPackageHost* Host=nullptr);

    bool CaptureIntactCore(
        const FOGEntityId& CoreId,
        const FOGEntityId& NewControllerRulerId,
        int64 WorldTick,
        FString& OutError);

    /**
     * Re-evaluates the metaphysical heart from persisted Core state. The caller
     * supplies only whether the authored/high-order ruin threshold has been
     * reached; no hard-coded ruin duration is invented here.
     */
    bool RefreshDomainHeartConsequences(
        const FOGEntityId& TerritoryId,
        int64 WorldTick,
        bool bRuinThresholdReached,
        FOGTerritoryDomainStateRecord& OutState,
        FString& OutError);

    /**
     * Links a separately validated exceptional recovery Project. Ordinary
     * construction/repair Projects must not call this automatically.
     */
    bool BeginHeartReconstitution(
        const FOGEntityId& TerritoryId,
        const FOGEntityId& ReconstitutionProjectId,
        int64 WorldTick,
        FString& OutError);

    bool CompleteHeartReconstitution(
        const FOGEntityId& TerritoryId,
        const FOGEntityId& NewCoreId,
        int64 WorldTick,
        FString& OutError);

private:
    friend class FOGDomainConceptSynthesisService;
    bool ReadConstructionContext(const FOGDomainConceptConstructionRequest& Request,int64 WorldTick,
        UOGDomainProfileDefinition*& OutProfile,FOGDomainOperationRule& OutOperation,
        FOGStrategicRuleContext& OutContext,bool& bEligible,FString& Reason,FString& OutError,FOGOptionalPackageHost* Host);
    bool ExecuteOperationInternal(const FOGEntityId& RulerId,const FOGEntityId& CoreId,
        const FOGContentId& OperationId,const FOGEntityId& TargetId,const FOGEntityId& RequestId,
        int64 WorldTick,bool bAutonomous,FString& OutError,FOGOptionalPackageHost* Host,
        const FOGDomainConceptConstructionRequest* Construction=nullptr,FOGContentId* OutConcept=nullptr);
    // The strategic fixture path supplies a precomputed outcome. Keep this
    // mutation private until an installed synthesis resolver can own it.
    friend class FOGFoundationStrategicRuntime;
#if WITH_DEV_AUTOMATION_TESTS
    friend class FOGDomainCoreFusionLineageTest;
    friend class FOGDomainCoreWideFusionOrdinalTest;
#endif

    bool FuseCores(
        const FOGDomainCoreFusionRequest& Request,
        int64 WorldTick,
        FOGDomainCoreFusionRecord& OutFusion,
        FString& OutError);

    bool EnsureConceptProjection(
        const FOGDomainCoreRecord& Core,
        TArray<FOGDomainCoreConceptRecord>& OutConcepts,
        FString& OutError);

    bool MarkHeartLostIfActive(
        const FOGDomainCoreRecord& Core,
        int64 WorldTick,
        FString& OutError);

    static FName HeartStateForIntactCore(
        const FOGDomainCoreRecord& Core);

    IOGWorldStore& Store;
};
