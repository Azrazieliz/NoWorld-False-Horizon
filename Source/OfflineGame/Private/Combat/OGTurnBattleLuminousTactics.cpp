#include "OGLegacyLuminousCombatState.h"
#include "Combat/OGNativeTacticalAssessment.h"
#include "Combat/OGApprovedLuminousSourceKit.h"
#include "Combat/OGLuminousAlterV1Projection.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

namespace
{
using FObject=TSharedPtr<FJsonObject>;
FObject Object(const FObject& Parent,const TCHAR* Key)
{
    const FObject* Value=nullptr;
    return Parent && Parent->TryGetObjectField(Key,Value)?*Value:FObject();
}
bool Integer(const FObject& Parent,const TCHAR* Key,int32& Out)
{
    double Value=0;
    if (!Parent || !Parent->TryGetNumberField(Key,Value) || !FMath::IsFinite(Value) ||
        Value<0 || Value>MAX_int32 || FMath::FloorToDouble(Value)!=Value) return false;
    Out=static_cast<int32>(Value); return true;
}
FObject Mechanic(const FObject& Skill,const TCHAR* Name)
{
    const TArray<TSharedPtr<FJsonValue>>* Effects=nullptr;
    if (Skill && Skill->TryGetArrayField(TEXT("effects"),Effects))
        for (const auto& Value:*Effects)
        {
            const auto Row=Value->AsObject(); FString Id;
            if (Row && Row->TryGetStringField(TEXT("mechanic"),Id) && Id==Name) return Row;
        }
    return {};
}
bool Scales(const FObject& Parent,const TCHAR* Key,TArray<int32>& Out)
{
    const TArray<TSharedPtr<FJsonValue>>* Values=nullptr;
    if (!Parent || !Parent->TryGetArrayField(Key,Values) || Values->IsEmpty()) return false;
    for (const auto& Value:*Values)
    {
        double Scale=0;
        if (!Value->TryGetNumber(Scale) || Scale<=0 || Scale>MAX_int32 || FMath::FloorToDouble(Scale)!=Scale) return false;
        Out.Add(static_cast<int32>(Scale));
    }
    return true;
}
bool MergeFraction(FOGNativeTacticalFraction& Into,const FOGNativeTacticalFraction& From)
{ return Into.Consider(From.Amount,From.Capacity); }
bool Cost(FOGNativeTacticalAssessment& Out,int32 Amount,int32 Available)
{ return Amount==0 || Out.ResourceCost.Consider(FOGLargeNumber::FromInt64(Amount),FOGLargeNumber::FromInt64(Available)); }
}

bool FOGTurnBattle::AssessLuminousTacticalAction(const FOGResolvedCombatAction& Action,
    FOGNativeTacticalAssessment& Out,FString& Error) const
{
    Out={};
    const auto* Source=FindUnit(Action.SourceUnitId);
    if (!Source) { Error=TEXT("Luminous tactical projection has no actual Manifestation."); return false; }
    const bool Base=Source->SkillSet.ActiveSkills.Contains(FOGContentId(TEXT("combat:luminous_valentine.base.skill.scarlet_cadence")));
    FOGApprovedLuminousSourceKitView BaseKit; FOGLuminousAlterV1Projection AlterKit;
    if (Base?!FOGApprovedLuminousSourceKit::LoadBaseV6(BaseKit,Error):!FOGLuminousAlterV1Projection::LoadApprovedV1(AlterKit,Error)) return false;
    const auto& Kit=Base?BaseKit.CoreSkills:AlterKit.Skills;
    FObject Root,Context;
    if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Base?BaseKit.AuthoritativeSourceJson:AlterKit.AuthoritativeSourceJson),Root) ||
        !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Action.ResolutionJson),Context))
    { Error=TEXT("Luminous tactical projection requires its exact source and accepted branch."); return false; }
    FString Branch,Mode;
    Context->TryGetStringField(TEXT("branch"),Branch); Context->TryGetStringField(TEXT("mode"),Mode);
    const int32 Slot=Kit.ActiveSkills.IndexOfByKey(Action.SkillId);
    const bool Ultimate=Kit.IsUltimate(Action.SkillId);
    const bool Field=Action.SkillId==(Base?BaseKit.WorldFantasmId:AlterKit.WorldFantasmId);
    const auto BaseState=LegacyLuminousState().LuminousBaseStates.FindRef(Source->UnitEntityId);
    const auto AlterState=LegacyLuminousState().LuminousAlterStates.FindRef(Source->UnitEntityId);
    const int64 Current=(Base?BaseState.OwnerActions:AlterState.OwnerActions)+1;
    Out.bHasMechanicalEvidence=true;
    // Contact-dependent marks, blood eligibility, mitigation, siphon and
    // source-specific reactions remain unresolved. Never execute a clone or
    // assert a kill from this read-only baseline packet evidence.
    Out.bHasUnresolvedMechanics=true; Out.RecoveryDelay=Action.ActionDelay;
    int32 Resource=0,Charge=0; int64 OwnerActions=0;
    if (!ReadLuminousResourceProjection(Source->UnitEntityId,Resource,Charge,OwnerActions)) return false;
    if (Field)
    {
        const auto Definition=Object(Root,TEXT("world_fantasm")); int32 Payment=0;
        if (!(Base?Integer(Object(Definition,TEXT("activation")),TEXT("cost_scarlet_reserve"),Payment):
            Integer(Definition,TEXT("activation_cost_red_tithe"),Payment)) || !Cost(Out,Payment,Resource)) return false;
        Out.UsefulStatusChanges=1; Out.UsefulRecipients=1; return true;
    }
    TArray<FObject> Actives;
    const TArray<TSharedPtr<FJsonValue>>* Entries=nullptr;
    if (!Root->TryGetArrayField(Base?TEXT("core_skills"):TEXT("actives"),Entries)) return false;
    for (const auto& Value:*Entries)
    {
        const auto Row=Value->AsObject(); FString Kind;
        if (Row && (!Base || (Row->TryGetStringField(TEXT("slot_type"),Kind) && Kind==TEXT("active")))) Actives.Add(Row);
    }
    if (Actives.Num()!=3 || (Slot==INDEX_NONE && !Ultimate)) return false;
    FObject Definition=Slot==INDEX_NONE?Object(Root,TEXT("ultimate")):Actives[Slot];
    int32 ResourceCost=0,ChargeCost=0,HpCostBps=0;
    if (Base)
    {
        if (Slot!=INDEX_NONE && !Integer(Object(Definition,TEXT("turn")),TEXT("cost_reserve"),ResourceCost)) return false;
        if (Slot==1) ResourceCost=FMath::Max(0,ResourceCost-BaseState.DiscountNextA2Reserve);
        if (Ultimate)
        {
            Definition=Object(Definition,Branch==TEXT("day")?TEXT("day"):TEXT("night"));
            if (!Integer(Definition,TEXT("cost_ultimate_percent"),ChargeCost)) return false;
        }
        if (Mode==TEXT("covenant") || Mode==TEXT("revival_prepare"))
        {
            if (!(Mode==TEXT("covenant")?Integer(Object(Actives[2],TEXT("alternate_cast_v6")),TEXT("total_reserve_cost"),ResourceCost):
                Integer(Object(Definition,TEXT("special")),TEXT("cost_additional_reserve"),ResourceCost))) return false;
            if (!Cost(Out,ResourceCost,Resource) || !Cost(Out,ChargeCost,Charge)) return false;
            const auto Prepared=Mode==TEXT("covenant")?BaseState.PreparedCovenantTarget:BaseState.PreparedDayUltimateRevivalTarget;
            const auto Expiry=Mode==TEXT("covenant")?BaseState.CovenantExpiryOwnerAction:BaseState.DayUltimateRevivalExpiryOwnerAction;
            if (!Action.TargetUnitIds.IsEmpty() && (Prepared!=Action.TargetUnitIds[0] || Expiry<Current))
            { Out.UsefulStatusChanges=1; Out.UsefulRecipients=1; }
            return true;
        }
    }
    else
    {
        if (Ultimate)
        {
            const TArray<TSharedPtr<FJsonValue>>* Variants=nullptr;
            if (!Definition->TryGetArrayField(TEXT("variants"),Variants)) return false;
            Definition={};
            for (const auto& Value:*Variants)
            {
                const auto Variant=Value->AsObject(); FString Id;
                if (Variant && Variant->TryGetStringField(TEXT("id"),Id) && Id==Branch) Definition=Variant;
            }
            if (!Integer(Definition,TEXT("cost_charge_percent"),ChargeCost) ||
                !Integer(Definition,TEXT("self_hp_cost_max_bps"),HpCostBps)) return false;
        }
        else if (Slot==2)
        { if (!Integer(Object(Definition,TEXT("scaling")),TEXT("cost_current_max_hp_bps"),HpCostBps)) return false; }
        else HpCostBps=Slot==0?200:400; // Exact existing v1 VitalityOffering / SacrificialBloodSupply.
        if (!Integer(Definition,TEXT("red_tithe_cost"),ResourceCost)) return false;
    }
    if (!Cost(Out,ResourceCost,Resource) || !Cost(Out,ChargeCost,Charge) ||
        !Out.HpCost.Consider(FOGLargeNumber::ScaleByBasisPoints(Source->Stats.MaxHp,HpCostBps),Source->CurrentHp)) return false;
    if (!Base && Slot==2)
    {
        if (AlterState.MartyrStanceExpires<Current) { Out.UsefulStatusChanges=1; Out.UsefulRecipients=1; }
        return true;
    }
    const bool Healing=Base && (Slot==2 || (Ultimate && Branch==TEXT("day")));
    auto Caster=GetNativeEffectiveStats(Source->UnitEntityId);
    ApplyLuminousOffensiveModifiers(Source->UnitEntityId,Caster);
    TSet<FOGEntityId> Useful;
    for (int32 TargetIndex=0;TargetIndex<Action.TargetUnitIds.Num();++TargetIndex)
    {
        const auto Id=Action.TargetUnitIds[TargetIndex]; const auto* Target=FindUnit(Id); if (!Target) return false;
        TArray<int32> Magnitudes;
        if (Base)
        {
            if (Healing)
            {
                int32 Value=0;
                if (!(Ultimate?Integer(Definition,TargetIndex==0?TEXT("heal_primary_ally_atk_bps"):TEXT("heal_other_eligible_allies_atk_bps"),Value):
                    Integer(Mechanic(Definition,TEXT("Restoration")),TargetIndex==0?TEXT("primary_ally_atk_bps"):TEXT("secondary_ally_atk_bps"),Value))) return false;
                Magnitudes.Add(Value);
            }
            else if (Ultimate) { if (!Scales(Definition,TEXT("strike_atk_bps"),Magnitudes)) return false; }
            else if (!Scales(Mechanic(Definition,Slot==0?TEXT("SwordAttackSequence"):TEXT("HematicLance")),
                Slot==0?TEXT("hit_atk_bps"):TEXT("atk_bps_per_hit"),Magnitudes)) return false;
        }
        else if (!Scales(Object(Definition,TEXT("scaling")),Slot==0 || (Ultimate && Branch==TEXT("harvest"))?
            TEXT("atk_bps_per_hit"):TEXT("atk_bps_per_target"),Magnitudes)) return false;
        FOGNativeAbilityDefinition Projection; Projection.SkillId=Action.SkillId;
        Projection.bNoResourceCost=true;
        for (const int32 Scale:Magnitudes)
        {
            FOGNativeAbilityPacket Packet;
            Packet.FlatAmount=FOGLargeNumber::ScaleByBasisPoints(Caster.Attack,Scale);
            Packet.Effect=Healing?EOGNativeAbilityEffect::Healing:EOGNativeAbilityEffect::Damage;
            Packet.bCanCrit=!Healing; Packet.bCanBeBlocked=!Healing;
            Packet.DefenseReference=EOGNativeDefenseReference::Fixed;
            Packet.FixedDefenseReference=GetNativeEffectiveStats(Source->UnitEntityId).Attack;
            if (Base && Ultimate && !Healing && TargetIndex>0)
                Packet.FlatAmount=FOGLargeNumber::ScaleByBasisPoints(Packet.FlatAmount,6000);
            if (Healing)
            {
                int32 Bonus=0;
                if (!Integer(Mechanic(Actives[2],TEXT("Restoration")),TEXT("healing_done_bonus_bps_from_passive"),Bonus)) return false;
                Packet.FlatAmount=FOGLargeNumber::ScaleByBasisPoints(Packet.FlatAmount,10000+Bonus);
                if (BaseState.bAttunementActive && BaseState.bDayAttunement && BaseState.AttunementExpiryAction>=Current)
                    Packet.FlatAmount=FOGLargeNumber::ScaleByBasisPoints(Packet.FlatAmount,11200);
                if (Ultimate && BaseState.DawnOathByBeneficiary.FindRef(Id)>=Current)
                {
                    if (!Integer(Definition,TEXT("dawn_oath_bonus_healing_bps"),Bonus)) return false;
                    Packet.FlatAmount=FOGLargeNumber::ScaleByBasisPoints(Packet.FlatAmount,10000+Bonus);
                }
            }
            Projection.Packets.Add(MoveTemp(Packet));
        }
        auto Single=Action; Single.TargetUnitIds={Id}; FOGNativeTacticalAssessment Evidence;
        if (!AssessNativeTacticalDefinition(Single,Projection,Evidence,Error) || !MergeFraction(Out.UsefulDamage,Evidence.UsefulDamage) ||
            !MergeFraction(Out.UsefulHealing,Evidence.UsefulHealing) || !MergeFraction(Out.UsefulProtection,Evidence.UsefulProtection)) return false;
        Out.AlliesSavedFromObservedThreat+=Evidence.AlliesSavedFromObservedThreat;
        if (Evidence.UsefulRecipients) Useful.Add(Id);
        if (Healing && (BaseState.BlessingExpiry.FindRef(Id)<Current || BaseState.BlessingCategory.FindRef(Id)<(Ultimate?2:1)))
        { ++Out.UsefulStatusChanges; Useful.Add(Id); }
    }
    Out.UsefulRecipients=Useful.Num(); return true;
}
