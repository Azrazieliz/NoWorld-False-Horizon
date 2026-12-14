#include "Intelligence/OGIntelligenceOutcomeFeedback.h"
#include "Intelligence/OGIntelligenceDomainConceptContext.h"
#include "World/OGCharacterWorldStateService.h"
#include "Persistence/OGWorldStore.h"
#include "Content/OGDefinitionLibrary.h"
#include "Dom/JsonObject.h"
#include "Misc/SecureHash.h"
#include "Serialization/JsonSerializer.h"

namespace
{
using FObject=TSharedPtr<FJsonObject>;
FOGEntityId Stable(const FString& Text)
{
    FGuid G; FGuid::ParseExact(FMD5::HashAnsiString(*Text),EGuidFormats::Digits,G); return FOGEntityId(G);
}
FOGEntityId Id(const FObject& O,const TCHAR* Key)
{
    FString S; FGuid G;
    return O && O->TryGetStringField(Key,S) && FGuid::Parse(S,G)?FOGEntityId(G):FOGEntityId();
}
bool Parse(const FString& Text,FObject& O,FString& Error)
{
    return UOGDefinitionLibrary::ValidateUnambiguousJson(Text,Error) &&
        FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text),O) && O.IsValid();
}
bool Exact(const FObject& O,const TCHAR* Key,int64& Number)
{
    FString S;
    return O->TryGetStringField(Key,S) && LexTryParseString(Number,*S) && S==LexToString(Number);
}
bool Fail(FString& Error,const TCHAR* Message)
{
    if (Error.IsEmpty()) Error=Message; return false;
}
bool ReadReceipt(IOGWorldStore& Store,const FOGEntityId& Receipt,const FOGEntityId& Perspective,
    FName Type,int64 Tick,FOGWorldEvent& Event,FObject& Body,FString& Error)
{
    bool Found=false;
    if (!Receipt.IsValid() || !Store.TryReadWorldEvent(Receipt,Found,Event,Error)) return false;
    if (!Found || Event.EventId!=Receipt || Event.EventType!=Type || Event.PrimaryEntity!=Perspective ||
        Event.WorldTick<0 || Event.WorldTick>Tick || !Parse(Event.PayloadJson,Body,Error))
        return Fail(Error,TEXT("Intelligence outcome lacks its exact perspective-owned canonical receipt."));
    return true;
}
bool ExplicitlyLinked(const FOGWorldEvent& Cause,const FObject& Body,const FOGEntityId& Node,
    const FOGEntityId& Effect,const FOGEntityId& Request)
{
    if (Cause.EventId==Node || Cause.EventId==Effect || Cause.EventId==Request) return true;
    // A shared character or created object is not proof of causal attribution.
    return Id(Body,TEXT("cause_event_id"))==Node || Id(Body,TEXT("cause_event_id"))==Effect ||
        Id(Body,TEXT("request_id"))==Request;
}

#include "OGInventionOutcome.inl"
}

bool FOGIntelligenceOutcomeFeedback::ProjectNode(IOGWorldStore& Store,const FOGEntityId& Node,
    const FOGEntityId& Job,const FOGEntityId& Thread,const FOGEntityId& Perspective,int64 Tick,
    bool bWorldAuthor,int32& RemainingEffects,const FOGWorldEvent* CurrentCause,FObject& Out,FString& Error)
{
    Out.Reset();
    if (!Job.IsValid() || !Thread.IsValid() || !Perspective.IsValid() || RemainingEffects<0) return false;
    FOGWorldEvent Parent; FObject Body; FString Schema,Operator; bool Applied=false;
    if (!ReadReceipt(Store,Node,Perspective,TEXT("world.strategic_resolved"),Tick,Parent,Body,Error) ||
        !Body->TryGetStringField(TEXT("schema"),Schema) || Schema!=TEXT("noworld.intelligence-plan-node.v1") ||
        Id(Body,TEXT("job_id"))!=Job || Id(Body,TEXT("thread_id"))!=Thread ||
        Id(Body,TEXT("actor_id"))!=Perspective || !Parent.RelatedEntities.Contains(Job) ||
        !Parent.RelatedEntities.Contains(Thread) || !Body->TryGetStringField(TEXT("operator_id"),Operator) ||
        Operator.IsEmpty() || !Body->TryGetBoolField(TEXT("effects_applied"),Applied) || !Applied)
        return Fail(Error,TEXT("Intelligence outcome does not belong to this settled job and thread."));
    Out=MakeShared<FJsonObject>();
    Out->SetStringField(TEXT("node_receipt_id"),Node.ToString());
    Out->SetStringField(TEXT("operator_id"),Operator);
    Out->SetStringField(TEXT("accepted_tick"),LexToString(Parent.WorldTick));
    Out->SetBoolField(TEXT("operation_accepted"),true);
    TArray<TSharedPtr<FJsonValue>> Rows;
    int64 Count=0;
    if (!Body->HasField(TEXT("effect_count_exact")))
    {
        if (Body->HasField(TEXT("construction_inquiry_id")))
            return Fail(Error,TEXT("A reviewed construction requires complete effect evidence."));
        // Legacy node receipt proves acceptance only, not the complete effect set.
        Out->SetBoolField(TEXT("effect_coverage_complete"),false);
        Out->SetStringField(TEXT("coverage_reason"),TEXT("legacy_receipt_without_effect_count"));
        Out->SetArrayField(TEXT("effects"),Rows);
        return true;
    }
    if (!Exact(Body,TEXT("effect_count_exact"),Count) || Count<0 || Count>MAX_int32)
        return Fail(Error,TEXT("Invalid canonical effect count."));
    const TArray<TSharedPtr<FJsonValue>>* Kinds=nullptr;
    if (!Body->TryGetArrayField(TEXT("effect_kinds"),Kinds) || Kinds->Num()!=Count)
        return Fail(Error,TEXT("Canonical node receipt lacks its exact ordered effect kinds."));
    if (Body->HasField(TEXT("construction_inquiry_id")) && Count!=1)
        return Fail(Error,TEXT("An independently reviewed construction has exactly one paid operation."));
    FObject CauseBody;
    if (CurrentCause)
    {
        bool Found=false; FOGWorldEvent ActualCause;
        if (!Store.TryReadWorldEvent(CurrentCause->EventId,Found,ActualCause,Error) || !Found ||
            ActualCause.PrimaryEntity!=CurrentCause->PrimaryEntity || ActualCause.EventType!=CurrentCause->EventType ||
            ActualCause.WorldTick!=CurrentCause->WorldTick || ActualCause.PayloadJson!=CurrentCause->PayloadJson ||
            ActualCause.RelatedEntities!=CurrentCause->RelatedEntities)
            return Fail(Error,TEXT("Current causal feedback does not match the canonical ledger."));
    }
    const bool bAdmittedCause=CurrentCause && CurrentCause->WorldTick>=Parent.WorldTick &&
        CurrentCause->WorldTick<=Tick && (bWorldAuthor || CurrentCause->PrimaryEntity==Perspective);
    // For an individual, only their own visible event can be linked; no author payload is exported.
    if (bAdmittedCause)
    {
        FString Ignored;
        if (!Parse(CurrentCause->PayloadJson,CauseBody,Ignored)) CauseBody.Reset();
    }
    const int32 Limit=static_cast<int32>(FMath::Min<int64>(Count,RemainingEffects));
    for (int32 Index=0;Index<Limit;++Index)
    {
        const auto Effect=Stable(Node.ToString()+TEXT(":effect:")+LexToString(Index));
        FOGWorldEvent Receipt; FObject Details; FString Kind; int64 ActualIndex=-1;
        if (!ReadReceipt(Store,Effect,Perspective,TEXT("world.strategic_effect_resolved"),Tick,Receipt,Details,Error) ||
            Receipt.WorldTick!=Parent.WorldTick || !Receipt.RelatedEntities.Contains(Node) ||
            Id(Details,TEXT("cause_event_id"))!=Node || !Exact(Details,TEXT("effect_index_exact"),ActualIndex) ||
            ActualIndex!=Index || !Details->TryGetStringField(TEXT("effect_kind"),Kind) || Kind.IsEmpty() ||
            !(*Kinds)[Index] || (*Kinds)[Index]->Type!=EJson::String || (*Kinds)[Index]->AsString()!=Kind)
            return Fail(Error,TEXT("Intelligence effect receipt has different canonical lineage."));
        const auto Request=Id(Details,TEXT("request_id"));
        if (!Request.IsValid()) return Fail(Error,TEXT("Intelligence effect receipt lacks its actual request identity."));
        auto Row=MakeShared<FJsonObject>();
        Row->SetStringField(TEXT("receipt_id"),Effect.ToString());
        Row->SetStringField(TEXT("request_id"),Request.ToString());
        Row->SetStringField(TEXT("effect_kind"),Kind);
        Row->SetStringField(TEXT("accepted_tick"),LexToString(Receipt.WorldTick));
        Row->SetBoolField(TEXT("operation_accepted"),true);
        FString Stage;
        if (Details->TryGetStringField(TEXT("execution_state"),Stage) && (Stage==TEXT("planning") || Stage==TEXT("completed")))
            Row->SetStringField(TEXT("execution_state_at_receipt"),Stage);
        // Never interpret acceptance as completion. The native executor alone
        // specifies any execution state, and later consequences need their own receipts.
        if (bWorldAuthor)
        {
            const TArray<TSharedPtr<FJsonValue>>* Created=nullptr;
            if (!Details->TryGetArrayField(TEXT("created_entity_ids"),Created))
                return Fail(Error,TEXT("Canonical effect receipt lacks its created entity set."));
            TArray<TSharedPtr<FJsonValue>> Ids;
            for (const auto& Value:*Created)
            {
                FString Text; FGuid G;
                if (!Value || !Value->TryGetString(Text) || !FGuid::Parse(Text,G) ||
                    !Receipt.RelatedEntities.Contains(FOGEntityId(G)))
                    return Fail(Error,TEXT("Effect output differs from its canonical related entity set."));
                if (Ids.Num()<64) Ids.Add(MakeShared<FJsonValueString>(FOGEntityId(G).ToString()));
            }
            Row->SetArrayField(TEXT("created_entity_ids"),Ids);
            Row->SetBoolField(TEXT("created_entity_ids_complete"),Ids.Num()==Created->Num());
        }
        if (Body->HasField(TEXT("construction_inquiry_id")))
        {
            FObject Result;
            if (!ConstructionOutcome::Read(Store,Parent,Body,Receipt,Details,Request,Kind,bWorldAuthor,Tick,Result,Error))
                return Fail(Error,TEXT("A paid invention lacks its current, exact inquiry and native settlement lineage."));
            Row->SetObjectField(TEXT("realized_result"),Result);
        }
        else if (Kind==TEXT("shipment") || Kind==TEXT("dispatch") || Kind==TEXT("project"))
        {
            const TArray<TSharedPtr<FJsonValue>>* Created=nullptr; FString Text; FGuid G;
            if (Details->TryGetArrayField(TEXT("created_entity_ids"),Created) && Created && Created->Num()==1 &&
                (*Created)[0] && (*Created)[0]->TryGetString(Text) && FGuid::Parse(Text,G) && G.IsValid() &&
                Receipt.RelatedEntities.Contains(FOGEntityId(G)))
            {
                const FOGEntityId Issued(G); FObject Result;
                if (CurrentCause && CurrentCause->WorldTick>=Parent.WorldTick && CurrentCause->WorldTick<=Tick &&
                    (CurrentCause->PrimaryEntity==Issued || CurrentCause->RelatedEntities.Contains(Issued)))
                {
                    FOGEntityId Sponsor;
                    if (!ReadIssuedOutcome(Store,*CurrentCause,Tick,Sponsor,Result,Error)) return false;
                    if (Result && (Sponsor!=Perspective || Id(Result,TEXT("issued_entity_id"))!=Issued ||
                        Result->GetStringField(TEXT("effect_kind"))!=Kind ||
                        Result->GetStringField(TEXT("issued_tick_exact"))!=LexToString(Receipt.WorldTick))) Result.Reset();
                }
                if (!Result && !RecallIssuedOutcome(Store,Perspective,Kind,Issued,Receipt.WorldTick,Tick,Result,Error)) return false;
                if (Result) Row->SetObjectField(TEXT("realized_result"),Result);
            }
        }
        if (bAdmittedCause && ExplicitlyLinked(*CurrentCause,CauseBody,Node,Effect,Request))
        {
            auto Link=MakeShared<FJsonObject>();
            Link->SetStringField(TEXT("event_id"),CurrentCause->EventId.ToString());
            Link->SetStringField(TEXT("event_type"),CurrentCause->EventType.ToString());
            Link->SetStringField(TEXT("world_tick"),LexToString(CurrentCause->WorldTick));
            Row->SetObjectField(TEXT("explicit_current_cause_link"),Link);
        }
        Rows.Add(MakeShared<FJsonValueObject>(Row));
    }
    RemainingEffects-=Limit;
    Out->SetArrayField(TEXT("effects"),Rows);
    Out->SetBoolField(TEXT("effect_coverage_complete"),Limit==Count);
    if (Limit!=Count) Out->SetStringField(TEXT("coverage_reason"),TEXT("projection_budget"));
    return true;
}
