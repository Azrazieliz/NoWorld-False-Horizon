#include "Narrative/OGNarrativeService.h"

#include "Narrative/OGNarrativeFingerprint.h"
#include "Narrative/OGNarrativeChronicle.h"
#include "Narrative/OGNarrativeJson.h"
#include "Narrative/OGNarrativeKnowledge.h"
#include "Runtime/OGCanonicalClockRuntime.h"
#include "Runtime/OGReportService.h"
#include "Serialization/JsonSerializer.h"
#include "World/OGStrategicOutcomeScope.h"
#include "World/OGStrategicRuleExecution.h"
#include "World/OGTerritoryControlService.h"

namespace
{
using namespace OGNarrative;

FOGEntityId NarrativeProject(const FOGNarrativeCommand& Command)
{
    const bool Quest=Command.Kind==EOGNarrativeCommand::AcceptQuest || Command.Kind==EOGNarrativeCommand::AdvanceQuest ||
        Command.Kind==EOGNarrativeCommand::CompleteQuest || Command.Kind==EOGNarrativeCommand::ResolveQuestOutcome || Command.Kind==EOGNarrativeCommand::AbandonQuest;
    FString Key; Part(Key,TEXT("noworld.narrative.project.v1")); Part(Key,Command.Context.RulerId.ToString());
    Part(Key,Quest?TEXT("quest"):TEXT("dialogue")); Part(Key,Command.ContentId.ToString());
    Part(Key,Quest?FOGEntityId().ToString():Command.Context.SubjectId.ToString());
    FGuid Guid; FGuid::ParseExact(Digest(Key),EGuidFormats::Digits,Guid); return FOGEntityId(Guid);
}
FOGEntityId AttemptId(const FOGEntityId& Project,const FOGNarrativeCommand& Command,int64 Tick,
    int64 Attempt,const FString& Token)
{
    FString Key; Part(Key,TEXT("noworld.narrative.execution.v1")); Part(Key,Project.ToString());
    Part(Key,CommandHash(Command)); Part(Key,LexToString(Tick)); Part(Key,LexToString(Attempt)); Part(Key,Token);
    FGuid Guid; FGuid::ParseExact(Digest(Key),EGuidFormats::Digits,Guid); return FOGEntityId(Guid);
}
bool Exact(const FObject& Object,const TCHAR* Key,int64& Value,FString& Error)
{
    FString Text;
    if (Object->TryGetStringField(Key,Text) && Decimal(Text,Value)) return true;
    return Fail(Error,TEXT("narrative execution"),FString::Printf(TEXT("missing exact nonnegative %s"),Key));
}
bool Entity(const FObject& Object,const TCHAR* Key,FOGEntityId& Out,bool Required,FString& Error)
{
    FString Text;
    if (!Object->TryGetStringField(Key,Text) || !FGuid::ParseExact(Text,EGuidFormats::DigitsWithHyphens,Out.Value) ||
        (Required && !Out.IsValid())) return Fail(Error,TEXT("narrative execution"),FString::Printf(TEXT("invalid %s"),Key));
    return true;
}
bool ReadExecution(IOGWorldStore& Store,const FOGEntityId& Id,int64 Tick,FOGProjectRecord& Project,
    FObject& Root,FObject& Execution,FOGNarrativeCommand& Command,FString& Error)
{
    bool Found=false;
    if (!Store.TryReadProject(Id,Found,Project,Error)) return false;
    if (!Found || (Project.ProjectTypeId!=FOGContentId(TEXT("noworld:narrative.quest")) &&
        Project.ProjectTypeId!=FOGContentId(TEXT("noworld:narrative.dialogue"))) || Project.ResolveWorldTick>Tick ||
        !ReadObject(Project.PayloadJson,Root,Error))
        return Fail(Error,TEXT("narrative execution"),TEXT("an existing narrative Project at this World tick is required"));
    const FObject* Saved=nullptr;
    if (!Root->TryGetObjectField(TEXT("narrative_execution"),Saved) || !Saved || !*Saved)
        return Fail(Error,TEXT("narrative execution"),TEXT("the narrative Project has no execution contract"));
    Execution=*Saved;
    FOGEntityId ReceiptId; FOGWorldEvent Receipt; FObject Proof; const FObject* Context=nullptr;
    FString Content,Definition,ReceiptDefinition,ReceiptContent;
    if (!Entity(Execution,TEXT("last_receipt_event_id"),ReceiptId,true,Error) ||
        !Store.TryReadWorldEvent(ReceiptId,Found,Receipt,Error) || !Found ||
        Receipt.EventType!=NarrativeReceiptType || Receipt.PrimaryEntity!=Project.OwnerEntityId || Receipt.WorldTick>Tick ||
        !ReadObject(Receipt.PayloadJson,Proof,Error) ||
        !Proof->TryGetObjectField(TEXT("execution_context"),Context) || !Context || !*Context ||
        !Root->TryGetStringField(TEXT("content_id"),Content) || !FOGContentId(Content).IsValid() ||
        !Root->TryGetStringField(TEXT("definition_hash"),Definition) ||
        !Proof->TryGetStringField(TEXT("definition_hash"),ReceiptDefinition) || Definition!=ReceiptDefinition ||
        !Proof->TryGetStringField(TEXT("content_id"),ReceiptContent) || Content!=ReceiptContent ||
        !Entity(*Context,TEXT("ruler_id"),Command.Context.RulerId,true,Error) || Command.Context.RulerId!=Project.OwnerEntityId ||
        !Entity(*Context,TEXT("interactor_id"),Command.Context.InteractorEntityId,false,Error) ||
        !Entity(*Context,TEXT("subject_id"),Command.Context.SubjectId,false,Error) ||
        !Entity(*Context,TEXT("location_id"),Command.Context.LocationId,false,Error))
        return Fail(Error,TEXT("narrative execution"),TEXT("execution context is not attested by its actual narrative command receipt"));
    Command.ContentId=FOGContentId(Content);
    Command.Kind=Project.ProjectTypeId==FOGContentId(TEXT("noworld:narrative.quest"))?EOGNarrativeCommand::AdvanceQuest:EOGNarrativeCommand::ResolveDialogueDecision;
    if (NarrativeProject(Command)!=Project.ProjectId)
        return Fail(Error,TEXT("narrative execution"),TEXT("the saved context does not identify this narrative Project"));
    return true;
}
bool Definitions(const FOGNarrativeCatalog& Catalog,const FOGProjectRecord& Project,const FObject& Root,
    const FOGContentId& Id,const FOGNarrativeQuestDefinition*& Quest,const FOGNarrativeDialogueDefinition*& Dialogue,FString& Error)
{
    Quest=nullptr; Dialogue=nullptr; FString Hash;
    if (!Root->TryGetStringField(TEXT("definition_hash"),Hash)) return false;
    if (Project.ProjectTypeId==FOGContentId(TEXT("noworld:narrative.quest")))
        Quest=Catalog.Quests.FindByPredicate([&](const auto& Q){return Q.QuestId==Id;});
    else Dialogue=Catalog.Dialogues.FindByPredicate([&](const auto& D){return D.DialogueId==Id;});
    if ((!Quest && !Dialogue) || Hash!=(Quest?DefinitionHash(*Quest):DefinitionHash(*Dialogue)))
        return Fail(Error,TEXT("narrative execution"),TEXT("the installed authored contract changed; an explicit content migration is required"));
    return true;
}
bool Terminal(const FOGProjectRecord& Project)
{ return Project.Status==EOGProjectStatus::Completed || Project.Status==EOGProjectStatus::Failed || Project.Status==EOGProjectStatus::Cancelled; }
bool After(int64 Tick,int64 Duration,int64& Out,FString& Error)
{
    if (Duration<0 || Duration>MAX_int64-Tick) return Fail(Error,TEXT("narrative execution"),TEXT("authored World time exceeds the canonical range"));
    Out=Tick+Duration; return true;
}
bool NextBoundary(const FOGNarrativeQuestDefinition* Quest,const FOGNarrativeDialogueDefinition* Dialogue,
    const FOGProjectRecord& Project,const FObject& Root,int64 Tick,bool Retrying,int64& Due,FString& Error)
{
    Due=MAX_int64; if (Terminal(Project)) return true;
    const int64 Review=Quest?Quest->AutomaticReviewWorldTicks:Dialogue->AutomaticReviewWorldTicks;
    if (Review>0 && !After(Tick,Review,Due,Error)) return false;
    if (Quest)
    {
        if (Quest->DeadlineWorldTicks>0)
        {
            int64 Deadline=0; if (!After(Project.StartWorldTick,Quest->DeadlineWorldTicks,Deadline,Error)) return false;
            if (Deadline>Tick || !Retrying) Due=FMath::Min(Due,FMath::Max(Tick,Deadline));
        }
        return true;
    }
    FString NodeId; if (!Root->TryGetStringField(TEXT("node_id"),NodeId)) return false;
    const auto* Node=Dialogue->Nodes.FindByPredicate([&](const auto& N){return N.NodeId==FOGContentId(NodeId);});
    if (!Node) return Fail(Error,TEXT("narrative execution"),TEXT("the saved participant decision node is missing"));
    if (Node->bSubjectDecides)
    {
        int64 Decision=0; if (!After(Project.ResolveWorldTick,Node->DecisionDelayWorldTicks,Decision,Error)) return false;
        if (Decision>Tick || !Retrying) Due=FMath::Min(Due,FMath::Max(Tick,Decision));
        else if (Node->RetryDecisionWorldTicks>0)
        { if (!After(Tick,Node->RetryDecisionWorldTicks,Decision,Error)) return false; Due=FMath::Min(Due,Decision); }
    }
    return true;
}
bool SelectResolution(FOGNarrativeService& Service,const FOGNarrativeCatalog& Catalog,
    const FOGNarrativeQuestDefinition* Quest,const FOGNarrativeDialogueDefinition* Dialogue,
    const FOGProjectRecord& Project,const FOGNarrativeCommand& Context,int64 Tick,
    bool& Selected,FOGNarrativeCommand& Command,FOGNarrativePreview& Quote,
    const FOGNarrativeEffects*& Effects,FString& Reason,FString& Error)
{
    Selected=false; Effects=nullptr; Reason.Reset(); Command=Context; Command.EvidenceEventIds.Reset();
    auto Review=[&](EOGNarrativeCommand Kind,const FOGContentId& Choice,const FOGNarrativeEffects& Consequences)->bool
    {
        Command.Kind=Kind; Command.ChoiceId=Choice;
        if (!Service.Preview(Catalog,Command,Tick,Quote,Error)) return false;
        if (Quote.bCanApply) { Selected=true; Effects=&Consequences; }
        else Reason=FString::Join(Quote.MissingRequirements,TEXT("\n"));
        return true;
    };
    if (Terminal(Project)) return true;
    if (Quest)
    {
        int64 Deadline=MAX_int64;
        if (Quest->DeadlineWorldTicks>0 && !After(Project.StartWorldTick,Quest->DeadlineWorldTicks,Deadline,Error)) return false;
        TArray<const FOGNarrativeQuestOutcome*> Outcomes;
        for (const auto& Outcome:Quest->Outcomes)
            if (Outcome.bAutomatic || (Tick>=Deadline && Outcome.OutcomeId==Quest->DeadlineOutcomeId)) Outcomes.Add(&Outcome);
        Outcomes.Sort([&](const auto& A,const auto& B)
        {
            const bool ADeadline=Tick>=Deadline && A.OutcomeId==Quest->DeadlineOutcomeId;
            const bool BDeadline=Tick>=Deadline && B.OutcomeId==Quest->DeadlineOutcomeId;
            if (ADeadline!=BDeadline) return ADeadline;
            return A.Priority!=B.Priority?A.Priority>B.Priority:A.OutcomeId.ToString()<B.OutcomeId.ToString();
        });
        for (const auto* Outcome:Outcomes)
        {
            if (!Review(EOGNarrativeCommand::ResolveQuestOutcome,Outcome->OutcomeId,Outcome->Effects)) return false;
            if (Selected) return true;
        }
        if (Quest->bAutomaticCompletion && !Review(EOGNarrativeCommand::CompleteQuest,{},Quest->CompletionEffects)) return false;
        return true;
    }
    if (!Dialogue->InterruptedWhenJson.IsEmpty())
    {
        if (!Review(EOGNarrativeCommand::InterruptDialogue,{},Dialogue->InterruptionEffects)) return false;
        if (Selected) return true;
    }
    FOGNarrativeDialogueState State;
    if (!Service.ReadDialogue(Context.Context,Dialogue->DialogueId,State,Error)) return false;
    const auto* Node=Dialogue->Nodes.FindByPredicate([&](const auto& N){return N.NodeId==State.NodeId;});
    if (!Node || !Node->bSubjectDecides) return true;
    int64 Decision=0; if (!After(State.UpdatedWorldTick,Node->DecisionDelayWorldTicks,Decision,Error)) return false;
    if (Tick<Decision) return true;
    TArray<const FOGNarrativeChoiceDefinition*> Choices;
    for (const auto& Choice:Node->Choices) Choices.Add(&Choice);
    Choices.Sort([](const auto& A,const auto& B)
    { return A.AutonomousPriority!=B.AutonomousPriority?A.AutonomousPriority>B.AutonomousPriority:A.ChoiceId.ToString()<B.ChoiceId.ToString(); });
    for (const auto* Choice:Choices)
    {
        if (!Review(EOGNarrativeCommand::ResolveDialogueDecision,Choice->ChoiceId,Choice->Effects)) return false;
        if (Selected) return true;
    }
    return true;
}
FOGStrategicRuleContext EffectContext(const FOGNarrativeCommand& Command,int64 Tick)
{
    const auto& C=Command.Context; FOGStrategicRuleContext Out;
    Out.ActorId=Command.Kind==EOGNarrativeCommand::ResolveDialogueDecision?C.SubjectId:
        C.InteractorEntityId.IsValid()?C.InteractorEntityId:C.RulerId;
    Out.SubjectId=C.SubjectId; Out.TargetId=C.RulerId; Out.LocationId=C.LocationId; Out.WorldTick=Tick;
    Out.Bindings.Add(TEXT("ruler"),C.RulerId); Out.Bindings.Add(TEXT("interactor"),C.InteractorEntityId.IsValid()?C.InteractorEntityId:C.RulerId);
    return Out;
}
bool Consequences(IOGWorldStore& Store,const FOGNarrativeCommand& Command,const FOGNarrativeEffects* Effects,
    int64 Tick,const FObject& Out,FString& Error)
{
    Out->SetStringField(TEXT("consequence_scope_id"),Command.Context.RulerId.ToString());
    Out->SetNumberField(TEXT("requested_loss_bps"),Effects?Effects->RequestedIrreversibleLossBps:0);
    Out->SetNumberField(TEXT("maximum_loss_bps"),Effects?Effects->MaximumOfflineLossBps:0);
    Out->SetBoolField(TEXT("protected_collapse"),Effects && Effects->bProtectedCatastrophicOutcome);
    Out->SetBoolField(TEXT("causally_locked"),false);
    FArray Scopes; if (!Effects) { Out->SetArrayField(TEXT("consequence_scopes"),Scopes); return true; }
    TSet<FOGEntityId> Affected;
    if (Effects->RequestedIrreversibleLossBps>0 || Effects->bProtectedCatastrophicOutcome) Affected.Add(Command.Context.RulerId);
    auto Context=EffectContext(Command,Tick);
    if (Context.LocationId.IsValid() && !FOGTerritoryControlService(Store).FindUniqueEffectiveTerritoryAtLocation(
        Context.LocationId,Command.Context.RulerId,Tick,Context.TerritoryId,Error)) return false;
    for (const auto& Effect:Effects->GameplayEffects)
    {
        FObject Payload; if (!ReadObject(Effect.PayloadJson,Payload,Error)) return false;
        if (Effect.Kind==TEXT("territorial_outcomes") || Effect.Kind==TEXT("facility_outcomes") || Effect.Kind==TEXT("geography_outcomes"))
        {
            const FArray* Authored=nullptr; FArray Resolved;
            if (!Payload->TryGetArrayField(TEXT("outcomes"),Authored)) return Fail(Error,TEXT("narrative consequences"),TEXT("missing authored outcome array"));
            FString Text; FJsonSerializer::Serialize(*Authored,TJsonWriterFactory<>::Create(&Text));
            if (!FOGStrategicOutcomeScope::ResolveArray(Text,Context,Resolved,Error) ||
                !FOGStrategicOutcomeScope::CollectSovereigns(Store,Resolved,Tick,Affected,Error)) return false;
        }
        else if (Effect.Kind==TEXT("core_outcome") || Effect.Kind==TEXT("project_interrupt") || Effect.Kind==TEXT("resource_transfer"))
        {
            FString Binding; const TCHAR* Key=Effect.Kind==TEXT("core_outcome")?TEXT("core_id"):Effect.Kind==TEXT("project_interrupt")?TEXT("project_id"):TEXT("from");
            if (!Payload->TryGetStringField(Key,Binding)) return false;
            const auto Id=FOGStrategicRuleExecution::ResolveEntity(Binding.StartsWith(TEXT("$"))?Binding.Mid(1):Binding,Context);
            bool Found=false;
            if (Effect.Kind==TEXT("core_outcome"))
            { FOGDomainCoreRecord Core; if (!Store.TryReadDomainCore(Id,Found,Core,Error)) return false; if (Found && Core.ControllerRulerId.IsValid()) Affected.Add(Core.ControllerRulerId); }
            else if (Effect.Kind==TEXT("project_interrupt"))
            { FOGProjectRecord Project; if (!Store.TryReadProject(Id,Found,Project,Error)) return false; if (Found) Affected.Add(Project.OwnerEntityId); }
            else if (Id.IsValid()) Affected.Add(Id);
        }
    }
    TArray<FOGEntityId> Ordered=Affected.Array(); Ordered.Sort([](const auto& A,const auto& B){return A.ToString()<B.ToString();});
    for (const auto& Ruler:Ordered)
    {
        auto Scope=MakeShared<FJsonObject>(); Scope->SetStringField(TEXT("scope_id"),Ruler.ToString());
        Scope->SetNumberField(TEXT("requested_loss_bps"),Effects->RequestedIrreversibleLossBps);
        Scope->SetNumberField(TEXT("maximum_loss_bps"),Effects->MaximumOfflineLossBps);
        Scope->SetBoolField(TEXT("protected_collapse"),Effects->bProtectedCatastrophicOutcome);
        Scope->SetBoolField(TEXT("causally_locked"),false); Scopes.Add(MakeShared<FJsonValueObject>(Scope));
    }
    auto Source=MakeShared<FJsonObject>(),SavedContext=MakeShared<FJsonObject>();
    SavedContext->SetStringField(TEXT("ruler_id"),Command.Context.RulerId.ToString());
    SavedContext->SetStringField(TEXT("interactor_id"),Command.Context.InteractorEntityId.ToString());
    SavedContext->SetStringField(TEXT("subject_id"),Command.Context.SubjectId.ToString());
    SavedContext->SetStringField(TEXT("location_id"),Command.Context.LocationId.ToString());
    Source->SetObjectField(TEXT("execution_context"),SavedContext);
    Source->SetStringField(TEXT("kind"),LexToString(static_cast<int32>(Command.Kind)));
    Source->SetStringField(TEXT("content_id"),Command.ContentId.ToString()); Source->SetStringField(TEXT("choice_id"),Command.ChoiceId.ToString());
    Source->SetStringField(TEXT("actor_id"),Context.ActorId.ToString()); Source->SetStringField(TEXT("subject_id"),Context.SubjectId.ToString());
    Source->SetStringField(TEXT("target_id"),Context.TargetId.ToString()); Source->SetStringField(TEXT("location_id"),Context.LocationId.ToString());
    if (!FOGStrategicOutcomeScope::CollectEffectConsequences(Store,Effects->GameplayEffects,Context,Command.Context.RulerId,Source,
        Effects->RequestedIrreversibleLossBps,Effects->MaximumOfflineLossBps,Effects->bProtectedCatastrophicOutcome,Scopes,Error,Context.PackageHost)) return false;
    Out->SetArrayField(TEXT("consequence_scopes"),Scopes); return true;
}
bool WriteExecution(IOGWorldStore& Store,FOGProjectRecord& Project,const FObject& Root,const FObject& Execution,FString& Error)
{
    Root->SetObjectField(TEXT("narrative_execution"),Execution); Project.PayloadJson=Write(Root);
    return Store.UpsertProject(Project,Project.StartWorldTick,Error);
}
bool NarrativeInput(FName Type)
{
    const FString Name=Type.ToString();
    return !Type.IsNone() && Type!=TEXT("noworld.narrative.resolution_prepared") && Type!=TEXT("noworld.narrative.lifecycle_blocked") &&
        Type!=TEXT("world.strategic.timer_issued") && !Name.StartsWith(TEXT("world_strategic.timer")) &&
        !Name.StartsWith(TEXT("clock.")) && !Name.StartsWith(TEXT("world_director.schedule"));
}
bool ConditionsWatch(const FOGNarrativeConditions& Conditions,FName Type)
{
    if (!Conditions.PredicateJson.IsEmpty() || !Conditions.RequiredDiscoveries.IsEmpty() || !Conditions.RequiredSubjectFacts.IsEmpty() ||
        !Conditions.RequiredLanguages.IsEmpty() || !Conditions.InteractorStateEquals.IsEmpty()) return true;
    if ((!Conditions.CompletedQuests.IsEmpty() || !Conditions.RequiredBranches.IsEmpty()) && Type==NarrativeReceiptType) return true;
    for (const auto& Rule:Conditions.RequiredEvents) if (Rule.EventType==Type) return true;
    for (const auto& Rule:Conditions.ExcludedEvents) if (Rule.EventType==Type) return true;
    return false;
}
bool QuestWatches(const FOGNarrativeQuestDefinition& Quest,FName Type)
{
    if (!Quest.ExpirationEvent.EventType.IsNone() && Quest.ExpirationEvent.EventType==Type) return true;
    if (Quest.bAutomaticProgress)
        for (const auto& Objective:Quest.Objectives) if (Objective.Event.EventType==Type) return true;
    if (Quest.bAutomaticCompletion && (Type==NarrativeReceiptType || ConditionsWatch(Quest.Conditions,Type))) return true;
    for (const auto& Outcome:Quest.Outcomes)
        if (Outcome.bAutomatic && (Type==NarrativeReceiptType || ConditionsWatch(Outcome.Conditions,Type))) return true;
    return false;
}
bool DialogueWatches(const FOGNarrativeDialogueDefinition& Dialogue,FName Type)
{
    if (!Dialogue.InterruptedWhenJson.IsEmpty()) return true;
    for (const auto& Node:Dialogue.Nodes)
        if (Node.bSubjectDecides && (Type==NarrativeReceiptType || ConditionsWatch(Dialogue.Conditions,Type) ||
            Node.Choices.ContainsByPredicate([&](const auto& Choice)
            { return !Choice.AutonomousWhenJson.IsEmpty() || ConditionsWatch(Choice.Conditions,Type); }))) return true;
    return false;
}
}

bool FOGNarrativeService::WatchesEventType(FName EventType,bool& Watches,FString& Error)
{
    Watches=false; if (!NarrativeInput(EventType)) return true;
    FOGNarrativeCatalog Catalog; if (!FOGNarrativeCatalog::LoadInstalled(Catalog,Error)) return false;
    for (const auto& Quest:Catalog.Quests) if (QuestWatches(Quest,EventType)) { Watches=true; return true; }
    for (const auto& Dialogue:Catalog.Dialogues) if (DialogueWatches(Dialogue,EventType)) { Watches=true; return true; }
    return true;
}

bool FOGNarrativeService::ObserveReceipt(const FOGEntityId& SourceId,int64 Tick,FString& Error)
{
    if (!Store.IsWriteTransactionActive() || Tick<0 || !SourceId.IsValid())
        return Fail(Error,TEXT("narrative observation"),TEXT("canonical receipt ingestion requires its owning World transaction"));
    bool Found=false; FOGWorldEvent Event;
    if (!Store.TryReadWorldEvent(SourceId,Found,Event,Error)) return false;
    if (!Found || Event.WorldTick<0 || Event.WorldTick>Tick)
        return Fail(Error,TEXT("narrative observation"),TEXT("the observed World event has not occurred"));
    if (!NarrativeInput(Event.EventType)) return true;
    FOGNarrativeCatalog Catalog; if (!FOGNarrativeCatalog::LoadInstalled(Catalog,Error)) return false;
    TArray<FOGEntityId> Projects; if (!Store.ListEntityIdsByKind(TEXT("project"),Projects,Error)) return false;
    for (const auto& Id:Projects)
    {
        FOGProjectRecord Project; FObject Root;
        if (!Store.TryReadProject(Id,Found,Project,Error)) return false;
        if (!Found || Terminal(Project) || Project.StartWorldTick>Event.WorldTick || Project.ResolveWorldTick>Tick ||
            (Project.ProjectTypeId!=FOGContentId(TEXT("noworld:narrative.quest")) && Project.ProjectTypeId!=FOGContentId(TEXT("noworld:narrative.dialogue")))) continue;
        if (!ReadObject(Project.PayloadJson,Root,Error)) return false;
        if (!Root->HasField(TEXT("narrative_execution"))) continue;
        FObject Execution; FOGNarrativeCommand Context;
        if (!ReadExecution(Store,Id,Tick,Project,Root,Execution,Context,Error)) return false;
        FString Last; if (Execution->TryGetStringField(TEXT("last_observed_event_id"),Last) && Last==SourceId.ToString()) continue;
        const FOGNarrativeQuestDefinition* Quest=nullptr; const FOGNarrativeDialogueDefinition* Dialogue=nullptr;
        if (!Definitions(Catalog,Project,Root,Context.ContentId,Quest,Dialogue,Error)) return false;
        bool Relevant=Quest?QuestWatches(*Quest,Event.EventType):DialogueWatches(*Dialogue,Event.EventType);
        if (!Relevant) continue;
        int64 Due=MAX_int64,Sequence=0;
        if (!Exact(Execution,TEXT("next_due_world_tick_exact"),Due,Error) || !Exact(Execution,TEXT("attempt_ordinal_exact"),Sequence,Error) || Sequence==MAX_int64)
            return Fail(Error,TEXT("narrative observation"),TEXT("invalid retained lifecycle boundary"));
        Execution->SetStringField(TEXT("next_due_world_tick_exact"),LexToString(FMath::Min(Due,Tick)));
        Execution->SetStringField(TEXT("attempt_ordinal_exact"),LexToString(Sequence+1));
        Execution->SetStringField(TEXT("last_observed_event_id"),SourceId.ToString());
        if (!WriteExecution(Store,Project,Root,Execution,Error)) return false;
    }
    return true;
}

bool FOGNarrativeService::ConfigureLifecycle(const FOGNarrativeCatalog& Catalog,const FOGNarrativeCommand& Command,
    const FOGEntityId& Receipt,int64 Tick,int64 Sequence,FString& Error)
{
    bool Found=false; FOGProjectRecord Project; FObject Root;
    if (!Store.TryReadProject(NarrativeProject(Command),Found,Project,Error) || !Found || !ReadObject(Project.PayloadJson,Root,Error)) return false;
    const FOGNarrativeQuestDefinition* Quest=nullptr; const FOGNarrativeDialogueDefinition* Dialogue=nullptr;
    if (!Definitions(Catalog,Project,Root,Command.ContentId,Quest,Dialogue,Error)) return false;
    int64 Due=MAX_int64; if (!NextBoundary(Quest,Dialogue,Project,Root,Tick,false,Due,Error)) return false;
    auto Execution=MakeShared<FJsonObject>(); Execution->SetStringField(TEXT("schema"),TEXT("noworld.narrative.execution.v1"));
    Execution->SetStringField(TEXT("owner_id"),Command.Context.RulerId.ToString());
    Execution->SetStringField(TEXT("kind"),Quest?TEXT("quest"):TEXT("dialogue"));
    Execution->SetStringField(TEXT("last_receipt_event_id"),Receipt.ToString());
    Execution->SetStringField(TEXT("next_due_world_tick_exact"),LexToString(Due));
    Execution->SetStringField(TEXT("reviewed_world_tick_exact"),LexToString(Tick));
    Execution->SetStringField(TEXT("attempt_ordinal_exact"),LexToString(Sequence));
    if (!Consequences(Store,Command,nullptr,Tick,Execution,Error) || !WriteExecution(Store,Project,Root,Execution,Error)) return false;
    return true;
}

bool FOGNarrativeService::DescribeLifecycleConsequences(const FOGEntityId& Id,int64 Tick,FObject& Out,FString& Error) const
{
    Out=MakeShared<FJsonObject>(); FOGProjectRecord Project; FObject Root,Execution; FOGNarrativeCommand Context;
    if (!ReadExecution(Store,Id,Tick,Project,Root,Execution,Context,Error)) return false;
    FOGNarrativeCatalog Catalog; if (!FOGNarrativeCatalog::LoadInstalled(Catalog,Error)) return false;
    const FOGNarrativeQuestDefinition* Quest=nullptr; const FOGNarrativeDialogueDefinition* Dialogue=nullptr;
    if (!Definitions(Catalog,Project,Root,Context.ContentId,Quest,Dialogue,Error)) return false;
    int64 Due=MAX_int64; if (!Exact(Execution,TEXT("next_due_world_tick_exact"),Due,Error)) return false;
    Out->SetStringField(TEXT("next_due_world_tick_exact"),LexToString(Due));
    const FObject* Pending=nullptr;
    if (!Terminal(Project) && Execution->TryGetObjectField(TEXT("prepared_resolution"),Pending) && Pending && *Pending)
    {
        FOGEntityId ReceiptId; bool Found=false; FOGWorldEvent Receipt; FObject Proof; const FObject* Assessment=nullptr;
        FString ProjectId,Token,SavedToken;
        if (!Entity(*Pending,TEXT("receipt_id"),ReceiptId,true,Error) || !Store.TryReadWorldEvent(ReceiptId,Found,Receipt,Error) ||
            !Found || Receipt.EventType!=TEXT("noworld.narrative.resolution_prepared") || Receipt.PrimaryEntity!=Project.OwnerEntityId ||
            Receipt.WorldTick>Tick || !ReadObject(Receipt.PayloadJson,Proof,Error) ||
            !Proof->TryGetStringField(TEXT("project_id"),ProjectId) || ProjectId!=Id.ToString() ||
            !Proof->TryGetStringField(TEXT("confirmation_token"),Token) || !(*Pending)->TryGetStringField(TEXT("confirmation_token"),SavedToken) || Token!=SavedToken ||
            !Proof->TryGetObjectField(TEXT("consequence_assessment"),Assessment) || !Assessment || !*Assessment)
            return Fail(Error,TEXT("narrative execution"),TEXT("prepared consequence assessment lacks its immutable decision receipt"));
        bool Selected=false; FOGNarrativeCommand Current; FOGNarrativePreview Quote;
        const FOGNarrativeEffects* Effects=nullptr; FString Reason; FOGNarrativeService Service(Store);
        if (!SelectResolution(Service,Catalog,Quest,Dialogue,Project,Context,Tick,Selected,Current,Quote,Effects,Reason,Error)) return false;
        if (!Selected || Quote.ConfirmationToken!=Token) return Consequences(Store,Context,nullptr,Tick,Out,Error);
        for (const auto& Field:(*Assessment)->Values) Out->SetField(Field.Key,Field.Value);
        return true;
    }
    return Consequences(Store,Context,nullptr,Tick,Out,Error);
}

bool FOGNarrativeService::AdvanceLifecycle(const FOGEntityId& Id,int64 Tick,bool Offline,
    const FOGWorldStrategicEffectExecutor& Gameplay,FOGCanonicalClockRuntime* Clock,
    int64& OutNextDue,FString& OutcomeJson,FString& Error)
{
    OutNextDue=MAX_int64; OutcomeJson=TEXT("{}");
    if (!Clock || !Clock->IsResolvingGameplayAction() || Clock->GetGameplayObservationTick()!=Tick || !Store.IsWriteTransactionActive())
        return Fail(Error,TEXT("narrative execution"),TEXT("the exact owning canonical gameplay transaction is required"));
    FOGProjectRecord Project; FObject Root,Execution; FOGNarrativeCommand Context;
    if (!ReadExecution(Store,Id,Tick,Project,Root,Execution,Context,Error)) return false;
    int64 Due=MAX_int64,Attempt=0;
    if (!Exact(Execution,TEXT("next_due_world_tick_exact"),Due,Error) || !Exact(Execution,TEXT("attempt_ordinal_exact"),Attempt,Error)) return false;
    if (Due==MAX_int64 || Due>Tick) { OutNextDue=Due; return true; }
    FOGNarrativeCatalog Catalog; if (!FOGNarrativeCatalog::LoadInstalled(Catalog,Error)) return false;
    const FOGNarrativeQuestDefinition* Quest=nullptr; const FOGNarrativeDialogueDefinition* Dialogue=nullptr;
    if (!Definitions(Catalog,Project,Root,Context.ContentId,Quest,Dialogue,Error)) return false;
    auto Outcome=MakeShared<FJsonObject>(); Outcome->SetStringField(TEXT("project_id"),Id.ToString());
    Outcome->SetBoolField(TEXT("offline"),Offline); Outcome->SetBoolField(TEXT("effects_applied"),false);
    bool Changed=false,Blocked=false; FString Reason;
    if (Quest && !Terminal(Project))
    {
        FOGNarrativeQuestState State; bool Missed=false;
        if (!ReconcileQuestLifecycle(*Quest,Project.OwnerEntityId,Tick,State,Missed,Error,Clock)) return false;
        if (State.bFailed || State.bResolvedByWorld || State.bCompleted)
        {
            bool Found=false; if (!Store.TryReadProject(Id,Found,Project,Error) || !Found || !ReadObject(Project.PayloadJson,Root,Error)) return false;
        }
        else if (Quest->bAutomaticProgress)
        {
            TMap<FOGEntityId,FOGWorldEvent> Candidates;
            for (const auto& Objective:Quest->Objectives)
            {
                if (State.CreditedEvents.FindRef(Objective.ObjectiveId).Num()>=Objective.RequiredCount) continue;
                const auto Subject=Objective.Event.bSubjectIsRuler?Project.OwnerEntityId:State.SubjectId;
                FOGWorldEventCursor Cursor;
                do
                {
                    TArray<FOGWorldEvent> Events; FOGWorldEventCursor Next;
                    if (!Store.ListWorldEventsPage(Subject,Objective.Event.EventType,false,256,Cursor,Events,Next,Error)) return false;
                    bool BeforeAcceptance=false;
                    for (const auto& Event:Events)
                    {
                        if (!Objective.bAllowHistoricalEvents && Event.WorldTick<State.StartedWorldTick) { BeforeAcceptance=true; break; }
                        if (MatchesQuestObjectiveEvidence(Event,Objective,Project.OwnerEntityId,State,Tick) &&
                            !State.CreditedEvents.FindRef(Objective.ObjectiveId).Contains(Event.EventId)) Candidates.Add(Event.EventId,Event);
                    }
                    Cursor=BeforeAcceptance?FOGWorldEventCursor():Next;
                } while (Cursor.EventId.IsValid());
            }
            TArray<FOGWorldEvent> Ordered; Candidates.GenerateValueArray(Ordered);
            Ordered.Sort([](const auto& A,const auto& B){return A.WorldTick!=B.WorldTick?A.WorldTick<B.WorldTick:A.EventId.ToString()<B.EventId.ToString();});
            bool PassChanged=false;
            do
            {
                PassChanged=false;
                for (int32 Offset=0;Offset<Ordered.Num();Offset+=256)
                {
                    FOGNarrativeCommand Command=Context; Command.Kind=EOGNarrativeCommand::AdvanceQuest; Command.ChoiceId={};
                    for (int32 Index=Offset;Index<FMath::Min(Offset+256,Ordered.Num());++Index) Command.EvidenceEventIds.Add(Ordered[Index].EventId);
                    FOGNarrativePreview Quote;
                    if (!Preview(Catalog,Command,Tick,Quote,Error)) return false;
                    if (!Quote.bCanApply) { Reason=FString::Join(Quote.MissingRequirements,TEXT("\n")); continue; }
                    bool Already=false;
                    if (!Apply(Catalog,Command,Quote.ConfirmationToken,AttemptId(Id,Command,Tick,Attempt,Quote.ConfirmationToken),
                        Tick,Already,Error,Gameplay,Clock)) return false;
                    PassChanged|=!Already; Changed|=!Already;
                }
            } while (PassChanged);
        }
    }
    bool Selected=false; FOGNarrativeCommand Command; FOGNarrativePreview Quote; const FOGNarrativeEffects* Effects=nullptr;
    if (!Changed && !Terminal(Project))
    {
        if (!SelectResolution(*this,Catalog,Quest,Dialogue,Project,Context,Tick,Selected,Command,Quote,Effects,Reason,Error)) return false;
        if (Selected)
        {
            const FObject* Pending=nullptr; FString PreparedToken,PreparedKind,PreparedChoice;
            const bool Prepared=Execution->TryGetObjectField(TEXT("prepared_resolution"),Pending) && Pending && *Pending &&
                (*Pending)->TryGetStringField(TEXT("confirmation_token"),PreparedToken) && PreparedToken==Quote.ConfirmationToken &&
                (*Pending)->TryGetStringField(TEXT("kind"),PreparedKind) && PreparedKind==LexToString(static_cast<int32>(Command.Kind)) &&
                (*Pending)->TryGetStringField(TEXT("choice_id"),PreparedChoice) && PreparedChoice==Command.ChoiceId.ToString();
            if (!Prepared)
            {
                auto Assessment=MakeShared<FJsonObject>();
                if (!Consequences(Store,Command,Effects,Tick,Assessment,Error)) return false;
                auto Payload=MakeShared<FJsonObject>(); Payload->SetStringField(TEXT("project_id"),Id.ToString());
                Payload->SetStringField(TEXT("confirmation_token"),Quote.ConfirmationToken);
                Payload->SetStringField(TEXT("kind"),LexToString(static_cast<int32>(Command.Kind)));
                Payload->SetStringField(TEXT("choice_id"),Command.ChoiceId.ToString());
                Payload->SetObjectField(TEXT("consequence_assessment"),Assessment); Payload->SetBoolField(TEXT("effects_applied"),false);
                FOGWorldEvent PreparedReceipt; PreparedReceipt.EventId=AttemptId(Id,Command,Tick,Attempt,Quote.ConfirmationToken+TEXT(":prepared"));
                PreparedReceipt.EventType=TEXT("noworld.narrative.resolution_prepared"); PreparedReceipt.PrimaryEntity=Project.OwnerEntityId;
                PreparedReceipt.RelatedEntities.Add(Id); if (Command.Context.SubjectId.IsValid()) PreparedReceipt.RelatedEntities.Add(Command.Context.SubjectId);
                PreparedReceipt.WorldTick=Tick; PreparedReceipt.PayloadJson=Write(Payload);
                if (!Store.AppendWorldEvent(PreparedReceipt,Error)) return false;
                auto PreparedState=MakeShared<FJsonObject>(); PreparedState->SetStringField(TEXT("receipt_id"),PreparedReceipt.EventId.ToString());
                PreparedState->SetStringField(TEXT("confirmation_token"),Quote.ConfirmationToken);
                PreparedState->SetStringField(TEXT("kind"),LexToString(static_cast<int32>(Command.Kind)));
                PreparedState->SetStringField(TEXT("choice_id"),Command.ChoiceId.ToString());
                Execution->SetObjectField(TEXT("prepared_resolution"),PreparedState);
                if (Attempt==MAX_int64) return Fail(Error,TEXT("narrative execution"),TEXT("decision sequence exceeds canonical range"));
                Execution->SetStringField(TEXT("attempt_ordinal_exact"),LexToString(Attempt+1));
                for (const auto& Field:Assessment->Values) Execution->SetField(Field.Key,Field.Value);
                Execution->SetStringField(TEXT("phase_state"),TEXT("ready"));
                Execution->SetStringField(TEXT("next_due_world_tick_exact"),LexToString(Tick));
                if (!WriteExecution(Store,Project,Root,Execution,Error)) return false;
                OutNextDue=Tick; Outcome->SetStringField(TEXT("state"),TEXT("ready"));
                Outcome->SetStringField(TEXT("next_due_world_tick_exact"),LexToString(Tick)); OutcomeJson=Write(Outcome); return true;
            }
            bool Already=false; const auto ReceiptId=AttemptId(Id,Command,Tick,Attempt,Quote.ConfirmationToken);
            if (!Apply(Catalog,Command,Quote.ConfirmationToken,ReceiptId,Tick,Already,Error,Gameplay,Clock,&Blocked))
            {
                if (!Blocked) return false;
                Reason=Error; Error.Reset();
                auto Payload=MakeShared<FJsonObject>(); Payload->SetStringField(TEXT("project_id"),Id.ToString());
                Payload->SetStringField(TEXT("content_id"),Command.ContentId.ToString()); Payload->SetStringField(TEXT("choice_id"),Command.ChoiceId.ToString());
                Payload->SetStringField(TEXT("reason"),Reason); Payload->SetBoolField(TEXT("effects_applied"),false);
                Payload->SetStringField(TEXT("attempt_ordinal_exact"),LexToString(Attempt));
                FOGWorldEvent Event; Event.EventId=ReceiptId; Event.EventType=TEXT("noworld.narrative.lifecycle_blocked");
                Event.PrimaryEntity=Project.OwnerEntityId; Event.RelatedEntities.Add(Id);
                if (Context.Context.SubjectId.IsValid()) Event.RelatedEntities.Add(Context.Context.SubjectId);
                Event.WorldTick=Tick; Event.PayloadJson=Write(Payload); Event.bChronicleEligible=true;
                if (!Store.AppendWorldEvent(Event,Error)) return false;
                FOGEntityId Report;
                if (!FOGReportService(Store).CreateReport(Project.OwnerEntityId,ReceiptId,TEXT("narrative"),0,Tick,Event.PayloadJson,Report,Error)) return false;
                if (Attempt==MAX_int64) return Fail(Error,TEXT("narrative execution"),TEXT("attempt history exhausted the exact ordinal range"));
                ++Attempt;
            }
            else
            {
                Changed=true; Outcome->SetStringField(TEXT("source_event_id"),ReceiptId.ToString());
                Outcome->SetBoolField(TEXT("effects_applied"),Effects->RequestedIrreversibleLossBps>0 || Effects->bProtectedCatastrophicOutcome);
            }
        }
    }
    if (!ReadExecution(Store,Id,Tick,Project,Root,Execution,Context,Error)) return false;
    if (!NextBoundary(Quest,Dialogue,Project,Root,Tick,!Changed,OutNextDue,Error)) return false;
    if (Changed && Quest && !Terminal(Project)) OutNextDue=Tick;
    Execution->SetStringField(TEXT("next_due_world_tick_exact"),LexToString(OutNextDue));
    Execution->SetStringField(TEXT("reviewed_world_tick_exact"),LexToString(Tick));
    int64 Sequence=0;
    if (!Exact(Execution,TEXT("attempt_ordinal_exact"),Sequence,Error) || Sequence==MAX_int64)
        return Fail(Error,TEXT("narrative execution"),TEXT("decision sequence exceeds canonical range"));
    Execution->SetStringField(TEXT("attempt_ordinal_exact"),LexToString(Sequence+1));
    Execution->RemoveField(TEXT("prepared_resolution"));
    Execution->SetStringField(TEXT("phase_state"),Terminal(Project)?TEXT("resolved"):Blocked?TEXT("blocked"):Changed?TEXT("progressed"):TEXT("waiting"));
    if (!Reason.IsEmpty()) Execution->SetStringField(TEXT("waiting_reason"),Reason); else Execution->RemoveField(TEXT("waiting_reason"));
    if (!Consequences(Store,Context,nullptr,Tick,Execution,Error) || !WriteExecution(Store,Project,Root,Execution,Error)) return false;
    Outcome->SetStringField(TEXT("state"),Terminal(Project)?TEXT("resolved"):Blocked?TEXT("blocked"):Changed?TEXT("progressed"):TEXT("waiting"));
    Outcome->SetStringField(TEXT("next_due_world_tick_exact"),LexToString(OutNextDue));
    if (!Reason.IsEmpty()) Outcome->SetStringField(TEXT("reason"),Reason);
    OutcomeJson=Write(Outcome); return true;
}
