#include "OGIndividualDecisionPolicy.h"
#include "Content/OGDefinitionLibrary.h"
#include "Persistence/OGWorldStore.h"
#include "OGMilitaryLogisticsInternal.h"

namespace OGIndividualDecision
{
namespace
{
// Eligibility is for the gameplay authority. Preferences are for an
// individual: no target mind-reading, raw entity data or privileged receipts.
// Use the same rule evaluator for evidence and exact comparisons in both.
bool Personal(const TSharedPtr<FJsonObject>& Node)
{
    if (Node->HasField(TEXT("constant"))) return true;
    const TSharedPtr<FJsonObject>* Negated=nullptr;
    if (Node->TryGetObjectField(TEXT("not"),Negated)) return Personal(*Negated);
    for (const TCHAR* Group:{TEXT("all"),TEXT("any")})
    {
        const TArray<TSharedPtr<FJsonValue>>* Items=nullptr;
        if (!Node->TryGetArrayField(Group,Items)) continue;
        for (const auto& Item:*Items)
            if (!Item || Item->Type!=EJson::Object || !Personal(Item->AsObject())) return false;
        return true;
    }
    FString Source,Path,Entity,Subject,Other;
    if (!Node->TryGetStringField(TEXT("source"),Source)) return false;
    if (Source==TEXT("fact"))
    {
        if (!Node->TryGetStringField(TEXT("path"),Path)) return false;
        return Path==TEXT("individual_available") || Path==TEXT("has_actual_presence") ||
            Path==TEXT("same_feedback_target") || Path.StartsWith(TEXT("decision_feedback."),ESearchCase::CaseSensitive) ||
            Path.StartsWith(TEXT("individual."),ESearchCase::CaseSensitive);
    }
    if (Source!=TEXT("knowledge") && Source!=TEXT("relationship") && Source!=TEXT("memory") && Source!=TEXT("language")) return false;
    if (!Node->TryGetStringField(TEXT("entity"),Entity) || (Entity!=TEXT("actor") && Entity!=TEXT("individual"))) return false;
    if (Node->HasField(TEXT("subject")) && !Node->TryGetStringField(TEXT("subject"),Subject)) return false;
    if (Node->HasField(TEXT("other")) && !Node->TryGetStringField(TEXT("other"),Other)) return false;
    if (!Other.IsEmpty() && (Source!=TEXT("relationship") || Other!=TEXT("target") || !Subject.IsEmpty())) return false;
    if (Source==TEXT("relationship")) return Subject.IsEmpty() || Subject==TEXT("target");
    return Subject.IsEmpty() || Subject==TEXT("target") || Subject==TEXT("actor") || Subject==TEXT("individual");
}
}

bool FPolicy::Read(const FString& Source,FString& Error)
{
    using namespace OGMilitaryLogistics;
    Eligible.Reset(); Preferences.Reset(); Activity={};
    TSharedPtr<FJsonObject> Root;
    if (!UOGDefinitionLibrary::ValidateUnambiguousJson(Source,Error) || !Parse(Source,Root,Error)) return false;
    const bool PersonalActivity=Root->HasField(TEXT("activity"));
    if (!Root->HasField(TEXT("eligible")) && !Root->HasField(TEXT("priorities")) && !PersonalActivity)
    {
        Eligible=Root;
        return FOGStrategicRuleExecution::ValidatePredicate(Source,Error);
    }
    const TSharedPtr<FJsonObject>* Gate=nullptr;
    const TArray<TSharedPtr<FJsonValue>>* Rules=nullptr;
    const bool HasPriorities=Root->HasField(TEXT("priorities"));
    if (Root->Values.Num()!=1+static_cast<int32>(PersonalActivity)+static_cast<int32>(HasPriorities) ||
        !Root->TryGetObjectField(TEXT("eligible"),Gate) || !Gate || !*Gate ||
        (!HasPriorities && !PersonalActivity) ||
        (HasPriorities && (!Root->TryGetArrayField(TEXT("priorities"),Rules) || !Rules || Rules->IsEmpty())))
    { Error=TEXT("Individual decision policy needs eligibility and explicit personal priorities or activity."); return false; }
    Eligible=*Gate;
    if (!FOGStrategicRuleExecution::ValidatePredicate(Json(Eligible),Error)) return false;
    if (PersonalActivity)
    {
        const TSharedPtr<FJsonObject>* Row=nullptr;
        const TSharedPtr<FJsonObject>* Awareness=nullptr;
        FString Psychology,Window;
        if (!Root->TryGetObjectField(TEXT("activity"),Row) || !Row || !*Row || (*Row)->Values.Num()!=6 ||
            !(*Row)->TryGetStringField(TEXT("psychology"),Psychology) || !FOGContentId(Psychology).IsValid() ||
            !(*Row)->TryGetStringField(TEXT("key"),Activity.Key) || Activity.Key.TrimStartAndEnd().IsEmpty() ||
            !(*Row)->TryGetStringField(TEXT("aim"),Activity.Aim) || Activity.Aim.TrimStartAndEnd().IsEmpty() ||
            !(*Row)->TryGetStringField(TEXT("approach"),Activity.Approach) || Activity.Approach.TrimStartAndEnd().IsEmpty() ||
            !(*Row)->TryGetStringField(TEXT("valid_for_ticks"),Window) ||
            !LexTryParseString(Activity.ValidForTicks,*Window) || Activity.ValidForTicks<=0 || LexToString(Activity.ValidForTicks)!=Window ||
            !(*Row)->TryGetObjectField(TEXT("consider_when"),Awareness) || !Awareness || !*Awareness ||
            !FOGStrategicRuleExecution::ValidatePredicate(Json(*Awareness),Error) || !Personal(*Awareness))
        { if (Error.IsEmpty()) Error=TEXT("A contemplated activity needs an exact psychological source, meaning, personal awareness and a finite time horizon."); return false; }
        Activity.Psychology=FOGContentId(Psychology);
        Activity.ConsiderWhen=*Awareness;
    }
    if (!Rules) return true;
    for (const auto& Row:*Rules)
    {
        const TSharedPtr<FJsonObject>* When=nullptr;
        double Priority=0;
        if (!Row || Row->Type!=EJson::Object || Row->AsObject()->Values.Num()!=2 ||
            !Row->AsObject()->TryGetObjectField(TEXT("when"),When) ||
            !Row->AsObject()->HasTypedField<EJson::Number>(TEXT("priority")) ||
            !Row->AsObject()->TryGetNumberField(TEXT("priority"),Priority) ||
            !FMath::IsFinite(Priority) || Priority<MIN_int32 || Priority>MAX_int32 || Priority!=FMath::FloorToDouble(Priority))
        { Error=TEXT("Individual preference needs an exact integer priority and one condition."); return false; }
        if (!FOGStrategicRuleExecution::ValidatePredicate(Json(*When),Error)) return false;
        if (!Personal(*When))
        { Error=TEXT("Individual priorities require the actor's own evidence or immediate decision feedback."); return false; }
        FPreference Rule; Rule.When=*When; Rule.Priority=static_cast<int32>(Priority);
        Preferences.Add(MoveTemp(Rule));
    }
    return true;
}

bool FPolicy::Rank(IOGWorldStore& Store,FOGStrategicRuleContext& Candidate,int32 DefaultPriority,int32& Priority,FString& Error) const
{
    Priority=DefaultPriority;
    if (Preferences.IsEmpty()) return true;
    auto PersonalContext=Candidate;
    // Do not publish private recollections, beliefs or relationships as
    // resolution evidence to every participant in the resulting action.
    PersonalContext.Evidence.Reset();
    for (int32 Index=0;Index<Preferences.Num();++Index)
    {
        bool Matches=false;
        if (!FOGStrategicRuleExecution::Evaluate(Store,Preferences[Index].When,PersonalContext,Matches,Error)) return false;
        if (!Matches) continue;
        Priority=Preferences[Index].Priority;
        Candidate.Evidence->SetNumberField(TEXT("individual_priority_rule"),Index);
        break;
    }
    Candidate.Evidence->SetNumberField(TEXT("individual_action_priority"),Priority);
    return true;
}

bool ProjectFeedback(IOGWorldStore& Store,const TSharedPtr<FJsonObject>& State,FOGStrategicRuleContext& Context,FString& Error)
{
    using namespace OGMilitaryLogistics;
    if (!State->HasField(TEXT("decision_feedback_id"))) return true;
    const auto ReceiptId=Id(State,TEXT("decision_feedback_id"));
    FOGWorldEvent Event; bool Found=false;
    if (!ReceiptId.IsValid() || ReceiptId!=Id(State,TEXT("last_action_event_id")))
    { Error=TEXT("Individual feedback does not refer to the current outcome."); return false; }
    if (!Store.TryReadWorldEvent(ReceiptId,Found,Event,Error)) return false;
    const bool Blocked=Event.EventType==TEXT("individual.action_blocked");
    if (!Found || Event.EventId!=ReceiptId || Event.PrimaryEntity!=Context.SubjectId ||
        !Event.RelatedEntities.Contains(Context.ActorId) || Event.WorldTick<0 || Event.WorldTick>Context.WorldTick ||
        (!Blocked && Event.EventType!=TEXT("individual.action_resolved")))
    { Error=TEXT("Individual feedback is missing its own canonical action receipt."); return false; }
    TSharedPtr<FJsonObject> Payload;
    if (!Parse(Event.PayloadJson,Payload,Error)) return false;
    const auto Target=Id(Payload,TEXT("target_id"));
    FString Objective,Action,Stage;
    if (Id(Payload,TEXT("individual_id"))!=Context.ActorId || !Target.IsValid() || !Event.RelatedEntities.Contains(Target) ||
        !Payload->TryGetStringField(TEXT("objective_id"),Objective) || Objective.IsEmpty() ||
        !Payload->TryGetStringField(TEXT("action_id"),Action) || Action.IsEmpty() ||
        !Payload->TryGetStringField(TEXT("stage"),Stage) ||
        (Blocked ? Stage!=TEXT("start") : (Stage!=TEXT("success") && Stage!=TEXT("failure") && Stage!=TEXT("abort"))))
    { Error=TEXT("The individual's decision feedback does not match the previous action."); return false; }
    if (!Blocked)
    {
        const TSharedPtr<FJsonObject>* Result=nullptr;
        int64 Completed=-1; FString Outcome;
        const FString Key=Objective+TEXT("|")+Action+TEXT("|")+Target.ToString();
        if (!State->GetObjectField(TEXT("action_results"))->TryGetObjectField(Key,Result) ||
            Id(*Result,TEXT("result_event_id"))!=ReceiptId || Id(Payload,TEXT("parent_action_id"))!=Id(State,TEXT("action_request_id")) ||
            !(*Result)->TryGetStringField(TEXT("outcome"),Outcome) || Outcome!=Stage ||
            !Tick(*Result,TEXT("completed_tick"),Completed,Error) || Completed!=Event.WorldTick)
        { Error=TEXT("The individual's decision feedback lost its bound action result."); return false; }
    }
    auto Feedback=MakeShared<FJsonObject>();
    Feedback->SetStringField(TEXT("objective_id"),Objective);
    Feedback->SetStringField(TEXT("action_id"),Action);
    Feedback->SetStringField(TEXT("outcome"),Blocked?FString(TEXT("blocked")):Stage);
    Put(Feedback,TEXT("event_id"),ReceiptId); Put(Feedback,TEXT("target_id"),Target);
    PutTick(Feedback,TEXT("elapsed_ticks"),Context.WorldTick-Event.WorldTick);
    Context.Facts->SetObjectField(TEXT("decision_feedback"),Feedback);
    return true;
}
}
