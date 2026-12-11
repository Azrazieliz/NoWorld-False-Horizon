#pragma once

#include "Combat/OGTurnBattle.h"
#include "Combat/OGNativeCombatMechanism.h"
#include "Math/OGOwnerActionDeadline.h"

// Alter v1's published HP gates compare canonical nominal HP, not its formula projection.
inline bool CompareAlterNominalHp(const FOGLargeNumber& Hp,const FOGLargeNumber& MaxHp,int32 Bps,int32& Order)
{
    return Hp.GetSign()>=0 && MaxHp.GetSign()>0 &&
        FOGLargeNumber::TryCompareIntegerScaled(Hp,10000,MaxHp,Bps,Order);
}

inline bool AlterSelfPaymentAllowed(const FOGCombatUnitState& Source,const FOGLargeNumber& Remaining,bool bA1,bool bA2,bool bA3)
{
    int32 Order=0;
    if (bA3 && (!CompareAlterNominalHp(Source.CurrentHp,Source.Stats.MaxHp,1500,Order) || Order<=0))
        return false;
    // Vitality Offering gates the payer before the third-swing offering;
    // Sacrificial Blood Supply gates the remaining life after the cast cost.
    if (bA1 && (!CompareAlterNominalHp(Source.CurrentHp,Source.Stats.MaxHp,800,Order) || Order<=0))
        return false;
    if (bA2)
        return CompareAlterNominalHp(Remaining,Source.Stats.MaxHp,800,Order) && Order>0;
    // Martyr Communion's approved post-payment boundary is strictly >1 HP.
    return Remaining.HasValidExactEncoding() && FOGLargeNumber::Compare(Remaining,FOGLargeNumber::FromInt64(bA3?1:0))>0;
}

struct FLuminousFieldState
{
    FOGContentId OwnerFantasmId;
    int64 ActivatedOwnerAction = 0;
    FOGOwnerActionDeadline ExpiresBeforeOwnerAction = INDEX_NONE;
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
    FOGOwnerActionDeadline RevivalAfterglowExpiresOwnerAction = INDEX_NONE;
    FOGOwnerActionDeadline MercifulEdgeExpiresOwnerAction = INDEX_NONE;
    int64 LastNightExecutionChargeOwnerAction = INDEX_NONE;
    bool bDayAttunement = false;
    bool bAttunementActive = true; // Initial Night from approved Base v6.
    FOGOwnerActionDeadline AttunementExpiryAction = 2;
    FOGOwnerActionDeadline NextA2ReadyOwnerAction = 0;
    FOGOwnerActionDeadline NextA3ReadyOwnerAction = 0;
    int32 DiscountNextA2Reserve = 0;
    bool bNextScarletCadenceDelayReduction = false;
    int64 LastBleedReserveOwnerAction = INDEX_NONE;
    TSet<FOGEntityId> PendingFourMarkTargetBonus;
    TSet<FOGEntityId> EclipseClaimTargets;
    TMap<FOGEntityId,FOGOwnerActionDeadline> EclipseClaimExpiryOwnerAction;
    bool bAllyRevivalSpent = false;
    FOGEntityId PreparedCovenantTarget;
    FOGOwnerActionDeadline CovenantExpiryOwnerAction = -1;
    // Approved Day Ultimate 35 Reserve/30% ally self-continuity rescue:
    // a prepared reaction, NOT free post-succession active resurrection.
    FOGEntityId PreparedDayUltimateRevivalTarget;
    FOGOwnerActionDeadline DayUltimateRevivalExpiryOwnerAction = -1;
    int64 OwnerActions = 0;
    TMap<FOGEntityId,int32> HemalMarks;
    TMap<FOGEntityId,FOGOwnerActionDeadline> HemalMarkExpiryOwnerAction;
    TMap<FOGEntityId,int32> HemorrhageStacks;
    TMap<FOGEntityId,FOGOwnerActionDeadline> HemorrhageEndOwnerAction;
    TMap<FOGEntityId,FOGOwnerActionDeadline> BlessingExpiry;
    // 1=A3 Benediction/Covenant; 2=Day Ultimate; 2 owner turns.
    TMap<FOGEntityId,uint8> BlessingCategory;
    FOGOwnerActionDeadline DawnOathExpiry = 0;
    TMap<FOGEntityId,FOGOwnerActionDeadline> DawnOathByBeneficiary;
    FOGOwnerActionDeadline NextFantasmReadyOwnerAction = 0;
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
    FOGOwnerActionDeadline ExpiresAfterOwnerAction = INDEX_NONE;
};

struct FLuminousAlterBattleRuntime
{
    int32 RedTithe = 20;
    int32 UltimateChargePercent = 0;
    int64 OwnerActions = 0;
    int32 MartyrMomentum = 0;
    FOGOwnerActionDeadline MomentumExpiresOwnerAction = -1;
    FOGOwnerActionDeadline MartyrStanceExpires = -1;
    bool bMartyrNextFinisherPending = false;
    FOGOwnerActionDeadline DeathPriceExpiresOwnerAction = -1;
    FOGOwnerActionDeadline EucharistNextAvailableAction = 0;
    FOGOwnerActionDeadline CommunionNextAvailableAction = 0;
    bool bSelfRevived = false;
    // Eclipse Harrier P4 Pursuit: once per owner turn after a genuinely
    // defeated, source-owned bleeding target. Applies to next legal
    // native action-value scheduling, never generic death events.
    int64 LastPursuitOwnerAction = -1;
    bool bPursuitDelayPending = false;
    // P6 Witness Ledger: last three verified enemy effect ContentIds.
    TArray<FOGContentId> ObservedEnemyContentIds;
    TMap<FOGEntityId,int32> RuptureSeals;
    TMap<FOGEntityId,FOGOwnerActionDeadline> SealExpiryOwnerAction;
    TMap<FOGEntityId,int32> SeveringWounds;
    TMap<FOGEntityId,FOGOwnerActionDeadline> WoundExpiryOwnerAction;
};


/** Historical Base/Alter mechanics preserve their authored time boundaries.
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
    bool SerializeLegacyTail(FArchive& Archive,uint32 Required,int32 Version,FString& Error);
    virtual TUniquePtr<FOGNativeCombatExtensionState> Clone() const override
    { return TUniquePtr<FOGNativeCombatExtensionState>(new FOGLegacyLuminousCombatState(*this)); }
    virtual bool SerializeCheckpoint(FArchive& Archive,int32 Version,FString& Error) override;
    virtual bool Validate(const FOGTurnBattle& Battle,FString& Error) const override;
    static bool DecodeLegacyV2(FArchive& Archive,uint32 Required,FOGTurnBattle& Battle,FString& Error);
};
