#pragma once

#include "Objects/OGObjectActionService.h"
#include "World/OGStrategicRuleExecution.h"
#include "World/OGStrategicOutcomeScope.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Misc/SecureHash.h"

namespace OGObjectWork
{
inline FString Json(const TSharedPtr<FJsonObject>& Object)
{ FString Text; FJsonSerializer::Serialize(Object.ToSharedRef(),TJsonWriterFactory<>::Create(&Text)); return Text; }
inline bool Parse(const FString& Text,TSharedPtr<FJsonObject>& Object,FString& Error)
{
    if (FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text),Object) && Object.IsValid()) return true;
    Error=TEXT("The object's retained execution contract is not a JSON object."); return false;
}
inline FOGEntityId Stable(const FString& Key)
{ FGuid Guid; FGuid::ParseExact(FMD5::HashAnsiString(*Key),EGuidFormats::Digits,Guid); return FOGEntityId(Guid); }
inline FOGEntityId Id(const TSharedPtr<FJsonObject>& Object,const TCHAR* Key)
{ FString Text; FGuid Guid; if (Object && Object->TryGetStringField(Key,Text)) FGuid::Parse(Text,Guid); return FOGEntityId(Guid); }
inline void Put(const TSharedPtr<FJsonObject>& Object,const TCHAR* Key,const FOGEntityId& Value)
{ Object->SetStringField(Key,Value.ToString()); }
inline bool Exact(const TSharedPtr<FJsonObject>& Object,const TCHAR* Key,int64& Value,FString& Error)
{
    FString Text;
    if (Object->TryGetStringField(Key,Text) && LexTryParseString(Value,*Text) && Text==LexToString(Value) && Value>=0) return true;
    Error=FString::Printf(TEXT("Object work is missing its exact %s."),Key); return false;
}
inline void PutExact(const TSharedPtr<FJsonObject>& Object,const TCHAR* Key,int64 Value)
{ Object->SetStringField(Key,LexToString(Value)); }
inline TSharedPtr<FJsonObject> ContextJson(const FOGObjectActionContext& C)
{
    auto J=MakeShared<FJsonObject>(); Put(J,TEXT("ruler_id"),C.RulerId); Put(J,TEXT("counterparty_id"),C.CounterpartyId);
    Put(J,TEXT("interactor_id"),C.InteractorEntityId);
    Put(J,TEXT("source_event_id"),C.SourceEventId);
    Put(J,TEXT("selected_item_id"),C.SelectedItemId); Put(J,TEXT("health_recipient_id"),C.HealthRecipientId);
    Put(J,TEXT("practicing_manifestation_id"),C.PracticingManifestationId); Put(J,TEXT("crafting_manifestation_id"),C.CraftingManifestationId); return J;
}
inline FOGObjectActionContext Context(const TSharedPtr<FJsonObject>& J)
{
    FOGObjectActionContext C; C.RulerId=Id(J,TEXT("ruler_id")); C.CounterpartyId=Id(J,TEXT("counterparty_id"));
    C.InteractorEntityId=Id(J,TEXT("interactor_id"));
    C.SourceEventId=Id(J,TEXT("source_event_id"));
    C.SelectedItemId=Id(J,TEXT("selected_item_id")); C.HealthRecipientId=Id(J,TEXT("health_recipient_id"));
    C.PracticingManifestationId=Id(J,TEXT("practicing_manifestation_id")); C.CraftingManifestationId=Id(J,TEXT("crafting_manifestation_id")); return C;
}
inline bool Read(IOGWorldStore& Store,const FOGEntityId& ProjectId,int64 Tick,
    FOGProjectRecord& Project,TSharedPtr<FJsonObject>& Root,TSharedPtr<FJsonObject>& Work,FString& Error)
{
    bool Found=false;
    if (!Store.TryReadProject(ProjectId,Found,Project,Error) || !Found || Project.StartWorldTick>Tick ||
        !Parse(Project.PayloadJson,Root,Error)) return false;
    const TSharedPtr<FJsonObject>* Child=nullptr;
    if (!Root->TryGetObjectField(TEXT("object_action_execution"),Child) || !Child || !Child->IsValid())
    { Error=TEXT("This Project does not retain an issued object production operation."); return false; }
    Work=*Child; FOGWorldEvent Receipt; TSharedPtr<FJsonObject> Proof;
    const auto Request=Id(Work,TEXT("start_receipt_id"));
    if (!Request.IsValid() || !Store.TryReadWorldEvent(Request,Found,Receipt,Error) || !Found ||
        Receipt.EventType!=TEXT("object_work.started") || Receipt.PrimaryEntity!=Project.OwnerEntityId ||
        Receipt.WorldTick!=Project.StartWorldTick || !Parse(Receipt.PayloadJson,Proof,Error) ||
        Id(Proof,TEXT("project_id"))!=ProjectId || Id(Work,TEXT("owner_id"))!=Project.OwnerEntityId ||
        Proof->GetStringField(TEXT("definition_fingerprint"))!=Work->GetStringField(TEXT("definition_fingerprint")))
    { if (Error.IsEmpty()) Error=TEXT("Object work does not match its actual issuance receipt."); return false; }
    return true;
}
inline FOGEntityId Escrow(const TSharedPtr<FJsonObject>& Work,EOGObjectActionParty Party)
{ return Id(Work,Party==EOGObjectActionParty::Ruler?TEXT("ruler_escrow_id"):TEXT("counterparty_escrow_id")); }
inline bool Terminal(const FOGProjectRecord& P)
{ return P.Status==EOGProjectStatus::Completed || P.Status==EOGProjectStatus::Failed || P.Status==EOGProjectStatus::Cancelled; }
inline bool PutOrigin(IOGWorldStore& Store,const FOGObjectActionContext& C,int64 Tick,
    const TSharedPtr<FJsonObject>& Payload,FString& Error)
{
    if (!C.SourceEventId.IsValid()) return true;
    bool Found=false; FOGWorldEvent Source; TSharedPtr<FJsonObject> SourcePayload;
    if (!Store.TryReadWorldEvent(C.SourceEventId,Found,Source,Error) || !Found || Source.WorldTick>Tick ||
        !Parse(Source.PayloadJson,SourcePayload,Error)) return false;
    Put(Payload,TEXT("source_event_id"),C.SourceEventId);
    auto Root=Id(SourcePayload,TEXT("root_cause_event_id")); if (!Root.IsValid()) Root=C.SourceEventId;
    Put(Payload,TEXT("root_cause_event_id"),Root); return true;
}
inline FOGStrategicRuleContext Rules(const FOGObjectActionContext& C,const FOGEntityId& Location,
    int64 Tick,const TSharedPtr<FJsonObject>& Work={})
{
    FOGStrategicRuleContext R; R.ActorId=C.CraftingManifestationId.IsValid()?C.CraftingManifestationId:
        (C.InteractorEntityId.IsValid()?C.InteractorEntityId:C.RulerId);
    R.SubjectId=C.SelectedItemId.IsValid()?C.SelectedItemId:C.ExecutionProjectId;
    R.TargetId=C.CounterpartyId.IsValid()?C.CounterpartyId:C.HealthRecipientId; R.LocationId=Location; R.WorldTick=Tick;
    R.Bindings.Add(TEXT("ruler"),C.RulerId); R.Bindings.Add(TEXT("owner"),C.RulerId);
    R.Bindings.Add(TEXT("effect_authority"),C.RulerId);
    R.Bindings.Add(TEXT("counterparty"),C.CounterpartyId); R.Bindings.Add(TEXT("item"),C.SelectedItemId);
    R.Bindings.Add(TEXT("interactor"),C.InteractorEntityId);
    R.Bindings.Add(TEXT("crafter"),C.CraftingManifestationId); R.Bindings.Add(TEXT("project"),C.ExecutionProjectId);
    R.Facts=MakeShared<FJsonObject>(); if (Work) R.Facts->SetObjectField(TEXT("work"),Work);
    return R;
}
inline bool ResolveReceiptArrays(const TArray<FOGWorldStrategicEventEffect>& Effects,
    const FOGStrategicRuleContext& Context,const TSharedPtr<FJsonObject>& Payload,FString& Error)
{
    for (const auto& Effect:Effects)
    {
        if (Effect.Kind!=TEXT("territorial_outcomes") && Effect.Kind!=TEXT("facility_outcomes") &&
            Effect.Kind!=TEXT("geography_outcomes") && Effect.Kind!=TEXT("individual_origins") && Effect.Kind!=TEXT("individual_origin")) continue;
        TSharedPtr<FJsonObject> Source;
        if (!Parse(Effect.PayloadJson,Source,Error)) return false;
        const TArray<TSharedPtr<FJsonValue>>* Rows=nullptr; TArray<TSharedPtr<FJsonValue>> One;
        if (Effect.Kind==TEXT("individual_origin")) { One.Add(MakeShared<FJsonValueObject>(Source)); Rows=&One; }
        else if (!Source->TryGetArrayField(TEXT("outcomes"),Rows)) { Error=TEXT("Object receipt effect lacks its actual outcome rows."); return false; }
        FString Text; FJsonSerializer::Serialize(*Rows,TJsonWriterFactory<>::Create(&Text));
        TArray<TSharedPtr<FJsonValue>> Resolved,Combined;
        if (!FOGStrategicOutcomeScope::ResolveArray(Text,Context,Resolved,Error)) return false;
        const FString Field=Effect.Kind==TEXT("individual_origin")?TEXT("individual_origins"):Effect.Kind.ToString();
        const TArray<TSharedPtr<FJsonValue>>* Existing=nullptr;
        if (Payload->TryGetArrayField(Field,Existing)) Combined=*Existing;
        Combined.Append(Resolved); Payload->SetArrayField(Field,Combined);
    }
    return true;
}
}
