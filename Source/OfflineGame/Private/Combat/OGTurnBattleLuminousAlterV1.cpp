#include "OGLegacyLuminousCombatState.h"
#include "Combat/OGLuminousAlterV1Projection.h"
#include "Combat/OGCombatMath.h"
#include "Random/OGDeterministicRng.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

namespace
{
FOGLargeNumber AlterMin(const FOGLargeNumber& A,const FOGLargeNumber& B)
{ return FOGLargeNumber::Compare(A,B)<0?A:B; }
bool AlterMissing(const FOGCombatUnitState& C,FOGLargeNumber& Out,FString& Error)
{
    if (!FOGLargeNumber::TrySubtract(C.Stats.MaxHp,C.CurrentHp,Out))
    { Error=TEXT("Invalid exact missing HP."); return false; }
    if (Out.GetSign()<0) Out=FOGLargeNumber();
    return true;
}
bool IsAlter(const FOGCombatUnitState& C)
{
    return C.IdentityId==FOGContentId(TEXT("character:luminous_valentine.identity"))
        && C.SkillSet.ActiveSkills.Contains(
            FOGContentId(TEXT("combat:luminous_valentine.alter.active_1")));
}
const FOGContentId A1(TEXT("combat:luminous_valentine.alter.active_1"));
const FOGContentId A2(TEXT("combat:luminous_valentine.alter.active_2"));
const FOGContentId A3(TEXT("combat:luminous_valentine.alter.active_3"));
const FOGContentId Ultimate(TEXT("combat:luminous_valentine.alter.ultimate.black_mass"));
}

bool FOGTurnBattle::ExecuteApprovedLuminousAlterAction(
    const FOGResolvedCombatAction& Action,FOGCombatUnitState& Source,
    FString& OutError)
{
    OutError.Reset();
    if(!IsAlter(Source))return true;
    // Execute only against the exact 35,551-byte user-approved Alter design
    // source. A draft content identifier is not installed Registry authority.
    FOGLuminousAlterV1Projection Approved;
    if(!FOGLuminousAlterV1Projection::LoadApprovedV1(Approved,OutError))
        return false;
    if(Approved.Skills.ActiveSkills[0]!=A1 ||
       Approved.Skills.ActiveSkills[1]!=A2 ||
       Approved.Skills.ActiveSkills[2]!=A3 ||
       Approved.Skills.UltimateSkill!=Ultimate)
    {
        OutError=TEXT("Alter v1 source IDs do not match the native executor binding.");
        return false;
    }
    const bool bA1=Action.SkillId==A1;
    const bool bA2=Action.SkillId==A2;
    const bool bA3=Action.SkillId==A3;
    const bool bUlt=Action.SkillId==Ultimate;
    const bool bField=Action.SkillId==Approved.WorldFantasmId;
    if(!bA1&&!bA2&&!bA3&&!bUlt&&!bField)return true;
    if(Source.SkillSet.ActiveSkills.Num()!=3 ||
       Source.SkillSet.PassiveSkills.Num()!=6 ||
       Source.SkillSet.UltimateSkill!=Ultimate ||
       !Source.SkillSet.ActiveSkills.Contains(A2) ||
       !Source.SkillSet.ActiveSkills.Contains(A3))
    {
        OutError=TEXT("Exact approved Alter v1 combat kit not present in source unit.");
        return false;
    }
    static const TCHAR* Passives[]={
        TEXT("combat:luminous_valentine.alter.passive_1"),
        TEXT("combat:luminous_valentine.alter.passive_2"),
        TEXT("combat:luminous_valentine.alter.passive_3"),
        TEXT("combat:luminous_valentine.alter.passive_4"),
        TEXT("combat:luminous_valentine.alter.passive_5"),
        TEXT("combat:luminous_valentine.alter.passive_6")
    };
    for(const TCHAR* Id:Passives)
        if(!Source.SkillSet.PassiveSkills.Contains(FOGContentId(Id)))
        {
            OutError=TEXT("Alter is missing a source-approved passive.");
            return false;
        }
    if(bField)
        return TryActivateLuminousAuthoredField(
            Source,Approved.WorldFantasmId,OutError);

    TSharedPtr<FJsonObject> Context;
    if(!FJsonSerializer::Deserialize(
        TJsonReaderFactory<>::Create(Action.ResolutionJson),Context) ||
       !Context.IsValid())
    {
        OutError=TEXT("Alter action requires a typed native resolution context.");
        return false;
    }
    FString Branch;
    if(bUlt && (!Context->TryGetStringField(TEXT("branch"),Branch) ||
       (Branch!=TEXT("ruin")&&Branch!=TEXT("harvest"))))
    {
        OutError=TEXT("Black Mass requires explicit Ruin or Hollow Crown selection.");
        return false;
    }
    // Area strike / Ruin hits every eligible active enemy in the field;
    // Martyr Communion and Hollow Crown stay specifically single target.
    const int32 MaxTargets=(bA1 || bA3 ||
        (bUlt && Branch!=TEXT("ruin")))?1:State.Units.Num();
    if(Action.TargetUnitIds.Num()<1 ||
       Action.TargetUnitIds.Num()>MaxTargets)
    {
        OutError=TEXT("Alter authored target count violation.");
        return false;
    }
    if(bA3 && (Action.TargetUnitIds.Num()!=1 ||
                 Action.TargetUnitIds[0]!=Source.UnitEntityId))
    {
        OutError=TEXT("Martyr Communion is self-targeted, not a team heal.");
        return false;
    }
    TSet<FOGEntityId> Seen;
    for(const FOGEntityId& Id:Action.TargetUnitIds)
    {
        const FOGCombatUnitState* T=FindUnit(Id);
        if(!T || !T->IsAlive() || T->Presence==EOGCombatPresence::Removed ||
           Seen.Contains(Id) ||
           (bA3?(Id!=Source.UnitEntityId):(T->TeamIndex==Source.TeamIndex)))
        {
            OutError=TEXT("Alter target allegiance, life or uniqueness invalid.");
            return false;
        }
        Seen.Add(Id);
    }
    FLuminousAlterBattleRuntime& Own=LegacyLuminousState().LuminousAlterStates.FindOrAdd(
        Source.UnitEntityId);
    if (Own.OwnerActions<0 || Own.OwnerActions==MAX_int64)
    { OutError=TEXT("Specialized own-action clock exhausted or invalid."); return false; }
    const int64 Current=Own.OwnerActions+1;
    if(bA2 && Current<Own.EucharistNextAvailableAction)
    {
        OutError=TEXT("Black Eucharist is on an authored 2-owner-action cooldown.");
        return false;
    }
    if(bA3 && Current<Own.CommunionNextAvailableAction)
    {
        OutError=TEXT("Martyr Communion is on an authored 3-owner-action cooldown.");
        return false;
    }
    const int32 CostRed=bA2?35:bA3?25:bUlt?(Branch==TEXT("ruin")?25:40):0;
    const int32 CostCharge=bUlt?(Branch==TEXT("ruin")?100:150):0;
    const int32 SelfCostBps=bA1?200:bA2?400:bA3?800:
        bUlt?(Branch==TEXT("ruin")?500:800):0;
    const FOGLargeNumber SelfCost=FOGLargeNumber::ScaleByBasisPoints(
        Source.Stats.MaxHp,SelfCostBps);
    FOGLargeNumber PostPayment;
    if (!FOGLargeNumber::TrySubtract(Source.CurrentHp,SelfCost,PostPayment))
    { OutError=TEXT("Invalid exact self payment."); return false; }
    if(Own.RedTithe<CostRed || Own.UltimateChargePercent<CostCharge ||
       !AlterSelfPaymentAllowed(Source,PostPayment,bA1,bA2,bA3))
    {
        OutError=TEXT("Alter lacks Red Tithe, ultimate charge or safe HP for the lawful self-cost.");
        return false;
    }
    Own.RedTithe-=CostRed;
    Own.UltimateChargePercent-=CostCharge;
    Own.OwnerActions=Current;
    if(Current>Own.MomentumExpiresOwnerAction)
        Own.MartyrMomentum=0;
    if(!bA1 && !SelfCost.IsZero())
    {
        // A cost, not enemy damage. Never triggers reflected attacks,
        // enemy HP-loss resource loops, or free defeated-caster actions.
        Source.CurrentHp=PostPayment;
        Own.RedTithe=FMath::Min(100,Own.RedTithe+(bA1?8:bA2?15:bA3?20:0));
        Own.MartyrMomentum=FMath::Min(3,Own.MartyrMomentum+1);
        Own.MomentumExpiresOwnerAction=FOGOwnerActionDeadline::After(Current,2);
    }
    if(bA2)Own.EucharistNextAvailableAction=FOGOwnerActionDeadline::After(Current,3);
    if(bA3)Own.CommunionNextAvailableAction=FOGOwnerActionDeadline::After(Current,4);
    // A3 is an owner action too: its previously inflicted, registered
    // Severing Wounds must still tick this turn. Returning early here used
    // to skip source P2 and P1, incorrectly extending enemy wound timers.
    TSet<FOGEntityId> Eligible;
    for(const FOGEntityId& TargetId:Action.TargetUnitIds)
        if(IsLuminousBloodStatusEligible(Source.UnitEntityId,TargetId,
            LegacyLuminousState().AcceptedBleedFamilyId))
            Eligible.Add(TargetId);

    // Alter-owned Rupture Seals expire after three owner turns; an
    // expired seal cannot fuel a delayed bonus or World Fantasm contest.
    for(auto It=Own.RuptureSeals.CreateIterator();It;++It)
    {
        if(Own.SealExpiryOwnerAction.FindRef(It.Key())<Current)
        {
            Own.SealExpiryOwnerAction.Remove(It.Key());
            It.RemoveCurrent();
        }
    }
    // P1 Blood's Accounting: DIRECT SWORD AND REGISTERED WOUND TICKS share
    // one 16% MaxHP actual-restoration allowance per owner action. Previously
    // each wound tick healed outside the cap and could bypass DeathPrice.
    const FOGLargeNumber SiphonCap=FOGLargeNumber::ScaleByBasisPoints(
        Source.Stats.MaxHp,1600);
    FOGLargeNumber ActualSiphonRestored;
    auto SiphonWithinAllowance=[&](const FOGLargeNumber& Candidate)->bool
    {
        FOGLargeNumber Remaining;
        if (!FOGLargeNumber::TrySubtract(SiphonCap,ActualSiphonRestored,Remaining))
        { OutError=TEXT("Invalid exact remaining siphon allowance."); return false; }
        if(FOGLargeNumber::Compare(Remaining,FOGLargeNumber())<=0 ||
           Candidate.IsZero())return true;
        FOGLargeNumber Missing;
        if (!AlterMissing(Source,Missing,OutError)) return false;
        if(Missing.IsZero())return true;
        // ApplyHealing owns the real target's authored healing-received
        // modifiers. Resolve their inverse BEFORE spending this allowance.
        int32 BuffAtk=0,BuffSpeed=0,BuffHealing=0,BuffReduction=0;
        GetApprovedDawnBlessingBps(Source.UnitEntityId,
            BuffAtk,BuffSpeed,BuffHealing,BuffReduction);
        const FOGLargeNumber MaxNominal=FOGLargeNumber::ScaleByBasisPoints(
            Remaining,100000000/(10000+BuffHealing));
        FOGLargeNumber Heal=AlterMin(AlterMin(Candidate,Missing),MaxNominal);
        if(Current<=Own.DeathPriceExpiresOwnerAction)
            Heal=FOGLargeNumber::ScaleByBasisPoints(Heal,7000);
        if(Heal.IsZero())return true;
        FOGLargeNumber Actual;
        if(!ApplyHealingMutating(Source.UnitEntityId,Source.UnitEntityId,
                        Heal,Action.SkillId,OutError,&Remaining,&Actual))return false;
        if (Actual.GetSign()>0 && !FOGLargeNumber::TryAccumulate(ActualSiphonRestored,Actual,ActualSiphonRestored))
        { OutError=TEXT("Invalid exact siphon restoration."); return false; }
        return true;
    };

    // P4 Pursuit must be based on an actual final HP hit, not projected
    // damage, a shield interaction or another Manifestation's kill.
    auto RegisterPursuitOnDefeat=[&](const FOGEntityId& Victim,const FOGLargeNumber& Actual,bool bHadOwnedBleed)->void
    {
        const FOGCombatUnitState* Defeated=FindUnit(Victim);
        if(!Defeated || Defeated->IsAlive() ||
           Own.LastPursuitOwnerAction==Current ||
           !bHadOwnedBleed || Actual.GetSign()<=0)
            return;
        Own.LastPursuitOwnerAction=Current;
        Own.bPursuitDelayPending=true;
    };

    // Registered Severing Wound ticks. End at source-approved 2 owner turns.
    for(auto It=Own.SeveringWounds.CreateIterator();It;++It)
    {
        if(Own.WoundExpiryOwnerAction.FindRef(It.Key())<Current)
        {
            Own.WoundExpiryOwnerAction.Remove(It.Key());
            It.RemoveCurrent();
            continue;
        }
        FOGCombatUnitState* T=FindMutableUnit(It.Key());
        if(!T || !T->IsAlive())continue;
        FOGLargeNumber Tick=FOGLargeNumber::ScaleByBasisPoints(
            GetNativeEffectiveStats(Source.UnitEntityId).Attack,1600*It.Value());
        // Martyr Crown P2: stance raises only the proven registered
        // Bleed-derived Severing Wound potency, never generic DoT.
        if(Current<=Own.MartyrStanceExpires)
            Tick=FOGLargeNumber::ScaleByBasisPoints(Tick,12200);
        if(!Tick.IsZero())
        {
            FOGLargeNumber Actual;
            if(!ApplyDamageMutating(Source.UnitEntityId,T->UnitEntityId,
                Tick,Action.SkillId,OutError,true,&Actual))return false;
            if(Actual.IsZero())continue;
            RegisterPursuitOnDefeat(T->UnitEntityId,Actual,true);
            Own.RedTithe=FMath::Min(100,Own.RedTithe+5);
            // 9% Wound Siphon uses the SAME allowance as direct damage.
            const FOGLargeNumber Heal=FOGLargeNumber::ScaleByBasisPoints(
                Actual,900);
            if(!SiphonWithinAllowance(Heal))return false;
        }
    }
    // Only after genuine wound-start damage/siphon has resolved can A3
    // establish its 2-turn Martyr Crown; it causes no free sword attack.
    if(bA3)
    {
        Own.MartyrStanceExpires=FOGOwnerActionDeadline::After(Current,2);
        Own.bMartyrNextFinisherPending=true;
        return true;
    }
    FOGDeterministicRng Rng(static_cast<uint64>(
        HashCombine(GetTypeHash(State.BattleId.ToString()),
                    GetTypeHash(Action.ActionId.ToString()))));
    FOGLargeNumber SiphonSum;
    auto Strike=[&](const FOGEntityId& Id,int32 AtkBps,
                    int32 SiphonRate,bool bSeal,bool bWound,FOGLargeNumber* HitLoss=nullptr)->bool
    {
        if (HitLoss) *HitLoss=FOGLargeNumber();
        // Source-owned hit provenance must not inherit a previous strike.
        LastEffectiveHpDamage.Remove(Id);
        FOGCombatUnitState* T=FindMutableUnit(Id);
        if(!T || !T->IsAlive())return true;
        // Bleeding is an actual admitted pre-hit status, distinct from
        // Pursuit's stronger exclusively source-owned condition.
        const auto& Legacy=LegacyLuminousState();
        const auto& BleedFamily=Legacy.AcceptedBleedFamilyId;
        const bool bOwnWound=Own.SeveringWounds.FindRef(Id)>0 && Own.WoundExpiryOwnerAction.FindRef(Id)>=Current;
        bool bHadActiveBleed=bOwnWound, bHadOwnedBleed=bOwnWound;
        if (BleedFamily.IsValid())
        {
            for (const auto& I:T->NativeEffects)
            {
                const auto* D=NativeEffectDefinitions.Find(I.EffectId);
                if (!D || I.Stacks<=0 || D->Mechanic!=EOGNativeEffectMechanic::PeriodicDamage ||
                    !D->MatchesSynergyFamily(BleedFamily)) continue;
                bHadActiveBleed=true;
                bHadOwnedBleed|=IsNativeEffectExclusivelyOwned(*D,I,Source.UnitEntityId);
            }
            if (!bHadActiveBleed)
                for (const auto& Entry:Legacy.LuminousBaseStates)
                    if (Entry.Value.HemorrhageStacks.FindRef(Id)>0 &&
                        Entry.Value.HemorrhageEndOwnerAction.FindRef(Id)>=Entry.Value.OwnerActions)
                    { bHadActiveBleed=true; break; }
            if (!bHadActiveBleed)
                for (const auto& Entry:Legacy.LuminousAlterStates)
                    if (Entry.Key!=Source.UnitEntityId && Entry.Value.SeveringWounds.FindRef(Id)>0 &&
                        Entry.Value.WoundExpiryOwnerAction.FindRef(Id)>=Entry.Value.OwnerActions)
                    { bHadActiveBleed=true; break; }
        }
        FNativeWideRates AttackerRates,DefenderRates;
        FOGCombatStats Attacker=GetNativeEffectiveStatsWithRates(Source.UnitEntityId,AttackerRates);
        const auto Defender=GetNativeEffectiveStatsWithRates(T->UnitEntityId,DefenderRates);
        int32 DawnAtk=0,DawnSpd=0,DawnHeal=0,DawnReduction=0;
        GetApprovedDawnBlessingBps(Source.UnitEntityId,
            DawnAtk,DawnSpd,DawnHeal,DawnReduction);
        if(DawnAtk>0)
            Attacker.Attack=FOGLargeNumber::ScaleByBasisPoints(
                Attacker.Attack,10000+DawnAtk);
        OGCombatRateArithmetic::FBonuses StrikeRates;
        StrikeRates.HitProjectionDeltaBps=AttackerRates.Hit-Attacker.HitBps;
        StrikeRates.DefensePenetrationProjectionDeltaBps=AttackerRates.DefensePenetration-Attacker.DefensePenetrationBps;
        StrikeRates.DodgeProjectionDeltaBps=DefenderRates.Dodge-Defender.DodgeBps;
        StrikeRates.DamageDealtProjectionDeltaBps=AttackerRates.DamageDealt-Attacker.DamageDealtMultiplierBps;
        StrikeRates.DamageTakenProjectionDeltaBps=DefenderRates.DamageTaken-Defender.DamageTakenMultiplierBps;
        StrikeRates.CritDamageBonusBps=Own.MartyrMomentum*800;
        if(Current<=Own.MartyrStanceExpires)
        {
            // Source A3 Martyr Crown: +26% ATK is a stat effect, not an
            // unrelated +26% generic damage multiplier. Crit +18%
            // and Bleed-specific penetration remain independent of damage multipliers.
            Attacker.Attack=FOGLargeNumber::ScaleByBasisPoints(
                Attacker.Attack,12600);
            StrikeRates.CritRateBps+=1800;
            if(bHadActiveBleed) StrikeRates.DefensePenetrationBps+=1200;
        }
        if(Current<=Own.DeathPriceExpiresOwnerAction)
            StrikeRates.CritDamageBonusBps+=2000;
        FOGDamageRequest Req;
        Req.BaseDamage=FOGLargeNumber::ScaleByBasisPoints(
            Attacker.Attack,AtkBps);
        Req.DefenseReference=GetNativeEffectiveStats(Source.UnitEntityId).Attack;
        Req.bAllowHitOverflowReplication=false;
        // Martyr Crown is already included in Attacker's actual ATK,
        // CritRate and conditional Bleed penetration; don't apply
        // a second duplicate +26% damage multiplier.
        // Approved v1 Open Wound is +14% to the authored sword chains,
        // not the later proposal's blanket ultimate bonus. Needle Rain
        // and Ruin's thorn array do not borrow the sword-only condition.
        const bool bAuthoredSwordBranch=bA1 || (bUlt && Branch==TEXT("harvest"));
        if (bAuthoredSwordBranch && Own.SeveringWounds.FindRef(Id)>=2 &&
            Own.WoundExpiryOwnerAction.FindRef(Id)>=Current)
            Req.AdditionalMultiplierBps.Add(11400);
        if(bHadActiveBleed)
        {
            int32 Order=0;
            if (!CompareAlterNominalHp(Source.CurrentHp,Source.Stats.MaxHp,4000,Order))
            { OutError=TEXT("Cannot compare Alter's exact Desperation HP threshold."); return false; }
            if (Order<=0) Req.AdditionalMultiplierBps.Add(11200);
        }
        const FOGDamageResolution D=FOGCombatMath::ResolveDamage(
            Req,Attacker,Defender,Rng,StrikeRates);
        if (!D.bExactArithmeticValid)
        { OutError=TEXT("Exact damage settlement is not representable."); return false; }
        if(D.TotalDamage.IsZero())return true;
        FOGLargeNumber Actual;
        if(!ApplyDamageMutating(Source.UnitEntityId,Id,D.TotalDamage,
                        Action.SkillId,OutError,false,&Actual))return false;
        if (HitLoss) *HitLoss=Actual;
        if(!Actual.IsZero())
            RegisterPursuitOnDefeat(Id,Actual,bHadOwnedBleed);
        if(!Actual.IsZero()&&Eligible.Contains(Id))
        {
            if(bSeal)
            {
                Own.RuptureSeals.FindOrAdd(Id)=
                    FMath::Min(3,Own.RuptureSeals.FindRef(Id)+1);
                Own.SealExpiryOwnerAction.Add(Id,FOGOwnerActionDeadline::After(Current,3));
            }
            if(bWound)
            {
                Own.SeveringWounds.FindOrAdd(Id)=
                    FMath::Min(2,Own.SeveringWounds.FindRef(Id)+1);
                Own.WoundExpiryOwnerAction.Add(Id,FOGOwnerActionDeadline::After(Current,2));
            }
            if (!FOGLargeNumber::TryAccumulate(SiphonSum,
                FOGLargeNumber::ScaleByBasisPoints(Actual,SiphonRate),SiphonSum))
            { OutError=TEXT("Invalid exact siphon accumulation."); return false; }
        }
        return true;
    };
    if(bA1)
    {
        const FOGEntityId Id=Action.TargetUnitIds[0];
        constexpr int32 Steps[]={4800,6400,10500};
        bool bActualThirdHit=false;
        for(int32 I=0;I<3;++I)
        {
            const int32 Before=Own.RuptureSeals.FindRef(Id);
            FOGLargeNumber ThisHit;
            if(!Strike(Id,Steps[I],1800,I==0||I==2,I==2 && Before>=2,&ThisHit))
                return false;
            if(I==2)
                bActualThirdHit=ThisHit.GetSign()>0;
            if(I==2 && Before>=3 && bActualThirdHit)
            {
                Own.RuptureSeals.Remove(Id);
                Own.SealExpiryOwnerAction.Remove(Id);
                if(!Strike(Id,7500,1800,false,false))return false;
            }
        }
        if(Own.bMartyrNextFinisherPending &&
           Current<=Own.MartyrStanceExpires && bActualThirdHit)
        {
            Own.bMartyrNextFinisherPending=false;
            if(!Strike(Id,5000,1800,false,false))return false;
        }
        // The v1 vitality offering is committed AFTER the third blade
        // swing, once even if that swing missed. It is not free opening
        // Momentum on the earlier two strikes.
        const auto DeferredCost=FOGLargeNumber::ScaleByBasisPoints(Source.Stats.MaxHp,SelfCostBps);
        FOGLargeNumber FinalPost;
        if (!FOGLargeNumber::TrySubtract(Source.CurrentHp,DeferredCost,FinalPost) ||
            !AlterSelfPaymentAllowed(Source,FinalPost,bA1,bA2,bA3))
        { OutError=TEXT("Invalid exact deferred self payment."); return false; }
        Source.CurrentHp=FinalPost;
        Own.RedTithe=FMath::Min(100,Own.RedTithe+8);
        Own.MartyrMomentum=FMath::Min(3,Own.MartyrMomentum+1);
        Own.MomentumExpiresOwnerAction=FOGOwnerActionDeadline::After(Current,2);
    }
    else if (bA2)
    {
        // Preserve the encounter's all-active area policy and its existing
        // primary-first expansion, but use the approved A2 packets.
        const auto Primary=Action.TargetUnitIds[0];
        const bool bPrimarySealedOnActivation=Own.RuptureSeals.FindRef(Primary)==3;
        constexpr int32 NeedleBps[]={9800,11200};
        constexpr int32 SiphonBps=1800; // Approved P1 direct sword/blood damage.
        for (const FOGEntityId& Id:Action.TargetUnitIds)
        {
            bool bDamaged=false;
            for (const int32 Power:NeedleBps)
            {
                FOGLargeNumber ThisHit;
                if (!Strike(Id,Power,SiphonBps,false,false,&ThisHit)) return false;
                bDamaged|=ThisHit.GetSign()>0;
            }
            bool bAppliedWound=false;
            const auto ApplyConfirmedWound=[&]()
            {
                if (!bAppliedWound && bDamaged && Eligible.Contains(Id))
                {
                    Own.SeveringWounds.FindOrAdd(Id)=FMath::Min(2,Own.SeveringWounds.FindRef(Id)+1);
                    Own.WoundExpiryOwnerAction.Add(Id,FOGOwnerActionDeadline::After(Current,2));
                    bAppliedWound=true;
                }
            };
            ApplyConfirmedWound();
            const auto* Target=FindUnit(Id);
            if (Id==Primary && bPrimarySealedOnActivation && Target && Target->IsLivingFieldTarget())
            {
                Own.RuptureSeals.Remove(Id);
                Own.SealExpiryOwnerAction.Remove(Id);
                FOGLargeNumber ExtraHit;
                if (!Strike(Id,10000,SiphonBps,false,false,&ExtraHit)) return false;
                bDamaged|=ExtraHit.GetSign()>0;
                ApplyConfirmedWound();
            }
        }
    }
    else if (bUlt && Branch == TEXT("ruin"))
    {
        const auto Primary=Action.TargetUnitIds[0];
        constexpr int32 RuinBps[]={14500,14500,8000};
        bool bPrimaryDefeatedByCast=false;
        for (const FOGEntityId& Id:Action.TargetUnitIds)
        {
            const auto* Target=FindUnit(Id);
            if (!Target || !Target->IsLivingFieldTarget()) continue;
            bool bDamaged=false;
            for (const int32 Power:RuinBps)
            {
                FOGLargeNumber ThisHit;
                if (!Strike(Id,Power,1800,false,false,&ThisHit)) return false;
                if (ThisHit.GetSign()<=0) continue;
                bDamaged=true;
                Target=FindUnit(Id);
                if (!Target || !Target->IsAlive())
                {
                    bPrimaryDefeatedByCast|=Id==Primary;
                    break;
                }
            }
            Target=FindUnit(Id);
            if (bDamaged && Target && Target->IsLivingFieldTarget() && Eligible.Contains(Id))
            {
                Own.SeveringWounds.FindOrAdd(Id)=FMath::Min(2,Own.SeveringWounds.FindRef(Id)+1);
                Own.WoundExpiryOwnerAction.Add(Id,FOGOwnerActionDeadline::After(Current,2));
            }
        }
        // Only this cast's genuine primary defeat earns the source's one
        // Tithe grant. Other defeats neither grant it nor create a new wave.
        if (bPrimaryDefeatedByCast) Own.RedTithe=FMath::Min(100,Own.RedTithe+10);
    }
    else if(bUlt)
    {
        const FOGEntityId Id=Action.TargetUnitIds[0];
        const bool bEligibleFinisher=Own.RuptureSeals.FindRef(Id)>=3;
        bool bFirstHitConfirmed=false;
        constexpr int32 Steps[]={5500,6500,7500,9000,10500,13500};
        for(int32 I=0;I<6;++I)
        {
            int32 Scale=Steps[I];
            if(I>=4)
            {
                int32 Order=0;
                if (!CompareAlterNominalHp(Source.CurrentHp,Source.Stats.MaxHp,4000,Order))
                { OutError=TEXT("Cannot compare Alter's exact Hollow Crown HP threshold."); return false; }
                if (Order<=0) Scale=Scale*12000/10000;
            }
            FOGLargeNumber ThisHit;
            if(!Strike(Id,Scale,2200,false,false,&ThisHit))return false;
            if(I==0 && bEligibleFinisher && ThisHit.GetSign()>0)
            {
                // Hollow Crown v1 consumes three seals on a successful
                // first hit ONLY; no mark loss on blocked/missed opener.
                bFirstHitConfirmed=true;
                Own.RuptureSeals.Remove(Id);
                Own.SealExpiryOwnerAction.Remove(Id);
            }
        }
        if(bFirstHitConfirmed &&
           !Strike(Id,13000,2200,false,false))return false;
    }
    // Remaining direct sword siphon (18%, Harvest 22%) is applied once
    // using the unused portion of the exact same owner-action HP cap.
    if(!SiphonWithinAllowance(SiphonSum))return false;
    return true;
}

void FOGTurnBattle::TryResolveApprovedLuminousAlterRevival(
    const FOGEntityId& UnitId)
{
    FLuminousAlterBattleRuntime* R=LegacyLuminousState().LuminousAlterStates.Find(UnitId);
    FOGCombatUnitState* U=FindMutableUnit(UnitId);
    if(!R || !U || !IsAlter(*U) || R->bSelfRevived || R->RedTithe<75 ||
       !IsLuminousRevivalEligible(UnitId,UnitId,false) ||
       U->Presence!=EOGCombatPresence::Defeated ||
       U->OccupiedLaneIndex==INDEX_NONE)return;
    const FOGLargeNumber Restore=FOGLargeNumber::ScaleByBasisPoints(
        U->Stats.MaxHp,1800);
    FString Error;
    if(Restore.IsZero() ||
       !ApplyAuthorizedRevivalHealing(UnitId,UnitId,Restore,
            FOGContentId(TEXT("combat:luminous_valentine.alter.passive_5")),Error))
        return;
    if(!ChangePresenceMutating(UnitId,EOGCombatPresence::Active,Error))return;
    R->RedTithe-=75;
    R->bSelfRevived=true;
    R->DeathPriceExpiresOwnerAction=FOGOwnerActionDeadline::After(R->OwnerActions,1);
}
