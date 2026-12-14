#pragma once
#include "CoreMinimal.h"
#include "Combat/OGCombatTypes.h"
#include "Persistence/OGWorldStore.h"

struct FOGTurnBattleState;
class FJsonObject;
struct FOGEquipmentCatalog;
/** Durable HP belongs to the actual entity/life, never an identity-wide or UI cache.
 * Deterministic combat_vitality state rows leave original entity metadata untouched. */
struct OFFLINEGAME_API FOGStoredCombatVitality
{
    FOGEntityId EntityId,LifeId,BattleId,ReceiptId;
    FOGContentId IdentityId,VersionId;
    FOGLargeNumber CurrentHp,MaximumHpAtCommit;
    int64 WorldTick=0;
    /** v1 legacy rounded receipt; v2 exact HP/maximum and Version evidence. */
    int32 ReceiptSchema=1;
};
/** Transaction-local pre-change authority; never a persisted or UI-provided quote. */
struct OFFLINEGAME_API FOGOwnedVitalityTransition
{
    const IOGWorldStore* Origin=nullptr;
    FOGCanonicalTransactionFrame Frame;
    int64 WorldTick=-1;
    FOGEntityId Entity;
    FOGStoredCombatVitality Prior;
    FOGLargeNumber ResolvedMaximumBefore;
    FOGContentId VersionBefore;
    bool bHasVitality=false;
};
class OFFLINEGAME_API FOGCombatVitalityService
{
public:
    explicit FOGCombatVitalityService(IOGWorldStore& InStore):Store(InStore) {}
    /** Read the entity's actual life marker before or after a first vitality
     * receipt. Missing is distinct from malformed; no HP is invented. */
    static bool TryReadCurrentLife(IOGWorldStore& Source,const FOGEntityId& Entity,
        bool& Found,FOGEntityId& Life,FString& Error);
    bool Read(const FOGEntityId& Entity,bool& Found,FOGStoredCombatVitality& Out,FString& Error) const;
    /** Same exact current-life receipt verification for read-only consumers.
     * Zero HP is not a declaration of physical or existential death. */
    static bool ReadStored(const IOGWorldStore& Database,const FOGEntityId& Entity,
        bool& Found,FOGStoredCombatVitality& Out,FString& Error);
    /** Out-of-encounter permanent mutations must not invalidate an admitted,
     * durable encounter snapshot. The admitted combat operation path is separate. */
    bool RequireOutsideCommittedEncounter(const FOGEntityId& Entity,FString& Error) const;
    /** Same retained reservation proof, with temporary ineligibility separated
     * from an unreadable or contradictory canonical record. */
    bool IsOutsideCommittedEncounter(const FOGEntityId& Entity,bool& Outside,FString& Error) const;
    /** Project exact stored HP, clamped down to the current resolved maximum. Never grants healing. */
    bool Project(FOGCombatUnitState& Unit,FString& Error) const;
    static bool TryResolveRestoredHealth(const FOGStoredCombatVitality& Saved,int32 RestoreHealthBps,
        FOGLargeNumber& Out,FString& Error);
    /** Seal the exact partial restoration of a retained maximum on the
     * paid object action, and verify it independently on a later retry. */
    bool CaptureRetainedHealthShare(const FOGEntityId& Recipient,int32 RestoreHealthBps,int64 Tick,
        const FOGLargeNumber& Before,const FOGLargeNumber& Maximum,const FOGLargeNumber& After,
        FJsonObject& Receipt,FString& Error) const;
    bool VerifyRetainedHealthShare(const FOGWorldEvent& Event,FString& Error) const;
    bool CommitConsumableRestoration(const FOGEntityId& Recipient,int32 RestoreHealthBps,
        const FOGWorldEvent& Receipt,FString& Error);
    /** Capture pre-change normal HP and exact current maximum inside the command transaction.
     * With no durable HP, this does not create an initial life or require an encounter source. */
    bool CaptureOwnedStatTransition(const FOGEntityId& Entity,const FOGEquipmentCatalog* Catalog,
        FOGOwnedVitalityTransition& Out,FString& Error,int64 WorldTick) const;
    /** Capture the actual physical wearer's vitality, not the item's owner or UI selection.
     * An unbound or retired historical item has no live wearer transition. */
    bool CaptureEquipmentStatTransition(const FOGEntityId& Item,const FOGEquipmentCatalog* Catalog,
        FOGOwnedVitalityTransition& Out,FString& Error,int64 WorldTick) const;
    /** Append the originating equipment/development event and any normal-HP
     * correction together. Caller owns transaction/rollback. No free healing. */
    bool AppendOwnedStatTransitionReceipt(const FOGOwnedVitalityTransition& Transition,
        const FOGEquipmentCatalog* Catalog,FOGWorldEvent& Receipt,FString& Error);
    /** Caller owns the action transaction and rolls back on failure. Requires its already appended receipt. */
    bool Commit(const FOGTurnBattleState& Before,const FOGTurnBattleState& After,
        const FOGEntityId& Ruler,const FOGWorldEvent& Receipt,FString& Error);
private:
    friend class FOGCharacterAdvancementService;
    bool CommitQualifiedRecovery(const FOGEntityId& Entity,const FOGLargeNumber& Amount,int32 MaximumHealthBps,
        bool bPermitResurrection,const FOGEntityId& Qualification,const FOGEntityId& ReceiptId,
        int64 Tick,FString& Error,FJsonObject& Outcome,const FOGEntityId& LiveBattle={},const FOGEntityId& LiveCombatReceipt={});
    bool ResolveOwnedMaximum(const FOGEntityId& Entity,const FOGEquipmentCatalog* Catalog,
        FOGContentId& Identity,FOGContentId& Version,FOGLargeNumber& Maximum,FString& Error,int64 WorldTick) const;
    IOGWorldStore& Store;
};
