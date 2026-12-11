#include "OGLegacyLuminousCombatState.h"
#include "Combat/OGApprovedLuminousSourceKit.h"
#include "Combat/OGLuminousAlterV1Projection.h"
#include "Combat/OGNativeCombatMechanism.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonReader.h"

bool FOGTurnBattle::ReadLuminousResourceProjection(const FOGEntityId& UnitId,
    int32& Resource,int32& Charge,int64& OwnerActions) const
{
    Resource=Charge=0; OwnerActions=0;
    const auto* Unit=FindUnit(UnitId);
    if (!Unit || Unit->IdentityId!=FOGContentId(TEXT("character:luminous_valentine.identity"))) return false;
    if (Unit->SkillSet.ActiveSkills.Contains(FOGContentId(TEXT("combat:luminous_valentine.base.skill.scarlet_cadence"))))
    {
        const FLuminousBaseBattleRuntime Default;
        const auto* Stored=LegacyLuminousState().LuminousBaseStates.Find(UnitId);
        const auto& Runtime=Stored?*Stored:Default;
        Resource=Runtime.ScarletReserve; Charge=Runtime.UltimateChargePercent; OwnerActions=Runtime.OwnerActions; return true;
    }
    if (Unit->SkillSet.ActiveSkills.Contains(FOGContentId(TEXT("combat:luminous_valentine.alter.active_1"))))
    {
        const FLuminousAlterBattleRuntime Default;
        const auto* Stored=LegacyLuminousState().LuminousAlterStates.Find(UnitId);
        const auto& Runtime=Stored?*Stored:Default;
        Resource=Runtime.RedTithe; Charge=Runtime.UltimateChargePercent; OwnerActions=Runtime.OwnerActions; return true;
    }
    return false;
}


void FOGTurnBattle::ApplyLuminousBeforeSchedule(const FOGResolvedCombatAction& Action,
    FOGCombatUnitState& Source,int64& AuthoredDelay)
{
    // Base v6 Queen of Nightfall P3 is an 8% owner Speed bonus while
    // the owner's Night attunement is active. Apply it to the actual
    // next-action timeline, never merely to a temporary damage stat.
    if(const FLuminousBaseBattleRuntime* S=
           LegacyLuminousState().LuminousBaseStates.Find(Source.UnitEntityId))
        if(S->bAttunementActive && !S->bDayAttunement)
            AuthoredDelay=FMath::Max<int64>(1,(AuthoredDelay/10800)*10000+(AuthoredDelay%10800)*10000/10800);
    // Alter v1 Martyr Crown supplies +12% SPD on the actual owner clock.
    // The prospective A3 deadline is published only on successful cast:
    // failed admission/execution discards this same detached candidate.
    if (Source.SkillSet.ActiveSkills.Contains(FOGContentId(TEXT("combat:luminous_valentine.alter.active_1"))))
    {
        const auto* Alter=LegacyLuminousState().LuminousAlterStates.Find(Source.UnitEntityId);
        const bool bCastingCrown=Action.SkillId==FOGContentId(TEXT("combat:luminous_valentine.alter.active_3"));
        const bool bActiveCrown=Alter && Alter->OwnerActions>=0 && Alter->OwnerActions<MAX_int64 &&
            Alter->OwnerActions+1<=Alter->MartyrStanceExpires;
        if (bCastingCrown || bActiveCrown)
            AuthoredDelay=FMath::Max<int64>(1,(AuthoredDelay/11200)*10000+(AuthoredDelay%11200)*10000/11200);
    }
    if(Action.SkillId==FOGContentId(
            TEXT("combat:luminous_valentine.base.skill.scarlet_cadence")))
        if(FLuminousBaseBattleRuntime* S=
               LegacyLuminousState().LuminousBaseStates.Find(Source.UnitEntityId))
            if(S->bNextScarletCadenceDelayReduction)
            {
                AuthoredDelay=FMath::Max<int64>(1,
                    (AuthoredDelay/10000)*9000+(AuthoredDelay%10000)*9000/10000);
                S->bNextScarletCadenceDelayReduction=false;
            }
}

void FOGTurnBattle::ApplyLuminousAfterOwnerAction(const FOGResolvedCombatAction& Action,FOGCombatUnitState& Source)
{
    // Alter v1 Eclipse Harrier P4: apply only after verified final HP damage
    // by Alter to an actively source-bleeding enemy, once per owner action.
    // The executor runs after timeline scheduling: adjust the real recorded
    // NextActionValue here (never a cosmetic Cobalt speed variable).
        if(FLuminousAlterBattleRuntime* Alter=
               LegacyLuminousState().LuminousAlterStates.Find(Source.UnitEntityId))
            if(Alter->bPursuitDelayPending)
            {
                const int64 Remaining=FMath::Max<int64>(
                    1,Source.NextActionValue-State.CurrentActionValue);
                Source.NextActionValue=State.CurrentActionValue+
                    FMath::Max<int64>(1,(Remaining/10000)*9200+(Remaining%10000)*9200/10000);
                Alter->bPursuitDelayPending=false;
            }
}

void FOGTurnBattle::ObserveLuminousAction(const FOGResolvedCombatAction& Action,
    const FOGCombatUnitState& Source,const FOGCombatUnitState& Observer)
{
    // P6 observed-technique ledger: only actually resolved, enemy-owned,
    // explicitly targeting actions. Never infer invisible casts from a
    // globally enumerated skill library or observe on a rejected action.
    // An observed ContentId confers neither copying permission nor victory.
    const FOGEntityId BeneficiaryId=Observer.UnitEntityId;
    TArray<FOGContentId>* Witnessed=nullptr;
    int32 Capacity=0;
    if(Observer.SkillSet.ActiveSkills.Contains(FOGContentId(
        TEXT("combat:luminous_valentine.base.skill.scarlet_cadence"))))
    {
        Witnessed=&LegacyLuminousState().LuminousBaseStates.FindOrAdd(
            BeneficiaryId).ObservedEnemyContentIds;
        Capacity=16; // Observation capacity != copied-technique limit 1.
    }
    else if(Observer.SkillSet.ActiveSkills.Contains(FOGContentId(
        TEXT("combat:luminous_valentine.alter.active_1"))))
    {
        Witnessed=&LegacyLuminousState().LuminousAlterStates.FindOrAdd(
            BeneficiaryId).ObservedEnemyContentIds;
        Capacity=3;
    }
    if(Witnessed && !Witnessed->Contains(Action.SkillId))
    {
        Witnessed->Add(Action.SkillId);
        if(Witnessed->Num()>Capacity)
            Witnessed->RemoveAt(0,Witnessed->Num()-Capacity);
    }

}

bool FOGTurnBattle::ApplyLuminousDamageModifiers(const FOGEntityId& TargetUnitId,FOGLargeNumber& Amount,FOGLargeNumber& Absorbed,FString& Error)
{
    // Dawn Sanctification P5 is a specific, source-owned 40% overheal
    // barrier capped at 8% target MaxHP, NOT a generic shield added to all
    // actors. Consume only live, unexpired layers; sorted per source GUID for
    // deterministic replay when two distinct Base Manifestations buff one ally.
    int32 DawnAtk=0,DawnSpeed=0,DawnHealing=0,DawnReduction=0;
    GetApprovedDawnBlessingBps(TargetUnitId,
        DawnAtk,DawnSpeed,DawnHealing,DawnReduction);
    // Day Ultimate typed 14% mitigation acts before Dawn barriers.
    if (DawnReduction>0) Amount=FOGLargeNumber::ScaleByBasisPoints(Amount,10000-DawnReduction);
    Absorbed=FOGLargeNumber();
    TArray<int32> BarrierIndices;
    for(int32 I=0;I<LegacyLuminousState().LuminousDawnBarriers.Num();++I)
        if(LegacyLuminousState().LuminousDawnBarriers[I].Beneficiary==TargetUnitId)
            BarrierIndices.Add(I);
    BarrierIndices.Sort([this](int32 A,int32 B)
    {
        return LegacyLuminousState().LuminousDawnBarriers[A].GrantingManifestation.ToString() <
               LegacyLuminousState().LuminousDawnBarriers[B].GrantingManifestation.ToString();
    });
    for(const int32 I:BarrierIndices)
    {
        FLuminousDawnBarrier& Barrier=LegacyLuminousState().LuminousDawnBarriers[I];
        const FLuminousBaseBattleRuntime* OwnerState=
            LegacyLuminousState().LuminousBaseStates.Find(Barrier.GrantingManifestation);
        if(!OwnerState || OwnerState->OwnerActions>Barrier.ExpiresAfterOwnerAction ||
           FOGLargeNumber::Compare(Barrier.Remaining,FOGLargeNumber())<=0 ||
           Amount.IsZero())
            continue;
        const FOGLargeNumber Used=
            FOGLargeNumber::Compare(Amount,Barrier.Remaining)<0
                ?Amount:Barrier.Remaining;
        FOGLargeNumber After,AmountAfter,Total;
        if (!FOGLargeNumber::TrySubtract(Barrier.Remaining,Used,After) ||
            !FOGLargeNumber::TrySubtract(Amount,Used,AmountAfter) ||
            !FOGLargeNumber::TryAccumulate(Absorbed,Used,Total))
        { Error=TEXT("Exact Dawn barrier consumption cannot be represented."); return false; }
        Barrier.Remaining=MoveTemp(After); Amount=MoveTemp(AmountAfter); Absorbed=MoveTemp(Total);
    }
    return true;
}

void FOGTurnBattle::ApplyLuminousHealingModifiers(const FOGEntityId& TargetUnitId,FOGLargeNumber& Amount) const
{
    int32 Atk=0,Speed=0,Healing=0,Reduction=0;
    GetApprovedDawnBlessingBps(TargetUnitId,Atk,Speed,Healing,Reduction);
    if (Healing>0) Amount=FOGLargeNumber::ScaleByBasisPoints(Amount,10000+Healing);
}

void FOGTurnBattle::ApplyLuminousOffensiveModifiers(const FOGEntityId& Source,FOGCombatStats& Stats) const
{
    int32 Attack=0,Speed=0,Healing=0,Reduction=0;
    GetApprovedDawnBlessingBps(Source,Attack,Speed,Healing,Reduction);
    if (Attack>0) Stats.Attack=FOGLargeNumber::ScaleByBasisPoints(Stats.Attack,10000+Attack);
}

void FOGTurnBattle::ResolveLuminousDefeat(const FOGEntityId& Target)
{
    // Overdraw is tied to actual defeat even when a lawful revival later
    // returns this body. Don't clear unrelated owner resources or buffs.
    if (auto* Alter=LegacyLuminousState().LuminousAlterStates.Find(Target))
    {
        Alter->MartyrStanceExpires=INDEX_NONE;
        Alter->bMartyrNextFinisherPending=false;
    }
    TryResolveApprovedLuminousBaseRevival(Target);
    TryResolveApprovedLuminousAllyCovenant(Target);
    TryResolveApprovedLuminousAlterRevival(Target);
}

bool FOGTurnBattle::ExpandLuminousFieldTargets(const FOGResolvedCombatAction& Original,
    FOGResolvedCombatAction& Expanded,bool& bOutArea,FString& OutError) const
{
    const auto* Source=FindUnit(Original.SourceUnitId);
    if (!Source || !Source->CanAct()) return true;
    const auto& Skills=Source->SkillSet;
    const bool bBase=Skills.ActiveSkills.Contains(
        FOGContentId(TEXT("combat:luminous_valentine.base.skill.scarlet_cadence")));
    const bool bAlter=Skills.ActiveSkills.Contains(
        FOGContentId(TEXT("combat:luminous_valentine.alter.active_1")));
    if (bBase==bAlter) return true;
    FOGResolvedSkillSet Approved;
    if (bBase)
    {
        FOGApprovedLuminousSourceKitView Kit;
        if (!FOGApprovedLuminousSourceKit::LoadBaseV6(Kit,OutError)) return false;
        Approved=Kit.CoreSkills;
    }
    else
    {
        FOGLuminousAlterV1Projection Kit;
        if (!FOGLuminousAlterV1Projection::LoadApprovedV1(Kit,OutError)) return false;
        Approved=Kit.Skills;
    }
    if (!FOGNativeCombatMechanisms::ContainsKit(Skills,Approved)) return true;
    const bool bA2=Original.SkillId==Approved.ActiveSkills[1];
    const bool bA3=Original.SkillId==Approved.ActiveSkills[2];
    const bool bUlt=Original.SkillId==Approved.UltimateSkill;
    if (!bA2 && !bA3 && !bUlt) return true;

    FString Branch,Mode;
    if (bUlt || (bBase && bA3))
    {
        TSharedPtr<FJsonObject> Context;
        if (!FJsonSerializer::Deserialize(
                TJsonReaderFactory<>::Create(Original.ResolutionJson),
                Context) || !Context.IsValid())
            return true; // Canonical preflight rejects invalid branch context.
        Context->TryGetStringField(TEXT("branch"),Branch);
        Context->TryGetStringField(TEXT("mode"),Mode);
    }
    // All-in-field applies to authentic AoE branches, never to:
    // Base A3 covenant, Base Day revival preparation, Alter self A3,
    // or Alter Harvest's single-target execution.
    const bool bAllies=bBase &&
        ((bA3 && Mode!=TEXT("covenant")) ||
         (bUlt && Branch==TEXT("day") && Mode!=TEXT("revival_prepare")));
    const bool bEnemies=bA2 ||
        (bBase && bUlt && Branch==TEXT("night")) ||
        (bAlter && bUlt && Branch==TEXT("ruin"));
    if (!bAllies && !bEnemies) return true;
    bOutArea=true;

    // If a primary is supplied, retain its intrinsic primary/bonus damage
    // role, but NEVER discard the remaining active opponents or allies.
    const FOGEntityId Primary=Original.TargetUnitIds.IsEmpty()
        ?FOGEntityId():Original.TargetUnitIds[0];
    TArray<FOGEntityId> All;
    All.Reserve(State.Units.Num());
    for (const FOGCombatUnitState& Target:State.Units)
    {
        if (!Target.IsLivingFieldTarget()) continue; // Reserve/off-field excluded; inability to act is not immunity.
        if (bAllies != (Target.TeamIndex==Source->TeamIndex)) continue;
        All.Add(Target.UnitEntityId);
    }
    if (All.IsEmpty())
    {
        OutError=TEXT("No eligible active field participants for this area skill.");
        return false;
    }
    if (All.Contains(Primary))
    {
        All.Remove(Primary);
        All.Insert(Primary,0);
    }
    Expanded.TargetUnitIds=MoveTemp(All);
    return true;
}
