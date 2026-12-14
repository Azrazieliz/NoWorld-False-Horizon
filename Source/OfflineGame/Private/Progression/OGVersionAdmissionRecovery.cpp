#include "OGPreparedVersionTransition.h"
#include "Combat/OGCombatActionJournal.h"
#include "Combat/OGCombatVitalityService.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "UObject/Class.h"
#include "Combat/OGCombatResourceDefinition.h"
#include "Dom/JsonObject.h"
#include "Progression/OGCharacterVersionTransitionDefinition.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

namespace OGVersionReceipt
{
bool Exact(const FJsonObject& Row,const TCHAR* Field,const FString& Expected)
{
    FString Value;
    return Row.HasTypedField<EJson::String>(Field) && Row.TryGetStringField(Field,Value) &&
        Value.Equals(Expected,ESearchCase::CaseSensitive);
}

bool ReadEntity(const FJsonObject& Row,const TCHAR* Field,FOGEntityId& Id)
{
    FString Text;
    return Row.TryGetStringField(Field,Text) && FGuid::ParseExact(Text,EGuidFormats::DigitsWithHyphensLower,Id.Value) &&
        Id.IsValid() && Exact(Row,Field,Id.ToString());
}

bool Count(const FJsonObject& Row,const TCHAR* Field,int64& Number)
{
    FString Text;
    return Row.HasTypedField<EJson::String>(Field) && Row.TryGetStringField(Field,Text) &&
        LexTryParseString(Number,*Text) && Number>=0 && Text==LexToString(Number);
}

bool SameValue(const FJsonObject& A,const FJsonObject& B,const TCHAR* Field,FOGLargeNumber& Value)
{
    FString Text;
    return A.TryGetStringField(Field,Text) && Exact(A,Field,Text) && Exact(B,Field,Text) &&
        FOGLargeNumber::TryParseExactString(Text,Value) && Value.GetSign()>0 &&
        Value.ToExactString().Equals(Text,ESearchCase::CaseSensitive);
}

bool Resources(const FJsonObject& Row,const TCHAR* Field,TMap<FOGContentId,int64>& Meters)
{
    const TArray<TSharedPtr<FJsonValue>>* Values=nullptr;
    auto* Registry=UOGDefinitionLibrary::Get();
    if (!Registry || !Row.TryGetArrayField(Field,Values) || !Values) return false;
    for (const auto& Value:*Values)
    {
        const auto Entry=Value && Value->Type==EJson::Object?Value->AsObject():TSharedPtr<FJsonObject>();
        FString Id; int64 Amount=0,Maximum=0;
        if (!Entry || !Entry->TryGetStringField(TEXT("resource_id"),Id) ||
            !Count(*Entry,TEXT("value_exact"),Amount) || !Count(*Entry,TEXT("maximum_exact"),Maximum) ||
            Amount>Maximum) return false;
        const FOGContentId Resource(Id);
        if (!Resource.IsValid() || Meters.Contains(Resource)) return false;
        Meters.Add(Resource,Amount);
    }
    return true;
}

bool MatchConsequences(const FJsonObject& Receipt,const FJsonObject& Event,const FOGEntityId& Subject,
    const UOGCharacterVersionTransitionDefinition& Rule,const FOGVersionEncounterTerms& Terms)
{
    const TArray<TSharedPtr<FJsonValue>>* Rows=nullptr;
    if (!Receipt.TryGetArrayField(TEXT("unit_deltas"),Rows) || !Rows || Rows->Num()!=1) return false;
    const auto& Value=(*Rows)[0];
    const auto Row=Value && Value->Type==EJson::Object?Value->AsObject():TSharedPtr<FJsonObject>();
    FOGLargeNumber Hp,HpAfter,Maximum,MaximumAfter;
    FString Before,After;
    if (!Row || !Exact(*Row,TEXT("unit_id"),Subject.ToString()) ||
        !Exact(*Row,TEXT("identity_id"),Rule.IdentityId.ToString()) ||
        !Exact(*Row,TEXT("version_before"),Rule.FromVersionId.ToString()) ||
        !Exact(*Row,TEXT("version_after"),Rule.ToVersionId.ToString()) ||
        !Row->TryGetStringField(TEXT("next_action_before"),Before) || !Row->TryGetStringField(TEXT("next_action_after"),After) ||
        Before!=After || !SameValue(*Row,Event,TEXT("hp_exact_before"),Hp) ||
        !SameValue(*Row,Event,TEXT("hp_exact_after"),HpAfter) ||
        !SameValue(*Row,Event,TEXT("max_hp_exact_before"),Maximum) ||
        !SameValue(*Row,Event,TEXT("max_hp_exact_after"),MaximumAfter) ||
        FOGLargeNumber::Compare(Hp,Maximum)>0 ||
        HpAfter!=(FOGLargeNumber::Compare(Hp,MaximumAfter)>0?MaximumAfter:Hp)) return false;
    const TArray<TSharedPtr<FJsonValue>>* Charges=nullptr;
    TMap<FOGContentId,int64> Original,Final;
    if (!Event.TryGetArrayField(TEXT("battle_costs"),Charges) || !Charges || Charges->Num()!=Terms.Costs.Num() ||
        !Resources(*Row,TEXT("battle_resources_before"),Original) ||
        !Resources(*Row,TEXT("battle_resources_after"),Final)) return false;
    TSet<FOGContentId> Debited;
    for (int32 Index=0;Index<Charges->Num();++Index)
    {
        const auto& Cost=Terms.Costs[Index]; const auto& Entry=(*Charges)[Index];
        const auto Charge=Entry && Entry->Type==EJson::Object?Entry->AsObject():TSharedPtr<FJsonObject>();
        const auto* Start=Original.Find(Cost.ResourceId); const auto* End=Final.Find(Cost.ResourceId);
        if (!Charge || !Start || !End || *Start<Cost.Amount || *End!=*Start-Cost.Amount ||
            !Exact(*Charge,TEXT("resource_id"),Cost.ResourceId.ToString()) ||
            !Exact(*Charge,TEXT("amount_exact"),LexToString(Cost.Amount)) ||
            !Exact(*Charge,TEXT("before_exact"),LexToString(*Start)) ||
            !Exact(*Charge,TEXT("after_exact"),LexToString(*End))) return false;
        Debited.Add(Cost.ResourceId);
    }
    for (const auto& Pair:Original)
        if (!Final.Contains(Pair.Key) || (!Debited.Contains(Pair.Key) && Final.FindRef(Pair.Key)!=Pair.Value)) return false;
    for (const auto& Pair:Final)
        if (!Original.Contains(Pair.Key))
        {
            auto* Registry=UOGDefinitionLibrary::Get();
            const auto* Definition=Registry?Cast<UOGCombatResourceDefinition>(
                Registry->Resolve(TEXT("combat_resource"),Pair.Key)):nullptr;
            if (!Definition || Definition->Specification.ResourceId!=Pair.Key ||
                !Definition->Specification.bHasEarnedAdmissionValue ||
                Definition->Specification.EarnedAdmissionValue!=Pair.Value) return false;
        }
    return true;
}
}

bool FOGPreparedVersionTransition::VerifyPreparation(const FJsonObject& Payload,const FOGEntityId& Transition,FString& Error)
{
    using namespace OGVersionReceipt;
    const auto Invalid=[&](){Error=TEXT("The acquired Version lacks a complete staged native rig and capability witness."); return false;};
    bool Live=false; double Parts=0,Layers=0; FString Rig,ActorClass;
    const TArray<TSharedPtr<FJsonValue>>* Native=nullptr;
    const TArray<TSharedPtr<FJsonValue>>* Capabilities=nullptr;
    if (!Exact(Payload,TEXT("transition_id"),Transition.ToString()) ||
        !Exact(Payload,TEXT("prepared_transition_id"),Transition.ToString()) ||
        !Payload.HasTypedField<EJson::Boolean>(TEXT("prepared_live_body")) ||
        !Payload.TryGetBoolField(TEXT("prepared_live_body"),Live) || !Live ||
        !Payload.TryGetStringField(TEXT("prepared_actor_class"),ActorClass) || ActorClass.IsEmpty() ||
        !Payload.TryGetStringField(TEXT("prepared_rig"),Rig) || Rig.TrimStartAndEnd().IsEmpty() || Rig==TEXT("None") ||
        !Payload.TryGetNumberField(TEXT("prepared_assembly_parts"),Parts) || !FMath::IsFinite(Parts) ||
        Parts<1 || Parts>MAX_int32 || Parts!=static_cast<int32>(Parts) ||
        !Payload.TryGetNumberField(TEXT("prepared_pose_layers"),Layers) || !FMath::IsFinite(Layers) ||
        Layers<0 || Layers>MAX_int32 || Layers!=static_cast<int32>(Layers) ||
        !Payload.TryGetArrayField(TEXT("prepared_native_parts"),Native) || !Native ||
        !Payload.TryGetArrayField(TEXT("prepared_capabilities"),Capabilities) || !Capabilities) return Invalid();
    FString Previous;
    for (const auto& Value:*Capabilities)
    {
        FString Name;
        if (!Value || Value->Type!=EJson::String || !Value->TryGetString(Name) || Name.IsEmpty() || Name==TEXT("None") ||
            (!Previous.IsEmpty() && Previous.Compare(Name,ESearchCase::CaseSensitive)>=0)) return Invalid();
        Previous=MoveTemp(Name);
    }
    TSet<FOGContentId> Seen;
    for (const auto& Value:*Native)
    {
        const auto Row=Value && Value->Type==EJson::Object?Value->AsObject():TSharedPtr<FJsonObject>();
        FString Part,Tag;
        if (!Row || !Row->TryGetStringField(TEXT("part_id"),Part) || !FOGContentId(Part).IsValid() ||
            Seen.Contains(FOGContentId(Part)) || !Row->TryGetStringField(TEXT("tag"),Tag) ||
            Tag.IsEmpty() || Tag==TEXT("None") || !Row->HasTypedField<EJson::Boolean>(TEXT("present"))) return Invalid();
        Seen.Add(FOGContentId(Part));
    }
    return true;
}

void FOGPreparedVersionTransition::GatherHistory(const FOGTurnBattle& Battle,TMap<FOGEntityId,int32>& Remaining)
{
    Remaining.Reset();
    for (const auto& Pair:Battle.NativeKitAdmissionHistory)
        for (int32 Index=Pair.Value.Num()-1;Index>=0;--Index)
            if (Pair.Value[Index].TransitionId.IsValid())
            { Remaining.Add(Pair.Key,Index); break; }
}

bool FOGPreparedVersionTransition::VerifyHistoricalEdge(IOGWorldStore& Store,const FOGTurnBattle& Battle,
    const FOGWorldEvent& Receipt,const FJsonObject& Payload,TMap<FOGEntityId,int32>& Remaining,FString& Error)
{
    using namespace OGVersionReceipt;
    const auto Invalid=[&]()
    { Error=TEXT("A retained form no longer matches its unique acquired operation, prior encounter and resulting kit."); return false; };
    const TSharedPtr<FJsonObject>* Proof=nullptr; FOGEntityId Subject;
    if (Receipt.EventType!=TEXT("combat.earned_kits_admitted") || Payload.HasField(TEXT("action_id")) ||
        Payload.HasField(TEXT("earned_kit_admission")) || !Payload.TryGetObjectField(TEXT("version_transition"),Proof) ||
        !Proof || !Proof->IsValid() || !Exact(**Proof,TEXT("schema"),TEXT("noworld.earned_version_admission.v1")) ||
        !ReadEntity(**Proof,TEXT("manifestation_id"),Subject) || !Receipt.RelatedEntities.Contains(Subject)) return Invalid();
    const auto* Unit=Battle.FindUnit(Subject);
    const auto* Prior=Battle.NativeKitAdmissionHistory.Find(Subject);
    const auto* Cursor=Remaining.Find(Subject);
    if (!Unit || !Cursor || !Prior || !Prior->IsValidIndex(*Cursor)) return Invalid();
    const int32 Index=*Cursor; const auto& Edge=(*Prior)[Index];
    const auto& Next=Prior->IsValidIndex(Index+1)?(*Prior)[Index+1].Skills:Unit->SkillSet;
    const auto& Authority=Prior->IsValidIndex(Index+1)?(*Prior)[Index+1].AuthorityJson:Unit->EffectiveKitAuthorityJson;
    if (Receipt.EventId!=Edge.CombatReceiptId || !Exact(**Proof,TEXT("transition_id"),Edge.TransitionId.ToString()) ||
        !Exact(**Proof,TEXT("previous_authority_json"),Edge.AuthorityJson) ||
        !Exact(**Proof,TEXT("admitted_authority_json"),Authority) ||
        !Exact(Payload,TEXT("previous_combat_receipt_id"),Edge.PriorCombatReceiptId.ToString())) return Invalid();
    bool Found=false; FOGWorldEvent Event;
    if (!Store.TryReadWorldEvent(Edge.TransitionId,Found,Event,Error)) return false;
    const auto BattleId=Battle.GetState().BattleId;
    TSharedPtr<FJsonObject> Record;
    if (!Found || Event.EventId!=Edge.TransitionId || Event.EventType!=TEXT("character.version_transition") ||
        Event.PrimaryEntity!=Subject || Event.WorldTick!=Receipt.WorldTick ||
        !Event.RelatedEntities.Contains(Receipt.PrimaryEntity) || !Event.RelatedEntities.Contains(BattleId) ||
        !Exact(**Proof,TEXT("transition_event_json"),Event.PayloadJson) ||
        !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Event.PayloadJson),Record) || !Record ||
        !VerifyPreparation(*Record,Edge.TransitionId,Error)) return Invalid();
    auto* Registry=UOGDefinitionLibrary::Get();
    const auto* Rule=Registry?Cast<UOGCharacterVersionTransitionDefinition>(
        Registry->Resolve(TEXT("character_version_transition"),Edge.VersionRuleId)):nullptr;
    double Mode=-1,After=-1; int64 Unlocked=-1,PreviousRevision=-1; FOGEntityId PriorVitality;
    if (!Rule || !Rule->ValidateDefinition(Error) || Rule->DefinitionId!=Edge.VersionRuleId ||
        Rule->IdentityId!=Unit->IdentityId || Rule->FromVersionId!=Edge.Skills.CurrentForm || Rule->ToVersionId!=Next.CurrentForm ||
        !Exact(*Record,TEXT("battle_id"),BattleId.ToString()) ||
        !Exact(*Record,TEXT("manifestation_id"),Subject.ToString()) ||
        !Exact(*Record,TEXT("owner_id"),Receipt.PrimaryEntity.ToString()) ||
        !Exact(*Record,TEXT("identity_id"),Rule->IdentityId.ToString()) ||
        !Exact(*Record,TEXT("rule_id"),Edge.VersionRuleId.ToString()) ||
        !Exact(*Record,TEXT("from_version"),Rule->FromVersionId.ToString()) ||
        !Exact(*Record,TEXT("to_version"),Rule->ToVersionId.ToString()) ||
        !Exact(*Record,TEXT("acquired_form"),Rule->RequiredFormId.ToString()) ||
        !Count(*Record,TEXT("form_unlocked_tick_exact"),Unlocked) || Unlocked>Event.WorldTick ||
        !Exact(*Record,TEXT("combat_admission_id"),Receipt.EventId.ToString()) ||
        !Exact(*Record,TEXT("prior_combat_receipt_id"),Edge.PriorCombatReceiptId.ToString()) ||
        !Exact(*Record,TEXT("life_id"),Edge.TransitionLifeId.ToString()) ||
        !ReadEntity(*Record,TEXT("prior_vitality_receipt_id"),PriorVitality) ||
        !Exact(*Record,TEXT("combat_sequence_exact"),LexToString(Edge.TransitionSequence)) ||
        !Count(*Record,TEXT("kit_revision_before_exact"),PreviousRevision) || PreviousRevision>=Edge.TransitionRevision ||
        !Exact(*Record,TEXT("kit_revision_after_exact"),LexToString(Edge.TransitionRevision)) ||
        !Payload.TryGetNumberField(TEXT("mode_before"),Mode) || !Payload.TryGetNumberField(TEXT("mode_after"),After) ||
        Mode!=After) return Invalid();
    const auto* Terms=Rule->SettledEncounterTerms.FindByPredicate([&](const auto& Row){return static_cast<uint8>(Row.Mode)==Mode;});
    if (!Terms || !MatchConsequences(Payload,*Record,Subject,*Rule,*Terms)) return Invalid();
    int32 Previous=Index-1;
    while (Previous>=0 && !(*Prior)[Previous].TransitionId.IsValid()) --Previous;
    if (Previous<0) Remaining.Remove(Subject); else Remaining.FindChecked(Subject)=Previous;
    return true;
}

bool FOGPreparedVersionTransition::VerifyPartySuccession(const UOGGameCoreSubsystem& Core,
    const FOGCombatUnitState& Before,const FOGEntityId& PriorBattle,const FOGEntityId& PriorReceipt,
    const FOGEntityId& CurrentReceipt,FString& Error)
{
    using namespace OGVersionReceipt;
    const auto Invalid=[&]()
    { if (Error.IsEmpty()) Error=TEXT("A party Version change requires the same body and its actual continuing encounter receipts."); return false; };
    const auto* Battle=Core.GetOwnedNativeEncounter();
    auto* Store=Core.GetWorldStore();
    const auto Owner=Core.GetOwnedBattleRulerId();
    if (!Battle || !Store || !Store->IsOpen() || Store->IsWriteTransactionActive() ||
        !Owner.IsValid() || !Before.UnitEntityId.IsValid() || PriorBattle!=Battle->GetState().BattleId ||
        !PriorReceipt.IsValid() || !CurrentReceipt.IsValid() || PriorReceipt==CurrentReceipt ||
        CurrentReceipt!=Core.GetLastNativeBattleReceipt() || Before.EffectiveKitAuthorityJson.IsEmpty()) return Invalid();
    const auto* Actual=Battle->FindUnit(Before.UnitEntityId);
    const auto* History=Battle->NativeKitAdmissionHistory.Find(Before.UnitEntityId);
    if (!Actual || !History || Actual->IdentityId!=Before.IdentityId ||
        Actual->SkillSet.CurrentForm==Before.SkillSet.CurrentForm) return Invalid();

    FOGCharacterManifestationRecord Copy; FOGEntityId Life; bool Found=false;
    FOGCanonicalReadStamp Start,End;
    if (!Store->TryGetCanonicalReadStamp(Start) ||
        !Store->TryReadCharacterManifestation(Before.UnitEntityId,Found,Copy,Error) || !Found ||
        Copy.ManifestationId!=Before.UnitEntityId || Copy.OwningRulerId!=Owner ||
        Copy.IdentityId!=Actual->IdentityId || Copy.ActiveVersionId!=Actual->SkillSet.CurrentForm ||
        !FOGCombatVitalityService::TryReadCurrentLife(*Store,Before.UnitEntityId,Found,Life,Error) ||
        !Found || !Life.IsValid()) return Invalid();

    // Usually the previous notification is the immediate predecessor. If
    // publication was interrupted, permit only the exact skipped suffix of
    // this same journal, not the mere existence of a later matching form.
    TMap<FOGEntityId,int32> Remaining; GatherHistory(*Battle,Remaining);
    FOGEntityId Id=CurrentReceipt;
    int64 Upper=Core.GetCanonicalWorldTick(); int32 Earliest=INDEX_NONE;
    for (;;)
    {
        FOGWorldEvent Event; TSharedPtr<FJsonObject> Data; double Schema=0;
        if (!Store->TryReadWorldEvent(Id,Found,Event,Error) || !Found || Event.EventId!=Id ||
            Event.PrimaryEntity!=Owner || Event.WorldTick<0 || Event.WorldTick>Upper ||
            !Event.RelatedEntities.Contains(PriorBattle) || !FOGCombatActionJournal::IsEncounterReceipt(Event.EventType) ||
            !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Event.PayloadJson),Data) || !Data ||
            !Exact(*Data,TEXT("battle_id"),PriorBattle.ToString()) ||
            !Data->HasTypedField<EJson::Number>(TEXT("combat_receipt_chain_version")) ||
            !Data->TryGetNumberField(TEXT("combat_receipt_chain_version"),Schema) || Schema!=1) return Invalid();
        if (Id==PriorReceipt) break;
        if (Data->HasField(TEXT("version_transition")))
        {
            const TSharedPtr<FJsonObject>* Link=nullptr; FOGEntityId Subject;
            if (!Data->TryGetObjectField(TEXT("version_transition"),Link) || !Link || !*Link ||
                !ReadEntity(**Link,TEXT("manifestation_id"),Subject)) return Invalid();
            if (Subject==Before.UnitEntityId)
            {
                const auto* Index=Remaining.Find(Subject);
                if (!Index || !History->IsValidIndex(*Index) || (*History)[*Index].TransitionLifeId!=Life) return Invalid();
                Earliest=*Index;
            }
            if (!VerifyHistoricalEdge(*Store,*Battle,Event,*Data,Remaining,Error)) return false;
        }
        FOGEntityId Previous; bool Comparable=false,Earlier=false;
        if (!ReadEntity(*Data,TEXT("previous_combat_receipt_id"),Previous) ||
            !Store->WasEventAppendedBefore(Previous,Id,Comparable,Earlier,Error) || !Comparable || !Earlier) return Invalid();
        Upper=Event.WorldTick; Id=Previous;
    }
    if (Earliest==INDEX_NONE) return Invalid();
    // An earlier non-Version kit admission can precede the first missed
    // transition. Never step across another Version to find a convenient match.
    bool Matched=false;
    for (int32 Index=Earliest;Index>=0;--Index)
    {
        const auto& Edge=(*History)[Index];
        if ((Index!=Earliest && Edge.TransitionId.IsValid()) || Edge.Skills.CurrentForm!=Before.SkillSet.CurrentForm) break;
        if (Edge.AuthorityJson==Before.EffectiveKitAuthorityJson &&
            FOGResolvedSkillSet::StaticStruct()->CompareScriptStruct(&Edge.Skills,&Before.SkillSet,0))
        { Matched=true; break; }
    }
    if (!Matched || Core.GetWorldStore()!=Store || Core.GetOwnedNativeEncounter()!=Battle ||
        Core.GetLastNativeBattleReceipt()!=CurrentReceipt || Core.GetOwnedBattleRulerId()!=Owner ||
        !Store->TryGetCanonicalReadStamp(End) || Start!=End) return Invalid();
    return true;
}
