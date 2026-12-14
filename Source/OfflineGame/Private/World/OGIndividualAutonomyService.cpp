#include "World/OGIndividualAutonomyService.h"
#include "World/OGCharacterWorldStateService.h"
#include "World/OGSharedWorldStateService.h"
#include "World/OGGatheringDispatch.h"
#include "World/OGProjectService.h"
#include "World/OGStrategicOutcomeScope.h"
#include "Interaction/OGInteractionDefinition.h"
#include "JsonObjectConverter.h"
#include "Misc/SecureHash.h"
#include "Misc/ScopeExit.h"
#include "OGMilitaryLogisticsInternal.h"
#include "OGIndividualDecisionPolicy.h"
#include "Intelligence/OGPersonalAgency.h"
#include "Intelligence/OGIntelligenceDefinition.h"
#include "OGIndividualObservation.h"
#include "Narrative/OGNarrativeChronicle.h"
#include "OGIndividualProvenance.h"

using namespace OGMilitaryLogistics;

namespace
{
FOGEntityId Stable(const FString& Text)
{ FGuid Value; FGuid::ParseExact(FMD5::HashAnsiString(*Text),EGuidFormats::Digits,Value); return FOGEntityId(Value); }
bool Fingerprint(const UOGIndividualAutonomyDefinition& Definition,FString& Out,FString& Error)
{
    FString Data;
    if (!FJsonObjectConverter::UStructToJsonObjectString(Definition.GetClass(),&Definition,Data,0,0))
    { Error=TEXT("The installed autonomy definition cannot retain its exact authored source."); return false; }
    auto* Library=UOGDefinitionLibrary::Get(); TSet<FOGContentId> Included;
    for (const auto& Goal:Definition.Objectives) for (const auto& Action:Goal.Actions)
        if (Action.Interaction.Id.IsValid() && !Included.Contains(Action.Interaction.Id))
        {
            const auto* Graph=Library?Cast<UOGInteractionDefinition>(Library->Resolve(Action.Interaction.System,Action.Interaction.Id)):nullptr;
            FString GraphSource;
            if (!Graph || !FJsonObjectConverter::UStructToJsonObjectString(Graph->GetClass(),Graph,GraphSource,0,0))
            { Error=TEXT("The individual's original native action source is unavailable."); return false; }
            Included.Add(Action.Interaction.Id); Data+=TEXT("\n")+Action.Interaction.Id.ToString()+TEXT("\n")+GraphSource;
        }
    Out=FMD5::HashAnsiString(*Data); return true;
}
bool ValidateConsequences(const FOGIndividualActionConsequences& C,FString& Error)
{
    if (C.RequestedIrreversibleLossBps<0 || C.RequestedIrreversibleLossBps>10000 || C.MaximumOfflineLossBps<0 || C.MaximumOfflineLossBps>10000)
    { Error=TEXT("Individual action consequence budgets must be authored basis-point values."); return false; }
    for (const auto& Effect:C.Effects)
    {
        TSharedPtr<FJsonObject> Payload;
        if (Effect.Kind.IsNone() || !UOGDefinitionLibrary::ValidateUnambiguousJson(Effect.PayloadJson,Error) || !Parse(Effect.PayloadJson,Payload,Error)) return false;
        if (Effect.Kind==TEXT("territorial_outcomes") || Effect.Kind==TEXT("facility_outcomes") || Effect.Kind==TEXT("geography_outcomes"))
        {
            const TArray<TSharedPtr<FJsonValue>>* Rows=nullptr;
            if (!Payload->TryGetArrayField(TEXT("outcomes"),Rows)) { Error=TEXT("Individual action consequences require their actual authored outcome rows."); return false; }
            if (!Rows->IsEmpty() && C.RequestedIrreversibleLossBps==0)
            { Error=TEXT("Consequential individual actions require an explicit offline consequence assessment."); return false; }
        }
    }
    return true;
}
bool ReadProfile(IOGWorldStore& Store,const FOGEntityId& Runtime,TSharedPtr<FJsonObject>& State,
    int64& Created,UOGIndividualAutonomyDefinition*& Definition,FString& Error,FOGOptionalPackageHost* Host)
{
    if (!Read(Store,Runtime,TEXT("individual_autonomy"),State,Created,Error)) return false;
    auto* Library=UOGDefinitionLibrary::Get();
    Definition=Library ? Cast<UOGIndividualAutonomyDefinition>(Library->Resolve(UOGIndividualAutonomyDefinition::DefinitionSystem(),
        FOGContentId(State->GetStringField(TEXT("definition_id"))))) : nullptr;
    if (!Definition || !Definition->ValidateDefinition(Error))
    { if (Error.IsEmpty()) Error=TEXT("The individual's exact authored decision source is unavailable."); return false; }
    FString Current;
    if (!Fingerprint(*Definition,Current,Error)) return false;
    if (Current!=State->GetStringField(TEXT("definition_fingerprint")))
    { Error=TEXT("The admitted individual objective/action source changed; its current action is preserved."); return false; }
    TSharedPtr<FJsonObject> Provenance;
    if (!FOGStrategicRuleExecution::CaptureDefinitionProvenance(Store,*Definition,Host,Provenance,Error)) return false;
    if (!OGIndividualProvenance::Same(State->GetObjectField(TEXT("provenance")),Provenance))
    { Error=TEXT("The individual's admitted source closure is unavailable or changed; original action history is retained."); return false; }
    return true;
}
// A retained profile is not a second source of authority. Resolve bindings
// with the same case-insensitive keys used by the rule executor, on admission
// and on reopen, before allowing any of them to enter the live context.
bool ProfileBindings(const TSharedPtr<FJsonObject>& Bindings,TMap<FName,FOGEntityId>& Out,FString& Error)
{
    static const TSet<FName> Reserved={TEXT("actor"),TEXT("subject"),TEXT("individual"),TEXT("owner"),TEXT("issuer"),
        TEXT("cause"),TEXT("action_request"),TEXT("action_completion"),TEXT("action_target"),TEXT("effect_authority"),
        TEXT("observed_receipt"),TEXT("source_primary"),TEXT("territory"),TEXT("location")};
    Out.Reset();
    for (const auto& Pair:Bindings->Values)
    {
        FString Text; FGuid Value;
        if (Pair.Key.IsEmpty() || Pair.Key.Len()>=NAME_SIZE || Pair.Key.StartsWith(TEXT("effect_"),ESearchCase::IgnoreCase) ||
            !Pair.Value.IsValid() || !Pair.Value->TryGetString(Text) || !FGuid::Parse(Text,Value) || !Value.IsValid())
        { Error=TEXT("Individual objective bindings need a real name and entity identity."); return false; }
        const FName Key(*Pair.Key);
        if (Key.IsNone() || Reserved.Contains(Key) || Out.Contains(Key) || (Key==TEXT("target") && Pair.Key!=TEXT("target")))
        { Error=TEXT("An individual objective binding aliases another binding or a canonical authority."); return false; }
        Out.Add(Key,FOGEntityId(Value));
    }
    return true;
}
bool IndividualContext(IOGWorldStore& Store,const FOGEntityId& Runtime,const TSharedPtr<FJsonObject>& State,
    int64 At,bool Offline,FOGStrategicRuleContext& Context,bool& CanAct,FString& Error,FOGOptionalPackageHost* Host)
{
    Context={}; Context.ActorId=Id(State,TEXT("actor_id")); Context.SubjectId=Runtime;
    Context.TargetId=Id(State,TEXT("objective_target_id")); Context.WorldTick=At; Context.PackageHost=Host;
    Context.Bindings.Add(TEXT("individual"),Context.ActorId); Context.Bindings.Add(TEXT("issuer"),Id(State,TEXT("initiator_id")));
    Context.Bindings.Add(TEXT("cause"),Id(State,TEXT("cause_event_id")));
    Context.Bindings.Add(TEXT("action_request"),Id(State,TEXT("action_request_id")));
    Context.Bindings.Add(TEXT("action_completion"),Id(State,TEXT("completion_receipt_id")));
    Context.Bindings.Add(TEXT("action_target"),Id(State,TEXT("target_id")));
    Context.Bindings.Add(TEXT("observed_receipt"),Id(State,TEXT("observed_receipt_id")));
    auto EffectFacts=MakeShared<FJsonObject>(); int32 EffectCount=0;
    State->TryGetNumberField(TEXT("effect_count"),EffectCount);
    const auto Request=Id(State,TEXT("action_request_id"));
    for (int32 Index=0;Request.IsValid() && Index<EffectCount;++Index)
    {
        const FString Name=TEXT("effect_")+LexToString(Index);
        const auto ReceiptId=Stable(Request.ToString()+TEXT(":effect:")+LexToString(Index));
        Context.Bindings.Add(FName(*Name),ReceiptId);
        Context.Bindings.Add(FName(*(Name+TEXT("_receipt"))),ReceiptId);
        bool Found=false; FOGWorldEvent Receipt;
        if (!Store.TryReadWorldEvent(ReceiptId,Found,Receipt,Error)) return false;
        if (!Found || Receipt.WorldTick>At || Receipt.EventType!=TEXT("world.strategic_effect_resolved")) continue;
        TSharedPtr<FJsonObject> Result;
        if (!Parse(Receipt.PayloadJson,Result,Error)) return false;
        if (Id(Result,TEXT("cause_event_id"))!=Request) { Error=TEXT("Individual action child result has lost its exact source request."); return false; }
        EffectFacts->SetObjectField(LexToString(Index),Result);
        const TArray<TSharedPtr<FJsonValue>>* Created=nullptr;
        if (Result->TryGetArrayField(TEXT("created_entity_ids"),Created))
            for (int32 Child=0;Child<Created->Num();++Child)
            {
                FString Text; FGuid IdValue;
                if (!(*Created)[Child]->TryGetString(Text) || !FGuid::Parse(Text,IdValue) || !IdValue.IsValid()) return false;
                Context.Bindings.Add(FName(*(Name+TEXT("_entity_")+LexToString(Child))),FOGEntityId(IdValue));
                Context.Bindings.Add(FName(*(Name+TEXT("_result_")+LexToString(Child))),FOGEntityId(IdValue));
                if (Child==0) Context.Bindings.Add(FName(*(Name+TEXT("_result"))),FOGEntityId(IdValue));
            }
    }
    const TSharedPtr<FJsonObject>* Bindings=nullptr;
    if (!State->TryGetObjectField(TEXT("bindings"),Bindings)) { Error=TEXT("Individual objective bindings are absent."); return false; }
    TMap<FName,FOGEntityId> Named;
    if (!ProfileBindings(*Bindings,Named,Error)) return false;
    if (Named.FindRef(TEXT("target"))!=Context.TargetId || !Context.ActorId.IsValid() ||
        Runtime!=FOGIndividualAutonomyService::RuntimeIdFor(Context.ActorId))
    { Error=TEXT("Retained individual or target does not match the admitted profile."); return false; }
    Context.Bindings.Append(Named);
    FOGWorldIndividualView Individual;
    if (!FOGCharacterWorldStateService(Store).ReadIndividual(Context.ActorId,At,Individual,Error)) return false;
    CanAct=Individual.bAvailable;
    const FOGEntityId Owner=Individual.ContractRulerId.IsValid() ? Individual.ContractRulerId : Context.ActorId;
    Context.Bindings.Add(TEXT("owner"),Owner);
    Context.Facts=MakeShared<FJsonObject>(); Context.Facts->SetBoolField(TEXT("individual_available"),CanAct);
    Context.Facts->SetObjectField(TEXT("effects"),EffectFacts);
    const TSharedPtr<FJsonObject>* Observation=nullptr;
    if (State->TryGetObjectField(TEXT("observed_event"),Observation))
    {
        const auto ReceiptId=Id(State,TEXT("observed_receipt_id")); bool Exists=false; FOGWorldEvent Event;
        if (!ReceiptId.IsValid() || Id(*Observation,TEXT("event_id"))!=ReceiptId ||
            !Store.TryReadWorldEvent(ReceiptId,Exists,Event,Error) || !Exists || Event.WorldTick>At || Event.WorldTick<0)
        { if (Error.IsEmpty()) Error=TEXT("Individual observation lost its exact source receipt."); return false; }
        TSharedPtr<FJsonObject> Raw,Visible;
        if (!Parse(Event.PayloadJson,Raw,Error)) return false;
        if (OGIndividualObservation::Project(Event,Context.ActorId,Raw,Visible))
        {
            const auto PerceivedSource=OGIndividualObservation::PerceivedSource(Event,Visible);
            auto Actual=MakeShared<FJsonObject>(); Put(Actual,TEXT("event_id"),ReceiptId);
            Put(Actual,TEXT("primary_entity_id"),PerceivedSource); PutTick(Actual,TEXT("source_world_tick"),Event.WorldTick);
            Actual->SetStringField(TEXT("event_type"),Event.EventType.ToString()); Actual->SetObjectField(TEXT("payload"),Visible);
            Context.Facts->SetObjectField(TEXT("observation"),Actual);
            Context.Bindings.Add(TEXT("source_primary"),PerceivedSource);
        }
        else Context.Bindings.Remove(TEXT("observed_receipt"));
    }
    Context.Facts->SetBoolField(TEXT("offline"),Offline);
    TSharedPtr<FJsonObject> IndividualFacts;
    if (!FOGCharacterWorldStateService(Store).BuildIndividualFacts(Context.ActorId,At,IndividualFacts,Error)) return false;
    Context.Facts->SetObjectField(TEXT("individual"),IndividualFacts);
    bool Found=false; FOGWorldPresenceRecord Presence;
    if (!Store.TryReadWorldPresence(Context.ActorId,Found,Presence,Error)) return false;
    Context.Facts->SetBoolField(TEXT("has_actual_presence"),Found && Presence.UpdatedWorldTick<=At);
    if (Found && Presence.UpdatedWorldTick<=At)
    {
        Context.LocationId=Presence.LocationId;
        FOGLocationRecord Location;
        if (!Store.TryReadLocation(Presence.LocationId,Found,Location,Error)) return false;
        if (Found) Context.TerritoryId=Location.TerritoryId;
    }
    const TSharedPtr<FJsonObject>* Evidence=nullptr;
    Context.Evidence=MakeShared<FJsonObject>();
    if (Context.Facts->HasField(TEXT("observation")) && State->TryGetObjectField(TEXT("observed_evidence"),Evidence))
        Context.Evidence->Values=(*Evidence)->Values;
    if (State->HasField(TEXT("native_interrupted"))) Context.Facts->SetBoolField(TEXT("native_interrupted"),State->GetBoolField(TEXT("native_interrupted")));
    else Context.Facts->SetBoolField(TEXT("native_interrupted"),false);
    return OGIndividualDecision::ProjectFeedback(Store,State,Context,Error);
}
bool InteractionRoles(const FOGIndividualActionChoice& Action,const FOGStrategicRuleContext& Context,
    TMap<FName,FOGEntityId>& Out,FString& Error)
{
    Out.Reset(); TSet<FOGEntityId> Participants;
    for (const auto& Binding:Action.InteractionRoles)
    {
        const auto Entity=FOGStrategicRuleExecution::ResolveEntity(Binding.EntityBinding.ToString(),Context);
        if (Binding.Role.IsNone() || Out.Contains(Binding.Role) || !Entity.IsValid() || Participants.Contains(Entity))
        { Error=TEXT("The authored contextual action requires distinct real participants in each exact role."); return false; }
        Participants.Add(Entity); Out.Add(Binding.Role,Entity);
    }
    if (!Out.Contains(TEXT("player")) || !Participants.Contains(Context.ActorId))
    { Error=TEXT("A native individual action must bind the actual individual and canonical player Ruler."); return false; }
    return true;
}
bool ActorUnassigned(IOGWorldStore& Store,const FOGEntityId& Actor,int64 At,bool& Free,FString& Error)
{
    TSet<FOGEntityId> Reserved;
    if (!FOGGatheringDispatch::ReadAssignedParticipants(Store,Reserved,Error)) return false;
    bool Project=false;
    if (!FOGProjectService::IsAssigneeCommitted(Store,Actor,At,MAX_int64,{},Project,Error)) return false;
    Free=!Project && !Reserved.Contains(Actor); return true;
}
bool AuthoredActionContext(IOGWorldStore& Store,const FOGIndividualActionChoice& Action,FOGStrategicRuleContext& Context,
    bool& Allowed,FString& Error)
{
    Allowed=false;
    const auto Authority=FOGStrategicRuleExecution::ResolveEntity(Action.EffectAuthorityBinding.ToString(),Context);
    if (!Authority.IsValid()) return true;
    Context.Bindings.Add(TEXT("effect_authority"),Authority);
    return Condition(Store,Action.AuthorityRequirementsJson,Context,Allowed,Error);
}
// Predicates append top-level evidence and selected actions add facts. Sharing
// these two objects would record a rejected candidate's private observations
// in another candidate's outcome (and change the offline assessment).
FOGStrategicRuleContext DecisionContext(const FOGStrategicRuleContext& Base)
{
    auto Copy=Base;
    Copy.Facts=MakeShared<FJsonObject>(); Copy.Evidence=MakeShared<FJsonObject>();
    if (Base.Facts) Copy.Facts->Values=Base.Facts->Values;
    if (Base.Evidence) Copy.Evidence->Values=Base.Evidence->Values;
    return Copy;
}

// Candidate enumeration is read-only. Keep one storage page and one winner,
// not the complete population, all of its Knowledge or a growing dedup set.
// Different witnessed facts for the same target are idempotent under the
// total choice order below. Page size is a work window, not a population cap.
bool VisitTargets(IOGWorldStore& Store,const FOGIndividualActionChoice& Choice,const FOGStrategicRuleContext& Context,
    TFunctionRef<bool(const FOGEntityId&)> Visit,FString& Error)
{
    constexpr int32 PageSize=128;
    if (Choice.TargetSelection==TEXT("self")) return Visit(Context.ActorId);
    if (Choice.TargetSelection==TEXT("binding"))
    {
        const auto Target=FOGStrategicRuleExecution::ResolveEntity(Choice.TargetBinding.ToString(),Context);
        return !Target.IsValid() || Visit(Target);
    }
    if (Choice.TargetSelection==TEXT("known"))
    {
        FOGKnowledgeFactCursor After;
        do
        {
            TArray<FOGKnowledgeFactPageEntry> Page; FOGKnowledgeFactCursor Next;
            if (!Store.ListKnowledgeFactsPage(Context.ActorId,Context.WorldTick,PageSize,After,Page,Next,Error)) return false;
            for (const auto& Entry:Page)
            {
                const auto& Fact=Entry.Fact;
                if (Fact.OwnerEntityId!=Context.ActorId)
                { Error=TEXT("Knowledge discovery crossed an individual's evidence boundary."); return false; }
                if (!Fact.SubjectEntityId.IsValid() || !Fact.SourceEventId.IsValid() || Fact.BeliefState==TEXT("unavailable") ||
                    (!Choice.KnowledgeFactKeys.IsEmpty() && !Choice.KnowledgeFactKeys.Contains(Fact.FactKey))) continue;
                bool Visible=false;
                if (!FOGSharedWorldStateService(Store).VerifyKnowledgeEvidence(Fact,Context.WorldTick,Visible,Error)) return false;
                if (Visible && !Visit(Fact.SubjectEntityId)) return false;
            }
            if (Next.IsValid() && (Page.IsEmpty() || !Next.Follows(After) || !(Next==Page.Last().Cursor)))
            { Error=TEXT("Known individual target discovery did not advance."); return false; }
            After=Next;
        } while (After.IsValid());
        return true;
    }
    if (Choice.TargetSelection==TEXT("nearby"))
    {
        if (!Context.LocationId.IsValid()) return true;
        FOGEntityId After;
        do
        {
            TArray<FOGEntityId> Page; FOGEntityId Next;
            if (!Store.ListPresentEntityIdsPage(Context.LocationId,Choice.TargetEntityKind,After,PageSize,Page,Next,Error)) return false;
            for (const auto& Entity:Page)
            {
                bool Found=false; FOGWorldPresenceRecord Presence;
                if (!Store.TryReadWorldPresence(Entity,Found,Presence,Error)) return false;
                if (Found && Presence.EntityId==Entity && Presence.UpdatedWorldTick>=0 &&
                    Presence.UpdatedWorldTick<=Context.WorldTick && !Presence.LocalPosition.ContainsNaN() &&
                    Presence.LocationId==Context.LocationId && !Visit(Entity)) return false;
            }
            if (Next.IsValid() && (Page.IsEmpty() || Next!=Page.Last() || (After.IsValid() && Next.ToString()<=After.ToString())))
            { Error=TEXT("Nearby individual target discovery did not advance."); return false; }
            After=Next;
        } while (After.IsValid());
        return true;
    }
    Error=TEXT("Individual target discovery has no installed executor."); return false;
}
FString AttemptKey(FName Objective,FName Action,const FOGEntityId& Target)
{ return Objective.ToString()+TEXT("|")+Action.ToString()+TEXT("|")+Target.ToString(); }
struct FChoice
{
    int32 Objective=INDEX_NONE,Action=INDEX_NONE,Priority=0;
    OGPersonalAgency::FConsideration Preference;
    bool bPreferred=false;
    FOGEntityId Target;
    FOGStrategicRuleContext Context;
};
bool SelectChoice(IOGWorldStore& Store,const UOGIndividualAutonomyDefinition& Definition,
    const TSharedPtr<FJsonObject>& State,const FOGStrategicRuleContext& Context,FChoice& Out,FString& Error)
{
    Out={};
    const auto Goals=State->GetObjectField(TEXT("objectives")); const auto Attempts=State->GetObjectField(TEXT("action_results"));
    bool Unassigned=false;
    if (!ActorUnassigned(Store,Context.ActorId,Context.WorldTick,Unassigned,Error) ||
        !OGPersonalAgency::ReadPreference(Store,State,Context,Out.Preference,Error)) return false;
    for (int32 GoalIndex=0;GoalIndex<Definition.Objectives.Num();++GoalIndex)
    {
        const auto& Goal=Definition.Objectives[GoalIndex]; FString Status;
        if (Goals->TryGetStringField(Goal.ObjectiveId.ToString(),Status) && (Status==TEXT("fulfilled") || Status==TEXT("abandoned"))) continue;
        auto Motivation=DecisionContext(Context);
        bool Eligible=false,Finished=false,Abandoned=false;
        if (!Condition(Store,Goal.FulfillmentRequirementsJson,Motivation,Finished,Error) ||
            !Condition(Store,Goal.AbandonRequirementsJson,Motivation,Abandoned,Error)) return false;
        if (Finished || Abandoned) continue;
        if (!Condition(Store,Goal.ActivationRequirementsJson,Motivation,Eligible,Error)) return false;
        if (!Eligible) continue;
        for (int32 ActionIndex=0;ActionIndex<Goal.Actions.Num();++ActionIndex)
        {
            const auto& Action=Goal.Actions[ActionIndex];
            if (Action.bRequiresUnassignedActor && !Unassigned) continue;
            OGIndividualDecision::FPolicy Policy;
            if (!Policy.Read(Action.RequirementsJson,Error)) return false;
            const auto Consider=[&](const FOGEntityId& Target)->bool
            {
                const TSharedPtr<FJsonObject>* Previous=nullptr;
                if (Attempts->TryGetObjectField(AttemptKey(Goal.ObjectiveId,Action.ActionId,Target),Previous))
                {
                    int64 Completed=0;
                    if (!Action.bRepeatable) return true;
                    if (!Tick(*Previous,TEXT("completed_tick"),Completed,Error)) return false;
                    if (Completed>MAX_int64-Action.RepeatCooldownTicks || Context.WorldTick<Completed+Action.RepeatCooldownTicks) return true;
                }
                bool Found=false; FName Kind; FString Json; int64 Revision=0;
                if (!Store.TryReadEntity(Target,Found,Kind,Json,Revision,Error)) return false;
                if (!Found || (!Action.TargetEntityKind.IsNone() && Kind!=Action.TargetEntityKind)) return true;
                auto Specific=DecisionContext(Motivation); Specific.TargetId=Target;
                Specific.Bindings.Add(TEXT("target"),Target);
                const TSharedPtr<FJsonObject>* Feedback=nullptr;
                if (Specific.Facts->TryGetObjectField(TEXT("decision_feedback"),Feedback))
                    Specific.Facts->SetBoolField(TEXT("same_feedback_target"),Id(*Feedback,TEXT("target_id"))==Target);
                bool Allowed=false;
                if (!Condition(Store,Action.PerceptionRequirementsJson,Specific,Allowed,Error)) return false;
                if (Allowed && !FOGStrategicRuleExecution::Evaluate(Store,Policy.Eligible,Specific,Allowed,Error)) return false;
                if (Allowed && !AuthoredActionContext(Store,Action,Specific,Allowed,Error)) return false;
                if (!Allowed) return true;
                int32 Priority=Action.Priority;
                if (!Policy.Rank(Store,Specific,Action.Priority,Priority,Error)) return false;
                bool Preferred=false;
                if (!OGPersonalAgency::Matches(Store,Out.Preference,Action,Policy,Specific,Preferred,Error)) return false;
                bool Better=Out.Objective==INDEX_NONE;
                if (!Better)
                {
                    const auto& CurrentGoal=Definition.Objectives[Out.Objective];
                    // Acquired preference can only break an actual tie
                    // after every native gate and personal priority rule.
                    Better=Goal.Priority>CurrentGoal.Priority || (Goal.Priority==CurrentGoal.Priority &&
                        (Priority>Out.Priority || (Priority==Out.Priority && (Preferred!=Out.bPreferred?Preferred:
                            (GoalIndex==Out.Objective && ActionIndex==Out.Action && Target.ToString()<Out.Target.ToString())))));
                }
                if (Better)
                {
                    Out.Objective=GoalIndex; Out.Action=ActionIndex; Out.Priority=Priority;
                    Out.Target=Target; Out.Context=MoveTemp(Specific); Out.bPreferred=Preferred;
                }
                return true;
            };
            if (!VisitTargets(Store,Action,Motivation,Consider,Error)) return false;
        }
    }
    return true;
}
bool ResolveRows(const FOGWorldStrategicEventEffect& Effect,const FOGStrategicRuleContext& Context,
    TArray<TSharedPtr<FJsonValue>>& Out,FString& Error)
{
    TSharedPtr<FJsonObject> P;
    if (!Parse(Effect.PayloadJson,P,Error)) return false;
    const TArray<TSharedPtr<FJsonValue>>* Values=nullptr; TArray<TSharedPtr<FJsonValue>> Single;
    if (Effect.Kind==TEXT("individual_origin")) { Single.Add(MakeShared<FJsonValueObject>(P)); Values=&Single; }
    else if (!P->TryGetArrayField(TEXT("outcomes"),Values)) return false;
    FString Text; FJsonSerializer::Serialize(*Values,TJsonWriterFactory<>::Create(&Text));
    return FOGStrategicOutcomeScope::ResolveArray(Text,Context,Out,Error);
}
bool Describe(IOGWorldStore& Store,const FOGIndividualActionConsequences& Outcome,const FOGStrategicRuleContext& Context,
    TSharedPtr<FJsonObject>& Out,FString& Error)
{
    auto EffectContext=Context;
    if (const auto Authority=Context.Bindings.FindRef(TEXT("effect_authority")); Authority.IsValid()) EffectContext.ActorId=Authority;
    TSet<FOGEntityId> Scopes; TArray<TSharedPtr<FJsonValue>> Rows;
    for (const auto& Binding:Outcome.ConsequenceScopeBindings)
    { const auto Scope=FOGStrategicRuleExecution::ResolveEntity(Binding.ToString(),EffectContext); if (Scope.IsValid()) Scopes.Add(Scope); }
    for (const auto& Effect:Outcome.Effects)
    {
        if (Effect.Kind==TEXT("territorial_outcomes") || Effect.Kind==TEXT("facility_outcomes") || Effect.Kind==TEXT("geography_outcomes"))
            { TArray<TSharedPtr<FJsonValue>> Actual; if (!ResolveRows(Effect,EffectContext,Actual,Error)) return false; Rows.Append(Actual); }
        if (Effect.Kind==TEXT("resource_transfer"))
        {
            TSharedPtr<FJsonObject> P; FString From;
            if (!Parse(Effect.PayloadJson,P,Error) || !P->TryGetStringField(TEXT("from"),From)) return false;
            const auto Source=FOGStrategicRuleExecution::ResolveEntity(From.StartsWith(TEXT("$"))?From.Mid(1):From,EffectContext);
            if (Source.IsValid()) Scopes.Add(Source);
        }
    }
    if (!FOGStrategicOutcomeScope::CollectSovereigns(Store,Rows,Context.WorldTick,Scopes,Error)) return false;
    if (Outcome.RequestedIrreversibleLossBps>0 && Scopes.IsEmpty()) Scopes.Add(Context.Bindings.FindRef(TEXT("owner")));
    Out=ConsequenceAssessment(Scopes,Outcome.RequestedIrreversibleLossBps,Outcome.MaximumOfflineLossBps,Outcome.bProtectedCollapse);
    return true;
}
bool NextAt(IOGWorldStore& Store,const FOGEntityId& Location,int64 At,int64 Delay,bool Local,int64 DeadlineTick,int64& Out,FString& Error)
{
    Out=INDEX_NONE;
    if (Delay>0 && !Deadline(Store,Location,At,Delay,Local,Out,Error)) return false;
    if (DeadlineTick>=At && (Out<0 || DeadlineTick<Out)) Out=DeadlineTick;
    return true;
}
}

bool OGPersonalAgency::OpenProfile(IOGWorldStore& Database,const UOGIntelligenceDefinition& Psychology,
    const FOGEntityId& Actor,int64 At,FOGOptionalPackageHost* Host,UOGIndividualAutonomyDefinition*& Definition,
    FDocument& State,FOGStrategicRuleContext& Context,FString& Error)
{
    State.Reset(); Context={}; Definition=nullptr;
    const auto Runtime=FOGIndividualAutonomyService::RuntimeIdFor(Actor);
    bool Exists=false; FName Kind; FString Raw; int64 Revision=0;
    if (!Database.TryReadEntity(Runtime,Exists,Kind,Raw,Revision,Error)) return false;
    if (!Exists) return true;
    FDocument Stored; FString Channel,Status;
    if (Kind!=TEXT("individual_autonomy") || !Parse(Raw,Stored,Error) ||
        Id(Stored,TEXT("actor_id"))!=Actor || !Stored->TryGetStringField(TEXT("status"),Status)) return false;
    if (!Stored->TryGetStringField(TEXT("personal_psychology_id"),Channel) ||
        Channel!=Psychology.DefinitionId.ToString() || Status==TEXT("completed")) return true;
    int64 Created=0,Updated=0;
    UOGIndividualAutonomyDefinition* Current=nullptr;
    if (!ReadProfile(Database,Runtime,State,Created,Current,Error,Host) ||
        !Tick(State,TEXT("updated_tick"),Updated,Error) || Created<0 || Created>Updated || Updated>At ||
        Channel!=State->GetStringField(TEXT("personal_psychology_id")) || Id(State,TEXT("actor_id"))!=Actor) return false;
    bool CanAct=false;
    if (!IndividualContext(Database,Runtime,State,At,false,Context,CanAct,Error,Host)) return false;
    if (CanAct) Definition=Current;
    return true;
}

bool UOGIndividualAutonomyDefinition::ValidateDefinition_Implementation(FString& Error) const
{
    if (!Super::ValidateDefinition_Implementation(Error) || BlockedReconsiderationTicks<0 || Objectives.IsEmpty() ||
        !FOGStrategicRuleExecution::ValidatePredicate(EnrollmentRequirementsJson,Error) ||
        !FOGStrategicRuleExecution::ValidatePredicate(ReadinessRequirementsJson,Error) ||
        !FOGStrategicRuleExecution::ValidatePredicate(ObservedEventRequirementsJson,Error)) return false;
    TSet<FName> Goals;
    TSet<FString> Activities;
    FOGContentId Psychology;
    for (const auto& Goal:Objectives)
    {
        if (Goal.ObjectiveId.IsNone() || Goal.ObjectiveId.ToString().Contains(TEXT("|")) || Goals.Contains(Goal.ObjectiveId) || Goal.Actions.IsEmpty())
        { Error=TEXT("Individual objectives need distinct identities and meaningful authored actions."); return false; }
        Goals.Add(Goal.ObjectiveId);
        for (const auto* Predicate:{&Goal.ActivationRequirementsJson,&Goal.FulfillmentRequirementsJson,&Goal.AbandonRequirementsJson})
            if (!FOGStrategicRuleExecution::ValidatePredicate(*Predicate,Error)) return false;
        TSet<FName> Actions;
        for (const auto& Action:Goal.Actions)
        {
            if (Action.ActionId.IsNone() || Action.ActionId.ToString().Contains(TEXT("|")) || Actions.Contains(Action.ActionId) || Action.MinimumDurationTicks<0 || Action.DeadlineDurationTicks<0 ||
                Action.ReconsiderationTicks<0 || Action.RepeatCooldownTicks<0 || (Action.bRepeatable && Action.RepeatCooldownTicks<=0) ||
                (Action.DeadlineDurationTicks>0 && Action.DeadlineDurationTicks<Action.MinimumDurationTicks) ||
                (Action.TargetSelection!=TEXT("self") && Action.TargetSelection!=TEXT("binding") && Action.TargetSelection!=TEXT("known") && Action.TargetSelection!=TEXT("nearby")) ||
                (Action.TargetSelection==TEXT("nearby") && Action.TargetEntityKind.IsNone()))
            { Error=TEXT("Individual action timing, target discovery or identity is invalid."); return false; }
            Actions.Add(Action.ActionId);
            OGIndividualDecision::FPolicy Policy;
            if (!Policy.Read(Action.RequirementsJson,Error)) return false;
            if (Policy.Activity.Psychology.IsValid())
            {
                if ((Action.TargetSelection!=TEXT("self") && Action.TargetSelection!=TEXT("known")) ||
                    (Psychology.IsValid() && Policy.Activity.Psychology!=Psychology) || Activities.Contains(Policy.Activity.Key))
                { Error=TEXT("Private alternatives must have unique meanings, one personal authority and self or known targets."); return false; }
                Psychology=Policy.Activity.Psychology;
                Activities.Add(Policy.Activity.Key);
            }
            for (const auto* Predicate:{&Action.PerceptionRequirementsJson,&Action.ContinuationRequirementsJson,
                &Action.CompletionRequirementsJson,&Action.AbortRequirementsJson,&Action.AuthorityRequirementsJson})
                if (!FOGStrategicRuleExecution::ValidatePredicate(*Predicate,Error)) return false;
            for (const auto* Outcome:{&Action.Start,&Action.Success,&Action.Failure,&Action.Abort}) if (!ValidateConsequences(*Outcome,Error)) return false;
            if (!Action.Interaction.Id.IsValid() && Action.Start.Effects.IsEmpty() && Action.Success.Effects.IsEmpty() &&
                Action.Failure.Effects.IsEmpty() && Action.Abort.Effects.IsEmpty())
            { Error=TEXT("A meaningful individual action requires actual gameplay consequences or an installed native interaction."); return false; }
            if (Action.Interaction.Id.IsValid() && (Action.Interaction.System!=TEXT("interaction") || Action.InteractionRoles.IsEmpty() || Action.InteractionCompletionNodes.IsEmpty()))
            { Error=TEXT("A physical contextual interaction requires its installed graph, exact roles and actual completion nodes."); return false; }
        }
    }
    return true;
}
void UOGIndividualAutonomyDefinition::CollectRequiredDefinitions(TArray<FOGDefinitionReference>& Out) const
{
    Super::CollectRequiredDefinitions(Out);
    for (const auto& Goal:Objectives) for (const auto& Action:Goal.Actions)
        if (Action.Interaction.Id.IsValid()) Out.Add(Action.Interaction);
}
bool UOGIndividualAutonomyDefinition::ValidateResolvedReferences(const FOGDefinitionResolver& Resolve,FString& Error) const
{
    for (const auto& Goal:Objectives) for (const auto& Action:Goal.Actions) if (Action.Interaction.Id.IsValid())
    {
        const auto* Definition=Cast<UOGInteractionDefinition>(Resolve(Action.Interaction.System,Action.Interaction.Id));
        FOGInteractionActionGraph Graph;
        if (!Definition || !Definition->BuildGraph(Graph,Error)) return false;
        for (const auto& Node:Action.InteractionCompletionNodes)
            if (!Graph.Nodes.ContainsByPredicate([&](const auto& Candidate){return Candidate.NodeId==Node;}))
            { Error=TEXT("Individual interaction completion must name an actual authored graph node."); return false; }
        TSet<FName> Roles;
        for (const auto& Role:Action.InteractionRoles)
        {
            if (Role.Role.IsNone() || Role.EntityBinding.IsNone() || Roles.Contains(Role.Role) || !Definition->Roles.Contains(Role.Role))
            { Error=TEXT("Individual interaction role does not belong to its actual graph."); return false; }
            Roles.Add(Role.Role);
        }
        if (Roles.Num()!=Definition->Roles.Num())
        { Error=TEXT("A contextual individual action must bind every role of its installed native graph."); return false; }
    }
    return true;
}
FOGEntityId FOGIndividualAutonomyService::RuntimeIdFor(const FOGEntityId& Individual)
{ return Stable(TEXT("individual_autonomy:")+Individual.ToString()); }

bool FOGIndividualAutonomyService::BeginProfile(const FOGEntityId& Individual,const FOGEntityId& Initiator,
    const FOGContentId& DefinitionId,const FString& BindingsJson,const FOGEntityId& CauseEvent,int64 At,
    FOGEntityId& OutRuntimeId,FString& Error,FOGOptionalPackageHost* Host)
{
    OutRuntimeId={}; Error.Reset();
    if (!Individual.IsValid() || !Initiator.IsValid() || !CauseEvent.IsValid() || At<0)
    { Error=TEXT("A meaningful individual objective requires actual participants, source history and canonical time."); return false; }
    auto* Library=UOGDefinitionLibrary::Get();
    auto* Definition=Library ? Cast<UOGIndividualAutonomyDefinition>(Library->Resolve(UOGIndividualAutonomyDefinition::DefinitionSystem(),DefinitionId)) : nullptr;
    if (!Definition || !Definition->ValidateDefinition(Error) ||
        !Definition->ValidateResolvedReferences([&](FName System,const FOGContentId& Id){return Library->Resolve(System,Id);},Error)) return false;
    TSharedPtr<FJsonObject> Bindings;
    if (!UOGDefinitionLibrary::ValidateUnambiguousJson(BindingsJson,Error) || !Parse(BindingsJson,Bindings,Error)) return false;
    TMap<FName,FOGEntityId> Named;
    if (!ProfileBindings(Bindings,Named,Error)) return false;
    if (!Store.BeginTransaction(Error)) return false;
    bool Committed=false; ON_SCOPE_EXIT { if (!Committed) { FString Ignored; Store.RollbackTransaction(Ignored); } };
    const auto Runtime=RuntimeIdFor(Individual); bool Found=false; FName Kind; FString Existing; int64 Revision=0;
    if (!Store.TryReadEntity(Runtime,Found,Kind,Existing,Revision,Error)) return false;
    if (Found)
    {
        TSharedPtr<FJsonObject> Previous; int64 Created=0,Updated=0;
        UOGIndividualAutonomyDefinition* Admitted=nullptr;
        if (!ReadProfile(Store,Runtime,Previous,Created,Admitted,Error,Host)) return false;
        const TSharedPtr<FJsonObject>* PreviousBindings=nullptr; TMap<FName,FOGEntityId> Enrolled;
        if (!Previous->TryGetObjectField(TEXT("bindings"),PreviousBindings) || !ProfileBindings(*PreviousBindings,Enrolled,Error) ||
            !Tick(Previous,TEXT("updated_tick"),Updated,Error) || At<Updated || Previous->GetStringField(TEXT("definition_id"))!=DefinitionId.ToString() ||
            Id(Previous,TEXT("actor_id"))!=Individual || Id(Previous,TEXT("initiator_id"))!=Initiator ||
            Id(Previous,TEXT("cause_event_id"))!=CauseEvent || !Named.OrderIndependentCompareEqual(Enrolled))
        { Error=TEXT("Only the exact original enrollment may reopen this individual's admitted objectives."); return false; }
        if (!Store.CommitTransaction(Error)) return false; Committed=true; OutRuntimeId=Runtime; return true;
    }
    FOGWorldEvent Cause;
    if (!Store.TryReadWorldEvent(CauseEvent,Found,Cause,Error)) return false;
    if (!Found || Cause.WorldTick>At || (Cause.PrimaryEntity!=Individual && Cause.PrimaryEntity!=Initiator &&
        !Cause.RelatedEntities.Contains(Individual) && !Cause.RelatedEntities.Contains(Initiator)))
    { Error=TEXT("Individual autonomy enrollment requires a causally related canonical event."); return false; }
    auto State=MakeShared<FJsonObject>(); State->SetStringField(TEXT("schema"),TEXT("individual_autonomy.v1"));
    State->SetStringField(TEXT("definition_id"),DefinitionId.ToString()); Put(State,TEXT("actor_id"),Individual);
    Put(State,TEXT("initiator_id"),Initiator); Put(State,TEXT("cause_event_id"),CauseEvent);
    State->SetObjectField(TEXT("bindings"),Bindings); State->SetObjectField(TEXT("objectives"),MakeShared<FJsonObject>());
    State->SetObjectField(TEXT("action_results"),MakeShared<FJsonObject>());
    State->SetObjectField(TEXT("observations"),MakeShared<FJsonObject>());
    TArray<TSharedPtr<FJsonValue>> EventTypes;
    for (const auto Type:Definition->ObservedEventTypes) EventTypes.Add(MakeShared<FJsonValueString>(Type.ToString()));
    State->SetArrayField(TEXT("observed_event_types"),EventTypes);
    Put(State,TEXT("target_id"),Id(Bindings,TEXT("target"))); Put(State,TEXT("objective_target_id"),Id(Bindings,TEXT("target")));
    PutTick(State,TEXT("created_tick"),At);
    PutTick(State,TEXT("sequence"),0); PutTick(State,TEXT("next_due_tick"),At);
    State->SetStringField(TEXT("status"),TEXT("deciding")); State->SetBoolField(TEXT("reserves_actor"),false);
    FString Source;
    if (!Fingerprint(*Definition,Source,Error)) return false;
    State->SetStringField(TEXT("definition_fingerprint"),Source);
    TSharedPtr<FJsonObject> Provenance;
    if (!FOGStrategicRuleExecution::CaptureDefinitionProvenance(Store,*Definition,Host,Provenance,Error)) return false;
    State->SetObjectField(TEXT("provenance"),Provenance);
    FOGStrategicRuleContext Context; bool CanAct=false,Eligible=false;
    if (!IndividualContext(Store,Runtime,State,At,false,Context,CanAct,Error,Host) ||
        !Condition(Store,Definition->EnrollmentRequirementsJson,Context,Eligible,Error)) return false;
    if (!Eligible) { Error=TEXT("The actual individual and source event do not qualify for these authored objectives."); return false; }
    Put(State,TEXT("owner_id"),Context.Bindings.FindRef(TEXT("owner"))); Put(State,TEXT("location_id"),Context.LocationId);
    State->SetNumberField(TEXT("requested_loss_bps"),0); State->SetNumberField(TEXT("maximum_loss_bps"),0);
    State->SetBoolField(TEXT("protected_collapse"),false); State->SetBoolField(TEXT("causally_locked"),false);
    auto Payload=MakeShared<FJsonObject>(); Put(Payload,TEXT("individual_id"),Individual); Put(Payload,TEXT("cause_event_id"),CauseEvent);
    Payload->SetStringField(TEXT("definition_id"),DefinitionId.ToString()); Payload->SetObjectField(TEXT("source_provenance"),Provenance);
    FOGContentId PersonalSource;
    for (const auto& Goal:Definition->Objectives) for (const auto& Action:Goal.Actions)
    {
        OGIndividualDecision::FPolicy Policy;
        if (!Policy.Read(Action.RequirementsJson,Error)) return false;
        if (Policy.Activity.Psychology.IsValid()) PersonalSource=Policy.Activity.Psychology;
    }
    FOGWorldEvent Admission;
    Admission.EventId=FOGEntityId::NewId(); Admission.PrimaryEntity=Runtime; Admission.WorldTick=At;
    Admission.EventType=TEXT("individual.objectives_admitted"); Admission.RelatedEntities={Individual,Initiator,CauseEvent};
    Admission.PayloadJson=Json(Payload);
    // The enrollment itself, unlike the ensuing deeds, is private. Older
    // profiles keep their original decision policy without fabricated proof.
    Admission.bChronicleEligible=false;
    Put(State,TEXT("enrollment_receipt_id"),Admission.EventId);
    if (PersonalSource.IsValid()) State->SetStringField(TEXT("personal_psychology_id"),PersonalSource.ToString());
    if (!Write(Store,Runtime,TEXT("individual_autonomy"),State,At,At,Error) ||
        !Store.AppendWorldEvent(Admission,Error) || !Store.CommitTransaction(Error)) return false;
    Committed=true; OutRuntimeId=Runtime; return true;
}

namespace
{
struct FStep
{
    FChoice Choice;
    bool bEvaluatedChoices=false;
    FName Stage;
    const FOGIndividualActionConsequences* Consequences=nullptr;
};
bool CurrentStep(IOGWorldStore& Store,const UOGIndividualAutonomyDefinition& Definition,
    const TSharedPtr<FJsonObject>& State,const FOGStrategicRuleContext& Base,bool CanAct,FStep& Out,FString& Error)
{
    Out={}; const auto Status=State->GetStringField(TEXT("status"));
    if (Status!=TEXT("executing") && Status!=TEXT("awaiting_native"))
    {
        bool Ready=false;
        if (!Condition(Store,Definition.ReadinessRequirementsJson,Base,Ready,Error)) return false;
        if (!CanAct || !Ready || (Definition.bRequiresPhysicalPresence && !Base.LocationId.IsValid())) return true;
        if (!SelectChoice(Store,Definition,State,Base,Out.Choice,Error)) return false;
        Out.bEvaluatedChoices=true;
        if (Out.Choice.Objective!=INDEX_NONE)
        {
            Out.Stage=TEXT("start");
            Out.Consequences=&Definition.Objectives[Out.Choice.Objective].Actions[Out.Choice.Action].Start;
        }
        return true;
    }
    const int32 Goal=static_cast<int32>(State->GetNumberField(TEXT("objective_index")));
    const int32 Choice=static_cast<int32>(State->GetNumberField(TEXT("action_index")));
    if (!Definition.Objectives.IsValidIndex(Goal) || !Definition.Objectives[Goal].Actions.IsValidIndex(Choice))
    { Error=TEXT("The individual's current action is not part of its admitted objective source."); return false; }
    const auto& Action=Definition.Objectives[Goal].Actions[Choice];
    Out.Choice.Objective=Goal; Out.Choice.Action=Choice; Out.Choice.Target=Id(State,TEXT("target_id"));
    Out.Choice.Context=DecisionContext(Base); Out.Choice.Context.TargetId=Out.Choice.Target;
    Out.Choice.Context.Bindings.Add(TEXT("target"),Out.Choice.Target);
    bool Continue=false,Abort=false,Complete=false,Authority=false;
    if (!Condition(Store,Action.ContinuationRequirementsJson,Out.Choice.Context,Continue,Error) ||
        !Condition(Store,Action.AbortRequirementsJson,Out.Choice.Context,Abort,Error) ||
        !AuthoredActionContext(Store,Action,Out.Choice.Context,Authority,Error)) return false;
    FString GoalState;
    State->GetObjectField(TEXT("objectives"))->TryGetStringField(Definition.Objectives[Goal].ObjectiveId.ToString(),GoalState);
    bool GoalFulfilled=false,GoalAbandoned=false;
    if (!Condition(Store,Definition.Objectives[Goal].FulfillmentRequirementsJson,Base,GoalFulfilled,Error) ||
        !Condition(Store,Definition.Objectives[Goal].AbandonRequirementsJson,Base,GoalAbandoned,Error)) return false;
    GoalFulfilled|=GoalState==TEXT("fulfilled"); Abort|=GoalState==TEXT("abandoned") || (!GoalFulfilled && GoalAbandoned);
    const bool NativeInterrupted=State->HasField(TEXT("native_interrupted")) && State->GetBoolField(TEXT("native_interrupted"));
    if (!CanAct || !Continue || !Authority || Abort || (Action.Interaction.Id.IsValid() && !Id(State,TEXT("completion_receipt_id")).IsValid() &&
        (NativeInterrupted || Base.LocationId!=Id(State,TEXT("action_location_id")))))
    {
        static const FOGIndividualActionConsequences NoUnauthorizedEffects;
        Out.Stage=TEXT("abort"); Out.Consequences=Authority ? &Action.Abort : &NoUnauthorizedEffects; return true;
    }
    int64 Earliest=0,DeadlineTick=-1;
    if (!Tick(State,TEXT("earliest_complete_tick"),Earliest,Error) || !Tick(State,TEXT("action_deadline_tick"),DeadlineTick,Error)) return false;
    if (Base.WorldTick>=Earliest && (!Action.Interaction.Id.IsValid() || Id(State,TEXT("completion_receipt_id")).IsValid()))
        if (!Condition(Store,Action.CompletionRequirementsJson,Out.Choice.Context,Complete,Error)) return false;
    if (Complete) { Out.Stage=TEXT("success"); Out.Consequences=&Action.Success; }
    else if (GoalFulfilled) { Out.Stage=TEXT("abort"); Out.Consequences=&Action.Abort; }
    else if (DeadlineTick>=0 && Base.WorldTick>=DeadlineTick) { Out.Stage=TEXT("failure"); Out.Consequences=&Action.Failure; }
    return true;
}
bool StepPayload(const TSharedPtr<FJsonObject>& State,const FStep& Step,const FOGStrategicRuleContext& Context,
    const FOGEntityId& Individual,TSharedPtr<FJsonObject>& Payload,FString& Error)
{
    const auto& Outcome=*Step.Consequences;
    Payload=MakeShared<FJsonObject>(); Put(Payload,TEXT("individual_id"),Individual); Put(Payload,TEXT("target_id"),Context.TargetId);
    Put(Payload,TEXT("location_id"),Context.LocationId); Put(Payload,TEXT("parent_action_id"),Id(State,TEXT("action_request_id")));
    Payload->SetStringField(TEXT("stage"),Step.Stage.ToString()); Payload->SetBoolField(TEXT("effects_applied"),!Outcome.Effects.IsEmpty());
    Payload->SetStringField(TEXT("objective_id"),Context.Facts->GetStringField(TEXT("objective_id")));
    Payload->SetStringField(TEXT("action_id"),Context.Facts->GetStringField(TEXT("action_id")));
    Payload->SetObjectField(TEXT("actual_context"),Context.Facts); Payload->SetObjectField(TEXT("provenance"),State->GetObjectField(TEXT("provenance")));
    Payload->SetObjectField(TEXT("resolution_evidence"),Context.Evidence);
    for (const auto& Effect:Outcome.Effects)
        if (Effect.Kind==TEXT("territorial_outcomes") || Effect.Kind==TEXT("facility_outcomes") || Effect.Kind==TEXT("geography_outcomes") ||
            Effect.Kind==TEXT("individual_origins") || Effect.Kind==TEXT("individual_origin"))
        {
            TArray<TSharedPtr<FJsonValue>> Rows,Combined;
            if (!ResolveRows(Effect,Context,Rows,Error)) return false;
            const TArray<TSharedPtr<FJsonValue>>* Existing=nullptr;
            const FString Field=Effect.Kind==TEXT("individual_origin") ? TEXT("individual_origins") : Effect.Kind.ToString();
            if (Payload->TryGetArrayField(Field,Existing)) Combined=*Existing;
            Combined.Append(Rows); Payload->SetArrayField(Field,Combined);
        }
    return true;
}
bool ApplyStep(IOGWorldStore& Store,const FOGEntityId& Runtime,const TSharedPtr<FJsonObject>& State,const FStep& Step,
    const FOGWorldStrategicEffectExecutor& Execute,int64 Sequence,FOGWorldEvent& Event,bool& Succeeded,FString& Failure,FString& Error)
{
    const auto& Outcome=*Step.Consequences;
    auto Context=Step.Choice.Context; const auto Individual=Context.ActorId;
    Context.ActorId=Context.Bindings.FindRef(TEXT("effect_authority"));
    if (!Context.ActorId.IsValid()) Context.ActorId=Individual;
    Event.EventId=Stable(Runtime.ToString()+TEXT(":action:")+LexToString(Sequence));
    Event.EventType=TEXT("individual.action_resolved"); Event.WorldTick=Context.WorldTick; Event.PrimaryEntity=Runtime;
    Event.RelatedEntities={Individual,Context.ActorId,Context.TargetId,Context.LocationId}; Event.bChronicleEligible=true;
    Event.RelatedEntities.Remove(FOGEntityId());
    TSharedPtr<FJsonObject> Payload;
    if (!StepPayload(State,Step,Context,Individual,Payload,Error)) return false;
    Event.PayloadJson=Json(Payload);
    if (!Store.BeginTransaction(Error)) return false;
    bool ChildOpen=true; ON_SCOPE_EXIT { if (ChildOpen) { FString Ignored; Store.RollbackTransaction(Ignored); } };
    if (Step.Stage!=TEXT("start") && State->GetBoolField(TEXT("reserves_actor")))
    {
        int64 Created=0; if (!Tick(State,TEXT("created_tick"),Created,Error)) return false;
        auto Released=MakeShared<FJsonObject>(); Released->Values=State->Values;
        Released->SetBoolField(TEXT("reserves_actor"),false);
        if (!Store.UpsertEntity(Runtime,TEXT("individual_autonomy"),Created,Json(Released),Error)) return false;
    }
    if (!Store.AppendWorldEvent(Event,Error)) return false;
    Succeeded=true;
    if (!Outcome.Effects.IsEmpty() && (!Execute || !Execute(Outcome.Effects,Context,Event.EventId,Succeeded,Failure,Error))) return false;
    if (Succeeded)
    {
        if (!Store.CommitTransaction(Error)) return false;
        ChildOpen=false; return true;
    }
    if (!Store.RollbackTransaction(Error)) return false;
    ChildOpen=false;
    Payload->RemoveField(TEXT("territorial_outcomes")); Payload->RemoveField(TEXT("facility_outcomes")); Payload->RemoveField(TEXT("geography_outcomes"));
    Payload->RemoveField(TEXT("individual_origins"));
    Payload->SetBoolField(TEXT("effects_applied"),false); Payload->SetStringField(TEXT("failure_reason"),Failure);
    Event.EventType=TEXT("individual.action_blocked"); Event.PayloadJson=Json(Payload);
    return Store.AppendWorldEvent(Event,Error);
}

bool UpdateObjectives(IOGWorldStore& Store,const FOGEntityId& Runtime,const UOGIndividualAutonomyDefinition& Definition,
    const TSharedPtr<FJsonObject>& State,const FOGStrategicRuleContext& Context,FString& Error)
{
    auto Goals=State->GetObjectField(TEXT("objectives"));
    for (const auto& Goal:Definition.Objectives)
    {
        FString Previous; Goals->TryGetStringField(Goal.ObjectiveId.ToString(),Previous);
        if (Previous==TEXT("fulfilled") || Previous==TEXT("abandoned")) continue;
        auto ObjectiveContext=DecisionContext(Context);
        bool Fulfilled=false,Abandoned=false,Active=false;
        if (!Condition(Store,Goal.FulfillmentRequirementsJson,ObjectiveContext,Fulfilled,Error) ||
            !Condition(Store,Goal.AbandonRequirementsJson,ObjectiveContext,Abandoned,Error) ||
            !Condition(Store,Goal.ActivationRequirementsJson,ObjectiveContext,Active,Error)) return false;
        const FString Current=Fulfilled ? TEXT("fulfilled") : Abandoned ? TEXT("abandoned") : Active ? TEXT("active") : TEXT("dormant");
        if (Current==Previous) continue;
        Goals->SetStringField(Goal.ObjectiveId.ToString(),Current);
        auto Payload=MakeShared<FJsonObject>(); Put(Payload,TEXT("individual_id"),Context.ActorId);
        Payload->SetStringField(TEXT("objective_id"),Goal.ObjectiveId.ToString()); Payload->SetStringField(TEXT("state"),Current);
        Payload->SetObjectField(TEXT("actual_context"),Context.Facts); Put(Payload,TEXT("observation_id"),Id(State,TEXT("observed_receipt_id")));
        FOGEntityId EventId;
        if (!Emit(Store,TEXT("individual.objective_changed"),Runtime,Context.WorldTick,Payload,{Context.ActorId,Context.TargetId},EventId,Error)) return false;
    }
    return true;
}
void Timer(const TSharedPtr<FJsonObject>& State,int64 At,int64 Duration,bool Local,int64 Due)
{
    PutTick(State,TEXT("timer_start_tick"),At); PutTick(State,TEXT("timer_duration_ticks"),Duration);
    State->SetBoolField(TEXT("timer_local"),Local); State->SetStringField(TEXT("timer_kind"),TEXT("duration"));
    PutTick(State,TEXT("next_due_tick"),Due);
}
bool IdleDeadline(IOGWorldStore& Store,const UOGIndividualAutonomyDefinition& Definition,const TSharedPtr<FJsonObject>& State,
    const FOGStrategicRuleContext& Context,int64& Due,FString& Error)
{
    if (!NextAt(Store,Context.LocationId,Context.WorldTick,Definition.BlockedReconsiderationTicks,false,-1,Due,Error)) return false;
    const auto Attempts=State->GetObjectField(TEXT("action_results"));
    for (const auto& Goal:Definition.Objectives) for (const auto& Choice:Goal.Actions) if (Choice.bRepeatable)
    {
        const FString Prefix=Goal.ObjectiveId.ToString()+TEXT("|")+Choice.ActionId.ToString()+TEXT("|");
        for (const auto& Pair:Attempts->Values) if (Pair.Key.StartsWith(Prefix))
        {
            int64 Completed=0;
            if (!Tick(Pair.Value->AsObject(),TEXT("completed_tick"),Completed,Error)) return false;
            if (Completed>MAX_int64-Choice.RepeatCooldownTicks) continue;
            const int64 Ready=Completed+Choice.RepeatCooldownTicks;
            if (Ready>Context.WorldTick && (Due<0 || Ready<Due)) Due=Ready;
        }
    }
    Timer(State,Context.WorldTick,Definition.BlockedReconsiderationTicks,false,Due); return true;
}
}

bool FOGIndividualAutonomyService::Advance(const FOGEntityId& Runtime,int64 At,bool Offline,
    const FOGWorldStrategicEffectExecutor& Execute,int64& OutNextDue,FString& OutOutcomeJson,FString& Error,FOGOptionalPackageHost* Host)
{
    OutNextDue=INDEX_NONE; OutOutcomeJson=TEXT("{\"effects_applied\":false}"); Error.Reset();
    if (!Store.BeginTransaction(Error)) return false;
    bool Committed=false; ON_SCOPE_EXIT { if (!Committed) { FString Ignored; Store.RollbackTransaction(Ignored); } };
    TSharedPtr<FJsonObject> State; int64 Created=0,Updated=0,Due=-1,Sequence=0; UOGIndividualAutonomyDefinition* Definition=nullptr;
    if (!ReadProfile(Store,Runtime,State,Created,Definition,Error,Host) || !Tick(State,TEXT("updated_tick"),Updated,Error) ||
        !Tick(State,TEXT("next_due_tick"),Due,Error) || !Tick(State,TEXT("sequence"),Sequence,Error)) return false;
    if (At<Updated || Sequence==MAX_int64) { Error=TEXT("Individual action progression cannot reverse chronology or exhaust its history identity."); return false; }
    if (Due<0 || At<Due)
    { OutNextDue=Due; if (!Store.CommitTransaction(Error)) return false; Committed=true; return true; }
    FOGStrategicRuleContext Context; bool CanAct=false;
    if (!IndividualContext(Store,Runtime,State,At,Offline,Context,CanAct,Error,Host) ||
        !UpdateObjectives(Store,Runtime,*Definition,State,Context,Error)) return false;
    Put(State,TEXT("owner_id"),Context.Bindings.FindRef(TEXT("owner"))); Put(State,TEXT("location_id"),Context.LocationId);
    FStep Step;
    if (!CurrentStep(Store,*Definition,State,Context,CanAct,Step,Error)) return false;
    // Immediate operational feedback is single-use. Long-term recollection
    // must come through accessible memory/Knowledge, never the action log.
    if (Step.bEvaluatedChoices) State->RemoveField(TEXT("decision_feedback_id"));
    bool EffectsApplied=false;
    if (Step.Consequences)
    {
        const auto& Goal=Definition->Objectives[Step.Choice.Objective]; const auto& Action=Goal.Actions[Step.Choice.Action];
        Step.Choice.Context.Facts->SetStringField(TEXT("objective_id"),Goal.ObjectiveId.ToString());
        Step.Choice.Context.Facts->SetStringField(TEXT("action_id"),Action.ActionId.ToString());
        FOGWorldEvent Result; bool Succeeded=false; FString Failure;
        if (!ApplyStep(Store,Runtime,State,Step,Execute,Sequence,Result,Succeeded,Failure,Error)) return false;
        if (Step.bEvaluatedChoices && !OGPersonalAgency::Consume(Store,Step.Choice.Preference,At,
            Succeeded && Step.Choice.bPreferred && Step.Stage==TEXT("start")?&Result:nullptr,Error)) return false;
        Put(State,TEXT("last_action_event_id"),Result.EventId);
        if ((!Succeeded && Step.Stage==TEXT("start")) || (Succeeded && Step.Stage!=TEXT("start")))
            Put(State,TEXT("decision_feedback_id"),Result.EventId);
        EffectsApplied=Succeeded && !Step.Consequences->Effects.IsEmpty();
        if (!Succeeded)
        {
            State->SetStringField(TEXT("blocked_reason"),Failure);
            if (!NextAt(Store,Context.LocationId,At,Definition->BlockedReconsiderationTicks,false,-1,OutNextDue,Error)) return false;
            Timer(State,At,Definition->BlockedReconsiderationTicks,false,OutNextDue);
        }
        else if (Step.Stage==TEXT("start"))
        {
            State->RemoveField(TEXT("blocked_reason")); State->RemoveField(TEXT("native_interrupted")); State->RemoveField(TEXT("completion_receipt_id"));
            State->RemoveField(TEXT("interaction_session_id")); State->RemoveField(TEXT("native_roles"));
            State->SetNumberField(TEXT("objective_index"),Step.Choice.Objective); State->SetNumberField(TEXT("action_index"),Step.Choice.Action);
            State->SetStringField(TEXT("objective_id"),Goal.ObjectiveId.ToString()); State->SetStringField(TEXT("action_id"),Action.ActionId.ToString());
            Put(State,TEXT("target_id"),Step.Choice.Target); Put(State,TEXT("action_request_id"),Result.EventId);
            Put(State,TEXT("action_location_id"),Context.LocationId); PutTick(State,TEXT("action_started_tick"),At);
            State->SetNumberField(TEXT("effect_count"),Action.Start.Effects.Num());
            State->SetBoolField(TEXT("reserves_actor"),Action.bReservesActor);
            State->SetStringField(TEXT("status"),Action.Interaction.Id.IsValid() ? TEXT("awaiting_native") : TEXT("executing"));
            int64 Earliest=At,DeadlineTick=INDEX_NONE;
            if (!Deadline(Store,Context.LocationId,At,Action.MinimumDurationTicks,Action.bLocalDuration,Earliest,Error)) return false;
            if (Action.DeadlineDurationTicks>0 && !Deadline(Store,Context.LocationId,At,Action.DeadlineDurationTicks,Action.bLocalDuration,DeadlineTick,Error)) return false;
            PutTick(State,TEXT("earliest_complete_tick"),Earliest); PutTick(State,TEXT("action_deadline_tick"),DeadlineTick);
            PutTick(State,TEXT("minimum_duration_ticks"),Action.MinimumDurationTicks); PutTick(State,TEXT("deadline_duration_ticks"),Action.DeadlineDurationTicks);
            State->SetBoolField(TEXT("action_local_duration"),Action.bLocalDuration);
            if (Action.Interaction.Id.IsValid())
            {
                TMap<FName,FOGEntityId> Roles;
                if (!InteractionRoles(Action,Step.Choice.Context,Roles,Error)) return false;
                auto SavedRoles=MakeShared<FJsonObject>();
                for (const auto& Role:Roles) SavedRoles->SetStringField(Role.Key.ToString(),Role.Value.ToString());
                State->SetObjectField(TEXT("native_roles"),SavedRoles);
                if (!NextAt(Store,Context.LocationId,At,Action.ReconsiderationTicks,Action.bLocalDuration,DeadlineTick,OutNextDue,Error)) return false;
                if (Earliest>At && (OutNextDue<0 || Earliest<OutNextDue)) OutNextDue=Earliest;
                Timer(State,At,Action.ReconsiderationTicks,Action.bLocalDuration,OutNextDue);
            }
            else { OutNextDue=Earliest; Timer(State,At,Action.MinimumDurationTicks,Action.bLocalDuration,OutNextDue); }
        }
        else
        {
            auto ResultState=MakeShared<FJsonObject>(); Put(ResultState,TEXT("result_event_id"),Result.EventId);
            ResultState->SetStringField(TEXT("outcome"),Step.Stage.ToString()); PutTick(ResultState,TEXT("completed_tick"),At);
            State->GetObjectField(TEXT("action_results"))->SetObjectField(AttemptKey(Goal.ObjectiveId,Action.ActionId,Step.Choice.Target),ResultState);
            State->SetStringField(TEXT("status"),TEXT("deciding")); State->SetBoolField(TEXT("reserves_actor"),false);
            State->RemoveField(TEXT("native_interrupted")); State->RemoveField(TEXT("blocked_reason"));
            OutNextDue=At; Timer(State,At,0,false,OutNextDue);
            FOGStrategicRuleContext Fresh; bool Available=false;
            if (!IndividualContext(Store,Runtime,State,At,Offline,Fresh,Available,Error,Host) ||
                !UpdateObjectives(Store,Runtime,*Definition,State,Fresh,Error)) return false;
        }
    }
    else if (State->GetStringField(TEXT("status"))==TEXT("executing") || State->GetStringField(TEXT("status"))==TEXT("awaiting_native"))
    {
        const auto& Action=Definition->Objectives[Step.Choice.Objective].Actions[Step.Choice.Action];
        int64 Limit=-1,Earliest=0;
        if (!Tick(State,TEXT("action_deadline_tick"),Limit,Error) || !Tick(State,TEXT("earliest_complete_tick"),Earliest,Error) ||
            !NextAt(Store,Context.LocationId,At,Action.ReconsiderationTicks,Action.bLocalDuration,Limit,OutNextDue,Error)) return false;
        if (Earliest>At && (OutNextDue<0 || Earliest<OutNextDue)) OutNextDue=Earliest;
        Timer(State,At,Action.ReconsiderationTicks,Action.bLocalDuration,OutNextDue);
    }
    else
    {
        if (Step.bEvaluatedChoices && !OGPersonalAgency::Consume(Store,Step.Choice.Preference,At,nullptr,Error)) return false;
        State->SetStringField(TEXT("status"),TEXT("waiting_context")); State->SetBoolField(TEXT("reserves_actor"),false);
        if (!IdleDeadline(Store,*Definition,State,Context,OutNextDue,Error)) return false;
    }
    bool AllResolved=true;
    for (const auto& Goal:Definition->Objectives)
    {
        FString Status; State->GetObjectField(TEXT("objectives"))->TryGetStringField(Goal.ObjectiveId.ToString(),Status);
        AllResolved&=Status==TEXT("fulfilled") || Status==TEXT("abandoned");
    }
    if (AllResolved && State->GetStringField(TEXT("status"))!=TEXT("executing") && State->GetStringField(TEXT("status"))!=TEXT("awaiting_native"))
    { State->SetStringField(TEXT("status"),TEXT("completed")); OutNextDue=INDEX_NONE; PutTick(State,TEXT("next_due_tick"),OutNextDue); }
    PutTick(State,TEXT("sequence"),Sequence+1); State->SetBoolField(TEXT("effects_applied"),EffectsApplied);
    State->SetNumberField(TEXT("requested_loss_bps"),0); State->SetNumberField(TEXT("maximum_loss_bps"),0);
    State->SetBoolField(TEXT("protected_collapse"),false); State->SetBoolField(TEXT("causally_locked"),false);
    if (!Write(Store,Runtime,TEXT("individual_autonomy"),State,Created,At,Error) || !Store.CommitTransaction(Error)) return false;
    OutOutcomeJson=Json(State); Committed=true; return true;
}

bool FOGIndividualAutonomyService::DescribeConsequences(const FOGEntityId& Runtime,int64 At,bool Offline,
    TSharedPtr<FJsonObject>& Out,FString& Error,FOGOptionalPackageHost* Host)
{
    Out=ConsequenceAssessment({},0,0,false);
    TSharedPtr<FJsonObject> State; int64 Created=0,Due=-1; UOGIndividualAutonomyDefinition* Definition=nullptr;
    if (!ReadProfile(Store,Runtime,State,Created,Definition,Error,Host) || !Tick(State,TEXT("next_due_tick"),Due,Error)) return false;
    if (Due<0 || At<Due) return true;
    FOGStrategicRuleContext Context; bool CanAct=false;
    if (!IndividualContext(Store,Runtime,State,At,Offline,Context,CanAct,Error,Host)) return false;
    FStep Step;
    if (!CurrentStep(Store,*Definition,State,Context,CanAct,Step,Error)) return false;
    if (Step.Consequences)
    {
        const auto& Goal=Definition->Objectives[Step.Choice.Objective]; const auto& Action=Goal.Actions[Step.Choice.Action];
        auto EffectContext=Step.Choice.Context; const auto Individual=EffectContext.ActorId;
        EffectContext.Facts->SetStringField(TEXT("objective_id"),Goal.ObjectiveId.ToString());
        EffectContext.Facts->SetStringField(TEXT("action_id"),Action.ActionId.ToString());
        if (const auto Authority=EffectContext.Bindings.FindRef(TEXT("effect_authority")); Authority.IsValid()) EffectContext.ActorId=Authority;
        TSharedPtr<FJsonObject> Payload;
        if (!StepPayload(State,Step,EffectContext,Individual,Payload,Error) ||
            !Describe(Store,*Step.Consequences,Step.Choice.Context,Out,Error)) return false;
        TArray<TSharedPtr<FJsonValue>> Scopes=Out->GetArrayField(TEXT("consequence_scopes"));
        if (!FOGStrategicOutcomeScope::CollectEffectConsequences(Store,Step.Consequences->Effects,EffectContext,Runtime,Payload,
            Step.Consequences->RequestedIrreversibleLossBps,Step.Consequences->MaximumOfflineLossBps,
            Step.Consequences->bProtectedCollapse,Scopes,Error,Host)) return false;
        Out->SetArrayField(TEXT("consequence_scopes"),Scopes);
    }
    return true;
}

namespace
{
bool NativeInteractionEvent(FName Type)
{ return Type==TEXT("interaction.entered") || Type==TEXT("interaction.action_completed") || Type==TEXT("interaction.exited"); }
bool AvailabilityEvent(FName Type)
{
    return Type==TEXT("individual.state_changed") || Type==TEXT("individual.died") || Type==TEXT("individual.revived") ||
        Type==TEXT("individual.recruited") || Type==TEXT("individual.released") || Type==TEXT("individual.promoted") ||
        Type==TEXT("individual.existentially_destroyed") || Type==TEXT("individual.regressed") ||
        Type==TEXT("individual.reincarnated") || Type==TEXT("individual.terminated") ||
        Type==TEXT("combat.encounter_started") || Type==TEXT("combat.turn_action_resolved") ||
        Type==TEXT("combat.world_projectile_launched") || Type==TEXT("combat.world_projectile_contact") || Type==TEXT("combat.world_projectile_retired") ||
        Type==TEXT("combat.ruler_command") || Type==TEXT("combat.world_impact_resolved") || Type==TEXT("combat.world_clock_advanced");
}
bool WantsReceipt(const TSharedPtr<FJsonObject>& State,FName Type)
{
    const FString Status=State->GetStringField(TEXT("status"));
    if (Status==TEXT("completed")) return false;
    if (AvailabilityEvent(Type) || OGIndividualObservation::CanChangeDecision(Type)) return true;
    if (Status==TEXT("awaiting_native") && NativeInteractionEvent(Type)) return true;
    const TArray<TSharedPtr<FJsonValue>>* Types=nullptr;
    if (!State->TryGetArrayField(TEXT("observed_event_types"),Types)) return false;
    return Types->ContainsByPredicate([&](const auto& Value){FString Name; return Value->TryGetString(Name) && Name==Type.ToString();});
}
bool NativeRolesMatch(const TSharedPtr<FJsonObject>& State,const TSharedPtr<FJsonObject>& Payload)
{
    const TSharedPtr<FJsonObject>* Roles=nullptr;
    const TArray<TSharedPtr<FJsonValue>>* Participants=nullptr;
    if (!State->TryGetObjectField(TEXT("native_roles"),Roles) || !Payload->TryGetArrayField(TEXT("participants"),Participants)) return false;
    TMap<FString,FOGEntityId> Actual;
    for (const auto& Value:*Participants)
    {
        if (!Value.IsValid() || Value->Type!=EJson::Object) return false;
        const auto Row=Value->AsObject(); FString Role; const auto Entity=Id(Row,TEXT("entity_id"));
        if (!Row->TryGetStringField(TEXT("role"),Role) || !Entity.IsValid() || Actual.Contains(Role)) return false;
        Actual.Add(Role,Entity);
    }
    for (const auto& Role:(*Roles)->Values)
    {
        FString Text; FGuid Entity;
        if (!Role.Value->TryGetString(Text) || !FGuid::Parse(Text,Entity) || Actual.FindRef(Role.Key)!=FOGEntityId(Entity)) return false;
    }
    return Actual.Num()==(*Roles)->Values.Num();
}
bool ReceiptRelates(const FOGWorldEvent& Receipt,const FOGEntityId& Entity)
{ return Entity.IsValid() && (Receipt.PrimaryEntity==Entity || Receipt.RelatedEntities.Contains(Entity)); }
}

bool FOGIndividualAutonomyService::WatchesEventType(FName EventType,bool& OutWatches,FString& Error) const
{
    OutWatches=false; FOGEntityId After;
    // A work page bounds resident identity enumeration, not the number of
    // individuals the World may contain or whose receipt may be relevant.
    constexpr int32 PageSize=256;
    do
    {
        TArray<FOGEntityId> Profiles; FOGEntityId Next;
        if (!Store.ListEntityIdsByKindPage(TEXT("individual_autonomy"),After,PageSize,Profiles,Next,Error)) return false;
        for (const auto& Runtime:Profiles)
        {
            TSharedPtr<FJsonObject> State; int64 Created=0;
            if (!Read(Store,Runtime,TEXT("individual_autonomy"),State,Created,Error)) return false;
            if (WantsReceipt(State,EventType)) { OutWatches=true; return true; }
        }
        if (Next.IsValid() && Next==After) { Error=TEXT("Individual watch paging did not advance."); return false; }
        After=Next;
    } while (After.IsValid());
    return true;
}

bool FOGIndividualAutonomyService::ObserveReceipt(const FOGEntityId& ReceiptId,int64 At,FString& Error,FOGOptionalPackageHost* Host)
{
    if (!Store.BeginTransaction(Error)) return false;
    bool Committed=false; ON_SCOPE_EXIT { if (!Committed) { FString Ignored; Store.RollbackTransaction(Ignored); } };
    bool Found=false; FOGWorldEvent Receipt;
    if (!Store.TryReadWorldEvent(ReceiptId,Found,Receipt,Error)) return false;
    if (!Found || Receipt.WorldTick<0 || Receipt.WorldTick>At)
    { Error=TEXT("An individual can only respond to an existing canonical receipt at its actual observation boundary."); return false; }
    TSharedPtr<FJsonObject> SharedPayload;
    FOGEntityId After;
    constexpr int32 PageSize=256;
    do
    {
        TArray<FOGEntityId> Profiles; FOGEntityId Next;
        if (!Store.ListEntityIdsByKindPage(TEXT("individual_autonomy"),After,PageSize,Profiles,Next,Error)) return false;
        for (const auto& Runtime:Profiles)
        {
        TSharedPtr<FJsonObject> State; int64 Created=0;
        if (!Read(Store,Runtime,TEXT("individual_autonomy"),State,Created,Error)) return false;
        if (Receipt.WorldTick<Created || !WantsReceipt(State,Receipt.EventType) || Receipt.PrimaryEntity==Runtime) continue;
        const TSharedPtr<FJsonObject>* Observations=nullptr;
        if (State->TryGetObjectField(TEXT("observations"),Observations) && (*Observations)->HasField(ReceiptId.ToString())) continue;
        const auto Individual=Id(State,TEXT("actor_id"));
        bool Relevant=ReceiptRelates(Receipt,Individual);
        // A requested operation's real result is an action completion signal.
        // Other distant entities require the individual's actual knowledge receipts.
        if (!Relevant)
        {
            int32 Count=0; State->TryGetNumberField(TEXT("effect_count"),Count);
            const auto Request=Id(State,TEXT("action_request_id"));
            for (int32 Index=0;Request.IsValid() && Index<Count && !Relevant;++Index)
            {
                FOGWorldEvent Child; bool ChildFound=false;
                const auto ChildId=Stable(Request.ToString()+TEXT(":effect:")+LexToString(Index));
                if (!Store.TryReadWorldEvent(ChildId,ChildFound,Child,Error)) return false;
                if (!ChildFound || Child.WorldTick>At || Child.EventType!=TEXT("world.strategic_effect_resolved")) continue;
                TSharedPtr<FJsonObject> Result; TArray<FOGEntityId> Entities;
                if (!Parse(Child.PayloadJson,Result,Error) || !Ids(Result,TEXT("created_entity_ids"),Entities,Error)) return false;
                if (Id(Result,TEXT("cause_event_id"))!=Request) { Error=TEXT("Individual action result is detached from its actual request."); return false; }
                for (const auto& Entity:Entities) Relevant|=ReceiptRelates(Receipt,Entity);
                Relevant|=ReceiptId==ChildId;
            }
        }
        if (!Relevant) continue;
        UOGIndividualAutonomyDefinition* Definition=nullptr;
        if (!ReadProfile(Store,Runtime,State,Created,Definition,Error,Host)) return false;
        if (!SharedPayload.IsValid() && !Parse(Receipt.PayloadJson,SharedPayload,Error)) return false;
        TSharedPtr<FJsonObject> Payload;
        if (!OGIndividualObservation::Project(Receipt,Individual,SharedPayload,Payload)) continue;
        FOGStrategicRuleContext Context; bool CanAct=false;
        if (!IndividualContext(Store,Runtime,State,At,false,Context,CanAct,Error,Host)) return false;
        const auto PerceivedSource=OGIndividualObservation::PerceivedSource(Receipt,Payload);
        Context.Bindings.Add(TEXT("observed_receipt"),ReceiptId); Context.Bindings.Add(TEXT("source_primary"),PerceivedSource);
        auto Observation=MakeShared<FJsonObject>(); Put(Observation,TEXT("event_id"),ReceiptId);
        Put(Observation,TEXT("primary_entity_id"),PerceivedSource); PutTick(Observation,TEXT("source_world_tick"),Receipt.WorldTick);
        Observation->SetStringField(TEXT("event_type"),Receipt.EventType.ToString()); Observation->SetObjectField(TEXT("payload"),Payload);
        Context.Facts->SetObjectField(TEXT("observation"),Observation); Context.Evidence=MakeShared<FJsonObject>();
        bool Accepted=false;
        const bool ActiveNative=State->GetStringField(TEXT("status"))==TEXT("awaiting_native");
        if (ActiveNative && NativeInteractionEvent(Receipt.EventType) && Id(Payload,TEXT("context_event_id"))==Id(State,TEXT("action_request_id")))
        {
            const int32 Goal=static_cast<int32>(State->GetNumberField(TEXT("objective_index")));
            const int32 Choice=static_cast<int32>(State->GetNumberField(TEXT("action_index")));
            if (!Definition->Objectives.IsValidIndex(Goal) || !Definition->Objectives[Goal].Actions.IsValidIndex(Choice))
            { Error=TEXT("Native action receipt has no retained authored objective action."); return false; }
            const auto& Action=Definition->Objectives[Goal].Actions[Choice]; FString Graph,Reason,Revision;
            const auto Session=Id(Payload,TEXT("session_id"));
            auto* Library=UOGDefinitionLibrary::Get();
            const auto* Native=Library?Cast<UOGInteractionDefinition>(Library->Resolve(TEXT("interaction"),Action.Interaction.Id)):nullptr;
            if (!Payload->TryGetStringField(TEXT("graph_id"),Graph) || Graph!=Action.Interaction.Id.ToString() ||
                !Payload->TryGetStringField(TEXT("reason"),Reason) || !Session.IsValid() || !NativeRolesMatch(State,Payload) || !Native) continue;
            Payload->TryGetStringField(TEXT("graph_source_revision"),Revision);
            if (Revision!=Native->SourceRevision) continue;
            const auto PriorSession=Id(State,TEXT("interaction_session_id"));
            if (PriorSession.IsValid() && PriorSession!=Session) continue;
            if (Receipt.EventType==TEXT("interaction.entered"))
            {
                if (Session!=ReceiptId) continue;
                Put(State,TEXT("interaction_session_id"),Session); Accepted=true;
            }
            else
            {
                FOGWorldEvent Entry; bool EntryFound=false; TSharedPtr<FJsonObject> EntryPayload;
                if (!Store.TryReadWorldEvent(Session,EntryFound,Entry,Error)) return false;
                if (!EntryFound || Entry.EventType!=TEXT("interaction.entered") || Entry.WorldTick>Receipt.WorldTick ||
                    Entry.PrimaryEntity!=Receipt.PrimaryEntity || !Parse(Entry.PayloadJson,EntryPayload,Error)) return false;
                if (Id(EntryPayload,TEXT("context_event_id"))!=Id(State,TEXT("action_request_id")) ||
                    EntryPayload->GetStringField(TEXT("graph_id"))!=Graph || !NativeRolesMatch(State,EntryPayload)) continue;
                Put(State,TEXT("interaction_session_id"),Session);
                if (Receipt.EventType==TEXT("interaction.action_completed") && Action.InteractionCompletionNodes.Contains(FName(*Reason)))
                { Put(State,TEXT("completion_receipt_id"),ReceiptId); Accepted=true; }
                else if (Receipt.EventType==TEXT("interaction.exited") && !Id(State,TEXT("completion_receipt_id")).IsValid())
                { State->SetBoolField(TEXT("native_interrupted"),true); Accepted=true; }
            }
        }
        if (!Accepted && AvailabilityEvent(Receipt.EventType) && ReceiptRelates(Receipt,Individual)) Accepted=true;
        if (!Accepted && Definition->ObservedEventTypes.Contains(Receipt.EventType))
            if (!Condition(Store,Definition->ObservedEventRequirementsJson,Context,Accepted,Error)) return false;
        // A newly accessible belief or changed relationship may unblock an
        // existing intent with no polling timer. It is not automatically an
        // authored observation and must not overwrite the retained stimulus.
        const bool EvidenceWake=OGIndividualObservation::CanChangeDecision(Receipt.EventType) &&
            (Receipt.PrimaryEntity==Individual || ((Receipt.EventType==TEXT("relationship.resolved") ||
            Receipt.EventType==TEXT("interaction.action_completed") || Receipt.EventType==OGNarrative::NarrativeReceiptType) &&
            Receipt.RelatedEntities.Contains(Individual)));
        if (!Accepted && !EvidenceWake) continue;
        int64 Sequence=0,Updated=0;
        if (!Tick(State,TEXT("sequence"),Sequence,Error) || !Tick(State,TEXT("updated_tick"),Updated,Error)) return false;
        if (At<Updated || Sequence==MAX_int64)
        { Error=TEXT("Individual receipt progression would reverse canonical time or exhaust its sequence identity."); return false; }
        auto Seen=State->HasTypedField<EJson::Object>(TEXT("observations")) ? State->GetObjectField(TEXT("observations")) : MakeShared<FJsonObject>();
        Seen->SetStringField(ReceiptId.ToString(),LexToString(At)); State->SetObjectField(TEXT("observations"),Seen);
        if (Accepted)
        {
            Put(State,TEXT("observed_receipt_id"),ReceiptId); State->SetObjectField(TEXT("observed_event"),Observation);
            State->SetObjectField(TEXT("observed_evidence"),Context.Evidence);
        }
        State->SetStringField(TEXT("timer_kind"),TEXT("wake"));
        PutTick(State,TEXT("sequence"),Sequence+1); PutTick(State,TEXT("next_due_tick"),At);
        if (!Write(Store,Runtime,TEXT("individual_autonomy"),State,Created,At,Error)) return false;
        }
        if (Next.IsValid() && Next==After) { Error=TEXT("Individual receipt paging did not advance."); return false; }
        After=Next;
    } while (After.IsValid());
    if (!Store.CommitTransaction(Error)) return false;
    Committed=true; return true;
}

bool FOGIndividualAutonomyService::RefreshDeadline(const FOGEntityId& Runtime,int64 At,FString& Error)
{
    TSharedPtr<FJsonObject> State; int64 Created=0;
    if (!Read(Store,Runtime,TEXT("individual_autonomy"),State,Created,Error)) return false;
    if (State->GetStringField(TEXT("status"))==TEXT("completed")) return true;
    bool ActionLocal=false,TimerLocal=false;
    State->TryGetBoolField(TEXT("action_local_duration"),ActionLocal); State->TryGetBoolField(TEXT("timer_local"),TimerLocal);
    const bool Active=State->GetStringField(TEXT("status"))==TEXT("executing") || State->GetStringField(TEXT("status"))==TEXT("awaiting_native");
    if (!TimerLocal && !(Active && ActionLocal)) return true;
    int64 Due=-1,PreviousDue=-1,TimerStart=0,Duration=0,Updated=0,Sequence=0;
    if (!Tick(State,TEXT("next_due_tick"),PreviousDue,Error) || !Tick(State,TEXT("updated_tick"),Updated,Error) ||
        !Tick(State,TEXT("sequence"),Sequence,Error)) return false;
    if (At<Created || At<Updated) return true;
    Due=PreviousDue; bool Changed=false;
    int64 Earliest=-1,ActionDeadline=-1;
    if (Active)
    {
        if (!Tick(State,TEXT("earliest_complete_tick"),Earliest,Error) || !Tick(State,TEXT("action_deadline_tick"),ActionDeadline,Error)) return false;
        if (ActionLocal)
        {
            int64 Start=0,Minimum=0,Limit=0,NewEarliest=-1,NewDeadline=-1;
            if (!Tick(State,TEXT("action_started_tick"),Start,Error) || !Tick(State,TEXT("minimum_duration_ticks"),Minimum,Error) ||
                !Tick(State,TEXT("deadline_duration_ticks"),Limit,Error) ||
                !Deadline(Store,Id(State,TEXT("action_location_id")),Start,Minimum,true,NewEarliest,Error)) return false;
            if (Limit>0 && !Deadline(Store,Id(State,TEXT("action_location_id")),Start,Limit,true,NewDeadline,Error)) return false;
            Changed=NewEarliest!=Earliest || NewDeadline!=ActionDeadline; Earliest=NewEarliest; ActionDeadline=NewDeadline;
            PutTick(State,TEXT("earliest_complete_tick"),Earliest); PutTick(State,TEXT("action_deadline_tick"),ActionDeadline);
        }
    }
    FString TimerKind; State->TryGetStringField(TEXT("timer_kind"),TimerKind);
    if (TimerKind!=TEXT("wake") && State->HasField(TEXT("timer_start_tick")))
    {
        if (!Tick(State,TEXT("timer_start_tick"),TimerStart,Error) || !Tick(State,TEXT("timer_duration_ticks"),Duration,Error)) return false;
        if (Duration>0)
        {
            const auto Location=Active ? Id(State,TEXT("action_location_id")) : Id(State,TEXT("location_id"));
            if (!Deadline(Store,Location,TimerStart,Duration,TimerLocal,Due,Error)) return false;
        }
        else Due=PreviousDue==TimerStart ? TimerStart : INDEX_NONE;
        if (Active && Earliest>TimerStart && (Due<0 || Earliest<Due)) Due=Earliest;
        if (Active && ActionDeadline>=0 && (Due<0 || ActionDeadline<Due)) Due=ActionDeadline;
    }
    Changed|=Due!=PreviousDue;
    if (!Changed) return true;
    if (Sequence==MAX_int64) { Error=TEXT("Individual deadline projection has exhausted its sequence identity."); return false; }
    PutTick(State,TEXT("next_due_tick"),Due); PutTick(State,TEXT("sequence"),Sequence+1);
    // Reprojection changes a deadline, not the last causal gameplay timestamp.
    return Store.UpsertEntity(Runtime,TEXT("individual_autonomy"),Created,Json(State),Error);
}

bool FOGIndividualAutonomyService::ReadInteractionRequest(const FOGEntityId& Individual,const FOGEntityId& PlayerRuler,
    int64 At,FOGIndividualInteractionRequest& Out,FString& Error,FOGOptionalPackageHost* Host)
{
    Out={}; const auto Runtime=RuntimeIdFor(Individual);
    TSharedPtr<FJsonObject> State; int64 Created=0; UOGIndividualAutonomyDefinition* Definition=nullptr;
    if (!ReadProfile(Store,Runtime,State,Created,Definition,Error,Host)) return false;
    if (State->GetStringField(TEXT("status"))!=TEXT("awaiting_native") || Id(State,TEXT("completion_receipt_id")).IsValid() ||
        (State->HasField(TEXT("native_interrupted")) && State->GetBoolField(TEXT("native_interrupted"))))
    { Error=TEXT("This individual has no pending native contextual action."); return false; }
    FOGStrategicRuleContext Context; bool CanAct=false;
    if (!IndividualContext(Store,Runtime,State,At,false,Context,CanAct,Error,Host)) return false;
    FStep Step;
    if (!CurrentStep(Store,*Definition,State,Context,CanAct,Step,Error)) return false;
    if (!CanAct || Step.Consequences || !Context.LocationId.IsValid() || Context.LocationId!=Id(State,TEXT("action_location_id")))
    { Error=TEXT("The individual's actual state no longer permits the pending contextual action."); return false; }
    const auto& Action=Definition->Objectives[Step.Choice.Objective].Actions[Step.Choice.Action];
    TMap<FName,FOGEntityId> Roles;
    if (!InteractionRoles(Action,Step.Choice.Context,Roles,Error)) return false;
    if (Roles.FindRef(TEXT("player"))!=PlayerRuler)
    { Error=TEXT("This contextual action requires its actual authored player participant."); return false; }
    const auto SavedRoles=State->GetObjectField(TEXT("native_roles"));
    for (const auto& Role:Roles)
    {
        FGuid Original;
        FString Saved;
        if (!SavedRoles->TryGetStringField(Role.Key.ToString(),Saved) || !FGuid::Parse(Saved,Original) || FOGEntityId(Original)!=Role.Value)
        { Error=TEXT("A contextual action's original participant binding changed before native admission."); return false; }
        FOGWorldIndividualView View; bool Found=false; FOGWorldPresenceRecord Presence;
        if (!FOGCharacterWorldStateService(Store).ReadIndividual(Role.Value,At,View,Error) ||
            !Store.TryReadWorldPresence(Role.Value,Found,Presence,Error)) return false;
        if (!View.bAvailable || !Found || Presence.UpdatedWorldTick>At || Presence.LocationId!=Context.LocationId)
        { Error=TEXT("Every contextual action participant must be available at the same actual physical location."); return false; }
    }
    bool Found=false; FOGWorldEvent Source;
    const auto Request=Id(State,TEXT("action_request_id"));
    if (!Store.TryReadWorldEvent(Request,Found,Source,Error)) return false;
    if (!Found || Source.EventType!=TEXT("individual.action_resolved") || Source.PrimaryEntity!=Runtime || Source.WorldTick>At)
    { Error=TEXT("The contextual action has no actual admitted source request."); return false; }
    Out.RuntimeId=Runtime; Out.IndividualId=Individual; Out.CauseEventId=Request;
    Out.LocationId=Context.LocationId; Out.GraphId=Action.Interaction.Id; Out.Roles=MoveTemp(Roles); return true;
}
