#include "OGQualifiedVitality.h"
#include "Combat/OGCombatActionJournal.h"

#include "Progression/OGCharacterAdvancementService.h"
#include "World/OGSovereigntyJson.h"

namespace OGQualifiedVitality
{
using namespace OGSovereigntyJson;
namespace
{
using FReceipt=TSharedPtr<FJsonObject>;
FReceipt Object(const FReceipt& Parent,const TCHAR* Key)
{
    const FReceipt* Child=nullptr;
    return Parent && Parent->TryGetObjectField(Key,Child) && Child?*Child:FReceipt();
}
bool Same(const FReceipt& Value,const TCHAR* Key,const FString& Expected)
{
    FString Text; return Value && Value->TryGetStringField(Key,Text) && Text==Expected;
}
bool Number(const FReceipt& Row,const TCHAR* Exact,const TCHAR* Display,FOGLargeNumber& Value)
{
    FString Text;
    return Row && Row->TryGetStringField(Exact,Text) && FOGLargeNumber::TryParseExactString(Text,Value) &&
        Value.GetSign()>=0 && Value.ToExactString()==Text && (!Display || Same(Row,Display,Value.ToDebugString()));
}
bool Precedes(const IOGWorldStore& Store,const FOGEntityId& First,const FOGEntityId& Last,FString& Error)
{
    bool Comparable=false,Earlier=false;
    return First!=Last && Store.WasEventAppendedBefore(First,Last,Comparable,Earlier,Error) && Comparable && Earlier;
}
}

bool Capture(IOGWorldStore& Store,const UOGCharacterAdvancementDefinition& Rule,
    const FOGCharacterAdvancementRequest& Request,FJsonObject& Qualification,FString& Error)
{
    auto Terms=MakeShared<FJsonObject>();
    for (int32 Index=0;Index<Rule.Operations.Num();++Index)
    {
        const auto& Operation=Rule.Operations[Index];
        if (Operation.Kind!=EOGCharacterAdvancementOperation::Recovery ||
            (Operation.HealthRestoration.IsZero() && Operation.HealthRestorationBps==0)) continue;
        const auto IdOfOperation=StableId(TEXT("character_advancement_operation"),Request.RequestId.ToString()+TEXT(":")+LexToString(Index));
        auto Term=MakeShared<FJsonObject>();
        Term->SetNumberField(TEXT("operation_index"),Index);
        Term->SetStringField(TEXT("amount_exact"),Operation.HealthRestoration.ToExactString());
        Term->SetNumberField(TEXT("maximum_health_bps"),Operation.HealthRestorationBps);
        // A prior operation can change the actual maximum. Bind the rule
        // now; mark its use only if the operation encounters retained digits.
        if (Operation.HealthRestorationBps>0 && Operation.HealthRestorationBps<10000)
            Term->SetStringField(TEXT("sparse_share_contract"),ShareSchema);
        Term->SetBoolField(TEXT("permits_zero"),Operation.bPermitResurrection);
        Terms->SetObjectField(IdOfOperation.ToString(),Term);
    }
    if (Terms->Values.IsEmpty()) return true;
    FOGEntityId Life; bool Found=false;
    if (!FOGCombatVitalityService::TryReadCurrentLife(Store,Request.SubjectId,Found,Life,Error) || !Found)
    { if (Error.IsEmpty()) Error=TEXT("Recovery requires the exact individual and current life before qualification."); return false; }
    Qualification.SetStringField(TEXT("recovery_schema"),Schema);
    Qualification.SetStringField(TEXT("recovery_life_id"),Life.ToString());
    Qualification.SetStringField(TEXT("advancement_request_id"),Request.RequestId.ToString());
    Qualification.SetObjectField(TEXT("health_terms"),Terms);
    return true;
}

bool Resolve(FOGStoredCombatVitality Saved,const FOGLargeNumber& Amount,int32 MaximumHealthBps,
    FOGLargeNumber& After,FString& Error)
{
    if (!Saved.CurrentHp.HasValidExactEncoding() || Saved.CurrentHp.GetSign()<0 ||
        !Saved.MaximumHpAtCommit.HasValidExactEncoding() || Saved.MaximumHpAtCommit.GetSign()<=0 ||
        !Amount.HasValidExactEncoding() || Amount.GetSign()<0 || MaximumHealthBps<0 || MaximumHealthBps>10000 ||
        (MaximumHealthBps>0)!=Amount.IsZero())
    { Error=TEXT("An exact restoration needs either a positive amount or a share of the actual maximum."); return false; }
    if (FOGLargeNumber::Compare(Saved.CurrentHp,Saved.MaximumHpAtCommit)>0) Saved.CurrentHp=Saved.MaximumHpAtCommit;
    if (MaximumHealthBps>0)
    {
        if (!FOGCombatVitalityService::TryResolveRestoredHealth(Saved,MaximumHealthBps,After,Error)) return false;
    }
    else if (!FOGLargeNumber::TryAccumulateUpTo(Saved.CurrentHp,Amount,Saved.MaximumHpAtCommit,After))
    { Error=TEXT("Authored recovery cannot retain its exact health consequence."); return false; }
    if (After.GetSign()<=0)
    { Error=TEXT("The authored mechanism did not restore actual positive vitality."); return false; }
    return true;
}

bool PreviousConsumable(const IOGWorldStore& Store,const FOGStoredCombatVitality& Saved,
    const FOGWorldEvent& Event,const FReceipt& Payload,const FReceipt& Delta,
    TOptional<FOGStoredCombatVitality>& Out,FString& Error)
{
    Out.Reset();
    const auto Share=Object(Payload,TEXT("retained_health_share"));
    FOGStoredCombatVitality Prior=Saved;
    FName Type; FOGEntityId Primary; bool Found=false;
    int64 Bps=-1,Scheme=-1; FOGLargeNumber Expected;
    FString Fingerprint,Action;
    if (!Share || Saved.ReceiptSchema!=2 || !Saved.MaximumHpAtCommit.HasExactAccumulation() ||
        !Same(Share,TEXT("schema"),ShareSchema) ||
        !Same(Payload,TEXT("ruler_id"),Event.PrimaryEntity.ToString()) ||
        !Payload->TryGetStringField(TEXT("action_id"),Action) || !FOGContentId(Action).IsValid() ||
        !Payload->TryGetStringField(TEXT("definition_fingerprint"),Fingerprint) || Fingerprint.IsEmpty() ||
        !Same(Share,TEXT("action_id"),Action) || !Same(Share,TEXT("definition_fingerprint"),Fingerprint) ||
        !Same(Share,TEXT("life_id"),Saved.LifeId.ToString()) ||
        !Same(Share,TEXT("identity_id"),Saved.IdentityId.ToString()) ||
        !Same(Share,TEXT("version_id"),Saved.VersionId.ToString()) ||
        !Integer(Share,TEXT("maximum_health_bps"),Bps,-1) || Bps<=0 || Bps>=10000 ||
        !Integer(Share,TEXT("previous_vitality_schema"),Scheme,-1) || (Scheme!=1 && Scheme!=2) ||
        !Id(Share,TEXT("previous_vitality_receipt_id"),Prior.ReceiptId) ||
        !Store.TryReadWorldEventIdentity(Prior.ReceiptId,Found,Type,Primary,Prior.WorldTick,Error) ||
        !Found || Prior.WorldTick<0 || Prior.WorldTick>Event.WorldTick ||
        !Precedes(Store,Prior.ReceiptId,Event.EventId,Error) ||
        !Number(Delta,TEXT("hp_exact_before"),TEXT("hp_before"),Prior.CurrentHp) || Prior.CurrentHp.GetSign()<=0 ||
        FOGLargeNumber::Compare(Prior.CurrentHp,Saved.CurrentHp)>=0 ||
        FOGLargeNumber::Compare(Saved.CurrentHp,Saved.MaximumHpAtCommit)>0 ||
        !FOGCombatVitalityService::TryResolveRestoredHealth(Prior,static_cast<int32>(Bps),Expected,Error) ||
        Expected!=Saved.CurrentHp) return false;
    Prior.ReceiptSchema=static_cast<int32>(Scheme);
    Out=MoveTemp(Prior);
    return true;
}

bool Previous(const IOGWorldStore& Store,const FOGStoredCombatVitality& Saved,const FOGWorldEvent& Event,
    const FReceipt& Payload,const FOGWorldEvent& Qualification,TOptional<FOGStoredCombatVitality>& Out,FString& Error)
{
    Out.Reset();
    FReceipt Proof;
    if (!Read(Qualification.PayloadJson,Proof,Error)) return false;
    if (!Payload->HasField(TEXT("recovery_schema")) && !Proof->HasField(TEXT("recovery_schema")))
        return !Proof->HasField(TEXT("health_terms")) && !Payload->HasField(TEXT("previous_vitality_schema")) &&
            !Payload->HasField(TEXT("health_share_arithmetic")) &&
            !Payload->HasField(TEXT("restored_from_zero")) && !Payload->HasField(TEXT("canonical_life_transition"));

    const auto Terms=Object(Proof,TEXT("health_terms"));
    const auto Term=Object(Terms,*Event.EventId.ToString());
    FOGEntityId RequestId,OriginalSource,PriorId;
    int64 Index=-1,Scheme=-1,Bps=-1,ActualBps=-1; bool PermitsZero=false,ClaimedPermit=false;
    FOGLargeNumber Amount; FString Definition;
    if (!Term || !Same(Payload,TEXT("recovery_schema"),Schema) || !Same(Proof,TEXT("recovery_schema"),Schema) ||
        Saved.ReceiptSchema!=2 || !Same(Payload,TEXT("source_event_id"),Qualification.EventId.ToString()) ||
        !Same(Payload,TEXT("life_id"),Saved.LifeId.ToString()) ||
        !Same(Proof,TEXT("subject_id"),Saved.EntityId.ToString()) ||
        !Same(Proof,TEXT("recovery_life_id"),Saved.LifeId.ToString()) ||
        !Proof->TryGetStringField(TEXT("definition_id"),Definition) || !FOGContentId(Definition).IsValid() ||
        !Same(Object(Proof,TEXT("definition_provenance")),TEXT("definition_id"),Definition) ||
        !Same(Object(Proof,TEXT("definition_provenance")),TEXT("definition_system"),UOGCharacterAdvancementDefinition::SystemId().ToString()) ||
        !Id(Proof,TEXT("advancement_request_id"),RequestId) ||
        StableId(TEXT("character_advancement_qualification"),RequestId.ToString())!=Qualification.EventId ||
        !Integer(Term,TEXT("operation_index"),Index,-1) || Index<0 || Index>MAX_int32 ||
        StableId(TEXT("character_advancement_operation"),RequestId.ToString()+TEXT(":")+LexToString(Index))!=Event.EventId ||
        !Number(Term,TEXT("amount_exact"),nullptr,Amount) || !Same(Payload,TEXT("authored_amount_exact"),Amount.ToExactString()) ||
        !Integer(Term,TEXT("maximum_health_bps"),Bps,-1) || Bps<0 || Bps>10000 ||
        !Integer(Payload,TEXT("authored_maximum_health_bps"),ActualBps,-1) || ActualBps!=Bps ||
        !Term->TryGetBoolField(TEXT("permits_zero"),PermitsZero) ||
        !Payload->TryGetBoolField(TEXT("permits_zero"),ClaimedPermit) || PermitsZero!=ClaimedPermit ||
        !Id(Payload,TEXT("previous_vitality_receipt_id"),PriorId) || !Event.RelatedEntities.Contains(PriorId) ||
        !Integer(Payload,TEXT("previous_vitality_schema"),Scheme,-1) || (Scheme!=1 && Scheme!=2) ||
        !Id(Proof,TEXT("source_event_id"),OriginalSource) || !Qualification.RelatedEntities.Contains(OriginalSource) ||
        !Precedes(Store,OriginalSource,Qualification.EventId,Error) ||
        !Precedes(Store,Qualification.EventId,Event.EventId,Error) || !Precedes(Store,PriorId,Event.EventId,Error))
        return false;
    bool Found=false; FOGWorldEvent Source;
    if (!Store.TryReadWorldEvent(OriginalSource,Found,Source,Error) || !Found || Source.EventId!=OriginalSource ||
        Source.WorldTick<0 || Source.WorldTick>Event.WorldTick ||
        (Source.PrimaryEntity!=Saved.EntityId && !Source.RelatedEntities.Contains(Saved.EntityId))) return false;

    const TArray<TSharedPtr<FJsonValue>>* Rows=nullptr;
    if (!Payload->TryGetArrayField(TEXT("unit_deltas"),Rows) || !Rows || Rows->Num()!=1 || !(*Rows)[0] ||
        (*Rows)[0]->Type!=EJson::Object) return false;
    const auto Row=(*Rows)[0]->AsObject();
    FOGStoredCombatVitality Prior=Saved; Prior.ReceiptId=PriorId; Prior.ReceiptSchema=static_cast<int32>(Scheme);
    FName Type; FOGEntityId Primary; bool FromZero=false,CompatibilityFlag=false,LifeTransition=false,HealthGained=false;
    if (!Store.TryReadWorldEventIdentity(PriorId,Found,Type,Primary,Prior.WorldTick,Error) || !Found ||
        Prior.WorldTick<0 || Prior.WorldTick>Event.WorldTick ||
        !Number(Row,TEXT("hp_exact_before"),TEXT("hp_before"),Prior.CurrentHp) ||
        !Number(Row,TEXT("max_hp_exact_before"),TEXT("max_hp_before"),Prior.MaximumHpAtCommit) ||
        Prior.MaximumHpAtCommit.GetSign()<=0 || FOGLargeNumber::Compare(Prior.CurrentHp,Prior.MaximumHpAtCommit)>0 ||
        !Payload->TryGetBoolField(TEXT("restored_from_zero"),FromZero) || FromZero!=Prior.CurrentHp.IsZero() ||
        !Payload->TryGetBoolField(TEXT("resurrection"),CompatibilityFlag) || CompatibilityFlag!=FromZero ||
        !Payload->TryGetBoolField(TEXT("canonical_life_transition"),LifeTransition) || LifeTransition ||
        !Payload->TryGetBoolField(TEXT("health_gained"),HealthGained) ||
        HealthGained!=(FOGLargeNumber::Compare(Saved.CurrentHp,Prior.CurrentHp)>0) ||
        (FromZero && !PermitsZero)) return false;

    if (Payload->HasField(TEXT("live_combat_receipt_id")) || Payload->HasField(TEXT("live_ruler_id")))
    {
        FOGEntityId Ruler,Boundary; FOGWorldEvent Contact; FReceipt Body;
        if (FromZero || PermitsZero || Saved.MaximumHpAtCommit!=Prior.MaximumHpAtCommit ||
            !Id(Payload,TEXT("live_combat_receipt_id"),Boundary) || !Id(Payload,TEXT("live_ruler_id"),Ruler) ||
            !Event.RelatedEntities.Contains(Boundary) || !Event.RelatedEntities.Contains(Ruler) ||
            !Store.TryReadWorldEvent(Boundary,Found,Contact,Error) || !Found || Contact.EventId!=Boundary ||
            Contact.PrimaryEntity!=Ruler || !FOGCombatActionJournal::IsEncounterReceipt(Contact.EventType) ||
            Contact.WorldTick<0 || Contact.WorldTick>Event.WorldTick || !Precedes(Store,Boundary,Event.EventId,Error) ||
            !Read(Contact.PayloadJson,Body,Error) || !Same(Body,TEXT("battle_id"),Saved.BattleId.ToString())) return false;
    }
    auto Effective=Prior; Effective.MaximumHpAtCommit=Saved.MaximumHpAtCommit;
    FOGLargeNumber Expected;
    const bool Conditional=Term->HasField(TEXT("sparse_share_contract"));
    const bool Marked=Payload->HasField(TEXT("health_share_arithmetic"));
    const bool SparsePartial=Bps>0 && Bps<10000 && Effective.MaximumHpAtCommit.HasExactAccumulation();
    if ((Conditional && (Bps<=0 || Bps>=10000 || !Same(Term,TEXT("sparse_share_contract"),ShareSchema))) ||
        Marked!=(Conditional && SparsePartial) || (Marked && !Same(Payload,TEXT("health_share_arithmetic"),ShareSchema)))
        return false;
    if (!Conditional && SparsePartial)
    {
        // An immutable pre-contract receipt used the formula projection.
        // Never reinterpret that historical resolution under the new rule.
        if (!Amount.IsZero()) return false;
        if (FOGLargeNumber::Compare(Effective.CurrentHp,Effective.MaximumHpAtCommit)>0)
            Effective.CurrentHp=Effective.MaximumHpAtCommit;
        const auto Grant=FOGLargeNumber::ScaleByBasisPoints(Effective.MaximumHpAtCommit,static_cast<int32>(Bps));
        if (!FOGLargeNumber::TryAccumulateUpTo(Effective.CurrentHp,Grant,Effective.MaximumHpAtCommit,Expected) ||
            Expected.GetSign()<=0) return false;
    }
    else if (!Resolve(Effective,Amount,static_cast<int32>(Bps),Expected,Error)) return false;
    if (Expected!=Saved.CurrentHp) return false;
    Out=MoveTemp(Prior);
    return true;
}
}
