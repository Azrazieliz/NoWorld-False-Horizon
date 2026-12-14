#include "OGReturnedEffectHistory.h"
#include "Combat/OGTurnBattle.h"
#include "Events/OGWorldEvent.h"
#include "Dom/JsonObject.h"
#include "Misc/LexFromString.h"

namespace
{
bool IsSpellField(const FJsonObject& Row,const TCHAR* Key,const FString& Expected)
{
    FString Value;
    return Row.HasTypedField<EJson::String>(Key) && Row.TryGetStringField(Key,Value) &&
        Value.Equals(Expected,ESearchCase::CaseSensitive);
}

bool ExactSpellIndex(const FJsonObject& Row,const TCHAR* Key,int32 Expected)
{
    double Value=-1;
    return Row.HasTypedField<EJson::Number>(Key) && Row.TryGetNumberField(Key,Value) && Value==Expected;
}

bool SpellFlag(const FJsonObject& Row,const TCHAR* Name)
{
    bool Value=false;
    return Row.HasTypedField<EJson::Boolean>(Name) && Row.TryGetBoolField(Name,Value) && Value;
}

const FJsonObject* SpellWitness(const FJsonObject& Payload)
{
    const TSharedPtr<FJsonObject>* Witness=nullptr;
    return Payload.TryGetObjectField(TEXT("native_projectile"),Witness) && Witness && Witness->IsValid()?
        Witness->Get():nullptr;
}
}

bool FOGReturnedEffectHistory::HasReturns(const FOGTurnBattleState& State)
{
    for (const auto& Unit:State.Units)
        for (const auto& Status:Unit.NativeEffects)
            if (Status.ReturnedBy.IsSet() || Status.StackContributions.ContainsByPredicate(
                [](const auto& Share){return Share.ReturnedBy.IsSet();})) return true;
    return false;
}

FOGReturnedEffectHistory::FOGReturnedEffectHistory(const FOGTurnBattleState& State)
{
    // Also cover an erased marker: if the most recent application for
    // this instance was returned, a normal-looking copy cannot replace it.
    for (const auto& Unit:State.Units)
        for (const auto& Status:Unit.NativeEffects)
        {
            Latest.Add(Unit.UnitEntityId.ToString()+TEXT("|")+Status.InstanceId.ToString(),
                FApplication{&Status,nullptr,Unit.UnitEntityId});
            if (Status.ReturnedBy.IsSet()) ++Pending;
            for (const auto& Share:Status.StackContributions)
            {
                Contributions.Add(Share.ApplicationSequence,FApplication{&Status,&Share,Unit.UnitEntityId});
                if (Share.ReturnedBy.IsSet()) ++Pending;
            }
        }
}

bool FOGReturnedEffectHistory::MatchesDelivery(const FApplication& Application,const FJsonObject& Payload,
    const FJsonObject& Witness,const FOGEntityId& Controller)
{
    const auto& Return=Application.Authority();
    const auto SameRoot=[&](const FJsonObject& Row)
    {
        return IsSpellField(Row,TEXT("projectile_id"),Return.Delivery.ToString()) &&
            IsSpellField(Row,TEXT("cast_id"),Return.OriginalAction.ToString()) &&
            IsSpellField(Row,TEXT("source_unit_id"),Return.OriginalPayer.ToString()) &&
            IsSpellField(Row,TEXT("controlling_owner_id"),Controller.ToString()) &&
            IsSpellField(Row,TEXT("skill_id"),Application.Skill().ToString()) &&
            IsSpellField(Row,TEXT("accepted_native_ability_key"),Application.Key()) &&
            IsSpellField(Row,TEXT("launch_sequence_exact"),LexToString(Return.LaunchSequence)) &&
            ExactSpellIndex(Row,TEXT("step_index"),Return.StepIndex) &&
            ExactSpellIndex(Row,TEXT("delivery_index"),Return.DeliveryIndex);
    };
    return SameRoot(Payload) && SameRoot(Witness) &&
        IsSpellField(Payload,TEXT("action_id"),Return.OriginalAction.ToString()) &&
        IsSpellField(Payload,TEXT("launch_payer_id"),Return.OriginalPayer.ToString()) &&
        IsSpellField(Payload,TEXT("source_version_id"),Application.Version().ToString()) &&
        IsSpellField(Witness,TEXT("schema"),TEXT("noworld.native_projectile_evidence.v1")) &&
        IsSpellField(Witness,TEXT("accepted_version_id"),Application.Version().ToString()) &&
        IsSpellField(Witness,TEXT("contribution_owner_id"),Controller.ToString());
}

bool FOGReturnedEffectHistory::Accept(const FApplication& Expected,const FJsonObject& Row,int64 Sequence,
    const FOGWorldEvent& Event,const FJsonObject& Payload)
{
    const auto& Return=Expected.Authority();
    if (!Return.IsSet()) return !Row.HasField(TEXT("returned_application"));
    const auto* Witness=SpellWitness(Payload);
    const TArray<TSharedPtr<FJsonValue>>* Targets=nullptr;
    if (Pending<=0 || Event.EventType!=TEXT("combat.world_projectile_contact") ||
        !Witness || !MatchesDelivery(Expected,Payload,*Witness,Expected.Executor()) ||
        !IsSpellField(*Witness,TEXT("operation"),TEXT("contact")) ||
        !SpellFlag(*Witness,TEXT("accepted_body_contact")) ||
        !IsSpellField(*Witness,TEXT("hit_unit_id"),Expected.Holder.ToString()) ||
        !Payload.TryGetArrayField(TEXT("target_unit_ids"),Targets) || !Targets || Targets->Num()!=1 ||
        !(*Targets)[0] || (*Targets)[0]->Type!=EJson::String || (*Targets)[0]->AsString()!=Expected.Holder.ToString() ||
        !Return.Matches(Row) || Sequence!=Return.ApplicationSequence ||
        !IsSpellField(Row,TEXT("instance_id"),Expected.Status->InstanceId.ToString()) ||
        !IsSpellField(Row,TEXT("effect_id"),Expected.Status->EffectId.ToString()) ||
        !IsSpellField(Row,TEXT("source_id"),Expected.Executor().ToString()) ||
        !IsSpellField(Row,TEXT("target_id"),Expected.Holder.ToString()) ||
        !IsSpellField(Row,TEXT("skill_id"),Expected.Skill().ToString()) ||
        !IsSpellField(Row,TEXT("source_version_id"),Expected.Version().ToString()) ||
        !IsSpellField(Row,TEXT("source_ability_key"),Expected.Key()) ||
        (Expected.Share && !ExactSpellIndex(Row,TEXT("net_stack_delta"),Expected.Share->Stacks))) return false;
    if (const auto* Prior=Deliveries.Find(Return.Delivery.ToString()))
    {
        const auto& Later=Prior->Application;
        if (Prior->PendingTransfers!=Return.Transfers.Num() || Later.Key()!=Expected.Key() ||
            Later.Version()!=Expected.Version() || Later.Skill()!=Expected.Skill() ||
            Later.Authority().OriginalPayer!=Return.OriginalPayer ||
            Later.Authority().OriginalAction!=Return.OriginalAction ||
            Later.Authority().LaunchSequence!=Return.LaunchSequence) return false;
        for (int32 I=0;I<Prior->PendingTransfers;++I)
            if (!(Return.Transfers[I]==Later.Authority().Transfers[I])) return false;
    }
    else Deliveries.Add(Return.Delivery.ToString(),FDelivery{Expected,Return.Transfers.Num()});
    --Pending;
    return true;
}

bool FOGReturnedEffectHistory::EarlierDelivery(const FOGWorldEvent& Event,const FJsonObject& Payload)
{
    FString ActionId;
    if (Event.EventType==TEXT("combat.world_cast_started") &&
        Payload.TryGetStringField(TEXT("action_id"),ActionId))
    {
        if (const auto* Expected=Casts.Find(ActionId))
        {
            if (!IsSpellField(Payload,TEXT("source_unit_id"),Expected->Authority().OriginalPayer.ToString()) ||
                !IsSpellField(Payload,TEXT("skill_id"),Expected->Skill().ToString())) return false;
            Casts.Remove(ActionId);
        }
        return true;
    }
    FString DeliveryId;
    if (Deliveries.IsEmpty() || !Payload.TryGetStringField(TEXT("projectile_id"),DeliveryId)) return true;
    auto* Delivery=Deliveries.Find(DeliveryId);
    if (!Delivery) return true;
    const auto& Application=Delivery->Application;
    const auto& Origin=Application.Authority();
    const auto* Witness=SpellWitness(Payload);
    if (!Witness) return false;
    if (Event.EventType==TEXT("combat.world_projectile_launched"))
    {
        if (Delivery->PendingTransfers!=0 || !MatchesDelivery(Application,Payload,*Witness,Origin.OriginalPayer) ||
            !IsSpellField(*Witness,TEXT("operation"),TEXT("launch"))) return false;
        const auto CastId=Origin.OriginalAction.ToString();
        if (const auto* Other=Casts.Find(CastId))
        {
            if (Other->Skill()!=Application.Skill() || Other->Version()!=Application.Version() ||
                Other->Key()!=Application.Key() || Other->Authority().OriginalPayer!=Origin.OriginalPayer) return false;
        }
        else Casts.Add(CastId,Application);
        Deliveries.Remove(DeliveryId);
        return true;
    }

    // Consume this exact spell's intervening field receipts, backwards.
    // Repeated transfers, including a return to the original payer, retain
    // their identity even if the current owner is the same at both ends.
    if (Event.EventType!=TEXT("combat.world_projectile_contact")) return false;
    const auto Owner=Delivery->PendingTransfers?
        Origin.Transfers[Delivery->PendingTransfers-1].NewOwner:Origin.OriginalPayer;
    FString Next,Prior;
    if (!Witness->TryGetStringField(TEXT("controlling_owner_id"),Prior)) return false;
    if (!Witness->TryGetStringField(TEXT("next_controlling_owner_id"),Next) || Next==Prior)
        return MatchesDelivery(Application,Payload,*Witness,Owner);
    if (Delivery->PendingTransfers<=0 || !SpellFlag(*Witness,TEXT("field_intercepted")) ||
        !SpellFlag(*Witness,TEXT("field_returned"))) return false;
    const auto& Edge=Origin.Transfers[Delivery->PendingTransfers-1];
    if (!MatchesDelivery(Application,Payload,*Witness,Edge.PriorOwner) || Next!=Edge.NewOwner.ToString() ||
        !IsSpellField(*Witness,TEXT("observation_ordinal_exact"),LexToString(Edge.Observation)) ||
        !IsSpellField(*Witness,TEXT("hit_field_instance_id"),Edge.FieldInstance.ToString())) return false;
    --Delivery->PendingTransfers;
    return true;
}

bool FOGReturnedEffectHistory::Observe(const FOGWorldEvent& Event,const FJsonObject& Payload)
{
    if (!EarlierDelivery(Event,Payload)) return false;
    if ((Latest.IsEmpty() && Contributions.IsEmpty()) || !Payload.HasField(TEXT("native_effect_applications"))) return true;
    const TArray<TSharedPtr<FJsonValue>>* Rows=nullptr;
    if (!Payload.TryGetArrayField(TEXT("native_effect_applications"),Rows) || !Rows) return false;
    for (int32 Index=Rows->Num()-1;Index>=0;--Index)
    {
        const auto& Value=(*Rows)[Index];
        const TSharedPtr<FJsonObject>* Saved=nullptr;
        if (!Value || !Value->TryGetObject(Saved) || !Saved || !Saved->IsValid()) return false;
        const auto& Row=**Saved;
        FString Holder,Instance,Ordinal;
        if (!Row.TryGetStringField(TEXT("target_id"),Holder) || !Row.TryGetStringField(TEXT("instance_id"),Instance) ||
            !Row.TryGetStringField(TEXT("sequence_exact"),Ordinal))
        {
            if (Row.HasField(TEXT("returned_application"))) return false;
            continue;
        }
        int64 Sequence=-1;
        if (!LexTryParseString(Sequence,*Ordinal) || Sequence<0 || LexToString(Sequence)!=Ordinal)
        {
            if (Row.HasField(TEXT("returned_application"))) return false;
            continue;
        }
        const FString Id=Holder+TEXT("|")+Instance;
        if (const auto* Expected=Latest.Find(Id))
        {
            if (!Accept(*Expected,Row,Sequence,Event,Payload)) return false;
            Latest.Remove(Id);
        }
        if (const auto* Expected=Contributions.Find(Sequence))
        {
            if (!Accept(*Expected,Row,Sequence,Event,Payload)) return false;
            Contributions.Remove(Sequence);
        }
    }
    return true;
}
