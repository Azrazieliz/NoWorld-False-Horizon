#include "OGMilitaryObjectives.h"
#include "OGMilitaryLogisticsInternal.h"
#include "World/OGFactionWarService.h"
#include "JsonObjectConverter.h"
#include "Misc/SecureHash.h"

namespace OGMilitaryObjectives
{
using namespace OGMilitaryLogistics;
namespace
{
using FRecord=TSharedPtr<FJsonObject>;
constexpr const TCHAR* ChoiceKey=TEXT("objective_choice_v1");

bool KnownScope(FName Scope) { return Scope==TEXT("war") || Scope==TEXT("front"); }

FString RowWitness(const FOGWarObjectiveRecord& Row)
{
    auto Data=MakeShared<FJsonObject>(); Put(Data,TEXT("war"),Row.WarId); Put(Data,TEXT("front"),Row.FrontId);
    Data->SetStringField(TEXT("id"),Row.ObjectiveId.ToString()); Put(Data,TEXT("target"),Row.TargetEntityId);
    Data->SetNumberField(TEXT("priority"),Row.Priority); Data->SetStringField(TEXT("status"),Row.Status.ToString());
    Data->SetStringField(TEXT("state"),Row.StateJson);
    return Fingerprint(Json(Data));
}

bool Slot(const FRecord& State,FRecord& Out,FString& Error)
{
    Out.Reset();
    if (!State->HasField(ChoiceKey))
    {
        if (State->HasField(TEXT("objective_scope")) || State->HasField(TEXT("declare_objective")))
        { Error=TEXT("The scoped military objective has lost its binding."); return false; }
        return true;
    }
    const FRecord* Stored=nullptr;
    FString Scope,Content,Proof; bool Declaring=false;
    if (!State->TryGetObjectField(ChoiceKey,Stored) || !Stored || !*Stored ||
        !(*Stored)->TryGetStringField(TEXT("scope"),Scope) || !KnownScope(FName(*Scope)) ||
        !(*Stored)->TryGetBoolField(TEXT("declaring"),Declaring) ||
        !(*Stored)->TryGetStringField(TEXT("objective_id"),Content) || !FOGContentId(Content).IsValid() ||
        Content!=State->GetStringField(TEXT("objective_id")) || Id(*Stored,TEXT("war_id"))!=Id(State,TEXT("war_id")) ||
        (Scope==TEXT("front") ? !Id(State,TEXT("front_id")).IsValid() ||
            Id(*Stored,TEXT("front_id"))!=Id(State,TEXT("front_id")) : Id(*Stored,TEXT("front_id")).IsValid()) ||
        !(*Stored)->TryGetStringField(TEXT("row_witness"),Proof) || Proof.IsEmpty())
    { Error=TEXT("The retained military objective has lost its exact scope or source."); return false; }
    Out=*Stored;
    return true;
}

bool Existing(IOGWorldStore& Store,const FRecord& State,const FRecord& Choice,
    FOGWarObjectiveRecord& Out,bool& Found,FString& Error)
{
    Found=false;
    const auto War=Id(State,TEXT("war_id")),Front=Id(State,TEXT("front_id"));
    const FOGContentId Content(State->GetStringField(TEXT("objective_id")));
    TArray<FOGWarObjectiveRecord> Rows;
    if (!Store.ListWarObjectives(War,Rows,Error)) return false;
    for (const auto& Row:Rows)
    {
        if (Row.WarId!=War || Row.ObjectiveId!=Content || (Row.FrontId.IsValid() && Row.FrontId!=Front)) continue;
        if (Choice && (Row.FrontId!=Id(Choice,TEXT("front_id")) || Row.TargetEntityId!=Id(Choice,TEXT("target_id")) ||
            Choice->GetStringField(TEXT("row_witness"))!=RowWitness(Row))) continue;
        // An older order may have named only an objective ID. Never choose
        // between a global and a front-local record by database priority.
        if (Found) { Found=false; return true; }
        Out=Row; Found=true;
    }
    return true;
}
}

FString Fingerprint(const FString& Value)
{
    FTCHARToUTF8 Bytes(*Value); uint8 Digest[20];
    FSHA1::HashBuffer(Bytes.Get(),Bytes.Length(),Digest);
    return BytesToHex(Digest,20).ToLower();
}

bool Validate(const FOGMilitaryOperationPlan& Plan,FString& Error)
{
    TSet<FString> Seen;
    for (const auto& Contract:Plan.ObjectiveContracts)
    {
        const auto Key=Contract.Scope.ToString().ToLower()+TEXT(":")+Contract.ObjectiveId.ToString();
        if (!KnownScope(Contract.Scope) || !Contract.ObjectiveId.IsValid() || Seen.Contains(Key) ||
            Contract.RequiredWarObjectiveType.IsNone() || Contract.RequirementsJson.TrimStartAndEnd().IsEmpty() ||
            !FOGStrategicRuleExecution::ValidatePredicate(Contract.RequirementsJson,Error))
        { if (Error.IsEmpty()) Error=TEXT("A military objective requires a unique scope, War purpose and actual eligibility."); return false; }
        Seen.Add(Key);
    }
    return true;
}

bool ReadIntent(const FRecord& Body,FOGMilitaryOperationRequest& R,FString& Error)
{
    R.ObjectiveScope=NAME_None; R.bDeclareObjective=false;
    FString Scope,Content;
    if (Body->HasField(TEXT("objective_id")) &&
        (!Body->TryGetStringField(TEXT("objective_id"),Content) || Content!=R.ObjectiveId.ToString()))
    { Error=TEXT("The selected campaign objective is not an exact content identity."); return false; }
    if (Body->HasField(TEXT("objective_scope")))
    {
        if (!Body->TryGetStringField(TEXT("objective_scope"),Scope) ||
            (Scope!=TEXT("war") && Scope!=TEXT("front")))
        { Error=TEXT("The military objective needs a campaign or front scope."); return false; }
        R.ObjectiveScope=FName(*Scope);
    }
    if (Body->HasField(TEXT("declare_objective")) &&
        !Body->TryGetBoolField(TEXT("declare_objective"),R.bDeclareObjective))
    { Error=TEXT("A new objective requires explicit intent."); return false; }
    if (R.bDeclareObjective && (Body->HasField(TEXT("objective_target_id")) ||
        Body->HasField(TEXT("objective_priority")) || Body->HasField(TEXT("objective_state"))))
    { Error=TEXT("The objective's target and initial state cannot be supplied by a command."); return false; }
    return true;
}

bool Choose(IOGWorldStore& Store,const FOGMilitaryOperationRequest& R,const FOGMilitaryOperationPlan& Plan,
    const FOGWarRecord& War,int64 At,FRecord& Choice,FString& Denied,FString& Error)
{
    Choice.Reset(); Denied.Reset();
    const auto Refuse=[&](const TCHAR* Message){ Denied=Message; return true; };
    if (R.ObjectiveId.IsEmpty() && R.ObjectiveScope.IsNone() && !R.bDeclareObjective) return true;
    if (!R.ObjectiveId.IsValid() || (!R.ObjectiveScope.IsNone() && !KnownScope(R.ObjectiveScope)) ||
        (R.ObjectiveScope==TEXT("front") && !R.FrontId.IsValid()) ||
        War.WarId!=R.WarId || War.StartWorldTick>At || War.Status!=EOGWarStatus::Active)
        return Refuse(TEXT("The proposed objective does not belong to this current campaign or front."));
    TArray<FOGWarObjectiveRecord> Rows;
    if (!Store.ListWarObjectives(R.WarId,Rows,Error)) return false;
    FOGWarObjectiveRecord Selected; bool Found=false;
    for (const auto& Row:Rows)
    {
        if (Row.WarId!=R.WarId || Row.ObjectiveId!=R.ObjectiveId ||
            (Row.FrontId.IsValid() && Row.FrontId!=R.FrontId) ||
            (R.ObjectiveScope==TEXT("war") && Row.FrontId.IsValid()) ||
            (R.ObjectiveScope==TEXT("front") && !Row.FrontId.IsValid())) continue;
        if (R.bDeclareObjective) return Refuse(TEXT("This objective already exists. A campaign cannot silently recreate it."));
        if (Row.Status!=TEXT("active")) continue;
        if (Found) return Refuse(TEXT("Choose whether the campaign or front objective is intended."));
        Selected=Row; Found=true;
    }
    if (R.bDeclareObjective)
    {
        const auto* Source=Plan.ObjectiveContracts.FindByPredicate([&](const auto& Entry)
        { return Entry.ObjectiveId==R.ObjectiveId && Entry.Scope==R.ObjectiveScope &&
            Entry.RequiredWarObjectiveType==War.ObjectiveType; });
        if (!Source || !KnownScope(R.ObjectiveScope) || R.ArmyIds.IsEmpty())
            return Refuse(TEXT("The operation does not authorize establishing this objective."));
        Selected.WarId=War.WarId; Selected.ObjectiveId=R.ObjectiveId; Selected.Priority=Source->Priority;
        if (R.ObjectiveScope==TEXT("front"))
        {
            FOGWarFrontRecord Front;
            if (!Store.TryReadWarFront(R.FrontId,Found,Front,Error)) return false;
            if (!Found || Front.WarId!=War.WarId || Front.StartWorldTick>At || Front.LocationId!=R.LocationId ||
                (Front.bHasEndWorldTick && Front.EndWorldTick<=At)) return Refuse(TEXT("The objective's front has changed."));
            Selected.FrontId=R.FrontId; Selected.TargetEntityId=Front.LocationId;
        }
        else Selected.TargetEntityId=War.ObjectiveTargetEntityId;
        if (!Selected.TargetEntityId.IsValid()) return Refuse(TEXT("The declared objective needs a real campaign or front target."));
        FOGStrategicRuleContext C;
        C.ActorId=R.IssuerId; C.SubjectId=Selected.FrontId.IsValid()?Selected.FrontId:War.WarId;
        C.TargetId=Selected.TargetEntityId; C.LocationId=R.LocationId; C.TerritoryId=R.TerritoryId; C.WorldTick=At;
        C.Bindings.Add(TEXT("war"),War.WarId); C.Bindings.Add(TEXT("front"),R.FrontId);
        C.Bindings.Add(TEXT("army"),R.ArmyIds[0]);
        C.Facts=MakeShared<FJsonObject>(); C.Facts->SetBoolField(TEXT("front_objective"),Selected.FrontId.IsValid());
        bool Eligible=false;
        if (!Condition(Store,Source->RequirementsJson,C,Eligible,Error)) return false;
        if (!Eligible) return Refuse(TEXT("The actual campaign does not meet the objective's conditions."));
    }
    else if (!Found) return Refuse(TEXT("The selected objective is no longer active in this scope."));
    Choice=MakeShared<FJsonObject>();
    Put(Choice,TEXT("war_id"),Selected.WarId); Put(Choice,TEXT("front_id"),Selected.FrontId);
    Put(Choice,TEXT("target_id"),Selected.TargetEntityId);
    Choice->SetStringField(TEXT("scope"),Selected.FrontId.IsValid()?TEXT("front"):TEXT("war"));
    Choice->SetStringField(TEXT("objective_id"),Selected.ObjectiveId.ToString());
    Choice->SetNumberField(TEXT("priority"),Selected.Priority);
    Choice->SetBoolField(TEXT("declaring"),R.bDeclareObjective);
    Choice->SetStringField(TEXT("row_witness"),RowWitness(Selected));
    return true;
}

bool RejoinUnpaid(IOGWorldStore& Store,const FOGMilitaryOperationRequest& R,const FRecord& State,
    int64 At,FString& Denied,FString& Error)
{
    FRecord Choice;
    if (!Slot(State,Choice,Error)) return false;
    if (!Choice) return true; // An older operation has no authority to establish an objective.
    bool Found=false;
    if (Choice->GetBoolField(TEXT("declaring")))
    {
        FOGWarRecord War; FOGMilitaryOperationPlan Plan; FRecord Current;
        if (!Store.TryReadWar(R.WarId,Found,War,Error) || !Found ||
            !FJsonObjectConverter::JsonObjectStringToUStruct(State->GetStringField(TEXT("plan_json")),&Plan,0,0) ||
            !Validate(Plan,Error) || !Choose(Store,R,Plan,War,At,Current,Denied,Error)) return false;
        if (Denied.IsEmpty() && (!Current || Json(Current)!=Json(Choice)))
            Denied=TEXT("The proposed objective's original scope or target has changed.");
        return true;
    }
    FOGWarObjectiveRecord Current;
    if (!Existing(Store,State,Choice,Current,Found,Error)) return false;
    if (!Found) Denied=TEXT("The original objective has changed since the last paid stage.");
    return true;
}

bool PublishPaid(IOGWorldStore& Store,const FOGEntityId& Operation,const FRecord& State,const FRecord& Payload,FString& Error)
{
    FRecord Choice;
    if (!Slot(State,Choice,Error)) return false;
    if (!Choice) return true;
    Payload->SetStringField(TEXT("objective_id"),Choice->GetStringField(TEXT("objective_id")));
    Payload->SetStringField(TEXT("objective_scope"),Choice->GetStringField(TEXT("scope")));
    if (!Choice->GetBoolField(TEXT("declaring")) || State->GetStringField(TEXT("status"))!=TEXT("active")) return true;
    const auto Admission=Id(State,TEXT("phase_admission_receipt_id"));
    if (!Admission.IsValid()) { Error=TEXT("No paid phase can establish this objective."); return false; }
    FOGWarObjectiveRecord Row; Row.WarId=Id(Choice,TEXT("war_id")); Row.FrontId=Id(Choice,TEXT("front_id"));
    Row.ObjectiveId=FOGContentId(Choice->GetStringField(TEXT("objective_id")));
    Row.TargetEntityId=Id(Choice,TEXT("target_id")); Row.Priority=Choice->GetIntegerField(TEXT("priority"));
    if (!Row.TargetEntityId.IsValid() || RowWitness(Row)!=Choice->GetStringField(TEXT("row_witness")))
    { Error=TEXT("The proposed objective no longer matches the original authority."); return false; }
    auto Origin=MakeShared<FJsonObject>(); Put(Origin,TEXT("operation_id"),Operation); Put(Origin,TEXT("order_id"),Id(State,TEXT("order_id")));
    Put(Origin,TEXT("admission_id"),Admission); Origin->SetStringField(TEXT("definition_id"),State->GetStringField(TEXT("definition_id")));
    Row.StateJson=Json(Origin);
    if (!FOGFactionWarService(Store).SetWarObjective(Row,Error)) return false;
    Choice->SetBoolField(TEXT("declaring"),false); Choice->SetStringField(TEXT("row_witness"),RowWitness(Row));
    Payload->SetBoolField(TEXT("objective_established"),true);
    return true;
}

bool Resolve(IOGWorldStore& Store,const FOGEntityId& Operation,const FOGEntityId& Cause,
    const FRecord& State,const FOGMilitaryOutcomeRule& Selected,const FRecord& Payload,bool& Changed,FString& Error)
{
    Changed=false;
    if (Selected.ObjectiveState.IsNone() || !FOGContentId(State->GetStringField(TEXT("objective_id"))).IsValid()) return true;
    FRecord Choice;
    if (!Slot(State,Choice,Error)) return false;
    bool Found=false; FOGWarObjectiveRecord Row;
    if (!Existing(Store,State,Choice,Row,Found,Error)) return false;
    if (!Found || (Choice && Choice->GetBoolField(TEXT("declaring"))))
    {
        // A paid engagement remains real even if a different campaign has
        // already changed this objective. Never retarget or stall the War.
        Payload->SetBoolField(TEXT("objective_transition_withheld"),true);
        return true;
    }
    Payload->SetStringField(TEXT("objective_scope"),Row.FrontId.IsValid()?TEXT("front"):TEXT("war"));
    Payload->SetStringField(TEXT("objective_id"),Row.ObjectiveId.ToString());
    if (Row.Status==Selected.ObjectiveState) return true;
    auto Next=MakeShared<FJsonObject>(); Put(Next,TEXT("cause_event_id"),Cause); Put(Next,TEXT("operation_id"),Operation);
    Next->SetStringField(TEXT("outcome"),Selected.Outcome.ToString());
    Next->SetStringField(TEXT("previous_objective_witness"),RowWitness(Row));
    Row.Status=Selected.ObjectiveState; Row.StateJson=Json(Next);
    if (!FOGFactionWarService(Store).SetWarObjective(Row,Error)) return false;
    if (Choice) Choice->SetStringField(TEXT("row_witness"),RowWitness(Row));
    Payload->SetStringField(TEXT("objective_status"),Row.Status.ToString()); Changed=true;
    return true;
}
}
