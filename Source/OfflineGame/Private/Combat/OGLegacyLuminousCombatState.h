#pragma once

#include "Combat/OGTurnBattle.h"
#include "Combat/OGNativeCombatMechanism.h"

struct FLuminousFieldState
{
    FOGContentId OwnerFantasmId;
    int32 ActivatedOwnerAction = 0;
    int32 ExpiresBeforeOwnerAction = INDEX_NONE;
    int32 BaseNocturneSuccessfulTargetCount = 0;
    TSet<FOGEntityId> NocturneConsumedTargets;
    TSet<FOGEntityId> RekindledAllies;
    bool bLastRoseUsed = false;
    int32 AlterBloodReversalSuccessCount = 0;
    TSet<FOGEntityId> AlterThornConsumedTargets;
    bool bAlterMirrorDebtUsed = false;
    TSet<uint8> AlterNegationRefundedCategories;
};

struct FLuminousBaseBattleRuntime
{
    int32 ScarletReserve = 35;
    int32 UltimateChargePercent = 0;
    bool bRevivalUsed = false;
    int32 RevivalAfterglowExpiresOwnerAction = INDEX_NONE;
    int32 MercifulEdgeExpiresOwnerAction = INDEX_NONE;
    int32 LastNightExecutionChargeOwnerAction = INDEX_NONE;
    bool bDayAttunement = false;
    bool bAttunementActive = true; // Initial Night from approved Base v6.
    int32 AttunementExpiryAction = 2;
    int32 NextA2ReadyOwnerAction = 0;
    int32 NextA3ReadyOwnerAction = 0;
    int32 DiscountNextA2Reserve = 0;
    bool bNextScarletCadenceDelayReduction = false;
    int32 LastBleedReserveOwnerAction = INDEX_NONE;
    TSet<FOGEntityId> PendingFourMarkTargetBonus;
    TSet<FOGEntityId> EclipseClaimTargets;
    TMap<FOGEntityId,int32> EclipseClaimExpiryOwnerAction;
    bool bAllyRevivalSpent = false;
    FOGEntityId PreparedCovenantTarget;
    int32 CovenantExpiryOwnerAction = -1;
    // Approved Day Ultimate 35 Reserve/30% ally self-continuity rescue:
    // a prepared reaction, NOT free post-succession active resurrection.
    FOGEntityId PreparedDayUltimateRevivalTarget;
    int32 DayUltimateRevivalExpiryOwnerAction = -1;
    int32 OwnerActions = 0;
    TMap<FOGEntityId,int32> HemalMarks;
    TMap<FOGEntityId,int32> HemalMarkExpiryOwnerAction;
    TMap<FOGEntityId,int32> HemorrhageStacks;
    TMap<FOGEntityId,int32> HemorrhageEndOwnerAction;
    TMap<FOGEntityId,int32> BlessingExpiry;
    // 1=A3 Benediction/Covenant; 2=Day Ultimate; 2 owner turns.
    TMap<FOGEntityId,uint8> BlessingCategory;
    int32 DawnOathExpiry = 0;
    TMap<FOGEntityId,int32> DawnOathByBeneficiary;
    int32 NextFantasmReadyOwnerAction = 0;
    // P6 Twilight Lawkeeper: source ContentIds from actually resolved
    // enemy actions targeted at this living Manifestation. Observing
    // is NOT acquiring permission to copy or automatically negate.
    TArray<FOGContentId> ObservedEnemyContentIds;
};


struct FLuminousDawnBarrier
{
    FOGEntityId GrantingManifestation;
    FOGEntityId Beneficiary;
    FOGLargeNumber Remaining;
    int32 ExpiresAfterOwnerAction = INDEX_NONE;
};

struct FLuminousAlterBattleRuntime
{
    int32 RedTithe = 20;
    int32 UltimateChargePercent = 0;
    int32 OwnerActions = 0;
    int32 MartyrMomentum = 0;
    int32 MomentumExpiresOwnerAction = -1;
    int32 MartyrStanceExpires = -1;
    bool bMartyrNextFinisherPending = false;
    int32 DeathPriceExpiresOwnerAction = -1;
    int32 EucharistNextAvailableAction = 0;
    int32 CommunionNextAvailableAction = 0;
    bool bSelfRevived = false;
    // Eclipse Harrier P4 Pursuit: once per owner turn after a genuinely
    // defeated, source-owned bleeding target. Applies to next legal
    // native action-value scheduling, never generic death events.
    int32 LastPursuitOwnerAction = -1;
    bool bPursuitDelayPending = false;
    // P6 Witness Ledger: last three verified enemy effect ContentIds.
    TArray<FOGContentId> ObservedEnemyContentIds;
    TMap<FOGEntityId,int32> RuptureSeals;
    TMap<FOGEntityId,int32> SealExpiryOwnerAction;
    TMap<FOGEntityId,int32> SeveringWounds;
    TMap<FOGEntityId,int32> WoundExpiryOwnerAction;
};


/** Historical Base/Alter mechanics retain their exact state representation.
 * This state is allocated only for encounters admitting the registered family,
 * cloned for combat transactions, and independently versioned in checkpoints. */
struct FOGLegacyLuminousCombatState final : FOGNativeCombatExtensionState
{
    TMap<FOGEntityId,FLuminousFieldState> LuminousFields;
    TMap<FOGEntityId,FLuminousBaseBattleRuntime> LuminousBaseStates;
    TMap<FOGEntityId,FLuminousAlterBattleRuntime> LuminousAlterStates;
    TArray<FLuminousDawnBarrier> LuminousDawnBarriers;
    FOGLuminousAcceptedFieldEligibility LuminousFieldEligibility;
    FOGLuminousRegisteredContestEvidence LuminousRegisteredContestEvidence;
    FOGLuminousNativeBloodEligibility LuminousBloodEligibility;
    FOGLuminousNativeRevivalEligibility LuminousRevivalEligibility;
    FOGContentId AcceptedBleedFamilyId;

    uint32 ExpectedCallbacks=0;
    FOGContentId ExpectedBleedFamily;
    uint32 CallbackRequirements() const;
    bool HasDurableData() const;
    bool SerializeLegacyTail(FArchive& Archive,uint32 Required,FString& Error);
    virtual TUniquePtr<FOGNativeCombatExtensionState> Clone() const override
    { return TUniquePtr<FOGNativeCombatExtensionState>(new FOGLegacyLuminousCombatState(*this)); }
    virtual bool SerializeCheckpoint(FArchive& Archive,int32 Version,FString& Error) override;
    virtual bool Validate(const FOGTurnBattle& Battle,FString& Error) const override;
    static bool DecodeLegacyV2(FArchive& Archive,uint32 Required,FOGTurnBattle& Battle,FString& Error);
};
