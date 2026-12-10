#include "OGLegacyLuminousCombatState.h"
#include "OGCombatCheckpointFields.h"
#include "Combat/OGLuminousCanonicalAuthorityBinding.h"

namespace
{
constexpr uint32 BloodCallback=8,RevivalCallback=16,FieldCallback=32,ContestCallback=64;
constexpr uint32 LegacyCallbacks=BloodCallback|RevivalCallback|FieldCallback|ContestCallback;
}
uint32 FOGLegacyLuminousCombatState::CallbackRequirements() const
{
    uint32 Mask=0;
    if (LuminousBloodEligibility) Mask|=BloodCallback;
    if (LuminousRevivalEligibility) Mask|=RevivalCallback;
    if (LuminousFieldEligibility) Mask|=FieldCallback;
    if (LuminousRegisteredContestEvidence) Mask|=ContestCallback;
    return Mask;
}
bool FOGLegacyLuminousCombatState::HasDurableData() const
{
    return ExpectedCallbacks!=0 || AcceptedBleedFamilyId.IsValid() ||
        !LuminousFields.IsEmpty() || !LuminousBaseStates.IsEmpty() ||
        !LuminousAlterStates.IsEmpty() || !LuminousDawnBarriers.IsEmpty();
}
bool FOGLegacyLuminousCombatState::SerializeLegacyTail(FArchive& Archive,uint32 Required,FString& Error)
{
    FCheckpointFields F(Archive);
    F.Field(AcceptedBleedFamilyId);
    F.MapWith(LuminousFields,[&](auto& V)
    {
        F.Field(V.OwnerFantasmId); F.Field(V.ActivatedOwnerAction); F.Field(V.ExpiresBeforeOwnerAction);
        F.Field(V.BaseNocturneSuccessfulTargetCount); F.Set(V.NocturneConsumedTargets); F.Set(V.RekindledAllies);
        F.Field(V.bLastRoseUsed); F.Field(V.AlterBloodReversalSuccessCount); F.Set(V.AlterThornConsumedTargets);
        F.Field(V.bAlterMirrorDebtUsed); F.Set(V.AlterNegationRefundedCategories);
    });
    F.MapWith(LuminousBaseStates,[&](auto& V)
    {
        F.Field(V.ScarletReserve); F.Field(V.UltimateChargePercent); F.Field(V.bRevivalUsed);
        F.Field(V.RevivalAfterglowExpiresOwnerAction); F.Field(V.MercifulEdgeExpiresOwnerAction);
        F.Field(V.LastNightExecutionChargeOwnerAction); F.Field(V.bDayAttunement); F.Field(V.bAttunementActive);
        F.Field(V.AttunementExpiryAction); F.Field(V.NextA2ReadyOwnerAction); F.Field(V.NextA3ReadyOwnerAction);
        F.Field(V.DiscountNextA2Reserve); F.Field(V.bNextScarletCadenceDelayReduction); F.Field(V.LastBleedReserveOwnerAction);
        F.Set(V.PendingFourMarkTargetBonus); F.Set(V.EclipseClaimTargets); F.Map(V.EclipseClaimExpiryOwnerAction);
        F.Field(V.bAllyRevivalSpent); F.Field(V.PreparedCovenantTarget); F.Field(V.CovenantExpiryOwnerAction);
        F.Field(V.PreparedDayUltimateRevivalTarget); F.Field(V.DayUltimateRevivalExpiryOwnerAction); F.Field(V.OwnerActions);
        F.Map(V.HemalMarks); F.Map(V.HemalMarkExpiryOwnerAction); F.Map(V.HemorrhageStacks); F.Map(V.HemorrhageEndOwnerAction);
        F.Map(V.BlessingExpiry); F.Map(V.BlessingCategory); F.Field(V.DawnOathExpiry); F.Map(V.DawnOathByBeneficiary);
        F.Field(V.NextFantasmReadyOwnerAction); F.Array(V.ObservedEnemyContentIds);
    });
    F.MapWith(LuminousAlterStates,[&](auto& V)
    {
        F.Field(V.RedTithe); F.Field(V.UltimateChargePercent); F.Field(V.OwnerActions); F.Field(V.MartyrMomentum);
        F.Field(V.MomentumExpiresOwnerAction); F.Field(V.MartyrStanceExpires); F.Field(V.bMartyrNextFinisherPending);
        F.Field(V.DeathPriceExpiresOwnerAction); F.Field(V.EucharistNextAvailableAction); F.Field(V.CommunionNextAvailableAction);
        F.Field(V.bSelfRevived); F.Field(V.LastPursuitOwnerAction); F.Field(V.bPursuitDelayPending);
        F.Array(V.ObservedEnemyContentIds); F.Map(V.RuptureSeals); F.Map(V.SealExpiryOwnerAction);
        F.Map(V.SeveringWounds); F.Map(V.WoundExpiryOwnerAction);
    });
    F.ArrayWith(LuminousDawnBarriers,[&](auto& V)
    { F.Field(V.GrantingManifestation); F.Field(V.Beneficiary); F.Field(V.Remaining); F.Field(V.ExpiresAfterOwnerAction); });

    if (Archive.IsError())
    { Error=TEXT("Historical native mechanism state could not be decoded."); return false; }
    if (Archive.IsLoading())
    {
        ExpectedCallbacks=Required&LegacyCallbacks;
        ExpectedBleedFamily=AcceptedBleedFamilyId;
    }
    return true;
}
bool FOGLegacyLuminousCombatState::SerializeCheckpoint(FArchive& Archive,int32 Version,FString& Error)
{
    if (Version!=1) { Error=TEXT("Unsupported legacy mechanism state revision."); return false; }
    uint32 Required=Archive.IsSaving()?CallbackRequirements():0;
    Archive<<Required;
    if ((Required&~LegacyCallbacks)!=0) { Error=TEXT("Invalid mechanism callback requirements."); return false; }
    return SerializeLegacyTail(Archive,Required,Error);
}
bool FOGLegacyLuminousCombatState::Validate(const FOGTurnBattle& Battle,FString& Error) const
{
    if ((CallbackRequirements()&ExpectedCallbacks)!=ExpectedCallbacks ||
        (ExpectedBleedFamily.IsValid() && ExpectedBleedFamily!=AcceptedBleedFamilyId))
    { Error=TEXT("Restored native mechanism authority does not match the recorded callback contract."); return false; }
    auto HasUnit=[&](const FOGEntityId& Id)
    { return Battle.GetState().Units.ContainsByPredicate([&](const auto& Unit){return Unit.UnitEntityId==Id;}); };
    auto OwnsState=[&](const FOGEntityId& Id)
    {
        const auto* Unit=Battle.GetState().Units.FindByPredicate([&](const auto& U){return U.UnitEntityId==Id;});
        const auto* M=Unit?FOGNativeCombatMechanisms::Find(*Unit):nullptr;
        return M && M->AuthorityId==FOGLuminousCanonicalAuthorityBinding::AuthorityId();
    };
    for (const auto& Pair:LuminousFields) if (!OwnsState(Pair.Key))
    { Error=TEXT("Saved field owner is not an admitted mechanism participant."); return false; }
    for (const auto& Pair:LuminousBaseStates) if (!OwnsState(Pair.Key))
    { Error=TEXT("Saved Base state owner is not an admitted mechanism participant."); return false; }
    for (const auto& Pair:LuminousAlterStates) if (!OwnsState(Pair.Key))
    { Error=TEXT("Saved Alter state owner is not an admitted mechanism participant."); return false; }
    for (const auto& Barrier:LuminousDawnBarriers)
        if (!OwnsState(Barrier.GrantingManifestation) || !HasUnit(Barrier.Beneficiary) ||
            !Barrier.Remaining.HasValidExactEncoding() || Barrier.Remaining.GetSign()<0)
        { Error=TEXT("Saved mechanism barrier references a missing participant or invalid exact amount."); return false; }
    return true;
}
bool FOGLegacyLuminousCombatState::DecodeLegacyV2(FArchive& Archive,uint32 Required,FOGTurnBattle& Battle,FString& Error)
{
    FOGLegacyLuminousCombatState Decoded;
    if (!Decoded.SerializeLegacyTail(Archive,Required,Error)) return false;
    const auto Id=FOGLuminousCanonicalAuthorityBinding::AuthorityId();
    const auto Active=FOGNativeCombatMechanisms::ActiveAuthorities(Battle.GetState().Units);
    const bool Admitted=Active.ContainsByPredicate([&](const auto* A){return A->Id==Id;});
    if (!Admitted && !Decoded.HasDurableData()) return true; // generic v2 image, empty historical tail
    auto* Slot=Battle.EnsureMechanismState(Id,Error);
    if (!Slot) return false;
    *static_cast<FOGLegacyLuminousCombatState*>(Slot)=MoveTemp(Decoded);
    return true;
}
FOGLegacyLuminousCombatState& FOGTurnBattle::LegacyLuminousState()
{
    auto* Value=FindMechanismState(FOGLuminousCanonicalAuthorityBinding::AuthorityId());
    checkf(Value,TEXT("Legacy native execution requires its admitted encounter state."));
    return *static_cast<FOGLegacyLuminousCombatState*>(Value);
}
const FOGLegacyLuminousCombatState& FOGTurnBattle::LegacyLuminousState() const
{
    static const FOGLegacyLuminousCombatState Empty;
    const auto* Value=FindMechanismState(FOGLuminousCanonicalAuthorityBinding::AuthorityId());
    return Value?*static_cast<const FOGLegacyLuminousCombatState*>(Value):Empty;
}

void FOGTurnBattle::BindLuminousAuthoritativeStatusGates(FOGLuminousNativeBloodEligibility InBlood,
    FOGLuminousNativeRevivalEligibility InRevival,FOGContentId InAcceptedBleedFamilyId)
{
    if (!FindMechanismState(FOGLuminousCanonicalAuthorityBinding::AuthorityId())) return;
    auto& Runtime=LegacyLuminousState();
    Runtime.LuminousBloodEligibility=MoveTemp(InBlood);
    Runtime.LuminousRevivalEligibility=MoveTemp(InRevival);
    Runtime.AcceptedBleedFamilyId=MoveTemp(InAcceptedBleedFamilyId);
}
void FOGTurnBattle::BindApprovedLuminousFieldEligibility(FOGLuminousAcceptedFieldEligibility InGate)
{
    if (FindMechanismState(FOGLuminousCanonicalAuthorityBinding::AuthorityId()))
        LegacyLuminousState().LuminousFieldEligibility=MoveTemp(InGate);
}
void FOGTurnBattle::BindLuminousRegisteredContestEvidence(FOGLuminousRegisteredContestEvidence InValidator)
{
    if (FindMechanismState(FOGLuminousCanonicalAuthorityBinding::AuthorityId()))
        LegacyLuminousState().LuminousRegisteredContestEvidence=MoveTemp(InValidator);
}

bool FOGTurnBattle::IsLuminousBloodStatusEligible(
    const FOGEntityId& AttackerId,
    const FOGEntityId& TargetId,
    const FOGContentId& StatusFamily) const
{
    // Bleed family ID must be provided from installed Registry; a
    // hand-made draft token is not permission to create blood statuses.
    if(!LegacyLuminousState().LuminousBloodEligibility || !LegacyLuminousState().AcceptedBleedFamilyId.IsValid() ||
       StatusFamily!=LegacyLuminousState().AcceptedBleedFamilyId)return false;
    const FOGCombatUnitState* Attacker=FindUnit(AttackerId);
    const FOGCombatUnitState* Target=FindUnit(TargetId);
    return Attacker && Target &&
        LegacyLuminousState().LuminousBloodEligibility(*Attacker,*Target,StatusFamily);
}
bool FOGTurnBattle::IsLuminousRevivalEligible(
    const FOGEntityId& RestoringId,
    const FOGEntityId& TargetId,
    bool bAlly) const
{
    if(!LegacyLuminousState().LuminousRevivalEligibility)return false;
    const FOGCombatUnitState* Restoring=FindUnit(RestoringId);
    const FOGCombatUnitState* Target=FindUnit(TargetId);
    return Restoring && Target &&
        LegacyLuminousState().LuminousRevivalEligibility(*Restoring,*Target,bAlly);
}
