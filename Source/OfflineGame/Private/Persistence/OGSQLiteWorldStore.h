#pragma once

#include "CoreMinimal.h"
#include "Persistence/OGWorldStore.h"

struct sqlite3;
struct sqlite3_stmt;

class FOGSQLiteWorldStore final : public IOGWorldStore
{
public:
    FOGSQLiteWorldStore() = default;
    // Both SQLite and its publication callback belong to this exact instance.
    FOGSQLiteWorldStore(const FOGSQLiteWorldStore&) = delete;
    FOGSQLiteWorldStore& operator=(const FOGSQLiteWorldStore&) = delete;
    virtual ~FOGSQLiteWorldStore() override;

    virtual bool Open(const FString&, FString&) override;
    /** Open an established SQLite image without admitting a new World. */
    virtual bool OpenExisting(const FString& AbsoluteDatabasePath, FString& OutError) override;
    /** Frozen history projection: no creation, migration, journal-mode change,
     * canonical clock or writable SQLite handle. */
    bool OpenReadOnlyExisting(const FString& AbsoluteDatabasePath,FString& OutError);
    virtual void Close() override;
    virtual bool IsOpen() const override { return Database != nullptr; }

    virtual bool IsWriteTransactionActive() const override { return bTransactionActive; }
    virtual bool TryGetCanonicalReadStamp(FOGCanonicalReadStamp& Out) const override;
    virtual bool TryGetActiveTransactionReadStamp(FOGCanonicalReadStamp& Out) const override;
    virtual bool TryGetActiveTransactionFrame(FOGCanonicalTransactionFrame& Out) const override;
    virtual TSharedPtr<FOGWorldStoreCommittedEvents> GetCommittedEventFeed() override
    { if (!CommittedFeed) CommittedFeed=MakeShared<FOGWorldStoreCommittedEvents>(); return CommittedFeed; }
    virtual bool BeginTransaction(FString&) override;
    virtual bool CommitTransaction(FString&) override;
    virtual bool RollbackTransaction(FString&) override;
    virtual bool BeginRollbackOnlyTransaction(FString&) override;
    virtual bool EndRollbackOnlyTransaction(FString&) override;
    virtual int32 GetSchemaVersion(FString&) const override;

    static int32 LatestSchemaVersion();
    virtual bool RunApplicationValidation(FString& OutReport, FString& OutError) const override;

    // Persistence-internal migration helpers. This concrete header lives under
    // Private; gameplay/UI code must continue to use IOGWorldStore instead.
    bool ExecuteSql(const FString&, FString&) const;

    virtual bool UpsertEntity(const FOGEntityId&, FName, int64, const FString&, FString&) override;
    virtual bool TryReadEntity(const FOGEntityId&, bool&, FName&, FString&, int64&, FString&) const override;
    virtual bool ListEntityIdsByKind(FName, TArray<FOGEntityId>&, FString&) const override;
    virtual bool ListEntityIdsByKindPage(FName,const FOGEntityId&,int32,TArray<FOGEntityId>&,FOGEntityId&,FString&) const override;

    virtual bool UpsertCharacterManifestation(const FOGCharacterManifestationRecord&, int64, FString&) override;
    virtual bool TryReadCharacterManifestation(const FOGEntityId&, bool&, FOGCharacterManifestationRecord&, FString&) const override;
    virtual bool ValidateOwnedVersionIdentity(const FOGContentId& Version,const FOGContentId& Identity,FString& Error) const override;
    virtual bool ListCharacterManifestationsByOwnerAndIdentity(
        const FOGEntityId&, const FOGContentId&, TArray<FOGCharacterManifestationRecord>&, FString&) const override;
    virtual bool TryReadNextAcquisitionOrdinal(const FOGEntityId&,const FOGContentId&,int64,int64&,FString&) const override;
    virtual bool ListCharacterManifestationsByOwner(
        const FOGEntityId&, TArray<FOGCharacterManifestationRecord>&, FString&) const override;
    virtual bool SetManifestationLifecycle(
        const FOGEntityId&, FName, FString&) override;

    bool MigrateLegacyDuplicateManifestations0007(FString& OutError);
    bool ValidateManifestationMigration0007(FString& OutError) const;

    virtual bool UpsertGachaState(const FOGGachaStateRecord&, FString&) override;
    virtual bool TryReadGachaState(const FOGEntityId&, FName, bool&, FOGGachaStateRecord&, FString&) const override;

    virtual bool UpsertLocation(const FOGLocationRecord&, int64, FString&) override;
    virtual bool TryReadLocation(const FOGEntityId&, bool&, FOGLocationRecord&, FString&) const override;
    virtual bool UpsertWorldPresence(const FOGWorldPresenceRecord&, FString&) override;
    virtual bool TryReadWorldPresence(const FOGEntityId&, bool&, FOGWorldPresenceRecord&, FString&) const override;
    virtual bool ListPresentEntityIdsPage(const FOGEntityId&,FName,const FOGEntityId&,int32,
        TArray<FOGEntityId>&,FOGEntityId&,FString&) const override;
    virtual bool UpsertKnowledgeFact(const FOGKnowledgeFactRecord&, FString&) override;
    virtual bool TryReadKnowledgeFact(const FOGEntityId&, FName, const FOGEntityId&, bool&, FOGKnowledgeFactRecord&, FString&) const override;
    virtual bool ListKnowledgeFactsByOwner(
        const FOGEntityId&, TArray<FOGKnowledgeFactRecord>&, FString&) const override;
    virtual bool ProjectOwnerKnowledge(const FOGEntityId&,int64,const TArray<FName>&,const FOGEntityId&,int32,
        TArray<FOGKnowledgeFactRecord>&,bool&,bool&,FString&) const override;
    virtual bool ListKnowledgeFactsPage(const FOGEntityId&, int64, int32,
        const FOGKnowledgeFactCursor&, TArray<FOGKnowledgeFactPageEntry>&,
        FOGKnowledgeFactCursor&, FString&) const override;

    virtual bool UpsertTerritory(const FOGTerritoryRecord&, int64, FString&) override;
    virtual bool TryReadTerritory(const FOGEntityId&, bool&, FOGTerritoryRecord&, FString&) const override;
    virtual bool UpsertLocationTerritory(const FOGLocationTerritoryRecord&, FString&, TOptional<int64> = {}) override;
    virtual bool ReadLocationTerritoryCoverage(const FOGEntityId&,const FOGEntityId&,int64,
        bool&,int32&,FString&) const override;
    virtual bool HasRecordedLocationCoverage(const FOGEntityId&,bool&,FString&) const override;
    virtual bool UpsertTerritoryClaim(const FOGTerritoryClaimRecord&, int64, FString&) override;
    virtual bool TryReadTerritoryClaim(const FOGEntityId&, bool&, FOGTerritoryClaimRecord&, FString&) const override;
    virtual bool ListTerritoryClaimsByTerritory(
        const FOGEntityId&, TArray<FOGTerritoryClaimRecord>&, FString&) const override;
    virtual bool ListTerritoryClaimsByRuler(
        const FOGEntityId&, TArray<FOGTerritoryClaimRecord>&, FString&) const override;
    virtual bool ListActiveClaimsForLocation(
        const FOGEntityId&, TArray<FOGTerritoryClaimRecord>&, FString&, int64 AsOfWorldTick = MAX_int64) const override;
    /** A covered claim born by observation may have a newer, unprovable state.
     * With no requested Ruler, any such claim can invalidate unique control. */
    virtual bool HasUnprovenLocationClaimState(const FOGEntityId& LocationId, int64 AsOfWorldTick,
        const FOGEntityId& RulerId, const FOGEntityId& RequiredTerritoryId, bool bHasOwnedClaim,
        bool& bOutUnproven, FString& OutError) const override;
    virtual bool UpsertRulerSovereigntyState(const FOGRulerSovereigntyStateRecord&, FString&) override;
    virtual bool TryReadRulerSovereigntyState(
        const FOGEntityId&, bool&, FOGRulerSovereigntyStateRecord&, FString&) const override;
    virtual bool UpsertRulerGachaAccess(const FOGRulerGachaAccessRecord&, FString&) override;
    virtual bool TryReadRulerGachaAccess(
        const FOGEntityId&, bool&, FOGRulerGachaAccessRecord&, FString&) const override;

    bool MigrateTerritorySovereignty0008(FString& OutError);
    bool ValidateTerritorySovereigntyMigration0008(FString& OutError) const;

    virtual bool UpsertDomainCore(const FOGDomainCoreRecord&, int64, FString&) override;
    virtual bool TryReadDomainCore(const FOGEntityId&, bool&, FOGDomainCoreRecord&, FString&) const override;
    virtual bool UpsertTerritoryDomainState(
        const FOGTerritoryDomainStateRecord&, FString&) override;
    virtual bool TryReadTerritoryDomainState(
        const FOGEntityId&, bool&, FOGTerritoryDomainStateRecord&, FString&) const override;
    virtual bool UpsertDomainCoreConcept(
        const FOGDomainCoreConceptRecord&, FString&) override;
    virtual bool ListDomainCoreConcepts(
        const FOGEntityId&, TArray<FOGDomainCoreConceptRecord>&, FString&) const override;
    virtual bool UpsertDomainCoreFusion(
        const FOGDomainCoreFusionRecord&, int64, FString&) override;
    virtual bool ListDomainCoreFusionsForResult(
        const FOGEntityId&, TArray<FOGDomainCoreFusionRecord>&, FString&) const override;
    virtual bool UpsertDomainCoreLineage(
        const FOGDomainCoreLineageRecord&, FString&) override;
    virtual bool ListDomainCoreLineage(
        const FOGEntityId&, TArray<FOGDomainCoreLineageRecord>&, FString&) const override;

    bool MigrateDomainHeartAndConcepts0009(FString& OutError);
    bool ValidateDomainHeartMigration0009(FString& OutError) const;

    virtual bool SetResourceBalance(const FOGEntityId&, const FOGContentId&, int64, FString&, TOptional<int64> AppliedWorldTick = {}) override;
    virtual bool TryReadResourceBalance(const FOGEntityId&, const FOGContentId&, bool&, int64&, FString&, TOptional<int64> AsOfWorldTick = {}) const override;
    bool ValidateSkillStateObservation0021(FString& OutError) const;
    bool ValidateLocationTerritoryCoverage0020(FString& OutError) const;
    bool ValidateResourceWalletTimeline0019(FString& OutError) const;
    virtual bool UpsertProject(const FOGProjectRecord&, int64, FString&,
        const FOGProjectWriteAuthority* Authority = nullptr) override;
    virtual bool TryReadProject(const FOGEntityId&, bool&, FOGProjectRecord&, FString&) const override;

    virtual bool UpsertEntityRankState(const FOGEntityRankStateRecord&, FString&) override;
    virtual bool TryReadEntityRankState(
        const FOGEntityId&, bool&, FOGEntityRankStateRecord&, FString&) const override;

    virtual bool TryReadFactorInstance(
        const FOGEntityId&, bool&, FOGFactorInstanceRecord&, FString&) const override;
    virtual bool ListFactorInstancesByOwner(
        const FOGEntityId&, TArray<FOGFactorInstanceRecord>&, FString&) const override;
    virtual bool ListFactorLineageForChild(
        const FOGEntityId&, TArray<FOGFactorLineageRecord>&, FString&) const override;

    virtual bool UpsertEntityClass(const FOGEntityClassRecord&, FString&) override;
    virtual bool TryReadEntityClass(
        const FOGEntityId&, const FOGContentId&, bool&, FOGEntityClassRecord&, FString&) const override;
    virtual bool ListEntityClasses(
        const FOGEntityId&, TArray<FOGEntityClassRecord>&, FString&) const override;
    virtual bool TryReadGrandClassSeat(
        const FOGContentId&, bool&, FOGGrandClassSeatRecord&, FString&) const override;

    virtual bool ListEntitySkills(
        const FOGEntityId&, TArray<FOGEntitySkillRecord>&, FString&) const override;
    virtual bool ListSkillProvenance(
        const FOGEntityId&, const FOGContentId&, TArray<FOGSkillProvenanceRecord>&, FString&) const override;

    virtual bool UpsertManifestationRouteNode(
        const FOGManifestationRouteNodeRecord&, FString&,TOptional<int64> ObservationTick={}) override;
    virtual bool ListManifestationRouteNodes(
        const FOGEntityId&, TArray<FOGManifestationRouteNodeRecord>&, FString&) const override;
    virtual bool UpsertManifestationForm(
        const FOGManifestationFormRecord&, FString&,TOptional<int64> ObservationTick={}) override;
    virtual bool ListManifestationForms(
        const FOGEntityId&, TArray<FOGManifestationFormRecord>&, FString&) const override;
    virtual bool UpsertManifestationReinforcement(
        const FOGManifestationReinforcementRecord&, FString&) override;
    virtual bool TryReadManifestationReinforcement(
        const FOGEntityId&, bool&, FOGManifestationReinforcementRecord&, FString&) const override;

    virtual bool TryReadEntityTranscendenceState(
        const FOGEntityId&, bool&, FOGEntityTranscendenceStateRecord&, FString&) const override;
    virtual bool TryReadManifestationWorldFantasmState(
        const FOGEntityId&, bool&, FOGManifestationWorldFantasmStateRecord&, FString&) const override;
    virtual bool TryReadProtagonistWorldManifestationState(
        const FOGEntityId&, bool&, FOGProtagonistWorldManifestationStateRecord&, FString&) const override;

    virtual bool TryReadCharacterConvergence(
        const FOGEntityId&, bool&, FOGCharacterConvergenceRecord&, FString&) const override;
    virtual bool ListCharacterConvergencesByIdentity(
        const FOGContentId&, TArray<FOGCharacterConvergenceRecord>&, FString&) const override;
    virtual bool ListCharacterConvergenceSources(
        const FOGEntityId&, TArray<FOGCharacterConvergenceSourceRecord>&, FString&) const override;

    bool MigrateProgression0010(FString& OutError);
    bool ValidateProgressionMigration0010(FString& OutError) const;

    virtual bool UpsertTimeDomain(const FOGTimeDomainRecord&, int64, FString&) override;
    virtual bool TryReadTimeDomainMappingAt(const FOGEntityId&,int64,FOGTimeDomainRecord&,int64&,FString&) const override;
    virtual bool TryReadNextTimeDomainMappingTick(const FOGEntityId&,int64,TOptional<int64>&,FString&) const override;
    virtual bool TryReadTimeDomain(
        const FOGEntityId&, bool&, FOGTimeDomainRecord&, FString&) const override;
    virtual bool UpsertRealityNode(const FOGRealityNodeRecord&, int64, FString&) override;
    virtual bool TryReadRealityNode(
        const FOGEntityId&, bool&, FOGRealityNodeRecord&, FString&) const override;
    virtual bool ListChildRealityNodes(
        const FOGEntityId&, TArray<FOGRealityNodeRecord>&, FString&) const override;
    virtual bool UpsertJunction(const FOGJunctionRecord&, int64, FString&) override;
    virtual bool TryReadJunction(
        const FOGEntityId&, bool&, FOGJunctionRecord&, FString&) const override;
    virtual bool ListJunctionsFromReality(
        const FOGEntityId&, TArray<FOGJunctionRecord>&, FString&) const override;
    virtual bool UpsertWorldDirectorSchedule(
        const FOGWorldDirectorScheduleRecord&, int64, FString&,
        const FOGEntityId& DelayReceiptId = FOGEntityId(),
        const FOGDirectorLifecycleWriteAuthority* LifecycleAuthority = nullptr) override;
    virtual bool TryReadWorldDirectorSchedule(
        const FOGEntityId&, bool&, FOGWorldDirectorScheduleRecord&, FString&) const override;
    virtual bool ListDirectorRegistrationCandidates(TArray<FOGEntityId>&,FString&) const override;
    virtual bool ListWorldDirectorSchedulesByContent(
        const FOGContentId&, TArray<FOGWorldDirectorScheduleRecord>&, FString&) const override;
    virtual bool UpsertContentUnlockState(
        const FOGContentUnlockStateRecord&, FString&,
        const FOGDirectorLifecycleWriteAuthority* ReleaseAuthority = nullptr) override;
    virtual bool TryReadContentUnlockState(
        const FOGContentId&, bool&, FOGContentUnlockStateRecord&, FString&) const override;
    virtual bool UpsertOfflineSimulationState(
        const FOGOfflineSimulationStateRecord&, FString&) override;
    virtual bool TryReadOfflineSimulationState(
        const FOGEntityId&, bool&, FOGOfflineSimulationStateRecord&, FString&) const override;

    bool ValidateRealityTimeDirectorMigration0011(FString& OutError) const;

    virtual bool ListDispatchIds(const FOGEntityId&,bool,TArray<FOGEntityId>&,FString&) const override;
    virtual bool ListDispatchReservationIdsPage(const FOGEntityId&,int32,
        TArray<FOGEntityId>&,FOGEntityId&,FString&) const override;
    virtual bool ListShipmentDependencyIdsPage(const FOGEntityId&,const FOGEntityId&,const FOGEntityId&,bool,
        const FOGEntityId&,int32,TArray<FOGEntityId>&,FOGEntityId&,FString&) const override;
    virtual bool ListPopulationSitesPage(const FOGEntityId&,const FOGContentId&,const FOGContentId&,
        const FOGEntityId&,const FOGEntityId&,int32,TArray<TPair<FOGEntityId,FString>>&,FOGEntityId&,FString&,bool=false) const override;
    virtual bool ListExplorationContactsPage(const FOGEntityId&,const FOGContentId&,const FOGEntityId&,
        const FOGEntityId&,int32,TArray<FOGEntityId>&,FOGEntityId&,FString&) const override;
    virtual bool ListActiveDispatchPassages(const FOGEntityId&,const FOGEntityId&,int32,
        TArray<FOGEntityId>&,FOGEntityId&,FString&) const override;
    virtual bool ListActivityReservationIdsPage(const FOGEntityId&,int32,
        TArray<FOGEntityId>&,FOGEntityId&,FString&) const override;
    virtual bool ListConstructionWorkPage(bool,const FOGEntityId&,int32,
        TArray<FOGEntityId>&,FOGEntityId&,FString&) const override;
    virtual bool UpsertDispatch(const FOGDispatchRecord&, int64, FString&,
        const FOGDispatchWriteAuthority* Authority = nullptr) override;
    virtual bool TryReadDispatch(const FOGEntityId&, bool&, FOGDispatchRecord&, FString&) const override;

    virtual bool ListDispatchObjectives(
        const FOGEntityId&, TArray<FOGDispatchObjectiveRecord>&, FString&) const override;
    virtual bool ListDispatchConstraints(
        const FOGEntityId&, TArray<FOGDispatchConstraintRecord>&, FString&) const override;

    virtual bool UpsertFaction(const FOGFactionRecord&, int64, FString&) override;
    virtual bool TryReadFaction(const FOGEntityId&, bool&, FOGFactionRecord&, FString&) const override;
    virtual bool ListFactionIdsLedBy(const FOGEntityId&,TArray<FOGEntityId>&,FString&) const override;
    virtual bool UpsertFactionLink(const FOGFactionLinkRecord&, FString&) override;
    virtual bool TryReadFactionLink(const FOGEntityId&, const FOGEntityId&, EOGFactionLinkType, bool&, FOGFactionLinkRecord&, FString&) const override;

    virtual bool UpsertArmy(const FOGArmyRecord&, int64, FString&) override;
    virtual bool TryReadArmy(const FOGEntityId&, bool&, FOGArmyRecord&, FString&) const override;

    virtual bool UpsertArmyCapability(
        const FOGArmyCapabilityRecord&, FString&) override;
    virtual bool ListArmyCapabilities(
        const FOGEntityId&, TArray<FOGArmyCapabilityRecord>&, FString&) const override;

    virtual bool UpsertWar(const FOGWarRecord&, int64, FString&) override;
    virtual bool TryReadWar(const FOGEntityId&, bool&, FOGWarRecord&, FString&) const override;
    virtual bool UpsertWarFront(const FOGWarFrontRecord&, int64, FString&) override;
    virtual bool TryReadWarFront(
        const FOGEntityId&, bool&, FOGWarFrontRecord&, FString&) const override;
    virtual bool ListWarFronts(
        const FOGEntityId&, TArray<FOGWarFrontRecord>&, FString&) const override;
    virtual bool UpsertWarObjective(
        const FOGWarObjectiveRecord&, FString&) override;
    virtual bool ListWarObjectives(
        const FOGEntityId&, TArray<FOGWarObjectiveRecord>&, FString&) const override;
    virtual bool UpsertWarOrder(const FOGWarOrderRecord&, int64, FString&) override;
    virtual bool TryReadWarOrder(
        const FOGEntityId&, bool&, FOGWarOrderRecord&, FString&) const override;
    virtual bool ListWarOrders(
        const FOGEntityId&, TArray<FOGWarOrderRecord>&, FString&) const override;
    virtual bool ListIssuedWarOrdersPage(const FOGEntityId&,const FOGEntityId&,int64,
        const FOGIssuedOrderCursor&,int32,FOGIssuedOrderPage&,FString&) const override;
    virtual bool UpsertWarParticipantHistory(
        const FOGWarParticipantHistoryRecord&, FString&) override;
    virtual bool ListWarParticipantHistory(
        const FOGEntityId&, TArray<FOGWarParticipantHistoryRecord>&, FString&) const override;

    virtual bool RequiresOwnedProjectExecution(const FOGProjectRecord&, bool&, FString&) const override;
    virtual bool UpsertProjectPhase(
        const FOGProjectPhaseRecord&, FString&,
        const FOGProjectWriteAuthority* Authority = nullptr) override;
    virtual bool ListProjectPhases(
        const FOGEntityId&, TArray<FOGProjectPhaseRecord>&, FString&) const override;
    virtual bool UpsertProjectAssignment(
        const FOGProjectAssignmentRecord&, FString&,
        const FOGProjectWriteAuthority* Authority = nullptr) override;
    virtual bool ListProjectAssignments(
        const FOGEntityId&, TArray<FOGProjectAssignmentRecord>&, FString&) const override;

    virtual bool UpsertCivilizationState(
        const FOGCivilizationStateRecord&, FString&) override;
    virtual bool TryReadCivilizationState(
        const FOGEntityId&, bool&, FOGCivilizationStateRecord&, FString&) const override;
    virtual bool ListCivilizationIds(TArray<FOGEntityId>&,FString&) const override;
    virtual bool ListSettlementProgramStartsPage(const FOGEntityId&,const FOGEntityId&,int32,
        TArray<TPair<FOGEntityId,FOGEntityId>>&,FOGEntityId&,FString&) const override;
    virtual bool UpsertCivilizationDimension(
        const FOGCivilizationDimensionRecord&, FString&) override;
    virtual bool ListCivilizationDimensions(
        const FOGEntityId&, TArray<FOGCivilizationDimensionRecord>&, FString&) const override;

    virtual bool UpsertLogisticsRoute(
        const FOGLogisticsRouteRecord&, int64, FString&) override;
    virtual bool TryReadLogisticsRoute(
        const FOGEntityId&, bool&, FOGLogisticsRouteRecord&, FString&) const override;
    virtual bool ListLogisticsRoutesByOwner(
        const FOGEntityId&, TArray<FOGLogisticsRouteRecord>&, FString&) const override;

    bool MigrateStrategy0012(FString& OutError);
    bool ValidateStrategyMigration0012(FString& OutError) const;

    virtual bool UpsertItemInstance(const FOGItemInstanceRecord&, int64, FString&) override;
    virtual bool TryReadItemInstance(
        const FOGEntityId&, bool&, FOGItemInstanceRecord&, FString&) const override;
    virtual bool ListItemInstancesByOwner(
        const FOGEntityId&, TArray<FOGItemInstanceRecord>&, FString&) const override;
    virtual bool UpsertItemModifier(const FOGItemModifierRecord&, FString&) override;
    virtual bool ListItemModifiers(
        const FOGEntityId&, TArray<FOGItemModifierRecord>&, FString&) const override;
    virtual bool UpsertEquipmentBinding(const FOGEquipmentBindingRecord&, FString&) override;
    virtual bool TryReadEquipmentBinding(
        const FOGEntityId&, const FOGContentId&, bool&, FOGEquipmentBindingRecord&, FString&) const override;
    virtual bool TryReadEquipmentBindingByItem(const FOGEntityId&, bool&,
        FOGEquipmentBindingRecord&, FString&) const override;
    virtual bool ListEquipmentBindings(
        const FOGEntityId&, TArray<FOGEquipmentBindingRecord>&, FString&) const override;
    virtual bool DeleteEquipmentBindingsForItem(
        const FOGEntityId&, FString&) override;
    virtual bool UpsertInventoryContainer(
        const FOGInventoryContainerRecord&, int64, FString&) override;
    virtual bool TryReadInventoryContainer(
        const FOGEntityId&, bool&, FOGInventoryContainerRecord&, FString&) const override;
    virtual bool ListInventoryContainersByOwner(
        const FOGEntityId&, TArray<FOGInventoryContainerRecord>&, FString&) const override;
    virtual bool UpsertContainerContent(const FOGContainerContentRecord&, FString&) override;
    virtual bool ListContainerContents(
        const FOGEntityId&, TArray<FOGContainerContentRecord>&, FString&) const override;
    virtual bool ListContainerPlacementsForItem(const FOGEntityId&,
        TArray<FOGContainerContentRecord>&,FString&) const override;
    virtual bool DeleteContainerContentsForItem(
        const FOGEntityId&, FString&) override;
    virtual bool UpsertItemOwnerAffinity(
        const FOGItemOwnerAffinityRecord&, FString&) override;
    virtual bool TryReadItemOwnerAffinity(
        const FOGEntityId&, const FOGEntityId&, bool&, FOGItemOwnerAffinityRecord&, FString&) const override;
    virtual bool UpsertEquipmentProficiency(
        const FOGEquipmentProficiencyRecord&, FString&) override;
    virtual bool TryReadEquipmentProficiency(
        const FOGEntityId&, const FOGContentId&, bool&, FOGEquipmentProficiencyRecord&, FString&) const override;
    virtual bool ListEquipmentProficienciesByOwner(
        const FOGEntityId&, TArray<FOGEquipmentProficiencyRecord>&, FString&) const override;
    virtual bool UpsertManifestationPresentationState(
        const FOGManifestationPresentationStateRecord&, FString&) override;
    virtual bool TryReadManifestationPresentationState(
        const FOGEntityId&, bool&, FOGManifestationPresentationStateRecord&, FString&) const override;
    virtual bool UpsertOwnedPresentationUnlock(
        const FOGOwnedPresentationUnlockRecord&, FString&) override;
    virtual bool ListOwnedPresentationUnlocks(
        const FOGEntityId&, TArray<FOGOwnedPresentationUnlockRecord>&, FString&) const override;
    virtual bool UpsertEntityLanguage(const FOGEntityLanguageRecord&, FString&) override;
    virtual bool ListEntityLanguages(
        const FOGEntityId&, TArray<FOGEntityLanguageRecord>&, FString&) const override;
    virtual bool UpsertSemanticMemory(
        const FOGSemanticMemoryRecord&, int64, FString&) override;
    virtual bool TryReadSemanticMemory(
        const FOGEntityId&, bool&, FOGSemanticMemoryRecord&, FString&) const override;
    virtual bool ListSemanticMemoriesByOwner(
        const FOGEntityId&, TArray<FOGSemanticMemoryRecord>&, FString&) const override;
    virtual bool VisitSemanticMemoriesByOwner(const FOGEntityId& Owner,
        TFunctionRef<bool(const FOGSemanticMemoryRecord&,bool&)> Visit,FString& Error) const override;
    virtual bool UpsertNpcPromotionState(
        const FOGNpcPromotionStateRecord&, FString&) override;
    virtual bool TryReadNpcPromotionState(
        const FOGEntityId&, bool&, FOGNpcPromotionStateRecord&, FString&) const override;
    virtual bool UpsertCharacterAdultRuntimeState(
        const FOGCharacterAdultRuntimeStateRecord&, FString&) override;
    virtual bool TryReadCharacterAdultRuntimeState(
        const FOGEntityId&, bool&, FOGCharacterAdultRuntimeStateRecord&, FString&) const override;
    virtual bool UpsertHeroicRecord(
        const FOGHeroicRecord&, int64, FString&) override;
    virtual bool TryReadHeroicRecord(
        const FOGEntityId&, bool&, FOGHeroicRecord&, FString&) const override;
    virtual bool ListHeroicRecordsByIdentity(
        const FOGContentId&, TArray<FOGHeroicRecord>&, FString&) const override;

    bool MigrateItemsKnowledgeCharacters0013(FString& OutError);
    bool ValidateItemsKnowledgeCharactersMigration0013(FString& OutError) const;

    virtual bool UpsertContentPackageRecord(
        const FOGContentPackageRecord&, FString&) override;
    virtual bool TryReadContentPackageRecord(
        const FOGContentId&, bool&, FOGContentPackageRecord&, FString&) const override;
    virtual bool ListContentPackageRecords(
        TArray<FOGContentPackageRecord>&, FString&) const override;
    virtual bool ListPackageIdsPage(const FOGContentId& Boundary,bool bReverse,int32 Limit,
        TArray<FOGContentId>& Out,FString& Error) const override;
    virtual bool UpsertPackageDependency(
        const FOGPackageDependencyRecord&, FString&) override;
    virtual bool ClearPackageDependencies(const FOGContentId&,FString&) override;
    virtual bool ListPackageDependencies(
        const FOGContentId&, TArray<FOGPackageDependencyRecord>&, FString&) const override;
    virtual bool ListPackageDependentIds(const FOGContentId& Provider,
        TArray<FOGContentId>& Out,FString& Error) const override;

    virtual bool UpsertReport(
        const FOGReportRecord&, int64, FString&) override;
    virtual bool TryReadReport(
        const FOGEntityId&, bool&, FOGReportRecord&, FString&) const override;
    virtual bool ListReportsByOwner(
        const FOGEntityId&, TArray<FOGReportRecord>&, FString&) const override;
    virtual bool CountReportsByOwnerAt(const FOGEntityId& Owner,int64 AtTick,
        int32& OutTotal,int32& OutUnread,FString& Error) const override;
    virtual bool ListUnreadReportsByOwner(const FOGEntityId& Owner, int32 MinimumPriority,
        TArray<FOGReportRecord>& Out, FString& Error) const override;
    virtual bool UpsertReportDelivery(
        const FOGReportDeliveryRecord&, FString&) override;
    virtual bool TryReadReportDelivery(
        const FOGEntityId&, FName, bool&, FOGReportDeliveryRecord&, FString&) const override;
    virtual bool ListReportDeliveries(
        const FOGEntityId&, TArray<FOGReportDeliveryRecord>&, FString&) const override;

    virtual bool UpsertManifestationManagementMetadata(
        const FOGManifestationManagementMetadataRecord&, FString&) override;
    virtual bool TryReadManifestationManagementMetadata(
        const FOGEntityId&, bool&, FOGManifestationManagementMetadataRecord&, FString&) const override;
    virtual bool UpsertManifestationContextSelection(
        const FOGManifestationContextSelectionRecord&, FString&) override;
    virtual bool TryReadManifestationContextSelection(
        const FOGEntityId&, const FOGContentId&, bool&, FOGManifestationContextSelectionRecord&, FString&) const override;

    bool MigratePackagesReportsManagement0014(FString& OutError);
    bool ValidatePackagesReportsManagementMigration0014(FString& OutError) const;
    bool MigrateDomainCoreDurability0015(FString& OutError);
    bool ValidateDomainCoreDurability0015(FString& OutError) const;
    bool ValidateCanonicalAuthorityMigration0016(FString& OutError) const;
    bool ValidateDomainCoreHistoryMigration0017(FString& OutError) const;
    bool MigrateTimeDomainMapping0018(FString& Error);
    bool ValidateTimeDomainMappingMigration0018(FString& Error) const;

    virtual bool UpsertContentPackage(const FOGContentId&, int32, const FString&, bool, bool, const FString&, FString&) override;
    virtual bool SetContentPackageActivated(const FOGContentId&, bool, FString&) override;
    virtual bool IsContentPackageActivated(const FOGContentId&, bool&, bool&, FString&) const override;

    virtual bool AppendWorldEvent(const FOGWorldEvent&, FString&) override;
    virtual bool TryReadWorldEvent(
        const FOGEntityId&, bool&, FOGWorldEvent&, FString&) const override;
    virtual bool TryReadWorldEventIdentity(const FOGEntityId&,bool&,FName&,FOGEntityId&,int64&,FString&) const override;
    virtual bool ListWorldEvents(
        const FOGEntityId&, FName, bool, int32,
        TArray<FOGWorldEvent>&, FString&) const override;
    virtual bool ListWorldEventsPage(const FOGEntityId&, FName, bool, int32,
        const FOGWorldEventCursor&, TArray<FOGWorldEvent>&, FOGWorldEventCursor&, FString&) const override;
    virtual bool ListWorldEventsAfterEvent(const FOGEntityId&,int32,TArray<FOGWorldEvent>&,FString&) const override;
    virtual bool WasEventAppendedBefore(const FOGEntityId&,const FOGEntityId&,bool&,bool&,FString&) const override;

    virtual bool BackupTo(const FString&, FString&) override;
    virtual bool RestoreFrom(const FString&, FString&) override;
    virtual bool RunIntegrityCheck(FString&, FString&) const override;
    virtual bool Checkpoint(FString&) override;

    virtual const FString& GetDatabasePath() const override { return DatabasePath; }

private:
    virtual bool VisitDirectorQueueKeys(const TArray<FOGEntityId>&,
        TFunctionRef<bool(int32,const FOGDirectorQueueKey&)>,bool&,FString&) const override;
    virtual bool ObserveProjectRetentions(const FOGEntityId&,const TArray<FOGEntityId>&,bool,FString&) override;
    virtual bool CompleteProjectRetentionPass(FString&) override;
    virtual bool ListWorkReservationCandidates(const FOGEntityId&,TArray<FOGEntityId>&,FString&) const override;
    virtual bool ObserveMilitaryBindings(const FOGEntityId&,const TArray<FOGEntityId>&,const FOGEntityId&,bool,FString&) override;
    virtual bool ListMilitaryCandidates(bool,const TArray<FOGEntityId>&,TArray<FOGEntityId>&,FString&) const override;
    virtual bool ListMerchantStockPage(const FOGEntityId&,const FOGContentId&,const FOGContentId&,const FOGContentId&,
        const FOGEntityId&,int32,TArray<FOGItemInstanceRecord>&,FOGEntityId&,bool&,FString&) const override;
    bool EnsureMerchantStockIndexes(FString& Error) const;
    bool EnsureIssuedOrderIndexes(FString& Error) const;
    virtual bool PrepareStrategicDiscovery(int64,int64,bool,bool&,FString&) override;
    virtual bool ListStrategicChangesPage(FName,const FOGEntityId&,int32,TArray<FOGEntityId>&,FOGEntityId&,FString&) const override;
    virtual bool ObserveStrategicWake(FName,const FOGEntityId&,int64,bool,FString&,
        const FOGEntityId&,const FOGEntityId&) override;
    bool RetireStrategicDiscovery(FString&) const;
    virtual bool UpsertDispatchObjective(
        const FOGDispatchObjectiveRecord&, FString&) override;
    virtual bool UpsertDispatchConstraint(
        const FOGDispatchConstraintRecord&, FString&) override;
    bool DecodeWorldEventRow(sqlite3_stmt* Statement, const FOGEntityId& EventId, int32 FirstColumn,
        FOGWorldEvent& OutEvent, FString& OutError) const;
    bool TryReadDataVersion(int64& OutVersion) const;
    bool OwnsOpenedWorldFile(FString& OutError) const;
    bool EnsureDirectorRecoveryIndexes(FString& Error) const;
    bool EnsureShipmentDependencyIndexes(FString& Error) const;
    bool EnsurePopulationDependencyIndexes(FString& Error) const;
    bool EnsureExplorationContactIndexes(FString& Error) const;
    bool EnsureConstructionWorkIndexes(FString& Error) const;
    bool EnsureSettlementProgramIndex(FString& Error) const;
    bool OpenInternal(const FString& AbsoluteDatabasePath, bool bAllowCreate, FString& OutError,bool ReadOnly=false);
    // 0: imported unknown origin, 1: automatically derived root, 2: independent authored association.
    bool ReadLocationTerritoryCoverageOrigin(const FOGLocationTerritoryRecord&, bool&, int32&, TOptional<int64>&, FString&) const;
    bool WriteLocationTerritoryCoverage(const FOGLocationTerritoryRecord&, TOptional<int64>, int32, FString&);
    bool ReadKnowledgeFactByStorageKey(const FOGEntityId& Owner,FName Key,const FOGEntityId& Subject,
        const FString& StorageKey,bool& Found,FOGKnowledgeFactRecord& Out,FString& Error) const;
    virtual bool UpsertManifestationWorldFantasmState(
        const FOGManifestationWorldFantasmStateRecord&, FString&) override;
    bool UpsertCharacterManifestationRow(
        const FOGCharacterManifestationRecord&, int64, bool bReconstructLegacyAcquisition, FString&,
        bool bAllowActiveVersionChange = false);

    virtual bool UpsertEntityTranscendenceState(
        const FOGEntityTranscendenceStateRecord&, FString&) override;
    virtual bool UpsertFactorInstance(const FOGFactorInstanceRecord&, int64, FString&) override;
    virtual bool UpsertFactorLineage(const FOGFactorLineageRecord&, FString&) override;
    virtual bool UpsertEntitySkill(const FOGEntitySkillRecord&, FString&) override;
    virtual bool UpsertSkillProvenance(const FOGSkillProvenanceRecord&, FString&) override;
    virtual bool UpsertGrandClassSeat(const FOGGrandClassSeatRecord&, FString&) override;
    virtual bool DeleteGrandClassSeat(const FOGContentId&, FString&) override;
    virtual bool SetManifestationAnchor(
        const FOGEntityId&, const FOGEntityId&, int64, FString&) override;
    virtual bool UpsertCharacterConvergence(
        const FOGCharacterConvergenceRecord&, int64, FString&) override;
    virtual bool UpsertManifestationWithVersionEvidence(
        const FOGCharacterManifestationRecord&, int64, FString&) override;
    virtual bool UpsertCharacterConvergenceSource(
        const FOGCharacterConvergenceSourceRecord&, FString&) override;
    virtual bool UpsertProtagonistWorldManifestationState(
        const FOGProtagonistWorldManifestationStateRecord&, FString&) override;

    bool EnsureMigrationTable(FString&);
    bool ApplyMigrations(FString&);
    bool RecordMigration(int32, const TCHAR*, FString&);
    FString LastError(const TCHAR*) const;

    sqlite3* Database = nullptr;
    bool bReadOnlyImage=false;
    bool bCanonicalWritableConnection=false;
    uint64 DatabaseReadEpoch=0;
    uint64 TransactionReadEpoch=0;
    FString DatabasePath;
    bool bTransactionActive = false;
    bool bRollbackOnlyRoot=false;
    bool bPublishingCheckedRoot=false;
    static int VetoUnownedPublication(void* Context);
    int32 TransactionDepth = 0;
    TSharedPtr<FOGWorldStoreCommittedEvents> CommittedFeed;
    TArray<FOGWorldEvent> PendingCommittedEvents;
    TArray<int32> EventSavepoints;
    TArray<uint64> TransactionFrameIds;
};
