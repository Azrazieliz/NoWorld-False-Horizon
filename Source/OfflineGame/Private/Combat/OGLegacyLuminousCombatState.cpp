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
bool FOGLegacyLuminousCombatState::SerializeLegacyTail(FArchive& Archive,uint32 Required,int32 Version,FString& Error)
{
    FCheckpointFields F(Archive);
    // Revision 1 (including the historical v2 envelope) used signed int32
    // counters and deadlines. Revision 2 retains field order, widens
    // counters and preserves all deadline comparisons beyond INT64_MAX.
    auto Clock=[&](int64& Value)
    {
        if (Version==1)
        {
            if (Archive.IsSaving() && (Value<-1 || Value>MAX_int32))
            { Archive.SetError(); return; }
            int32 Old=Archive.IsSaving()?static_cast<int32>(Value):0;
            F.Field(Old);
            if (Archive.IsLoading()) Value=Old;
        }
        else F.Field(Value);
        if (Value<-1) Archive.SetError();
    };
    auto Deadline=[&](FOGOwnerActionDeadline& Value)
    {
        if (Version==1)
        {
            std::int32_t OldValue=0;
            if (Archive.IsSaving() && !Value.TryLegacyValue(OldValue))
            { Archive.SetError(); return; }
            int32 Old=static_cast<int32>(OldValue);
            F.Field(Old);
            if (Archive.IsLoading()) Value=FOGOwnerActionDeadline(Old);
        }
        else
        {
            uint64 Encoded=Archive.IsSaving()?static_cast<uint64>(Value.Encoded()):0;
            F.Field(Encoded);
            if (Archive.IsLoading() && !Value.RestoreEncoded(Encoded)) Archive.SetError();
        }
        if (!Value.IsValid()) Archive.SetError();
    };
    auto DeadlineMap=[&](auto& Values)
    { F.MapWith(Values,[&](FOGOwnerActionDeadline& Value){Deadline(Value);}); };
    F.Field(AcceptedBleedFamilyId);
    F.MapWith(LuminousFields,[&](auto& V)
    {
        F.Field(V.OwnerFantasmId); Clock(V.ActivatedOwnerAction); Deadline(V.ExpiresBeforeOwnerAction);
        F.Field(V.BaseNocturneSuccessfulTargetCount); F.Set(V.NocturneConsumedTargets); F.Set(V.RekindledAllies);
        F.Field(V.bLastRoseUsed); F.Field(V.AlterBloodReversalSuccessCount); F.Set(V.AlterThornConsumedTargets);
        F.Field(V.bAlterMirrorDebtUsed); F.Set(V.AlterNegationRefundedCategories);
    });
    F.MapWith(LuminousBaseStates,[&](auto& V)
    {
        F.Field(V.ScarletReserve); F.Field(V.UltimateChargePercent); F.Field(V.bRevivalUsed);
        Deadline(V.RevivalAfterglowExpiresOwnerAction); Deadline(V.MercifulEdgeExpiresOwnerAction);
        Clock(V.LastNightExecutionChargeOwnerAction); F.Field(V.bDayAttunement); F.Field(V.bAttunementActive);
        Deadline(V.AttunementExpiryAction); Deadline(V.NextA2ReadyOwnerAction); Deadline(V.NextA3ReadyOwnerAction);
        F.Field(V.DiscountNextA2Reserve); F.Field(V.bNextScarletCadenceDelayReduction); Clock(V.LastBleedReserveOwnerAction);
        F.Set(V.PendingFourMarkTargetBonus); F.Set(V.EclipseClaimTargets); DeadlineMap(V.EclipseClaimExpiryOwnerAction);
        F.Field(V.bAllyRevivalSpent); F.Field(V.PreparedCovenantTarget); Deadline(V.CovenantExpiryOwnerAction);
        F.Field(V.PreparedDayUltimateRevivalTarget); Deadline(V.DayUltimateRevivalExpiryOwnerAction); Clock(V.OwnerActions);
        F.Map(V.HemalMarks); DeadlineMap(V.HemalMarkExpiryOwnerAction); F.Map(V.HemorrhageStacks); DeadlineMap(V.HemorrhageEndOwnerAction);
        DeadlineMap(V.BlessingExpiry); F.Map(V.BlessingCategory); Deadline(V.DawnOathExpiry); DeadlineMap(V.DawnOathByBeneficiary);
        Deadline(V.NextFantasmReadyOwnerAction); F.Array(V.ObservedEnemyContentIds);
    });
    F.MapWith(LuminousAlterStates,[&](auto& V)
    {
        F.Field(V.RedTithe); F.Field(V.UltimateChargePercent); Clock(V.OwnerActions); F.Field(V.MartyrMomentum);
        Deadline(V.MomentumExpiresOwnerAction); Deadline(V.MartyrStanceExpires); F.Field(V.bMartyrNextFinisherPending);
        Deadline(V.DeathPriceExpiresOwnerAction); Deadline(V.EucharistNextAvailableAction); Deadline(V.CommunionNextAvailableAction);
        F.Field(V.bSelfRevived); Clock(V.LastPursuitOwnerAction); F.Field(V.bPursuitDelayPending);
        F.Array(V.ObservedEnemyContentIds); F.Map(V.RuptureSeals); DeadlineMap(V.SealExpiryOwnerAction);
        F.Map(V.SeveringWounds); DeadlineMap(V.WoundExpiryOwnerAction);
    });
    F.ArrayWith(LuminousDawnBarriers,[&](auto& V)
    { F.Field(V.GrantingManifestation); F.Field(V.Beneficiary); F.Field(V.Remaining); Deadline(V.ExpiresAfterOwnerAction); });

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
    if (Version!=1 && Version!=2) { Error=TEXT("Unsupported legacy mechanism state revision."); return false; }
    uint32 Required=Archive.IsSaving()?CallbackRequirements():0;
    Archive<<Required;
    if ((Required&~LegacyCallbacks)!=0) { Error=TEXT("Invalid mechanism callback requirements."); return false; }
    return SerializeLegacyTail(Archive,Required,Version,Error);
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
    auto ValidDeadlines=[](const auto& Values)
    {
        for (const auto& Pair:Values) if (!Pair.Value.IsValid()) return false;
        return true;
    };
    for (const auto& Pair:LuminousFields)
        if (!OwnsState(Pair.Key) || Pair.Value.ActivatedOwnerAction<0 ||
            !Pair.Value.ExpiresBeforeOwnerAction.IsValid() ||
            Pair.Value.ExpiresBeforeOwnerAction<Pair.Value.ActivatedOwnerAction)
        { Error=TEXT("Saved field owner or exact action interval is invalid."); return false; }
    for (const auto& Pair:LuminousBaseStates)
    {
        const auto& V=Pair.Value;
        if (!OwnsState(Pair.Key) || V.OwnerActions<0 ||
            V.LastNightExecutionChargeOwnerAction<-1 || V.LastBleedReserveOwnerAction<-1 ||
            !V.RevivalAfterglowExpiresOwnerAction.IsValid() || !V.MercifulEdgeExpiresOwnerAction.IsValid() ||
            !V.AttunementExpiryAction.IsValid() || !V.NextA2ReadyOwnerAction.IsValid() ||
            !V.NextA3ReadyOwnerAction.IsValid() || !V.CovenantExpiryOwnerAction.IsValid() ||
            !V.DayUltimateRevivalExpiryOwnerAction.IsValid() || !V.DawnOathExpiry.IsValid() ||
            !V.NextFantasmReadyOwnerAction.IsValid() || !ValidDeadlines(V.EclipseClaimExpiryOwnerAction) ||
            !ValidDeadlines(V.HemalMarkExpiryOwnerAction) || !ValidDeadlines(V.HemorrhageEndOwnerAction) ||
            !ValidDeadlines(V.BlessingExpiry) || !ValidDeadlines(V.DawnOathByBeneficiary))
        { Error=TEXT("Saved Base owner or exact action clock is invalid."); return false; }
    }
    for (const auto& Pair:LuminousAlterStates)
    {
        const auto& V=Pair.Value;
        if (!OwnsState(Pair.Key) || V.OwnerActions<0 || V.LastPursuitOwnerAction<-1 ||
            V.MartyrMomentum<0 || V.MartyrMomentum>3 ||
            !V.MomentumExpiresOwnerAction.IsValid() || !V.MartyrStanceExpires.IsValid() ||
            !V.DeathPriceExpiresOwnerAction.IsValid() || !V.EucharistNextAvailableAction.IsValid() ||
            !V.CommunionNextAvailableAction.IsValid() || !ValidDeadlines(V.SealExpiryOwnerAction) ||
            !ValidDeadlines(V.WoundExpiryOwnerAction))
        { Error=TEXT("Saved Alter owner or exact action clock is invalid."); return false; }
    }
    for (const auto& Barrier:LuminousDawnBarriers)
        if (!OwnsState(Barrier.GrantingManifestation) || !HasUnit(Barrier.Beneficiary) ||
            !Barrier.Remaining.HasValidExactEncoding() || Barrier.Remaining.GetSign()<0 ||
            !Barrier.ExpiresAfterOwnerAction.IsValid())
        { Error=TEXT("Saved mechanism barrier references a missing participant or invalid exact amount."); return false; }
    return true;
}
bool FOGLegacyLuminousCombatState::DecodeLegacyV2(FArchive& Archive,uint32 Required,FOGTurnBattle& Battle,FString& Error)
{
    FOGLegacyLuminousCombatState Decoded;
    if (!Decoded.SerializeLegacyTail(Archive,Required,1,Error)) return false;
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
