#include "Narrative/OGNarrativeService.h"
#include "World/OGSharedWorldStateService.h"
#include "Narrative/OGNarrativeChronicle.h"
#include "Narrative/OGNarrativeFingerprint.h"
#include "Narrative/OGNarrativeJson.h"
#include "Narrative/OGNarrativeKnowledge.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "World/OGStrategicRuleExecution.h"
#include "World/OGStrategicOutcomeScope.h"
#include "World/OGSovereigntyService.h"
#include "World/OGTerritoryControlService.h"
#include "World/OGCharacterWorldStateService.h"
#include "Runtime/OGCanonicalClockRuntime.h"
#include "Runtime/OGReportService.h"

namespace
{
using namespace OGNarrative;
const TCHAR* StateSchema = TEXT("noworld.narrative_state.v1");
using FLocks = TMap<FOGContentId,FOGContentId>;
bool QuestCommand(EOGNarrativeCommand Kind)
{ return Kind==EOGNarrativeCommand::AcceptQuest || Kind==EOGNarrativeCommand::AdvanceQuest || Kind==EOGNarrativeCommand::CompleteQuest || Kind==EOGNarrativeCommand::ResolveQuestOutcome || Kind==EOGNarrativeCommand::AbandonQuest; }
bool ChoiceCommand(EOGNarrativeCommand Kind)
{ return Kind==EOGNarrativeCommand::ChooseDialogue || Kind==EOGNarrativeCommand::ResolveDialogueDecision || Kind==EOGNarrativeCommand::ResolveQuestOutcome; }
FOGStrategicRuleContext NarrativeRuleContext(const FOGNarrativeContext& C,int64 Tick,const FObject& Facts={})
{
    FOGStrategicRuleContext Context; Context.ActorId=C.InteractorEntityId.IsValid()?C.InteractorEntityId:C.RulerId;
    Context.SubjectId=C.SubjectId; Context.TargetId=C.RulerId; Context.LocationId=C.LocationId; Context.WorldTick=Tick;
    Context.Bindings.Add(TEXT("ruler"),C.RulerId); Context.Bindings.Add(TEXT("interactor"),Context.ActorId);
    Context.Facts=Facts?Facts:MakeShared<FJsonObject>(); Context.Evidence=MakeShared<FJsonObject>(); return Context;
}
bool NarrativePredicate(IOGWorldStore& Store,const FString& Predicate,const FOGNarrativeContext& C,int64 Tick,
    const FObject& Facts,bool& Satisfied,FString& Stamp,FString& Error,bool SubjectDecides=false)
{
    Satisfied=true; if (Predicate.IsEmpty()) return true;
    auto Context=NarrativeRuleContext(C,Tick,Facts); if (SubjectDecides) Context.ActorId=C.SubjectId;
    if (!FOGStrategicRuleExecution::Evaluate(Store,Predicate,Context,Satisfied,Error)) return false;
    Part(Stamp,Predicate); Part(Stamp,LexToString(Satisfied)); Part(Stamp,Write(Context.Evidence)); return true;
}
FObject QuestFacts(const FOGNarrativeQuestDefinition& Q,const FOGNarrativeQuestState& State,int64 Tick)
{
    auto Facts=MakeShared<FJsonObject>(),Quest=MakeShared<FJsonObject>(),Counts=MakeShared<FJsonObject>(),Completed=MakeShared<FJsonObject>();
    for (const auto& Objective:Q.Objectives)
    {
        const auto* Credits=State.CreditedEvents.Find(Objective.ObjectiveId);
        const int32 Count=Credits?Credits->Num():0;
        Counts->SetNumberField(Objective.ObjectiveId.ToString(),Count);
        Completed->SetBoolField(Objective.ObjectiveId.ToString(),Count>=Objective.RequiredCount);
    }
    Quest->SetObjectField(TEXT("objective_counts"),Counts); Quest->SetObjectField(TEXT("objectives_completed"),Completed);
    Quest->SetStringField(TEXT("started_world_tick_exact"),LexToString(State.StartedWorldTick));
    const bool Deadline=Q.DeadlineWorldTicks>0 && State.bExists && Q.DeadlineWorldTicks<=MAX_int64-State.StartedWorldTick && Tick>=State.StartedWorldTick+Q.DeadlineWorldTicks;
    Quest->SetBoolField(TEXT("deadline_passed"),Deadline); Facts->SetObjectField(TEXT("quest"),Quest); return Facts;
}
bool ObjectivePrerequisites(const FOGNarrativeQuestDefinition& Q,const FOGNarrativeObjective& Objective,const FOGNarrativeQuestState& State)
{
    for (const auto& Need:Objective.RequiredEarlierObjectives)
    {
        const auto* Required=Q.Objectives.FindByPredicate([&](const auto& O){return O.ObjectiveId==Need;});
        const auto* Credits=State.CreditedEvents.Find(Need);
        if (!Required || !Credits || Credits->Num()<Required->RequiredCount) return false;
    }
    return true;
}

FOGEntityId ProjectId(const FOGEntityId& Ruler, const TCHAR* Kind, const FOGContentId& Content,
    const FOGEntityId& Subject = FOGEntityId())
{
    FString Key; Part(Key,TEXT("noworld.narrative.project.v1")); Part(Key,Ruler.ToString());
    Part(Key,Kind); Part(Key,Content.Value); Part(Key,Subject.ToString());
    FGuid Guid; FGuid::ParseExact(Digest(Key),EGuidFormats::Digits,Guid); return FOGEntityId(Guid);
}
const FName QuestTrackingKind(TEXT("narrative_quest_tracking"));
const TCHAR* QuestTrackingSchema = TEXT("noworld.narrative_tracking.v1");

FOGEntityId QuestTrackingId(const FOGEntityId& Ruler)
{
    FString Key;
    Part(Key, QuestTrackingSchema);
    Part(Key, Ruler.ToString());
    FGuid Guid;
    FGuid::ParseExact(Digest(Key), EGuidFormats::Digits, Guid);
    return FOGEntityId(Guid);
}

FOGContentId ProjectType(const TCHAR* Kind) { return FOGContentId(FString(TEXT("noworld:narrative.")) + Kind); }
void StampProject(FString& Stamp, bool Found, const FOGProjectRecord& P)
{
    Part(Stamp,LexToString(Found));
    if (Found)
    {
        // Scheduling metadata does not change the reviewed quest/dialogue state.
        // In particular a prepared autonomous decision must retain its token
        // while the same clock registers its consequence assessment.
        FString Payload=P.PayloadJson; FObject State;
        if (FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Payload),State) && State && State->HasField(TEXT("narrative_execution")))
        { State->RemoveField(TEXT("narrative_execution")); Payload=Write(State); }
        for (const auto& S : {P.ProjectId.ToString(),P.OwnerEntityId.ToString(),P.LocationId.ToString(),P.ProjectTypeId.Value,
            LexToString(static_cast<int32>(P.Status)),LexToString(P.StartWorldTick),LexToString(P.ResolveWorldTick),LexToString(P.ProgressBps),Payload}) Part(Stamp,S);
    }
}
bool Load(IOGWorldStore& Store, const FOGEntityId& Ruler, const TCHAR* Kind, const FOGContentId& Content,
    const FOGEntityId& Subject, bool& Found, FOGProjectRecord& P, FObject& Root, FString& Error)
{
    if (!Store.IsOpen() || !Ruler.IsValid() || !Content.IsValid()) return Fail(Error,TEXT("narrative"),TEXT("open world, ruler and content ID required"));
    const auto Id = ProjectId(Ruler,Kind,Content,Subject);
    if (!Store.TryReadProject(Id,Found,P,Error)) return false;
    if (!Found)
    {
        FName EntityKind; FString EntityState; int64 Revision = 0; bool EntityFound = false;
        if (!Store.TryReadEntity(Id,EntityFound,EntityKind,EntityState,Revision,Error)) return false;
        return !EntityFound || Fail(Error,TEXT("narrative"),TEXT("reserved project ID is already occupied by another entity"));
    }
    if (P.OwnerEntityId != Ruler || P.ProjectTypeId != ProjectType(Kind) || P.StartWorldTick < 0 ||
        P.ResolveWorldTick < P.StartWorldTick || !P.LocationId.IsValid()) return Fail(Error,TEXT("narrative"),TEXT("project owner/type/timeline mismatch"));
    if (!ReadObject(P.PayloadJson,Root,Error)) return false;
    FString Schema;
    return (String(Root,TEXT("schema"),Schema,TEXT("state"),Error) && Schema.Equals(StateSchema,ESearchCase::CaseSensitive)) ||
        Fail(Error,TEXT("state"),TEXT("unsupported narrative save schema"));
}
bool SavedIdentity(const FObject& Root, const FOGContentId& Content, FOGEntityId& Subject,
    FString& Definition, FString& Error)
{
    FOGContentId Id; FString Text;
    if (!OGNarrative::Id(Root,TEXT("content_id"),Id,TEXT("state"),Error) || Id != Content ||
        !String(Root,TEXT("definition_hash"),Definition,TEXT("state"),Error) ||
        !String(Root,TEXT("subject_id"),Text,TEXT("state"),Error,true,true)) return Fail(Error,TEXT("state"),TEXT("saved content identity/hash mismatch"));
    if (Text.IsEmpty()) { Subject = FOGEntityId(); return true; }
    FGuid Guid;
    if (!FGuid::ParseExact(Text,EGuidFormats::DigitsWithHyphens,Guid) || !Guid.IsValid()) return Fail(Error,TEXT("state.subject_id"),TEXT("invalid entity UUID"));
    Subject = FOGEntityId(Guid); return true;
}
bool VerifyQuestOpportunityEvidence(IOGWorldStore& Store,const FOGEntityId& Ruler,const FOGContentId& Quest,
    const FOGEntityId& Subject,const FOGProjectRecord& Project,const FObject& State,const FString& Hash,FString& Error)
{
    if (!State->HasField(TEXT("observation_event_id"))) return true;
    const auto FailObservation=[&]()
    { return Fail(Error,TEXT("quest opportunity"),TEXT("saved reviewed offer lacks exact observation evidence")); };
    FString IdText; FGuid Guid;
    if (!State->TryGetStringField(TEXT("observation_event_id"),IdText) ||
        !FGuid::ParseExact(IdText,EGuidFormats::DigitsWithHyphens,Guid) || !Guid.IsValid())
        return FailObservation();
    const FOGEntityId EventId(Guid);
    FOGWorldEvent Event; bool Found=false;
    if (!Store.TryReadWorldEvent(EventId,Found,Event,Error)) return false;
    FObject Evidence;
    FString Content,SubjectLookup,RecordedHash,Token;
    if (Found && Event.EventId==EventId && Event.EventType==TEXT("narrative.quest_opportunity_observed") &&
        Event.PrimaryEntity==Ruler && Event.WorldTick==Project.StartWorldTick &&
        (!Subject.IsValid() || Event.RelatedEntities.Contains(Subject)) &&
        ReadObject(Event.PayloadJson,Evidence,Error) &&
        Evidence->TryGetStringField(TEXT("quest_id"),Content) && Content==Quest.ToString() &&
        Evidence->TryGetStringField(TEXT("subject_id"),SubjectLookup) &&
        SubjectLookup==(Subject.IsValid()?Subject.ToString():FString()) &&
        Evidence->TryGetStringField(TEXT("definition_hash"),RecordedHash) && RecordedHash==Hash &&
        Evidence->TryGetStringField(TEXT("confirmation_token"),Token) && !Token.IsEmpty())
        return true;
    return FailObservation();
}
bool EventRoleMatches(const FOGWorldEvent& Event,const FOGNarrativeEventRule& Rule,const FOGEntityId& Subject)
{
    return Subject.IsValid() && (Event.PrimaryEntity==Subject ||
        (!Rule.bRequirePrimarySubject && Event.RelatedEntities.Contains(Subject)));
}
bool EventPayloadMatches(const FOGWorldEvent& Event,const FOGNarrativeEventRule& Rule)
{
    if (Rule.PayloadStringEquals.IsEmpty()) return true;
    FObject Payload;
    FString Error;
    if (!ReadObject(Event.PayloadJson,Payload,Error)) return false;
    for (const auto& Need:Rule.PayloadStringEquals)
    {
        FString Actual;
        const auto* Value=Payload->Values.Find(Need.Key);
        if (!Value || !Value->IsValid() || (*Value)->Type!=EJson::String ||
            !(*Value)->TryGetString(Actual) || !Actual.Equals(Need.Value,ESearchCase::CaseSensitive)) return false;
    }
    return true;
}
bool VerifySavedQuestClosure(IOGWorldStore& Store,const FOGEntityId& Ruler,const FOGContentId& Quest,
    const FOGEntityId& Subject,const FOGProjectRecord& Project,const FObject& State,
    const TCHAR* Kind,int64& CauseTick,FString& Error,const FOGNarrativeEventRule* Rule=nullptr)
{
    CauseTick=-1;
    FString CauseText; FGuid CauseGuid;
    if (!State->TryGetStringField(TEXT("closure_event_id"),CauseText) ||
        !FGuid::Parse(CauseText,CauseGuid) || !CauseGuid.IsValid())
        return Fail(Error,TEXT("quest closure"),TEXT("saved outcome does not identify a real source event"));
    const FOGEntityId CauseId(CauseGuid);
    FOGWorldEvent Cause; bool Found=false;
    if (!Store.TryReadWorldEvent(CauseId,Found,Cause,Error)) return false;
    const auto AppliesToClosure=[&](const FOGEntityId& Entity)
    { return Entity.IsValid() && (Cause.PrimaryEntity==Entity || Cause.RelatedEntities.Contains(Entity)); };
    if (!Found || Cause.EventId!=CauseId || Cause.WorldTick<Project.StartWorldTick ||
        Cause.WorldTick>Project.ResolveWorldTick || (!AppliesToClosure(Ruler) && !AppliesToClosure(Subject)))
        return Fail(Error,TEXT("quest closure"),TEXT("saved source does not match the quest timeline or subject"));
    if (Rule && (Rule->EventType.IsNone() || Cause.EventType!=Rule->EventType || !EventPayloadMatches(Cause,*Rule) ||
        !EventRoleMatches(Cause,*Rule,Rule->bSubjectIsRuler ? Ruler : Subject)))
        return Fail(Error,TEXT("quest closure"),TEXT("saved source does not match the authored closure event type and subject role"));

    const FOGEntityId ReceiptId=ProjectId(Ruler,Kind,Quest,CauseId);
    FOGWorldEvent Receipt;
    if (!Store.TryReadWorldEvent(ReceiptId,Found,Receipt,Error)) return false;
    FObject Outcome; FString Schema,SavedKind,Content,SavedCause;
    if (!Found || Receipt.EventId!=ReceiptId || Receipt.EventType!=NarrativeReceiptType ||
        Receipt.WorldTick!=Cause.WorldTick || Receipt.PrimaryEntity!=Ruler ||
        (Subject.IsValid() && !Receipt.RelatedEntities.Contains(Subject)) ||
        !ReadObject(Receipt.PayloadJson,Outcome,Error) ||
        !Outcome->TryGetStringField(TEXT("schema"),Schema) || !IsNarrativeReceiptSchema(Schema) ||
        !Outcome->TryGetStringField(TEXT("kind"),SavedKind) || SavedKind!=Kind ||
        !Outcome->TryGetStringField(TEXT("content_id"),Content) || Content!=Quest.ToString() ||
        !Outcome->TryGetStringField(TEXT("cause_event_id"),SavedCause) || SavedCause!=CauseId.ToString())
        return Fail(Error,TEXT("quest closure"),TEXT("saved outcome lacks its exact canonical closure receipt"));
    CauseTick=Cause.WorldTick;
    return true;
}
FString AcceptanceBaselineFingerprint(const FOGNarrativeQuestState& State)
{
    FString Stamp;
    Part(Stamp,TEXT("noworld.quest_acceptance_baseline.v1"));
    TArray<FOGContentId> Keys;
    State.AcceptanceBaseline.GetKeys(Keys);
    Keys.Sort([](const auto& A,const auto& B){return A.Value<B.Value;});
    Part(Stamp,LexToString(Keys.Num()));
    for (const auto& Key:Keys)
    {
        Part(Stamp,Key.ToString());
        TArray<FString> Events;
        for (const auto& Event:State.AcceptanceBaseline.FindChecked(Key)) Events.Add(Event.ToString());
        Events.Sort();
        Part(Stamp,LexToString(Events.Num()));
        for (const auto& Event:Events) Part(Stamp,Event);
    }
    return Digest(Stamp);
}
FString QuestCreditFingerprint(const FOGNarrativeQuestState& State)
{
    FString Stamp;
    Part(Stamp,TEXT("noworld.quest_credit.v1"));
    TArray<FOGContentId> Keys;
    State.CreditedEvents.GetKeys(Keys);
    Keys.Sort([](const auto& A,const auto& B){return A.Value<B.Value;});
    Part(Stamp,LexToString(Keys.Num()));
    for (const auto& Key:Keys)
    {
        Part(Stamp,Key.ToString());
        TArray<FString> Events;
        for (const auto& Event:State.CreditedEvents.FindChecked(Key)) Events.Add(Event.ToString());
        Events.Sort();
        Part(Stamp,LexToString(Events.Num()));
        for (const auto& Event:Events) Part(Stamp,Event);
    }
    return Digest(Stamp);
}
bool VerifyQuestCreditReceipt(IOGWorldStore& Store,const FOGEntityId& Ruler,const FOGContentId& Quest,
    const FOGNarrativeQuestState& State,const FOGProjectRecord& P,const FObject& Root,FString& Error)
{
    if (!Root->HasField(TEXT("quest_credit_event_id"))) return true;
    FString IdText; FGuid Guid;
    if (!Root->TryGetStringField(TEXT("quest_credit_event_id"),IdText) ||
        !FGuid::ParseExact(IdText,EGuidFormats::DigitsWithHyphens,Guid) || !Guid.IsValid())
        return Fail(Error,TEXT("quest credit"),TEXT("invalid committed credit identity"));
    const FOGEntityId CreditId(Guid);
    bool Found=false;
    FOGWorldEvent Receipt;
    if (!Store.TryReadWorldEvent(CreditId,Found,Receipt,Error)) return false;
    FObject Evidence;
    FString Schema, Kind, Content, Subject, CreditHash, Hash, Token;
    const auto ExpectedKind=State.bAbandoned ? EOGNarrativeCommand::AbandonQuest :
        State.OutcomeId.IsValid() ? EOGNarrativeCommand::ResolveQuestOutcome :
        State.bCompleted ? EOGNarrativeCommand::CompleteQuest : EOGNarrativeCommand::AdvanceQuest;
    if (!Found || Receipt.EventId!=CreditId || Receipt.EventType!=NarrativeReceiptType ||
        Receipt.PrimaryEntity!=Ruler || Receipt.WorldTick<P.StartWorldTick || Receipt.WorldTick>P.ResolveWorldTick ||
        (!State.bFailed && !State.bResolvedByWorld && Receipt.WorldTick!=P.ResolveWorldTick) ||
        !ReadObject(Receipt.PayloadJson,Evidence,Error) ||
        !Evidence->TryGetStringField(TEXT("schema"),Schema) || !IsNarrativeReceiptSchema(Schema) ||
        !Evidence->TryGetStringField(TEXT("kind"),Kind) || Kind!=LexToString(static_cast<int32>(ExpectedKind)) ||
        !Evidence->TryGetStringField(TEXT("content_id"),Content) || Content!=Quest.ToString() ||
        !Evidence->TryGetStringField(TEXT("quest_credit_subject_id"),Subject) || Subject!=State.SubjectId.ToString() ||
        !Evidence->TryGetStringField(TEXT("quest_credit_hash"),CreditHash) || CreditHash!=QuestCreditFingerprint(State) ||
        !Evidence->TryGetStringField(TEXT("command_hash"),Hash) || Hash.IsEmpty() ||
        !Evidence->TryGetStringField(TEXT("confirmation_token"),Token) || Token.IsEmpty())
        return Fail(Error,TEXT("quest credit"),TEXT("saved credits differ from the committed quest outcome"));
    return true;
}
bool LoadQuest(IOGWorldStore& Store, const FOGEntityId& Ruler, const FOGContentId& Id,
    FOGNarrativeQuestState& Out, FOGProjectRecord& P, FString& Definition, FString& Error)
{
    Out = FOGNarrativeQuestState(); FObject Root;
    if (!Load(Store,Ruler,TEXT("quest"),Id,FOGEntityId(),Out.bExists,P,Root,Error)) return false;
    if (!Out.bExists) return true;
    if (!Fields(Root,{TEXT("schema"),TEXT("content_id"),TEXT("definition_hash"),TEXT("subject_id"),TEXT("completed"),TEXT("objectives"),TEXT("acceptance_baseline"),TEXT("acceptance_event_id"),TEXT("completion_event_id"),TEXT("quest_credit_event_id"),TEXT("closure_event_id"),
        TEXT("outcome_id"),TEXT("outcome_state"),TEXT("outcome_event_id"),TEXT("narrative_execution")},TEXT("quest state"),Error) ||
        !SavedIdentity(Root,Id,Out.SubjectId,Definition,Error) || !Root->HasField(TEXT("completed")) ||
        !Boolean(Root,TEXT("completed"),Out.bCompleted,TEXT("quest state"),Error)) return Fail(Error,TEXT("quest state"),TEXT("invalid saved quest fields"));
    Out.RetainedDefinition=Definition;
    FString AcceptedBaselineHash;
    if (Root->HasField(TEXT("acceptance_event_id")))
    {
        FString IdText; FGuid Guid;
        if (!Root->TryGetStringField(TEXT("acceptance_event_id"),IdText) ||
            !FGuid::ParseExact(IdText,EGuidFormats::DigitsWithHyphens,Guid) || !Guid.IsValid())
            return Fail(Error,TEXT("quest acceptance"),TEXT("saved acceptance identity is invalid"));
        Out.AcceptanceEventId=FOGEntityId(Guid);
        bool Found=false;
        FOGWorldEvent Receipt;
        if (!Store.TryReadWorldEvent(Out.AcceptanceEventId,Found,Receipt,Error)) return false;
        FObject Evidence;
        FString Schema, Kind, Content, Hash, Token;
        if (!Found || Receipt.EventId!=Out.AcceptanceEventId || Receipt.EventType!=NarrativeReceiptType ||
            Receipt.PrimaryEntity!=Ruler || Receipt.WorldTick!=P.StartWorldTick ||
            (Out.SubjectId.IsValid() && !Receipt.RelatedEntities.Contains(Out.SubjectId)) ||
            !ReadObject(Receipt.PayloadJson,Evidence,Error) ||
            !Evidence->TryGetStringField(TEXT("schema"),Schema) || !IsNarrativeReceiptSchema(Schema) ||
            !Evidence->TryGetStringField(TEXT("kind"),Kind) ||
            Kind!=LexToString(static_cast<int32>(EOGNarrativeCommand::AcceptQuest)) ||
            !Evidence->TryGetStringField(TEXT("content_id"),Content) || Content!=Id.ToString() ||
            !Evidence->TryGetStringField(TEXT("command_hash"),Hash) || Hash.IsEmpty() ||
            !Evidence->TryGetStringField(TEXT("confirmation_token"),Token) || Token.IsEmpty())
            return Fail(Error,TEXT("quest acceptance"),TEXT("saved quest has no matching accepted command receipt"));
        Evidence->TryGetStringField(TEXT("display_name"),Out.RetainedTitle);
        if (Evidence->HasField(TEXT("acceptance_baseline_hash")) &&
            (!Evidence->TryGetStringField(TEXT("acceptance_baseline_hash"),AcceptedBaselineHash) || AcceptedBaselineHash.IsEmpty()))
            return Fail(Error,TEXT("quest acceptance"),TEXT("invalid committed baseline fingerprint"));
    }
    for (int32 MapIndex = 0; MapIndex < 2; ++MapIndex)
    {
      const TCHAR* Key = MapIndex == 0 ? TEXT("objectives") : TEXT("acceptance_baseline");
      const auto* Values = Root->Values.Find(Key); FObject Objectives;
      if (!Values || !Object(*Values,Objectives,Key,Error) || Objectives->Values.Num() > 64)
          return Fail(Error,TEXT("quest state"),TEXT("invalid saved objectives/baseline"));
      for (const auto& Pair : Objectives->Values)
      {
        FOGContentId Objective(FString(*Pair.Key)); const FArray* Events = nullptr;
        if (!Objective.IsValid() || !Pair.Value.IsValid() || !Pair.Value->TryGetArray(Events) || !Events || Events->Num() > 1000)
            return Fail(Error,TEXT("quest state"),TEXT("invalid objective evidence array"));
        auto& Credits = (MapIndex == 0 ? Out.CreditedEvents : Out.AcceptanceBaseline).FindOrAdd(Objective); TSet<FOGEntityId> Seen;
        for (const auto& V : *Events)
        {
            FString Text; FGuid Guid;
            if (!V.IsValid() || V->Type != EJson::String || !V->TryGetString(Text) ||
                !FGuid::ParseExact(Text,EGuidFormats::DigitsWithHyphens,Guid) || !Guid.IsValid() || Seen.Contains(FOGEntityId(Guid)))
                return Fail(Error,TEXT("quest state"),TEXT("invalid or duplicate credited event UUID"));
            Seen.Add(FOGEntityId(Guid)); Credits.Emplace(Guid);
        }
      }
    }
    if (!AcceptedBaselineHash.IsEmpty() && AcceptedBaselineHash!=AcceptanceBaselineFingerprint(Out))
        return Fail(Error,TEXT("quest acceptance"),TEXT("same-tick exclusions differ from the committed acceptance baseline"));
    Out.bFailed = P.Status == EOGProjectStatus::Failed;
    Out.bResolvedByWorld = P.Status == EOGProjectStatus::Cancelled;
    FString OutcomeId,OutcomeState;
    Root->TryGetStringField(TEXT("outcome_id"),OutcomeId); Out.OutcomeId=FOGContentId(OutcomeId);
    Root->TryGetStringField(TEXT("outcome_state"),OutcomeState); Out.OutcomeState=FName(*OutcomeState);
    Out.bAbandoned=OutcomeState==TEXT("abandoned");
    if (Root->HasField(TEXT("outcome_event_id")))
    {
        FString IdText; FOGEntityId IdValue; bool Found=false; FOGWorldEvent Receipt; FObject Proof;
        FString Kind,Content,SavedOutcome,SavedStatus;
        if (!Root->TryGetStringField(TEXT("outcome_event_id"),IdText) || !FGuid::Parse(IdText,IdValue.Value) || !IdValue.IsValid() ||
            !Store.TryReadWorldEvent(IdValue,Found,Receipt,Error) || !Found || Receipt.EventId!=IdValue || Receipt.EventType!=NarrativeReceiptType ||
            Receipt.PrimaryEntity!=Ruler || Receipt.WorldTick!=P.ResolveWorldTick || !ReadObject(Receipt.PayloadJson,Proof,Error) ||
            !Proof->TryGetStringField(TEXT("kind"),Kind) ||
            (Kind!=LexToString(static_cast<int32>(EOGNarrativeCommand::ResolveQuestOutcome)) && Kind!=LexToString(static_cast<int32>(EOGNarrativeCommand::AbandonQuest))) ||
            !Proof->TryGetStringField(TEXT("content_id"),Content) || Content!=Id.ToString() ||
            !Proof->TryGetStringField(TEXT("quest_outcome_id"),SavedOutcome) || SavedOutcome!=OutcomeId ||
            !Proof->TryGetStringField(TEXT("quest_outcome_state"),SavedStatus) || SavedStatus!=OutcomeState ||
            (Out.bAbandoned!=(Kind==LexToString(static_cast<int32>(EOGNarrativeCommand::AbandonQuest)))) ||
            (Out.bAbandoned?!Out.OutcomeId.IsEmpty():!Out.OutcomeId.IsValid()) ||
            (OutcomeState!=TEXT("completed") && OutcomeState!=TEXT("failed") && OutcomeState!=TEXT("resolved_by_world") && OutcomeState!=TEXT("abandoned")) ||
            Out.bCompleted!=(OutcomeState==TEXT("completed")) ||
            P.Status!=(OutcomeState==TEXT("completed")?EOGProjectStatus::Completed:OutcomeState==TEXT("failed")?EOGProjectStatus::Failed:EOGProjectStatus::Cancelled))
            return Fail(Error,TEXT("quest outcome"),TEXT("saved terminal state lacks its actual applied outcome receipt"));
        // Reopen the result that was actually committed, never a summary
        // fetched from today's catalogue. Older receipts can lack a label.
        FString Schema,Choice,Hash,Token;
        if (!Out.bAbandoned && Proof->TryGetStringField(TEXT("schema"),Schema) && IsNarrativeReceiptSchema(Schema) &&
            Proof->TryGetStringField(TEXT("choice_id"),Choice) && Choice==OutcomeId &&
            Proof->TryGetStringField(TEXT("command_hash"),Hash) && !Hash.IsEmpty() &&
            Proof->TryGetStringField(TEXT("confirmation_token"),Token) && !Token.IsEmpty() &&
            (!Out.SubjectId.IsValid() || Receipt.RelatedEntities.Contains(Out.SubjectId)))
            Proof->TryGetStringField(TEXT("outcome_summary"),Out.CommittedOutcomeSummary);
    }
    else if (Out.bFailed || Out.bResolvedByWorld)
    {
        if (Out.bCompleted)
            return Fail(Error,TEXT("quest state"),TEXT("player completion cannot also be a World closure"));
        int64 CauseTick=-1;
        const TCHAR* Kind=Out.bResolvedByWorld ? TEXT("quest_resolved_by_world") : TEXT("quest_failed");
        if (!VerifySavedQuestClosure(Store,Ruler,Id,Out.SubjectId,P,Root,Kind,CauseTick,Error))
            return false;
    }
    else if (Root->HasField(TEXT("closure_event_id")) ||
        P.Status != (Out.bCompleted ? EOGProjectStatus::Completed : EOGProjectStatus::Active))
        return Fail(Error,TEXT("quest state"),TEXT("saved completion/status mismatch"));
    // Terminal projection must reflect the particular command that committed
    // the payout, not a mutable project flag or an unrelated same-tick event.
    // Saves written before the terminal link retain their original format.
    if (Root->HasField(TEXT("completion_event_id")))
    {
        FString IdText; FGuid Guid;
        if (!Out.bCompleted || !Root->TryGetStringField(TEXT("completion_event_id"),IdText) ||
            !FGuid::ParseExact(IdText,EGuidFormats::DigitsWithHyphens,Guid) || !Guid.IsValid())
            return Fail(Error,TEXT("quest completion"),TEXT("saved completion identity is invalid"));
        const FOGEntityId CompletionId(Guid);
        bool Found=false;
        FOGWorldEvent Receipt;
        if (!Store.TryReadWorldEvent(CompletionId,Found,Receipt,Error)) return false;
        FObject Evidence;
        FString Schema, Kind, Content, Subject, Hash, Token;
        if (!Found || Receipt.EventId!=CompletionId || Receipt.EventType!=NarrativeReceiptType ||
            Receipt.PrimaryEntity!=Ruler || Receipt.WorldTick!=P.ResolveWorldTick ||
            !ReadObject(Receipt.PayloadJson,Evidence,Error) ||
            !Evidence->TryGetStringField(TEXT("schema"),Schema) || !IsNarrativeReceiptSchema(Schema) ||
            !Evidence->TryGetStringField(TEXT("kind"),Kind) ||
            Kind!=LexToString(static_cast<int32>(EOGNarrativeCommand::CompleteQuest)) ||
            !Evidence->TryGetStringField(TEXT("content_id"),Content) || Content!=Id.ToString() ||
            !Evidence->TryGetStringField(TEXT("completed_quest_subject_id"),Subject) ||
            Subject!=Out.SubjectId.ToString() ||
            !Evidence->TryGetStringField(TEXT("command_hash"),Hash) || Hash.IsEmpty() ||
            !Evidence->TryGetStringField(TEXT("confirmation_token"),Token) || Token.IsEmpty())
            return Fail(Error,TEXT("quest completion"),TEXT("saved quest has no matching completion command receipt"));
    }
    if (!VerifyQuestCreditReceipt(Store,Ruler,Id,Out,P,Root,Error)) return false;
    Out.StartedWorldTick = P.StartWorldTick; Out.UpdatedWorldTick = P.ResolveWorldTick; return true;
}
bool LoadDialogue(IOGWorldStore& Store, const FOGNarrativeContext& Context, const FOGContentId& Id,
    FOGNarrativeDialogueState& Out, FOGProjectRecord& P, FString& Definition, FString& Error)
{
    Out = FOGNarrativeDialogueState(); FObject Root; FOGEntityId Subject;
    if (!Context.SubjectId.IsValid()) return Fail(Error,TEXT("dialogue"),TEXT("canonical subject entity is required"));
    if (!Load(Store,Context.RulerId,TEXT("dialogue"),Id,Context.SubjectId,Out.bExists,P,Root,Error)) return false;
    if (!Out.bExists) return true;
    if (!Fields(Root,{TEXT("schema"),TEXT("content_id"),TEXT("definition_hash"),TEXT("subject_id"),TEXT("node_id"),TEXT("completed"),TEXT("transition_event_id"),TEXT("interrupted"),TEXT("narrative_execution")},TEXT("dialogue state"),Error) ||
        !SavedIdentity(Root,Id,Subject,Definition,Error) || Subject != Context.SubjectId || !Root->HasField(TEXT("completed")) ||
        !Boolean(Root,TEXT("completed"),Out.bCompleted,TEXT("dialogue state"),Error) ||
        !OGNarrative::Id(Root,TEXT("node_id"),Out.NodeId,TEXT("dialogue state"),Error)) return Fail(Error,TEXT("dialogue state"),TEXT("invalid saved dialogue fields"));
    if (!Boolean(Root,TEXT("interrupted"),Out.bInterrupted,TEXT("dialogue state"),Error)) return false;
    if (P.Status != (Out.bInterrupted ? EOGProjectStatus::Failed : Out.bCompleted ? EOGProjectStatus::Completed : EOGProjectStatus::Active))
        return Fail(Error,TEXT("dialogue state"),TEXT("saved completion/status mismatch"));
    if (Root->HasField(TEXT("transition_event_id")))
    {
        FString IdText; FGuid Guid;
        if (!Root->TryGetStringField(TEXT("transition_event_id"),IdText) ||
            !FGuid::ParseExact(IdText,EGuidFormats::DigitsWithHyphens,Guid) || !Guid.IsValid())
            return Fail(Error,TEXT("dialogue state"),TEXT("invalid saved transition identity"));
        const FOGEntityId TransitionId(Guid);
        bool Found=false;
        FOGWorldEvent Receipt;
        if (!Store.TryReadWorldEvent(TransitionId,Found,Receipt,Error)) return false;
        FObject Evidence;
        FString Schema, Kind, Content, Node, Hash, Token;
        bool Terminal=false,Interrupted=false;
        const FString StartKind=LexToString(static_cast<int32>(EOGNarrativeCommand::StartDialogue));
        const FString ChoiceKind=LexToString(static_cast<int32>(EOGNarrativeCommand::ChooseDialogue));
        if (!Found || Receipt.EventId!=TransitionId || Receipt.EventType!=NarrativeReceiptType ||
            Receipt.PrimaryEntity!=Context.RulerId || !Receipt.RelatedEntities.Contains(Subject) ||
            Receipt.WorldTick!=P.ResolveWorldTick || !ReadObject(Receipt.PayloadJson,Evidence,Error) ||
            !Evidence->TryGetStringField(TEXT("schema"),Schema) || !IsNarrativeReceiptSchema(Schema) ||
            !Evidence->TryGetStringField(TEXT("kind"),Kind) || (Kind!=StartKind && Kind!=ChoiceKind &&
                Kind!=LexToString(static_cast<int32>(EOGNarrativeCommand::ResolveDialogueDecision)) && Kind!=LexToString(static_cast<int32>(EOGNarrativeCommand::InterruptDialogue))) ||
            !Evidence->TryGetStringField(TEXT("content_id"),Content) || Content!=Id.ToString() ||
            !Evidence->TryGetStringField(TEXT("dialogue_result_node_id"),Node) || Node!=Out.NodeId.ToString() ||
            !Evidence->TryGetBoolField(TEXT("dialogue_result_terminal"),Terminal) || Terminal!=Out.bCompleted ||
            (Evidence->HasField(TEXT("dialogue_interrupted")) && (!Evidence->TryGetBoolField(TEXT("dialogue_interrupted"),Interrupted) || Interrupted!=Out.bInterrupted)) ||
            (Out.bInterrupted && Kind!=LexToString(static_cast<int32>(EOGNarrativeCommand::InterruptDialogue))) ||
            !Evidence->TryGetStringField(TEXT("command_hash"),Hash) || Hash.IsEmpty() ||
            !Evidence->TryGetStringField(TEXT("confirmation_token"),Token) || Token.IsEmpty())
            return Fail(Error,TEXT("dialogue state"),TEXT("saved dialogue does not match its committed transition"));
    }
    Out.UpdatedWorldTick = P.ResolveWorldTick; return true;
}
const FOGContentId BranchContent(TEXT("noworld:narrative.branches"));
bool LoadLocks(IOGWorldStore& Store, const FOGEntityId& Ruler, FLocks& Out,
    bool& Found, FOGProjectRecord& P, FString& Error, FObject* OutOrigins = nullptr)
{
    FObject Root; Out.Reset();
    if (OutOrigins) *OutOrigins = MakeShared<FJsonObject>();
    if (!Load(Store,Ruler,TEXT("branches"),BranchContent,FOGEntityId(),Found,P,Root,Error)) return false;
    if (!Found) return true;
    if (!Fields(Root,{TEXT("schema"),TEXT("locks"),TEXT("lock_receipts")},TEXT("branch state"),Error)) return false;
    const auto* V = Root->Values.Find(TEXT("locks")); FObject Locks;
    if (!V || !Object(*V,Locks,TEXT("locks"),Error) || Locks->Values.Num() > 4096 || P.Status != EOGProjectStatus::Active)
        return Fail(Error,TEXT("branch state"),TEXT("invalid lock map or project status"));
    for (const auto& Pair : Locks->Values)
    {
        FString Value;
        if (!FOGContentId(FString(*Pair.Key)).IsValid() || !Pair.Value.IsValid() || Pair.Value->Type != EJson::String ||
            !Pair.Value->TryGetString(Value) || !FOGContentId(Value).IsValid()) return Fail(Error,TEXT("branch state"),TEXT("invalid canonical branch/value ID"));
        Out.Add(FOGContentId(FString(*Pair.Key)),FOGContentId(Value));
    }
    // Older entries may lack typed links. Newly recorded entries must prove
    // the exact branch value in the immutable command that established it.
    if (const auto* Links = Root->Values.Find(TEXT("lock_receipts")))
    {
        FObject Origins;
        if (!Object(*Links,Origins,TEXT("lock_receipts"),Error) || Origins->Values.Num()>Out.Num())
            return Fail(Error,TEXT("branch state"),TEXT("invalid branch origin map"));
        for (const auto& Pair : Origins->Values)
        {
            const auto* Value=Out.Find(FOGContentId(FString(*Pair.Key)));
            FString IdText; FGuid Guid;
            if (!Value || !Pair.Value.IsValid() || !Pair.Value->TryGetString(IdText) ||
                !FGuid::ParseExact(IdText,EGuidFormats::DigitsWithHyphens,Guid) || !Guid.IsValid())
                return Fail(Error,TEXT("branch state"),TEXT("invalid branch receipt identity"));
            const FOGEntityId ReceiptId(Guid);
            FOGWorldEvent Receipt; bool Seen=false;
            if (!Store.TryReadWorldEvent(ReceiptId,Seen,Receipt,Error)) return false;
            FObject Evidence;
            FString Schema, Hash, Token;
            const FArray* Changes=nullptr;
            if (!Seen || Receipt.EventId!=ReceiptId || Receipt.PrimaryEntity!=Ruler ||
                Receipt.EventType!=NarrativeReceiptType || Receipt.WorldTick<P.StartWorldTick ||
                Receipt.WorldTick>P.ResolveWorldTick || !ReadObject(Receipt.PayloadJson,Evidence,Error) ||
                !Evidence->TryGetStringField(TEXT("schema"),Schema) || !IsNarrativeReceiptSchema(Schema) ||
                !Evidence->TryGetStringField(TEXT("command_hash"),Hash) || Hash.IsEmpty() ||
                !Evidence->TryGetStringField(TEXT("confirmation_token"),Token) || Token.IsEmpty() ||
                !Evidence->TryGetArrayField(TEXT("branch_changes"),Changes) || !Changes)
                return Fail(Error,TEXT("branch state"),TEXT("branch origin is not a canonical decision receipt"));
            if (!Changes->ContainsByPredicate([&](const auto& Change)
            {
                if (!Change.IsValid() || Change->Type!=EJson::Object) return false;
                const auto& Row=Change->AsObject();
                FString Branch,Selected;
                return Row.IsValid() && Row->TryGetStringField(TEXT("branch_id"),Branch) &&
                    Branch==Pair.Key && Row->TryGetStringField(TEXT("value_id"),Selected) && Selected==(*Value).Value;
            }))
                return Fail(Error,TEXT("branch state"),TEXT("saved branch value differs from its canonical decision"));
        }
        if (OutOrigins) *OutOrigins=Origins;
    }
    return true;
}
bool FindNarrativeBranchWitness(IOGWorldStore& Store,const FOGEntityId& Ruler,const FOGNarrativeBranch& Need,
    int64 Tick,FOGWorldEvent& Out,FString& Error)
{
    Out=FOGWorldEvent();
    FOGWorldEventCursor Cursor;
    while (true)
    {
        TArray<FOGWorldEvent> Events;
        FOGWorldEventCursor Next;
        if (!Store.ListWorldEventsPage(Ruler,NarrativeReceiptType,true,64,Cursor,Events,Next,Error)) return false;
        for (const auto& Event:Events)
        {
            if (!Event.EventId.IsValid() || Event.WorldTick<0 || Event.WorldTick>Tick ||
                Event.PrimaryEntity!=Ruler || Event.EventType!=NarrativeReceiptType) continue;
            FObject Receipt; FString DecodeError,Schema,Kind,Token,Command;
            const FArray* Changes=nullptr;
            if (!ReadObject(Event.PayloadJson,Receipt,DecodeError) ||
                !Receipt->TryGetStringField(TEXT("schema"),Schema) || !IsNarrativeReceiptSchema(Schema) ||
                !Receipt->TryGetStringField(TEXT("kind"),Kind) ||
                (Kind!=LexToString(static_cast<int32>(EOGNarrativeCommand::ChooseDialogue)) &&
                 Kind!=LexToString(static_cast<int32>(EOGNarrativeCommand::AcceptQuest)) &&
                 Kind!=LexToString(static_cast<int32>(EOGNarrativeCommand::CompleteQuest))) ||
                !Receipt->TryGetStringField(TEXT("confirmation_token"),Token) || Token.IsEmpty() ||
                !Receipt->TryGetStringField(TEXT("command_hash"),Command) || Command.IsEmpty() ||
                !Receipt->TryGetArrayField(TEXT("branch_changes"),Changes) || !Changes) continue;
            for (const auto& Change:*Changes)
            {
                if (!Change || Change->Type!=EJson::Object) continue;
                const auto Row=Change->AsObject();
                FString Branch,Value;
                if (Row && Row->TryGetStringField(TEXT("branch_id"),Branch) && Branch==Need.BranchId.ToString() &&
                    Row->TryGetStringField(TEXT("value_id"),Value) && Value==Need.ValueId.ToString())
                {
                    Out=Event;
                    return true;
                }
            }
        }
        if (!Next.EventId.IsValid()) return true;
        if (Cursor.EventId.IsValid() && (Next.WorldTick>Cursor.WorldTick ||
            (Next.WorldTick==Cursor.WorldTick && Next.EventId.ToString()>=Cursor.EventId.ToString())))
            return Fail(Error,TEXT("branch condition"),TEXT("canonical branch history did not advance"));
        Cursor=Next;
    }
}
bool Entity(IOGWorldStore& Store, const FOGEntityId& Id, const FString& Role,
    FName& Kind, FString& State, FString& Stamp, TArray<FString>& Missing, FString& Error)
{
    bool Found = false; int64 Revision = 0;
    if (!Id.IsValid()) { Missing.Add(Role + TEXT(" entity is required.")); return true; }
    if (!Store.TryReadEntity(Id,Found,Kind,State,Revision,Error)) return false;
    for (const auto& S : {Role,Id.ToString(),LexToString(Found),Kind.ToString(),State,LexToString(Revision)}) Part(Stamp,S);
    if (!Found) Missing.Add(Role + TEXT(" entity no longer exists."));
    else if (State.Contains(TEXT("\"diagnosticFixture\""))) Missing.Add(Role + TEXT(" is a diagnostic fixture, not a canonical narrative participant."));
    return true;
}
bool Presence(IOGWorldStore& Store, const FOGEntityId& Id, const FOGEntityId& Location,
    int64 Tick, FString& Stamp, TArray<FString>& Missing, FString& Error)
{
    bool Found = false; FOGWorldPresenceRecord P;
    if (!Id.IsValid()) { Missing.Add(TEXT("Local interaction needs a canonical entity.")); return true; }
    if (!Store.TryReadWorldPresence(Id,Found,P,Error)) return false;
    for (const auto& S : {Id.ToString(),LexToString(Found),P.LocationId.ToString(),P.LocalPosition.ToString(),P.MovementContext.ToString(),LexToString(P.UpdatedWorldTick)}) Part(Stamp,S);
    if (!Found || P.LocationId != Location) Missing.Add(TEXT("Interactor and subject must occupy this canonical location."));
    if (Found && P.UpdatedWorldTick > Tick) return Fail(Error,TEXT("presence"),TEXT("command tick precedes current canonical presence"));
    return true;
}
bool ContextCheck(IOGWorldStore& Store, const FOGNarrativeContext& C, bool Local, int64 Tick,
    FString& Stamp, TArray<FString>& Missing, FString& Error,bool RequireLiveInteractor=true)
{
    FName Kind; FString State;
    if (!Entity(Store,C.RulerId,TEXT("Ruler"),Kind,State,Stamp,Missing,Error)) return false;
    if (Kind != FName(TEXT("ruler"))) Missing.Add(TEXT("Narrative ownership requires a canonical ruler entity."));
    if (!State.IsEmpty())
    {
        FObject RulerState;
        if (!ReadObject(State,RulerState,Error)) return false;
        if (RulerState->HasField(TEXT("diagnosticFixture"))) Missing.Add(TEXT("Diagnostic fixtures cannot own canonical narrative rewards or quests."));
    }
    const auto Interactor = C.InteractorEntityId.IsValid() ? C.InteractorEntityId : C.RulerId;
    if (Interactor != C.RulerId && RequireLiveInteractor)
    {
        bool Found = false; FOGCharacterManifestationRecord M;
        if (!Store.TryReadCharacterManifestation(Interactor,Found,M,Error)) return false;
        for (const auto& S : {Interactor.ToString(),LexToString(Found),M.OwningRulerId.ToString(),M.IdentityId.Value,M.ActiveVersionId.Value,M.LifecycleState.ToString()}) Part(Stamp,S);
        bool Commandable=false;
        if (!FOGSovereigntyService(Store).CanCommandManifestation(C.RulerId,Interactor,Tick,NAME_None,Commandable,Error)) return false;
        bool Individual=Commandable;
        if (Found)
            Individual&=M.ManifestationId==Interactor && M.IsLiveLifecycle() && M.AcquisitionWorldTick>=0 && M.AcquisitionWorldTick<=Tick &&
                !M.IdentityId.Value.StartsWith(TEXT("diagnostic:")) && !M.ActiveVersionId.Value.StartsWith(TEXT("diagnostic:"));
        else if (Commandable)
        {
            FOGWorldIndividualView View;
            if (!FOGCharacterWorldStateService(Store).ReadIndividual(Interactor,Tick,View,Error)) return false;
            Individual=View.bUniqueWorldIndividual && View.bAvailable; Part(Stamp,View.LifecycleJson);
        }
        if (!Individual) Missing.Add(TEXT("Interactor must be an available character under this Ruler's actual contract Authority."));
        if (!Entity(Store,Interactor,TEXT("Interactor"),Kind,State,Stamp,Missing,Error)) return false;
    }
    if (!Local) return true; // Journal reads/writes never manufacture observation.
    bool Found = false; FOGLocationRecord L;
    if (!C.LocationId.IsValid()) { Missing.Add(TEXT("Local interaction needs its canonical location.")); return true; }
    if (!Store.TryReadLocation(C.LocationId,Found,L,Error)) return false;
    for (const auto& S : {C.LocationId.ToString(),LexToString(Found),L.Kind.ToString(),L.ParentLocationId.ToString(),L.TerritoryId.ToString(),LexToString(L.bPhysicallyAccessible)}) Part(Stamp,S);
    if (!Found || !L.bPhysicallyAccessible) Missing.Add(TEXT("Interaction location is unavailable."));
    if (Found && L.LatestGeometryWorldTick > Tick)
        return Fail(Error,TEXT("location"),TEXT("command tick precedes the retained canonical geometry"));
    return Presence(Store,Interactor,C.LocationId,Tick,Stamp,Missing,Error);
}
bool SubjectCheck(IOGWorldStore& Store, const FOGNarrativeSubjectRule& Rule, const FOGNarrativeContext& C,
    bool Local, int64 Tick, FString& Stamp, TArray<FString>& Missing, FString& Error,bool CheckCurrentState=true)
{
    if (Rule.ActorId.IsEmpty() && Rule.IdentityId.IsEmpty()) return true;
    FName Kind; FString Json;
    const int32 Before = Missing.Num();
    if (!Entity(Store,C.SubjectId,TEXT("Subject"),Kind,Json,Stamp,Missing,Error)) return false;
    if (Missing.Num() != Before) return true;
    if (Kind != Rule.EntityKind) Missing.Add(TEXT("This entity is not an authored subject for this content."));
    FObject State;
    if (!ReadObject(Json,State,Error)) return false;
    if (State->HasField(TEXT("diagnosticFixture"))) Missing.Add(TEXT("Diagnostic subjects cannot unlock canonical narrative choices."));
    if (!Rule.ActorId.IsEmpty())
    {
        FString Actor;
        const auto* V = State->Values.Find(TEXT("narrative_actor_id"));
        if (!V || !V->IsValid() || (*V)->Type != EJson::String || !(*V)->TryGetString(Actor) ||
            !Actor.Equals(Rule.ActorId.Value,ESearchCase::CaseSensitive)) Missing.Add(TEXT("Subject's canonical actor identity does not match."));
        if (CheckCurrentState && Kind==TEXT("npc"))
        {
            FOGWorldIndividualView View;
            if (!FOGCharacterWorldStateService(Store).ReadIndividual(C.SubjectId,Tick,View,Error)) return false;
            Part(Stamp,View.LifecycleJson);
            if (!View.bAvailable) Missing.Add(TEXT("The actual resident is unavailable for this interaction."));
        }
    }
    else
    {
        bool Found = false; FOGCharacterManifestationRecord M;
        if (!Store.TryReadCharacterManifestation(C.SubjectId,Found,M,Error)) return false;
        for (const auto& S : {LexToString(Found),M.IdentityId.Value,M.ActiveVersionId.Value,M.LifecycleState.ToString(),M.OwningRulerId.ToString()}) Part(Stamp,S);
        if (!Found || M.ManifestationId != C.SubjectId || M.IdentityId != Rule.IdentityId ||
            (CheckCurrentState && M.LifecycleState != Rule.LifecycleState) || M.AcquisitionWorldTick < 0 || M.AcquisitionWorldTick > Tick)
            Missing.Add(TEXT("Subject's canonical identity, lifecycle or acquisition does not meet this scene's authored context."));
    }
    if (CheckCurrentState) for (const auto& Predicate : Rule.StateEquals)
    {
        FString Actual; const auto* V = State->Values.Find(*Predicate.Key);
        if (!V || !V->IsValid() || (*V)->Type != EJson::String || !(*V)->TryGetString(Actual) ||
            !Actual.Equals(Predicate.Value,ESearchCase::CaseSensitive))
            Missing.Add(TEXT("Subject's current canonical state does not meet the authored scene conditions."));
    }
    return !Local || Presence(Store,C.SubjectId,C.LocationId,Tick,Stamp,Missing,Error);
}
bool AppliesTo(const FOGWorldEvent& E, const FOGEntityId& Id)
{
    return Id.IsValid() && (E.PrimaryEntity == Id || E.RelatedEntities.Contains(Id));
}
void StampEvent(FString& Stamp, const FOGWorldEvent& E)
{
    for (const auto& S : {E.EventId.ToString(),E.EventType.ToString(),LexToString(E.WorldTick),E.PrimaryEntity.ToString(),E.PayloadJson,LexToString(E.bChronicleEligible)}) Part(Stamp,S);
    Part(Stamp,LexToString(E.RelatedEntities.Num())); for (const auto& Id : E.RelatedEntities) Part(Stamp,Id.ToString());
}
bool FindNarrativeEventAsOf(IOGWorldStore& Store, const FOGNarrativeEventRule& Rule, const FOGEntityId& Ruler,
    const FOGEntityId& Subject, int64 Tick, FOGWorldEvent& Out, FString& Error)
{
    Out = FOGWorldEvent();
    const FOGEntityId EventSubject = Rule.bSubjectIsRuler ? Ruler : Subject;
    if (Rule.EventType.IsNone() || !EventSubject.IsValid()) return true;

    FOGWorldEventCursor Cursor;
    while (true)
    {
        TArray<FOGWorldEvent> Events;
        FOGWorldEventCursor Next;
        if (!Store.ListWorldEventsPage(EventSubject,Rule.EventType,false,128,Cursor,Events,Next,Error)) return false;
        for (const FOGWorldEvent& Event : Events)
        {
            if (!Event.EventId.IsValid() || Event.WorldTick < 0 ||
                Event.EventType != Rule.EventType || !AppliesTo(Event,EventSubject))
                return Fail(Error,TEXT("event condition"),TEXT("invalid canonical narrative event evidence"));
            if (Event.WorldTick > Tick || !EventRoleMatches(Event,Rule,EventSubject) || !EventPayloadMatches(Event,Rule)) continue;
            Out = Event;
            return true;
        }
        if (!Next.EventId.IsValid()) return true;
        if (Cursor.EventId.IsValid() && (Next.WorldTick > Cursor.WorldTick ||
            (Next.WorldTick == Cursor.WorldTick && Next.EventId.ToString() >= Cursor.EventId.ToString())))
            return Fail(Error,TEXT("event condition"),TEXT("narrative event history did not advance"));
        Cursor=Next;
    }
}

bool AcceptanceBaseline(IOGWorldStore& Store, const FOGNarrativeQuestDefinition& Q, const FOGNarrativeContext& C,
    int64 Tick, FOGNarrativeQuestState& State, FString& Stamp, FString& Error)
{
    for (const auto& O : Q.Objectives)
    {
        auto& Baseline = State.AcceptanceBaseline.FindOrAdd(O.ObjectiveId);
        Part(Stamp,O.ObjectiveId.Value);
        if (O.bAllowHistoricalEvents) { Part(Stamp,TEXT("historical")); continue; }
        const auto Subject = O.Event.bSubjectIsRuler ? C.RulerId : C.SubjectId;
        if (!Subject.IsValid()) return Fail(Error,TEXT("acceptance"),TEXT("objective subject must be bound before accepting"));
        FOGWorldEventCursor Cursor;
        bool ReachedPast=false;
        while (!ReachedPast)
        {
            TArray<FOGWorldEvent> Events;
            FOGWorldEventCursor Next;
            if (!Store.ListWorldEventsPage(Subject,O.Event.EventType,false,128,Cursor,Events,Next,Error)) return false;
            for (const auto& E:Events)
            {
                if (E.EventType!=O.Event.EventType || !AppliesTo(E,Subject))
                    return Fail(Error,TEXT("acceptance"),TEXT("store returned an objective event outside its exact scope"));
                if (E.WorldTick<Tick) { ReachedPast=true; break; }
                if (!EventRoleMatches(E,O.Event,Subject) || !EventPayloadMatches(E,O.Event)) continue;
                if (E.WorldTick>Tick)
                    return Fail(Error,TEXT("acceptance"),TEXT("cannot accept before latest canonical objective history"));
                if (Baseline.Num()==1000)
                    return Fail(Error,TEXT("acceptance"),TEXT("same-tick matching baseline exceeds retained state contract"));
                Baseline.Add(E.EventId);
            }
            if (!Next.EventId.IsValid()) break;
            if (Cursor.EventId.IsValid() && (Next.WorldTick>Cursor.WorldTick ||
                (Next.WorldTick==Cursor.WorldTick && Next.EventId.ToString()>=Cursor.EventId.ToString())))
                return Fail(Error,TEXT("acceptance"),TEXT("canonical objective evidence did not advance"));
            Cursor=Next;
        }
        TArray<FString> Ids; for (const auto& Id : Baseline) Ids.Add(Id.ToString()); Ids.Sort();
        Part(Stamp,LexToString(Ids.Num())); for (const auto& Id : Ids) Part(Stamp,Id);
    }
    return true;
}
bool FindQuestCompletionReceipt(IOGWorldStore& Store,const FOGEntityId& Ruler,const FOGContentId& Quest,
    int64 CompletionTick,int64 AsOf,FOGWorldEvent& Out,FString& Error)
{
    Out=FOGWorldEvent();
    if (CompletionTick<0 || CompletionTick>AsOf) return true;
    FOGWorldEventCursor Cursor;
    while (true)
    {
        TArray<FOGWorldEvent> Events;
        FOGWorldEventCursor Next;
        if (!Store.ListWorldEventsPage(Ruler,NarrativeReceiptType,true,64,Cursor,Events,Next,Error)) return false;
        for (const auto& Event:Events)
        {
            if (Event.WorldTick<CompletionTick) return true;
            if (Event.WorldTick!=CompletionTick || !Event.EventId.IsValid() ||
                Event.EventType!=NarrativeReceiptType || Event.PrimaryEntity!=Ruler) continue;
            FObject Receipt;
            FString Schema,Content,Kind,Command,Token;
            if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Event.PayloadJson),Receipt) || !Receipt ||
                !Receipt->TryGetStringField(TEXT("schema"),Schema) || !IsNarrativeReceiptSchema(Schema) ||
                !Receipt->TryGetStringField(TEXT("content_id"),Content) || Content!=Quest.ToString() ||
                !Receipt->TryGetStringField(TEXT("kind"),Kind) ||
                Kind!=LexToString(static_cast<int32>(EOGNarrativeCommand::CompleteQuest)) ||
                !Receipt->TryGetStringField(TEXT("command_hash"),Command) || Command.IsEmpty() ||
                !Receipt->TryGetStringField(TEXT("confirmation_token"),Token) || Token.IsEmpty()) continue;
            Out=Event;
            return true;
        }
        if (!Next.EventId.IsValid()) return true;
        if (Cursor.EventId.IsValid() && (Next.WorldTick>Cursor.WorldTick ||
            (Next.WorldTick==Cursor.WorldTick && Next.EventId.ToString()>=Cursor.EventId.ToString())))
            return Fail(Error,TEXT("quest condition"),TEXT("canonical completion history did not advance"));
        Cursor=Next;
    }
}
bool VerifyLanguageTeachingEvidence(IOGWorldStore& Store, const FOGEntityLanguageRecord& Language,
    bool& Verified, FOGWorldEvent& Event, FString& Error)
{
    Verified=false; Event=FOGWorldEvent();
    FObject State; FString Invalid, Source;
    if (!ReadObject(Language.StateJson,State,Invalid)) return true;
    // Typed observations from other owners need no narrative receipt.
    if (!State->HasField(TEXT("language_teaching_event_id"))) { Verified=true; return true; }
    FGuid Guid;
    if (!String(State,TEXT("language_teaching_event_id"),Source,TEXT("language"),Invalid) ||
        !FGuid::Parse(Source,Guid) || !Guid.IsValid() || !Language.bHasObservedWorldTick ||
        Language.ObservedWorldTick<0) return true;
    const FOGEntityId ReceiptId(Guid);
    bool Found=false;
    if (!Store.TryReadWorldEvent(ReceiptId,Found,Event,Error)) return false;
    if (!Found || Event.EventId!=ReceiptId || Event.EventType!=NarrativeReceiptType ||
        Event.WorldTick!=Language.ObservedWorldTick || !Event.PrimaryEntity.IsValid() ||
        (Event.PrimaryEntity!=Language.EntityId && !Event.RelatedEntities.Contains(Language.EntityId))) return true;
    FObject Receipt; FString Schema, Kind;
    const FArray* Lessons=nullptr;
    if (!ReadObject(Event.PayloadJson,Receipt,Invalid) ||
        !String(Receipt,TEXT("schema"),Schema,TEXT("lesson"),Invalid) || Schema!=NarrativeCommandReceiptSchema ||
        !String(Receipt,TEXT("kind"),Kind,TEXT("lesson"),Invalid) ||
        (Kind!=LexToString(static_cast<int32>(EOGNarrativeCommand::ChooseDialogue)) &&
         Kind!=LexToString(static_cast<int32>(EOGNarrativeCommand::AcceptQuest)) &&
         Kind!=LexToString(static_cast<int32>(EOGNarrativeCommand::CompleteQuest))) ||
        !Array(Receipt,TEXT("language_teaching"),Lessons,TEXT("lesson"),Invalid,true)) return true;
    int32 MatchingLessons=0;
    for (const auto& Value:*Lessons)
    {
        FObject Lesson; FString Learner; FOGContentId Id;
        if (!Object(Value,Lesson,TEXT("lesson"),Invalid) ||
            !String(Lesson,TEXT("learner_id"),Learner,TEXT("lesson"),Invalid) ||
            !OGNarrative::Id(Lesson,TEXT("language_id"),Id,TEXT("lesson"),Invalid)) return true;
        if (Learner!=Language.EntityId.ToString() || Id!=Language.LanguageId) continue;
        int32 Spoken=0, Written=0;
        if (!Integer(Lesson,TEXT("spoken_proficiency_bps"),Spoken,TEXT("lesson"),Invalid,0,10000,true) ||
            !Integer(Lesson,TEXT("written_proficiency_bps"),Written,TEXT("lesson"),Invalid,0,10000,true)) return true;
        if (!(Spoken==Language.SpokenProficiencyBps && Written==Language.WrittenProficiencyBps)) return true;
        ++MatchingLessons;
    }
    Verified=MatchingLessons==1;
    return true;
}

bool Conditions(IOGWorldStore& Store, const FOGNarrativeConditions& C, const FOGNarrativeContext& Context,
    const FLocks& Locks, int64 Tick, FString& Stamp, TArray<FString>& Missing, FString& Error,const FObject& Facts={})
{
    bool Canonical=true;
    if (!NarrativePredicate(Store,C.PredicateJson,Context,Tick,Facts,Canonical,Stamp,Error)) return false;
    if (!Canonical) Missing.Add(TEXT("The authored canonical circumstances are not satisfied."));
    if (!ReviewSubjectFacts(Store,Context,C.RequiredSubjectFacts,Tick,Stamp,&Missing,Error)) return false;
    if (!C.RequiredLanguages.IsEmpty())
    {
        const auto Interactor=Context.InteractorEntityId.IsValid()?Context.InteractorEntityId:Context.RulerId;
        TArray<FOGEntityLanguageRecord> Languages;
        if (!Store.ListEntityLanguages(Interactor,Languages,Error)) return false;
        for (const auto& Need:C.RequiredLanguages)
        {
            const auto* Proof=Languages.FindByPredicate([&](const auto& Language)
            { return Language.EntityId==Interactor && Language.LanguageId==Need.LanguageId; });
            bool Known=Proof && Proof->bHasObservedWorldTick &&
                Proof->ObservedWorldTick>=0 && Proof->ObservedWorldTick<=Tick;
            FOGWorldEvent Lesson;
            if (Known && !VerifyLanguageTeachingEvidence(Store,*Proof,Known,Lesson,Error)) return false;
            const int32 Proficiency=Known ? (Need.bWritten ? Proof->WrittenProficiencyBps : Proof->SpokenProficiencyBps) : 0;
            Part(Stamp,Interactor.ToString()); Part(Stamp,Need.LanguageId.ToString());
            Part(Stamp,LexToString(Known));
            if (Known)
            {
                Part(Stamp,LexToString(Proficiency));
                Part(Stamp,LexToString(Proof->ObservedWorldTick));
                if (Lesson.EventId.IsValid()) StampEvent(Stamp,Lesson);
            }
            if (!Known || Proficiency<Need.MinimumProficiencyBps)
                Missing.AddUnique(TEXT("The current character cannot establish the required language understanding."));
        }
    }
    for (const auto& Id : C.CompletedQuests)
    {
        FOGNarrativeQuestState State; FOGProjectRecord P; FString Hash;
        if (!LoadQuest(Store,Context.RulerId,Id,State,P,Hash,Error)) return false;
        StampProject(Stamp,State.bExists,P);
        FOGWorldEvent Completion;
        if (State.bExists && State.bCompleted &&
            !FindQuestCompletionReceipt(Store,Context.RulerId,Id,State.UpdatedWorldTick,Tick,Completion,Error)) return false;
        if (!Completion.EventId.IsValid()) Missing.Add(TEXT("A required quest has not been completed."));
        else StampEvent(Stamp,Completion);
    }
    for (const FOGContentId& Id : C.RequiredDiscoveries)
    {
        bool bFound = false;
        FOGKnowledgeFactRecord Fact;
        if (!ReadDiscoveryFact(Store,Context.RulerId,Id,bFound,Fact,Error)) return false;
        Part(Stamp,LexToString(bFound));
        if (bFound)
        {
            Part(Stamp,Fact.SourceEventId.ToString());
            Part(Stamp,LexToString(Fact.UpdatedWorldTick));
            Part(Stamp,Fact.BeliefState.ToString());
        }
        if (!bFound || !Fact.SourceEventId.IsValid() || Fact.LearnedWorldTick > Tick || Fact.UpdatedWorldTick > Tick)
            Missing.Add(TEXT("A required discovery has not been learned."));
    }
    if (!C.InteractorStateEquals.IsEmpty())
    {
        const FOGEntityId Interactor = Context.InteractorEntityId.IsValid()
            ? Context.InteractorEntityId : Context.RulerId;
        FName Kind;
        FString Json;
        if (!Entity(Store,Interactor,TEXT("Interactor"),Kind,Json,Stamp,Missing,Error)) return false;
        if (!Json.IsEmpty())
        {
            FObject State;
            if (!ReadObject(Json,State,Error)) return false;
            for (const auto& Predicate : C.InteractorStateEquals)
            {
                FString Actual;
                const auto* Value = State->Values.Find(Predicate.Key);
                if (!Value || !Value->IsValid() || (*Value)->Type != EJson::String ||
                    !(*Value)->TryGetString(Actual) || !Actual.Equals(Predicate.Value,ESearchCase::CaseSensitive))
                {
                    Missing.Add(TEXT("The current character does not meet this authored requirement."));
                    break;
                }
            }
        }
    }
    for (const auto& Need : C.RequiredBranches)
    {
        const auto* Value = Locks.Find(Need.BranchId);
        FOGWorldEvent Witness;
        if (Value && *Value == Need.ValueId &&
            !FindNarrativeBranchWitness(Store,Context.RulerId,Need,Tick,Witness,Error)) return false;
        if (!Witness.EventId.IsValid()) Missing.Add(TEXT("This authored branch requirement has not been met."));
        else StampEvent(Stamp,Witness);
    }
    for (int32 Index = 0; Index < 2; ++Index)
        for (const auto& Rule : Index == 0 ? C.RequiredEvents : C.ExcludedEvents)
        {
            const auto Subject = Rule.bSubjectIsRuler ? Context.RulerId : Context.SubjectId;
            if (!Subject.IsValid()) { Missing.Add(TEXT("Event condition requires its bound canonical subject.")); continue; }
            FOGWorldEvent Witness;
            if (!FindNarrativeEventAsOf(Store,Rule,Context.RulerId,Context.SubjectId,Tick,Witness,Error)) return false;
            Part(Stamp,LexToString(Witness.EventId.IsValid() ? 1 : 0));
            if (Witness.EventId.IsValid()) StampEvent(Stamp,Witness);
            if (Index == 0 ? !Witness.EventId.IsValid() : Witness.EventId.IsValid())
                Missing.Add(Index == 0 ? TEXT("A required canonical event has not occurred.") : TEXT("A canonical event excludes this authored branch."));
        }
    return true;
}
bool ReviewLanguageTeaching(IOGWorldStore& Store,const FOGNarrativeContext& Context,
    const FOGNarrativeEffects& Effects,int64 Tick,FString& Stamp,
    TArray<FOGEntityLanguageRecord>& Out,FString& Error)
{
    if (Effects.LanguageTeaching.IsEmpty()) return true;
    const auto Learner=Context.InteractorEntityId.IsValid()?Context.InteractorEntityId:Context.RulerId;
    TArray<FOGEntityLanguageRecord> Languages;
    if (!Store.ListEntityLanguages(Learner,Languages,Error)) return false;
    for (const auto& Rule:Effects.LanguageTeaching)
    {
        const auto* Prior=Languages.FindByPredicate([&](const auto& Row)
        {return Row.EntityId==Learner && Row.LanguageId==Rule.LanguageId;});
        const int32 BeforeSpoken=Prior?Prior->SpokenProficiencyBps:0;
        const int32 BeforeWritten=Prior?Prior->WrittenProficiencyBps:0;
        if (Prior && Prior->bHasObservedWorldTick && Prior->ObservedWorldTick>Tick)
            return Fail(Error,TEXT("language teaching"),TEXT("lesson cannot precede retained language history"));
        if (Prior)
        {
            FOGWorldEvent Lesson; bool Verified=false;
            if (!VerifyLanguageTeachingEvidence(Store,*Prior,Verified,Lesson,Error)) return false;
            if (!Verified) return Fail(Error,TEXT("language teaching"),TEXT("retained lesson has no matching causal outcome"));
            if (Lesson.EventId.IsValid()) StampEvent(Stamp,Lesson);
        }
        for (const auto& Value:{Learner.ToString(),Rule.LanguageId.ToString(),LexToString(BeforeSpoken),
            LexToString(BeforeWritten),Prior?Prior->StateJson:FString()})
            Part(Stamp,Value);
        const int32 Spoken=FMath::Max(BeforeSpoken,Rule.AuthoredSpokenBps);
        const int32 Written=FMath::Max(BeforeWritten,Rule.AuthoredWrittenBps);
        if (Spoken==BeforeSpoken && Written==BeforeWritten) continue;
        FOGEntityLanguageRecord Teaching=Prior?*Prior:FOGEntityLanguageRecord();
        Teaching.EntityId=Learner; Teaching.LanguageId=Rule.LanguageId;
        Teaching.SpokenProficiencyBps=Spoken; Teaching.WrittenProficiencyBps=Written;
        Teaching.bHasObservedWorldTick=true; Teaching.ObservedWorldTick=Tick;
        Out.Add(MoveTemp(Teaching));
    }
    return true;
}

bool Resources(IOGWorldStore& Store, const FOGEntityId& Ruler, const FOGNarrativeEffects& E,
    const FLocks& Locks, int64 Tick, FString& Stamp, FOGNarrativePreview& Out, FString& Error)
{
    TMap<FOGContentId,FOGNarrativeResourcePreview> Rows;
    for (int32 Index = 0; Index < 2; ++Index)
        for (const auto& R : Index == 0 ? E.Costs : E.Rewards)
        {
            auto& Row = Rows.FindOrAdd(R.ResourceId); Row.ResourceId = R.ResourceId; Row.DisplayName = R.DisplayName;
            (Index == 0 ? Row.Cost : Row.Reward) = R.Amount;
        }
    TArray<FOGContentId> Keys; Rows.GetKeys(Keys); Keys.Sort([](const auto& A,const auto& B){return A.Value < B.Value;});
    for (const auto& Key : Keys)
    {
        auto Row = Rows.FindRef(Key); bool Found = false;
        if (!Store.TryReadResourceBalance(Ruler,Key,Found,Row.BalanceBefore,Error,Tick)) return false;
        if (!Found) Row.BalanceBefore = 0;
        for (const auto& S : {Key.Value,LexToString(Found),LexToString(Row.BalanceBefore)}) Part(Stamp,S);
        if (Row.BalanceBefore < 0) return Fail(Error,TEXT("resources"),TEXT("canonical balance cannot be negative"));
        if (Row.BalanceBefore < Row.Cost) Out.MissingRequirements.Add(TEXT("Insufficient ") + Row.DisplayName + TEXT("."));
        else if (Row.Reward > MAX_int64 - (Row.BalanceBefore - Row.Cost)) Out.MissingRequirements.Add(TEXT("Reward exceeds the canonical resource capacity for ") + Row.DisplayName + TEXT("."));
        else Row.BalanceAfter = Row.BalanceBefore - Row.Cost + Row.Reward;
        Out.Resources.Add(MoveTemp(Row));
    }
    for (const auto& B : E.BranchLocks)
        if (const auto* Existing = Locks.Find(B.BranchId))
            if (*Existing != B.ValueId) Out.MissingRequirements.Add(TEXT("A previous canonical choice locks the alternative branch."));
    return true;
}

bool Save(IOGWorldStore& Store, const FOGNarrativeContext& C, const TCHAR* Kind, const FOGContentId& Id,
    const FOGEntityId& BoundSubject, const FObject& Root, int64 Tick, bool Completed, int32 Progress, FString& Error)
{
    bool Found = false; FOGProjectRecord P; FObject Old;
    if (!Load(Store,C.RulerId,Kind,Id,BoundSubject,Found,P,Old,Error)) return false;
    if (Found && Tick < P.ResolveWorldTick) return Fail(Error,TEXT("narrative"),TEXT("cannot overwrite later canonical history"));
    if (!Found)
    {
        P.ProjectId = ProjectId(C.RulerId,Kind,Id,BoundSubject); P.OwnerEntityId = C.RulerId;
        P.LocationId = C.LocationId; P.ProjectTypeId = ProjectType(Kind); P.StartWorldTick = Tick;
    }
    P.ResolveWorldTick = Tick; P.Status = Completed ? EOGProjectStatus::Completed : EOGProjectStatus::Active;
    P.ProgressBps = Progress; P.PayloadJson = Write(Root);
    return Store.UpsertProject(P,P.StartWorldTick,Error);
}
FObject Base(const FOGContentId& Id, const FOGEntityId& Subject, const FString& Hash, bool Completed)
{
    auto Root = MakeShared<FJsonObject>(); Root->SetStringField(TEXT("schema"),StateSchema);
    Root->SetStringField(TEXT("content_id"),Id.Value); Root->SetStringField(TEXT("subject_id"),Subject.IsValid() ? Subject.ToString() : TEXT(""));
    Root->SetStringField(TEXT("definition_hash"),Hash); Root->SetBoolField(TEXT("completed"),Completed); return Root;
}
struct FTransaction
{
    IOGWorldStore& Store; FString& Error; bool Active = false;
    FTransaction(IOGWorldStore& S,FString& E) : Store(S),Error(E) {}
    ~FTransaction() { if (Active) { FString E; if (!Store.RollbackTransaction(E)) Error += TEXT(" Rollback failed: ") + E; } }
    bool Begin() { Active = Store.BeginTransaction(Error); return Active; }
    bool Commit() { if (!Store.CommitTransaction(Error)) return false; Active = false; return true; }
};
}

bool FOGNarrativeService::ReadQuest(const FOGEntityId& RulerId, const FOGContentId& QuestId,
    FOGNarrativeQuestState& Out, FString& Error) const
{
    Error.Reset(); FOGProjectRecord P; FString Hash; return LoadQuest(Store,RulerId,QuestId,Out,P,Hash,Error);
}
bool FOGNarrativeService::ReadQuestGuidance(const FOGNarrativeQuestDefinition& Quest,const FOGEntityId& Ruler,
    int64 Tick,FString& Text,FOGEntityId& ExactLocation,FString& Error) const
{
    Text.Reset(); ExactLocation=FOGEntityId();
    if (!Ruler.IsValid() || Tick<0) return Fail(Error,TEXT("quest guidance"),TEXT("a current World and Ruler are required"));
    if (!Quest.Guidance.ExactLocationId.IsValid()) return true;
    FOGNarrativeQuestState State;
    FOGProjectRecord Project;
    FString AcceptedDefinition;
    if (!LoadQuest(Store,Ruler,Quest.QuestId,State,Project,AcceptedDefinition,Error)) return false;
    if (!State.bExists || State.bFailed || State.bResolvedByWorld || State.bCompleted || State.UpdatedWorldTick>Tick ||
        AcceptedDefinition!=DefinitionHash(Quest))
        return true;
    Text=Quest.Guidance.Clue;
    bool Known=false;
    EOGLocationKnowledgeLevel Level=EOGLocationKnowledgeLevel::Unknown;
    if (!FOGSharedWorldStateService(Store).TryReadLocationKnowledge(Ruler,Quest.Guidance.ExactLocationId,Known,Level,Error,Tick))
        return false;
    if (!Known || Level<EOGLocationKnowledgeLevel::Located) return true;
    bool Found=false;
    FOGLocationRecord Location;
    if (!Store.TryReadLocation(Quest.Guidance.ExactLocationId,Found,Location,Error)) return false;
    if (!Found || Location.LocationId!=Quest.Guidance.ExactLocationId ||
        Location.CreatedWorldTick<0 || Location.CreatedWorldTick>Tick || Location.LatestGeometryWorldTick>Tick)
        return true;
    ExactLocation=Location.LocationId;
    Text=Quest.Guidance.ExactLocationLabel;
    return true;
}

bool FOGNarrativeService::ReadTrackedQuestId(const FOGEntityId& Ruler, FOGContentId& Out, FString& Error,
    int64 AsOfWorldTick) const
{
    Out = FOGContentId();
    Error.Reset();
    if (!Store.IsOpen() || !Ruler.IsValid())
        return Fail(Error, TEXT("quest tracking"), TEXT("an open world and canonical Ruler are required"));

    bool bFound = false;
    FName Kind;
    FString Json;
    int64 Revision = 0;
    if (!Store.TryReadEntity(QuestTrackingId(Ruler), bFound, Kind, Json, Revision, Error))
        return false;
    if (!bFound) return true;

    FObject Payload;
    FString Schema, Owner, Quest;
    if (Kind != QuestTrackingKind || !ReadObject(Json, Payload, Error) ||
        !String(Payload, TEXT("schema"), Schema, TEXT("quest tracking"), Error) || Schema != QuestTrackingSchema ||
        !String(Payload, TEXT("ruler_id"), Owner, TEXT("quest tracking"), Error) || Owner != Ruler.ToString() ||
        !String(Payload, TEXT("quest_id"), Quest, TEXT("quest tracking"), Error, true, true))
        return Fail(Error, TEXT("quest tracking"), TEXT("saved tracking record has an invalid kind, owner or payload"));

    // Entity revision is a mutation count, not the World tick. Legacy
    // preferences carry no as-of evidence and keep their original behavior.
    if (Payload->HasField(TEXT("updated_world_tick")))
    {
        FString TickText;
        int64 LastTick = -1;
        if (!Payload->TryGetStringField(TEXT("updated_world_tick"), TickText) ||
            !LexTryParseString(LastTick, *TickText) || LastTick < 0 ||
            TickText != LexToString(LastTick) || LastTick > AsOfWorldTick)
            return Fail(Error, TEXT("quest tracking"), TEXT("saved tracking preference is invalid or newer than this World tick"));
    }

    if (!Quest.IsEmpty())
    {
        FOGContentId Id(Quest);
        if (!Id.IsValid()) return Fail(Error, TEXT("quest tracking"), TEXT("saved quest ID is invalid"));
        Out = MoveTemp(Id);
    }
    return true;
}

bool FOGNarrativeService::SetTrackedQuest(const FOGNarrativeCatalog& Catalog, const FOGEntityId& Ruler,
    const FOGContentId& QuestId, bool bTrack, int64 Tick, FString& Error)
{
    Error.Reset();
    if (!IsInGameThread() || !Store.IsOpen() || !Ruler.IsValid() || !QuestId.IsValid() || Tick < 0)
        return Fail(Error, TEXT("quest tracking"), TEXT("a canonical Ruler, quest and world tick are required"));

    FTransaction Transaction(Store, Error);
    if (!Transaction.Begin()) return false;
    FOGNarrativeContext Context;
    Context.RulerId = Ruler;
    FString Stamp;
    TArray<FString> Missing;
    if (!ContextCheck(Store, Context, false, Tick, Stamp, Missing, Error)) return false;
    if (!Missing.IsEmpty())
        return Fail(Error, TEXT("quest tracking"), Missing[0]);

    FOGContentId Current;
    if (!ReadTrackedQuestId(Ruler, Current, Error, Tick)) return false;
    if (bTrack)
    {
        const auto* Definition = Catalog.Quests.FindByPredicate(
            [&](const FOGNarrativeQuestDefinition& Quest) { return Quest.QuestId == QuestId; });
        if (!Definition)
            return Fail(Error, TEXT("quest tracking"), TEXT("this quest is no longer installed"));

        FOGNarrativeQuestState State;
        FOGProjectRecord Project;
        FString Hash;
        if (!LoadQuest(Store, Ruler, QuestId, State, Project, Hash, Error)) return false;
        if (!State.bExists || State.bCompleted || State.bFailed || State.bResolvedByWorld || Hash != DefinitionHash(*Definition))
            return Fail(Error, TEXT("quest tracking"), TEXT("only an active accepted quest with its installed definition can be tracked"));

        if (Tick < State.UpdatedWorldTick)
            return Fail(Error, TEXT("quest tracking"), TEXT("tracking cannot precede saved quest history"));
        bool bExpired = false;
        if (!ReadQuestExpiration(*Definition, Ruler, State.SubjectId, Tick, bExpired, Error)) return false;
        if (bExpired)
            return Fail(Error, TEXT("quest tracking"), TEXT("this quest has closed"));
        if (Current == QuestId) return Transaction.Commit();
    }
    else if (Current != QuestId)
    {
        return Fail(Error, TEXT("quest tracking"), TEXT("the tracked quest changed"));
    }

    auto Payload = MakeShared<FJsonObject>();
    Payload->SetStringField(TEXT("schema"), QuestTrackingSchema);
    Payload->SetStringField(TEXT("ruler_id"), Ruler.ToString());
    Payload->SetStringField(TEXT("quest_id"), bTrack ? QuestId.ToString() : FString());
    Payload->SetStringField(TEXT("updated_world_tick"), LexToString(Tick));
    return Store.UpsertEntity(QuestTrackingId(Ruler), QuestTrackingKind, Tick, Write(Payload), Error) &&
        Transaction.Commit();
}

bool FOGNarrativeService::RememberReviewedQuestOffer(const FOGNarrativeCatalog& Catalog,
    const FOGNarrativeCommand& Command, const FString& Token, int64 Tick, FString& Error)
{
    Error.Reset();
    const auto* Quest = Catalog.Quests.FindByPredicate(
        [&](const FOGNarrativeQuestDefinition& Definition) { return Definition.QuestId == Command.ContentId; });
    if (Command.Kind != EOGNarrativeCommand::AcceptQuest || !Quest || Token.IsEmpty())
        return Fail(Error, TEXT("quest opportunity"), TEXT("a reviewed quest offer is required"));
    // Reviewing a real offer remains part of the player's history even
    // without an expiry rule. Merely opening the journal does not enroll it.
    const auto& Context = Command.Context;
    FTransaction Transaction(Store, Error);
    if (!Transaction.Begin()) return false;
    FOGNarrativePreview Fresh;
    if (!Preview(Catalog, Command, Tick, Fresh, Error)) return false;
    if (!Fresh.bCanApply || Fresh.ConfirmationToken != Token)
        return Fail(Error, TEXT("quest opportunity"), TEXT("the reviewed offer is no longer available"));

    bool bFound = false;
    FOGProjectRecord Existing;
    FObject Old;
    if (!Load(Store, Context.RulerId, TEXT("quest_opportunity"), Quest->QuestId, FOGEntityId(),
            bFound, Existing, Old, Error)) return false;
    const FString Hash = DefinitionHash(*Quest);
    if (bFound)
    {
        FOGEntityId Subject;
        FString SavedHash;
        if (!SavedIdentity(Old, Quest->QuestId, Subject, SavedHash, Error)) return false;
        if (SavedHash != Hash)
            return Fail(Error, TEXT("quest opportunity"), TEXT("the reviewed offer requires a definition migration"));
        // Keep the first observed opportunity. It remains tied to the exact
        // subject the player met even when the same definition appears elsewhere.
        return VerifyQuestOpportunityEvidence(Store,Context.RulerId,Quest->QuestId,Subject,Existing,Old,Hash,Error) &&
            Transaction.Commit();
    }

    auto Payload = Base(Quest->QuestId, Fresh.Quest.SubjectId, Hash, false);
    Payload->SetStringField(TEXT("display_name"), Quest->DisplayName);
    FOGWorldEvent Observation;
    Observation.EventId=FOGEntityId::NewId();
    Observation.EventType=TEXT("narrative.quest_opportunity_observed");
    Observation.PrimaryEntity=Context.RulerId;
    Observation.WorldTick=Tick;
    if (Fresh.Quest.SubjectId.IsValid()) Observation.RelatedEntities.Add(Fresh.Quest.SubjectId);
    auto Evidence=MakeShared<FJsonObject>();
    Evidence->SetStringField(TEXT("quest_id"),Quest->QuestId.ToString());
    Evidence->SetStringField(TEXT("subject_id"),Fresh.Quest.SubjectId.IsValid()?Fresh.Quest.SubjectId.ToString():FString());
    Evidence->SetStringField(TEXT("definition_hash"),Hash);
    Evidence->SetStringField(TEXT("confirmation_token"),Token);
    Observation.PayloadJson=Write(Evidence);
    Payload->SetStringField(TEXT("observation_event_id"),Observation.EventId.ToString());
    return Store.AppendWorldEvent(Observation,Error) &&
        Save(Store, Context, TEXT("quest_opportunity"), Quest->QuestId, FOGEntityId(),
            Payload, Tick, false, 0, Error) && Transaction.Commit();
}

namespace
{
bool FindFirstQuestClosure(IOGWorldStore& Store, const FOGNarrativeEventRule& Rule,
    const FOGEntityId& Ruler, const FOGEntityId& Subject, int64 Since, int64 Tick,
    FOGWorldEvent& Out, FString& Error)
{
    const FOGEntityId EventSubject = Rule.bSubjectIsRuler ? Ruler : Subject;
    if (!EventSubject.IsValid() || Rule.EventType.IsNone()) return true;
    FOGWorldEventCursor Before;
    do
    {
        TArray<FOGWorldEvent> Events;
        FOGWorldEventCursor Next;
        if (!Store.ListWorldEventsPage(EventSubject, Rule.EventType, false, 128, Before, Events, Next, Error))
            return false;
        for (const FOGWorldEvent& Event : Events)
        {
            if (Event.WorldTick < Since) return true;
            if (Event.WorldTick <= Tick && Event.EventId.IsValid() && Event.EventType == Rule.EventType &&
                EventRoleMatches(Event,Rule,EventSubject) && EventPayloadMatches(Event,Rule))
                Out = Event;
        }
        Before = Next;
    } while (Before.EventId.IsValid());
    return true;
}
}

bool FOGNarrativeService::ReconcileQuestLifecycle(const FOGNarrativeQuestDefinition& Quest,
    const FOGEntityId& Ruler, int64 Tick, FOGNarrativeQuestState& Out, bool& bMissed, FString& Error,
    FOGCanonicalClockRuntime* Clock,bool bProjectionOnly)
{
    Error.Reset();
    bMissed = false;
    if (Tick < 0) return Fail(Error, TEXT("quest lifecycle"), TEXT("canonical world time is unavailable"));

    FOGProjectRecord Project;
    FString Hash;
    if (!LoadQuest(Store, Ruler, Quest.QuestId, Out, Project, Hash, Error)) return false;
    if ((Out.bFailed || Out.bResolvedByWorld) && !Out.OutcomeId.IsValid() && !Out.bAbandoned && Hash==DefinitionHash(Quest))
    {
        if (Out.bResolvedByWorld!=Quest.bWorldResolvesOnExpiration)
            return Fail(Error,TEXT("quest lifecycle"),TEXT("saved outcome does not match the installed closure rule"));
        FObject Saved;
        int64 CauseTick=-1;
        const TCHAR* Kind=Out.bResolvedByWorld ? TEXT("quest_resolved_by_world") : TEXT("quest_failed");
        if (!ReadObject(Project.PayloadJson,Saved,Error) ||
            !VerifySavedQuestClosure(Store,Ruler,Quest.QuestId,Out.SubjectId,Project,Saved,
                Kind,CauseTick,Error,&Quest.ExpirationEvent))
            return false;
    }
    if (Out.bCompleted || Out.bFailed || Out.bResolvedByWorld ||
        (Quest.ExpirationEvent.EventType.IsNone() && (!bProjectionOnly || Out.bExists))) return true;

    const bool bAccepted = Out.bExists;
    FOGEntityId Subject = Out.SubjectId;
    FObject Payload;
    if (bAccepted)
    {
        if (!ReadObject(Project.PayloadJson, Payload, Error)) return false;
    }
    else
    {
        bool bFound = false;
        if (!Load(Store, Ruler, TEXT("quest_opportunity"), Quest.QuestId, FOGEntityId(),
                bFound, Project, Payload, Error)) return false;
        if (!bFound) return true;
        if (!SavedIdentity(Payload, Quest.QuestId, Subject, Hash, Error) ||
            !VerifyQuestOpportunityEvidence(Store,Ruler,Quest.QuestId,Subject,Project,Payload,Hash,Error)) return false;
        if (Project.StartWorldTick>Tick) return true;
        Out.bReviewedOffer=true; Out.RetainedDefinition=Hash;
        Payload->TryGetStringField(TEXT("display_name"),Out.RetainedTitle);
        if (Project.Status == EOGProjectStatus::Failed || Project.Status == EOGProjectStatus::Cancelled)
        {
            const bool Resolved=Project.Status==EOGProjectStatus::Cancelled;
            int64 CauseTick=-1;
            const auto* Rule=Hash==DefinitionHash(Quest) ? &Quest.ExpirationEvent : nullptr;
            if (Rule && Resolved!=Quest.bWorldResolvesOnExpiration)
                return Fail(Error,TEXT("quest lifecycle"),TEXT("saved opportunity outcome differs from the installed rule"));
            const TCHAR* Kind=Resolved ? TEXT("quest_opportunity_resolved_by_world") : TEXT("quest_missed");
            if (!VerifySavedQuestClosure(Store,Ruler,Quest.QuestId,Subject,Project,Payload,Kind,CauseTick,Error,Rule))
                return false;
            Out.bResolvedByWorld=Resolved && CauseTick<=Tick;
            bMissed=!Resolved && CauseTick<=Tick;
            return true;
        }
        if (Project.Status != EOGProjectStatus::Active)
            return Fail(Error, TEXT("quest opportunity"), TEXT("invalid saved opportunity status"));
    }

    // A changed definition cannot retroactively close an accepted or observed story.
    if (Hash != DefinitionHash(Quest)) return true;
    FOGWorldEvent Cause;
    if (!FindFirstQuestClosure(Store, Quest.ExpirationEvent, Ruler, Subject, Project.StartWorldTick, Tick,
            Cause, Error)) return false;
    if (!Cause.EventId.IsValid()) return true;
    if (bProjectionOnly || (Store.IsWriteTransactionActive() && (!Clock || !Clock->IsResolvingGameplayAction() || Clock->GetGameplayObservationTick()!=Tick)))
    {
        // Only the canonical lifecycle settles an observed closure. A menu
        // rebuild can explain a pending change but cannot publish a receipt.
        Out.bClosurePending=true;
        Out.bResolvedByWorld=Quest.bWorldResolvesOnExpiration;
        Out.bFailed=bAccepted && !Out.bResolvedByWorld;
        bMissed=!bAccepted && !Out.bResolvedByWorld;
        return true;
    }

    const FString PreviousPayload = Project.PayloadJson;
    FTransaction Transaction(Store, Error);
    if (!Transaction.Begin()) return false;
    bool bStillFound = false;
    FOGProjectRecord Current;
    if (!Store.TryReadProject(Project.ProjectId, bStillFound, Current, Error)) return false;
    if (!bStillFound || Current.Status != EOGProjectStatus::Active || Current.PayloadJson != PreviousPayload)
        return Fail(Error, TEXT("quest lifecycle"), TEXT("the saved quest changed during closure"));

    Payload->SetStringField(TEXT("closure_event_id"), Cause.EventId.ToString());
    Project.PayloadJson = Write(Payload);
    Project.Status = Quest.bWorldResolvesOnExpiration ? EOGProjectStatus::Cancelled : EOGProjectStatus::Failed;
    Project.ResolveWorldTick = FMath::Max(Project.ResolveWorldTick, Cause.WorldTick);

    const TCHAR* Kind = Quest.bWorldResolvesOnExpiration ?
        (bAccepted ? TEXT("quest_resolved_by_world") : TEXT("quest_opportunity_resolved_by_world")) :
        (bAccepted ? TEXT("quest_failed") : TEXT("quest_missed"));
    auto Receipt = MakeShared<FJsonObject>();
    Receipt->SetStringField(TEXT("schema"), NarrativeReceiptSchema);
    Receipt->SetStringField(TEXT("kind"), Kind);
    Receipt->SetStringField(TEXT("content_id"), Quest.QuestId.Value);
    FString DisplayName;
    if (!Payload->TryGetStringField(TEXT("display_name"), DisplayName) || DisplayName.IsEmpty())
        DisplayName = Quest.DisplayName;
    Receipt->SetStringField(TEXT("display_name"), DisplayName);
    Receipt->SetStringField(TEXT("cause_event_id"), Cause.EventId.ToString());
    FOGWorldEvent Event;
    Event.EventId = ProjectId(Ruler, Kind, Quest.QuestId, Cause.EventId);
    Event.EventType = NarrativeReceiptType;
    Event.PrimaryEntity = Ruler;
    if (Subject.IsValid()) Event.RelatedEntities.Add(Subject);
    Event.WorldTick = Cause.WorldTick;
    Event.PayloadJson = Write(Receipt);
    Event.bChronicleEligible = true;
    if (!Store.UpsertProject(Project, Project.StartWorldTick, Error) ||
        !Store.AppendWorldEvent(Event, Error) || !Transaction.Commit())
        return false;

    Out.bResolvedByWorld=Quest.bWorldResolvesOnExpiration;
    Out.bFailed=bAccepted && !Out.bResolvedByWorld;
    if (bAccepted) Out.UpdatedWorldTick = Project.ResolveWorldTick;
    bMissed=!bAccepted && !Out.bResolvedByWorld;
    return true;
}

bool FOGNarrativeService::ReadQuestExpiration(const FOGNarrativeQuestDefinition& Quest,
    const FOGEntityId& Ruler, const FOGEntityId& Subject, int64 Tick, bool& bExpired, FString& Error) const
{
    bExpired = false;
    FOGWorldEvent Event;
    if (!FindNarrativeEventAsOf(Store,Quest.ExpirationEvent,Ruler,Subject,Tick,Event,Error)) return false;
    bExpired = Event.EventId.IsValid();
    return true;
}

bool FOGNarrativeService::ReadDialogue(const FOGNarrativeContext& Context, const FOGContentId& DialogueId,
    FOGNarrativeDialogueState& Out, FString& Error) const
{
    Error.Reset(); FOGProjectRecord P; FString Hash; return LoadDialogue(Store,Context,DialogueId,Out,P,Hash,Error);
}

bool FOGNarrativeService::MatchesQuestObjectiveEvidence(const FOGWorldEvent& Event,const FOGNarrativeObjective& Objective,
    const FOGEntityId& Ruler,const FOGNarrativeQuestState& State,int64 AsOf)
{
    const FOGEntityId Subject=Objective.Event.bSubjectIsRuler ? Ruler : State.SubjectId;
    const auto* Baseline=State.AcceptanceBaseline.Find(Objective.ObjectiveId);
    return Event.EventId.IsValid() && Event.WorldTick>=0 && Event.WorldTick<=AsOf &&
        Event.EventType==Objective.Event.EventType && EventPayloadMatches(Event,Objective.Event) &&
        EventRoleMatches(Event,Objective.Event,Subject) &&
        (Objective.bAllowHistoricalEvents || Event.WorldTick>State.StartedWorldTick ||
            (Event.WorldTick==State.StartedWorldTick && Baseline && !Baseline->Contains(Event.EventId)));
}
namespace
{
// Shared by journal discovery, automatic review, and final confirmation.
// An event matching a subject/type is not necessarily eligible; it must
// satisfy this objective's predicates in the actual accepted quest state.
bool QualifyObjective(IOGWorldStore& Store,const FOGNarrativeQuestDefinition& Quest,
    const FOGNarrativeObjective& Objective,const FOGNarrativeContext& Context,
    const FOGNarrativeQuestState& State,const FOGWorldEvent& Event,int64 Tick,
    bool& bEligible,FString& Stamp,FString& Error)
{
    bEligible=false;
    const auto* Credits=State.CreditedEvents.Find(Objective.ObjectiveId);
    if (!Credits || Credits->Num()>=Objective.RequiredCount || Credits->Contains(Event.EventId) ||
        !ObjectivePrerequisites(Quest,Objective,State) ||
        !FOGNarrativeService::MatchesQuestObjectiveEvidence(Event,Objective,Context.RulerId,State,Tick)) return true;
    if (Objective.EligibilityJson.IsEmpty()) { bEligible=true; return true; }
    FObject Payload;
    if (!ReadObject(Event.PayloadJson,Payload,Error)) return false;
    auto Facts=QuestFacts(Quest,State,Tick);
    Facts->SetObjectField(TEXT("event"),Payload);
    return NarrativePredicate(Store,Objective.EligibilityJson,Context,Tick,Facts,bEligible,Stamp,Error);
}
}

bool FOGNarrativeService::CollectQuestEvidence(const FOGNarrativeQuestDefinition& Quest,
    const FOGNarrativeContext& Context,const FOGNarrativeQuestState& State,int64 Tick,bool bEarliestFirst,
    TArray<FOGEntityId>& Out,FString& Error) const
{
    Out.Reset();
    if (!State.bExists || State.bCompleted || State.bFailed || State.bResolvedByWorld ||
        State.bAbandoned || State.UpdatedWorldTick>Tick || Tick<0 || !Context.RulerId.IsValid() ||
        (State.SubjectId.IsValid() && State.SubjectId!=Context.SubjectId)) return true;
    // This is the existing command envelope, not a limit on history or
    // total credits. Retain only addresses, never all matching event bodies.
    constexpr int32 Batch=256;
    struct FCredit { FOGEntityId Id; int64 Tick=0; };
    TArray<TArray<FCredit>> PerObjective;
    for (const auto& Objective:Quest.Objectives)
    {
        const auto* Credits=State.CreditedEvents.Find(Objective.ObjectiveId);
        if (!Credits || Credits->Num()>=Objective.RequiredCount || !ObjectivePrerequisites(Quest,Objective,State)) continue;
        const auto Subject=Objective.Event.bSubjectIsRuler?Context.RulerId:State.SubjectId;
        if (!Subject.IsValid()) continue;
        const int32 Needed=FMath::Min(Batch,Objective.RequiredCount-Credits->Num());
        TArray<FCredit> Eligible; int32 Replace=0; FOGWorldEventCursor Cursor;
        for (;;)
        {
            TArray<FOGWorldEvent> Events; FOGWorldEventCursor Next;
            if (!Store.ListWorldEventsPage(Subject,Objective.Event.EventType,false,Batch,Cursor,Events,Next,Error)) return false;
            bool Finished=false;
            for (const auto& Event:Events)
            {
                if (!Objective.bAllowHistoricalEvents && Event.WorldTick<State.StartedWorldTick) { Finished=true; break; }
                bool Accepted=false; FString Uncommitted;
                if (!QualifyObjective(Store,Quest,Objective,Context,State,Event,Tick,Accepted,Uncommitted,Error)) return false;
                if (!Accepted) continue;
                if (Eligible.Num()<Needed) Eligible.Add({Event.EventId,Event.WorldTick});
                else
                {
                    Eligible[Replace]={Event.EventId,Event.WorldTick};
                    Replace=(Replace+1)%Needed;
                }
                if (!bEarliestFirst && Eligible.Num()==Needed) { Finished=true; break; }
            }
            if (Finished || !Next.EventId.IsValid()) break;
            if (Cursor.EventId.IsValid() && (Next.WorldTick>Cursor.WorldTick ||
                (Next.WorldTick==Cursor.WorldTick && Next.EventId.ToString()>=Cursor.EventId.ToString())))
            { Error=TEXT("Quest history lost its ordered continuation."); return false; }
            Cursor=Next;
        }
        if (!Eligible.IsEmpty()) PerObjective.Add(MoveTemp(Eligible));
    }
    if (bEarliestFirst)
    {
        TArray<FCredit> Ordered;
        for (const auto& Rows:PerObjective) Ordered.Append(Rows);
        Ordered.Sort([](const auto& A,const auto& B)
        { return A.Tick!=B.Tick?A.Tick<B.Tick:A.Id.ToString()<B.Id.ToString(); });
        for (const auto& Row:Ordered) { Out.AddUnique(Row.Id); if (Out.Num()==Batch) break; }
    }
    else
    {
        // Preserve journal fairness: one per open objective before taking
        // a second from any. A later review continues from committed credits.
        for (int32 Round=0;Round<Batch && Out.Num()<Batch;++Round)
        {
            bool More=false;
            for (const auto& Rows:PerObjective)
            {
                if (!Rows.IsValidIndex(Round)) continue;
                More=true; Out.AddUnique(Rows[Round].Id);
                if (Out.Num()==Batch) break;
            }
            if (!More) break;
        }
    }
    return true;
}

bool FOGNarrativeService::Preview(const FOGNarrativeCatalog& Catalog, const FOGNarrativeCommand& Command,
    int64 Tick, FOGNarrativePreview& Out, FString& Error) const
{
    Out = FOGNarrativePreview(); Error.Reset();
    if (!FOGNarrativeCatalog::Validate(Catalog,Error)) return false;
    const bool IsQuest=QuestCommand(Command.Kind);
    const auto* Q=IsQuest?Catalog.Quests.FindByPredicate([&](const auto& V){return V.QuestId==Command.ContentId;}):nullptr;
    const auto* D=!IsQuest?Catalog.Dialogues.FindByPredicate([&](const auto& V){return V.DialogueId==Command.ContentId;}):nullptr;
    return PreviewLoaded(Q,D,Command,Tick,Out,Error);
}

bool FOGNarrativeService::PreviewLoaded(const FOGNarrativeQuestDefinition* Q,const FOGNarrativeDialogueDefinition* D,
    const FOGNarrativeCommand& Command,int64 Tick,FOGNarrativePreview& Out,FString& Error) const
{
    Out=FOGNarrativePreview(); Error.Reset();
    const auto& C = Command.Context;
    const bool IsQuest = QuestCommand(Command.Kind);
    const bool IsDialogue = Command.Kind == EOGNarrativeCommand::StartDialogue || Command.Kind == EOGNarrativeCommand::ChooseDialogue ||
        Command.Kind==EOGNarrativeCommand::ResolveDialogueDecision || Command.Kind==EOGNarrativeCommand::InterruptDialogue;
    const bool Closing = Command.Kind==EOGNarrativeCommand::ResolveQuestOutcome || Command.Kind==EOGNarrativeCommand::AbandonQuest || Command.Kind==EOGNarrativeCommand::InterruptDialogue;
    if (!Store.IsOpen() || !C.RulerId.IsValid() || !Command.ContentId.IsValid() || Tick < 0 || (!IsQuest && !IsDialogue) ||
        (ChoiceCommand(Command.Kind) ? !Command.ChoiceId.IsValid() : !Command.ChoiceId.IsEmpty()) ||
        (Command.Kind == EOGNarrativeCommand::AdvanceQuest ? Command.EvidenceEventIds.IsEmpty() : !Command.EvidenceEventIds.IsEmpty()) ||
        Command.EvidenceEventIds.Num() > 256) return Fail(Error,TEXT("command"),TEXT("invalid narrative command, IDs, evidence batch or tick"));
    TSet<FOGEntityId> EvidenceIds;
    for (const auto& Id : Command.EvidenceEventIds)
    {
        if (!Id.IsValid() || EvidenceIds.Contains(Id)) return Fail(Error,TEXT("evidence"),TEXT("event IDs must be valid and unique"));
        EvidenceIds.Add(Id);
    }
    if ((IsQuest && (!Q || D || Q->QuestId!=Command.ContentId)) ||
        (IsDialogue && (!D || Q || D->DialogueId!=Command.ContentId)))
        return Fail(Error,TEXT("command"),TEXT("content ID is not in the approved catalog"));
    FOGProjectRecord Project, BranchProject; FString SavedHash; FLocks Locks; bool BranchFound = false;
    if (!LoadLocks(Store,C.RulerId,Locks,BranchFound,BranchProject,Error)) return false;
    if (BranchFound && BranchProject.ResolveWorldTick > Tick) return Fail(Error,TEXT("branches"),TEXT("command precedes saved history"));
    FString Stamp; Part(Stamp,CommandHash(Command)); StampProject(Stamp,BranchFound,BranchProject);
    FOGNarrativeEffects NoEffects; const FOGNarrativeEffects* Effects = &NoEffects;
    const auto& SubjectRule = Q ? Q->Subject : D->Subject;
    const bool HasSubject = !SubjectRule.ActorId.IsEmpty() || !SubjectRule.IdentityId.IsEmpty();
    const bool Local = (IsDialogue && !Closing) || Command.Kind == EOGNarrativeCommand::AcceptQuest ||
        (Command.Kind == EOGNarrativeCommand::CompleteQuest && HasSubject && !Q->bAllowRemoteCompletion);
    const bool RequiresAvailableParticipant=!Closing && Command.Kind!=EOGNarrativeCommand::AdvanceQuest;
    if (!ContextCheck(Store,C,Local,Tick,Stamp,Out.MissingRequirements,Error,RequiresAvailableParticipant) ||
        !SubjectCheck(Store,SubjectRule,C,Local && HasSubject,Tick,Stamp,Out.MissingRequirements,Error,RequiresAvailableParticipant)) return false;

    if (Q)
    {
        const FString Hash = DefinitionHash(*Q); Part(Stamp,Hash); Out.DisplayName = Q->DisplayName;
        if (!LoadQuest(Store,C.RulerId,Q->QuestId,Out.Quest,Project,SavedHash,Error)) return false;
        StampProject(Stamp,Out.Quest.bExists,Project);
        if (Out.Quest.bExists)
        {
            if (SavedHash != Hash) return Fail(Error,Q->QuestId.Value,TEXT("authored quest changed after acceptance; explicit save/content migration required"));
            if (Tick < Out.Quest.UpdatedWorldTick) return Fail(Error,Q->QuestId.Value,TEXT("command precedes saved quest history"));
            if (HasSubject && Out.Quest.SubjectId != C.SubjectId) Out.MissingRequirements.Add(TEXT("Quest commands must keep the originally accepted subject."));
            if (Out.Quest.CreditedEvents.Num() != Q->Objectives.Num() || Out.Quest.AcceptanceBaseline.Num() != Q->Objectives.Num()) return Fail(Error,Q->QuestId.Value,TEXT("saved objective/baseline set differs from authored content"));
            for (const auto& O : Q->Objectives)
            {
                const auto* Credits = Out.Quest.CreditedEvents.Find(O.ObjectiveId);
                if (!Credits || Credits->Num() > O.RequiredCount || !Out.Quest.AcceptanceBaseline.Contains(O.ObjectiveId)) return Fail(Error,Q->QuestId.Value,TEXT("invalid saved objective credits/baseline"));
            }
        }
        if (Out.Quest.bFailed || Out.Quest.bResolvedByWorld)
            Out.MissingRequirements.Add(Out.Quest.bResolvedByWorld ?
                TEXT("This situation has already been resolved in the World.") : TEXT("This quest has failed."));
        else if (!Out.Quest.bCompleted && !Q->ExpirationEvent.EventType.IsNone())
        {
            FOGWorldEvent Expiration;
            const FOGEntityId Subject = Out.Quest.bExists ? Out.Quest.SubjectId : C.SubjectId;
            if (!FindNarrativeEventAsOf(Store,Q->ExpirationEvent,C.RulerId,Subject,Tick,Expiration,Error)) return false;
            if (Expiration.EventId.IsValid())
            {
                StampEvent(Stamp,Expiration);
                Out.MissingRequirements.Add(Q->bWorldResolvesOnExpiration ?
                    TEXT("This situation has already been resolved in the World.") : TEXT("This quest is no longer active."));
            }
        }
        if (Command.Kind == EOGNarrativeCommand::AcceptQuest)
        {
            if (Out.Quest.bExists) Out.MissingRequirements.Add(TEXT("This quest was already accepted and cannot be restarted."));
            else
            {
                Out.Quest.bExists = true; Out.Quest.SubjectId = HasSubject ? C.SubjectId : FOGEntityId();
                Out.Quest.StartedWorldTick = Tick;
                for (const auto& O : Q->Objectives) Out.Quest.CreditedEvents.Add(O.ObjectiveId,TArray<FOGEntityId>());
                if (!AcceptanceBaseline(Store,*Q,C,Tick,Out.Quest,Stamp,Error)) return false;
            }
            if (!Conditions(Store,Q->Conditions,C,Locks,Tick,Stamp,Out.MissingRequirements,Error)) return false;
            Effects = &Q->AcceptEffects;
        }
        else
        {
            if (!Out.Quest.bExists || Out.Quest.bCompleted) Out.MissingRequirements.Add(TEXT("An active accepted quest is required."));
            if (Command.Kind == EOGNarrativeCommand::AdvanceQuest)
            {
                int32 Added = 0;
                for (const auto& Id : Command.EvidenceEventIds)
                {
                    bool Found = false; FOGWorldEvent E;
                    if (!Store.TryReadWorldEvent(Id,Found,E,Error)) return false;
                    if (!Found || E.WorldTick < 0 || E.WorldTick > Tick) return Fail(Error,TEXT("evidence"),TEXT("objective evidence must already exist in the canonical ledger at this tick"));
                    StampEvent(Stamp,E);
                    if (!Out.Quest.bExists || Out.Quest.bCompleted) continue;
                    for (const auto& O : Q->Objectives)
                    {
                        bool Eligible=false;
                        if (!QualifyObjective(Store,*Q,O,C,Out.Quest,E,Tick,Eligible,Stamp,Error)) return false;
                        if (Eligible) { Out.Quest.CreditedEvents.FindChecked(O.ObjectiveId).Add(E.EventId); ++Added; }
                    }
                }
                if (Added == 0) Out.MissingRequirements.Add(TEXT("No new canonical objective evidence matched this accepted quest."));
            }
            else if (Command.Kind==EOGNarrativeCommand::AbandonQuest)
            {
                if (!Q->bAllowAbandon) Out.MissingRequirements.Add(TEXT("This authored quest does not permit abandonment."));
                Effects=&Q->AbandonEffects; Out.Quest.bAbandoned=true; Out.Quest.bResolvedByWorld=true;
                Out.Quest.OutcomeState=TEXT("abandoned");
            }
            else
            {
                const FOGNarrativeQuestOutcome* Selected=nullptr;
                if (Command.Kind==EOGNarrativeCommand::CompleteQuest && !Q->bAllowStandardCompletion)
                    Out.MissingRequirements.Add(TEXT("This quest has no ordinary turn-in."));
                if (Command.Kind==EOGNarrativeCommand::ResolveQuestOutcome)
                {
                    Selected=Q->Outcomes.FindByPredicate([&](const auto& O){return O.OutcomeId==Command.ChoiceId;});
                    if (!Selected) return Fail(Error,Q->QuestId.Value,TEXT("unknown authored quest outcome"));
                    if (Command.ChoiceId==Q->DeadlineOutcomeId && (Q->DeadlineWorldTicks>MAX_int64-Out.Quest.StartedWorldTick ||
                        Tick<Out.Quest.StartedWorldTick+Q->DeadlineWorldTicks))
                        Out.MissingRequirements.Add(TEXT("This quest's authored deadline has not elapsed."));
                }
                for (const auto& O : Q->Objectives)
                {
                    const auto* Credits = Out.Quest.CreditedEvents.Find(O.ObjectiveId);
                    if (!O.bOptional && (!Selected || Selected->bRequireMandatoryObjectives) &&
                        (!Credits || Credits->Num() < O.RequiredCount)) Out.MissingRequirements.Add(TEXT("Incomplete objective: ") + O.DisplayName);
                    if (!Credits) continue;
                    // Recovered project credit IDs are pointers, not authority to
                    // pay. Check the original predicate against retained events.
                    for (const auto& Id : *Credits)
                    {
                        bool Found=false;
                        FOGWorldEvent Event;
                        if (!Store.TryReadWorldEvent(Id,Found,Event,Error)) return false;
                        if (!Found || Event.EventId!=Id ||
                            !MatchesQuestObjectiveEvidence(Event,O,C.RulerId,Out.Quest,Out.Quest.UpdatedWorldTick))
                            return Fail(Error,TEXT("quest reward evidence"),TEXT("saved credit does not match canonical objective evidence"));
                        StampEvent(Stamp,Event);
                    }
                }
                if (!Conditions(Store,Selected?Selected->Conditions:Q->Conditions,C,Locks,Tick,Stamp,Out.MissingRequirements,Error,QuestFacts(*Q,Out.Quest,Tick))) return false;
                Effects=Selected?&Selected->Effects:&Q->CompletionEffects;
                Out.Quest.bCompleted=!Selected || Selected->Status==TEXT("completed");
                Out.Quest.bFailed=Selected && Selected->Status==TEXT("failed");
                Out.Quest.bResolvedByWorld=Selected && Selected->Status==TEXT("resolved_by_world");
                if (Selected) { Out.Quest.OutcomeId=Selected->OutcomeId; Out.Quest.OutcomeState=Selected->Status; }
                else Out.Quest.OutcomeState=TEXT("completed");
            }
        }
        Out.Quest.UpdatedWorldTick = Tick;
    }
    else
    {
        const FString Hash = DefinitionHash(*D); Part(Stamp,Hash); Out.DisplayName = D->DisplayName;
        if (!LoadDialogue(Store,C,D->DialogueId,Out.Dialogue,Project,SavedHash,Error)) return false;
        StampProject(Stamp,Out.Dialogue.bExists,Project);
        if (Out.Dialogue.bExists && SavedHash != Hash) return Fail(Error,D->DialogueId.Value,TEXT("authored dialogue changed after start; explicit save/content migration required"));
        if (Out.Dialogue.bExists && Tick < Out.Dialogue.UpdatedWorldTick) return Fail(Error,D->DialogueId.Value,TEXT("command precedes saved conversation history"));
        if (!Closing && !Conditions(Store,D->Conditions,C,Locks,Tick,Stamp,Out.MissingRequirements,Error)) return false;
        if (Out.Dialogue.bInterrupted) Out.MissingRequirements.Add(TEXT("This conversation has already been interrupted."));
        if (Command.Kind == EOGNarrativeCommand::StartDialogue)
        {
            if (Out.Dialogue.bExists) Out.MissingRequirements.Add(TEXT("This subject-bound conversation was already started and cannot restart."));
            else
            {
                Out.Dialogue.bExists = true; Out.Dialogue.NodeId = D->EntryNodeId;
                const auto* Entry = D->Nodes.FindByPredicate([&](const auto& N){return N.NodeId == D->EntryNodeId;});
                if (!Entry) return Fail(Error,D->DialogueId.Value,TEXT("missing entry node"));
                Out.Dialogue.bCompleted = Entry->bTerminal;
            }
        }
        else if (Command.Kind==EOGNarrativeCommand::InterruptDialogue)
        {
            bool Interrupted=false;
            if (!Out.Dialogue.bExists || Out.Dialogue.bCompleted || D->InterruptedWhenJson.IsEmpty())
                Out.MissingRequirements.Add(TEXT("No authored active conversation interruption applies."));
            else if (!NarrativePredicate(Store,D->InterruptedWhenJson,C,Tick,{},Interrupted,Stamp,Error)) return false;
            if (!Interrupted) Out.MissingRequirements.Add(TEXT("The conversation's actual interruption condition has not occurred."));
            Effects=&D->InterruptionEffects; Out.Dialogue.bInterrupted=true;
        }
        else
        {
            if (!Out.Dialogue.bExists || Out.Dialogue.bCompleted) Out.MissingRequirements.Add(TEXT("An active conversation at this subject is required."));
            const auto* Node = D->Nodes.FindByPredicate([&](const auto& N){return N.NodeId == Out.Dialogue.NodeId;});
            if (Out.Dialogue.bExists && (!Node || Node->bTerminal != Out.Dialogue.bCompleted)) return Fail(Error,D->DialogueId.Value,TEXT("saved conversation node/status mismatch"));
            const auto* Choice = Node ? Node->Choices.FindByPredicate([&](const auto& V){return V.ChoiceId == Command.ChoiceId;}) : nullptr;
            if (!Choice) Out.MissingRequirements.Add(TEXT("This authored choice is not available at the current node."));
            else
            {
                if (Node->bSubjectDecides != (Command.Kind==EOGNarrativeCommand::ResolveDialogueDecision))
                    Out.MissingRequirements.Add(TEXT("This narrative decision belongs to a different participant."));
                if (Node->bSubjectDecides)
                {
                    if (Node->DecisionDelayWorldTicks>MAX_int64-Out.Dialogue.UpdatedWorldTick || Tick<Out.Dialogue.UpdatedWorldTick+Node->DecisionDelayWorldTicks)
                        Out.MissingRequirements.Add(TEXT("The participant's authored decision time has not elapsed."));
                    bool DecisionEligible=false;
                    if (!NarrativePredicate(Store,Choice->AutonomousWhenJson,C,Tick,{},DecisionEligible,Stamp,Error,true)) return false;
                    if (!DecisionEligible) Out.MissingRequirements.Add(TEXT("The participant's actual decision conditions do not select this choice."));
                }
                if (!Conditions(Store,Choice->Conditions,C,Locks,Tick,Stamp,Out.MissingRequirements,Error)) return false;
                Effects = &Choice->Effects; Out.Dialogue.NodeId = Choice->NextNodeId;
                const auto* Next = D->Nodes.FindByPredicate([&](const auto& N){return N.NodeId == Choice->NextNodeId;});
                if (!Next) return Fail(Error,D->DialogueId.Value,TEXT("missing authored destination node"));
                Out.Dialogue.bCompleted = Next->bTerminal;
            }
        }
        Out.Dialogue.UpdatedWorldTick = Tick;
    }
    if (!ReviewLanguageTeaching(Store,C,*Effects,Tick,Stamp,Out.LanguageTeaching,Error) ||
        !Resources(Store,C.RulerId,*Effects,Locks,Tick,Stamp,Out,Error) ||
        !ReviewSubjectFacts(Store,C,Effects->WitnessedFacts,Tick,Stamp,nullptr,Error)) return false;
    Out.ConfirmationToken = Digest(Stamp); Out.bCanApply = Out.MissingRequirements.IsEmpty(); return true;
}

bool FOGNarrativeService::Apply(const FOGNarrativeCatalog& Catalog, const FOGNarrativeCommand& Command,
    const FString& Token, const FOGEntityId& RequestId, int64 Tick, bool& Already, FString& Error,
    const FOGWorldStrategicEffectExecutor& Gameplay,FOGCanonicalClockRuntime* Clock,bool* GameplayBlocked)
{
    return ApplyResolved(EOrigin::Unattributed,Catalog,Command,Token,RequestId,Tick,Already,Error,Gameplay,Clock,GameplayBlocked);
}

bool FOGNarrativeService::ApplyResolved(EOrigin Origin,const FOGNarrativeCatalog& Catalog,const FOGNarrativeCommand& Command,
    const FString& Token,const FOGEntityId& RequestId,int64 Tick,bool& Already,FString& Error,
    const FOGWorldStrategicEffectExecutor& Gameplay,FOGCanonicalClockRuntime* Clock,bool* GameplayBlocked)
{
    const FString OriginName=Origin==EOrigin::NativeReview?TEXT("native_review"):
        Origin==EOrigin::AuthoredChoice?TEXT("authored_choice"):Origin==EOrigin::World?TEXT("world"):TEXT("");
    if (GameplayBlocked) *GameplayBlocked=false;
    Already = false; Error.Reset();
    if (!Store.IsOpen() || !RequestId.IsValid() || !Command.Context.RulerId.IsValid() || Token.IsEmpty() || Tick < 0)
        return Fail(Error,TEXT("narrative"),TEXT("reviewed request ID, confirmation token and valid ruler/tick required"));
    FTransaction Transaction(Store,Error); if (!Transaction.Begin()) return false;
    bool Found = false; FOGWorldEvent Existing;
    if (!Store.TryReadWorldEvent(RequestId,Found,Existing,Error)) return false;
    if (Found)
    {
        const auto& C = Command.Context;
        FObject Receipt; FString Schema, Kind, Content, Choice, Hash, Confirmed, RecordedOrigin;
        if (Existing.EventId != RequestId || Existing.EventType != NarrativeReceiptType ||
            Existing.WorldTick < 0 || Existing.WorldTick > Tick || Existing.PrimaryEntity != C.RulerId ||
            !ReadObject(Existing.PayloadJson,Receipt,Error) ||
            !String(Receipt,TEXT("schema"),Schema,TEXT("receipt"),Error) || !IsNarrativeReceiptSchema(Schema) ||
            // A retry never reattributes an older or unclassified receipt.
            (!OriginName.IsEmpty() && Receipt->HasField(TEXT("command_origin")) &&
                (!Receipt->TryGetStringField(TEXT("command_origin"),RecordedOrigin) || RecordedOrigin!=OriginName)) ||
            // v1/v2 keep their command-hash proof without retroactively requiring the current role index.
            (Schema == NarrativeCommandReceiptSchema &&
                ((C.SubjectId.IsValid() && !Existing.RelatedEntities.Contains(C.SubjectId)) ||
                 (C.InteractorEntityId.IsValid() && C.InteractorEntityId != C.RulerId &&
                    !Existing.RelatedEntities.Contains(C.InteractorEntityId)) ||
                 !String(Receipt,TEXT("kind"),Kind,TEXT("receipt"),Error) || Kind != LexToString(static_cast<int32>(Command.Kind)) ||
                 !String(Receipt,TEXT("content_id"),Content,TEXT("receipt"),Error) || Content != Command.ContentId.Value ||
                 !String(Receipt,TEXT("choice_id"),Choice,TEXT("receipt"),Error,true,true) || Choice != Command.ChoiceId.Value)) ||
            !String(Receipt,TEXT("command_hash"),Hash,TEXT("receipt"),Error) || Hash != CommandHash(Command) ||
            !String(Receipt,TEXT("confirmation_token"),Confirmed,TEXT("receipt"),Error) || Confirmed != Token)
            return Fail(Error,TEXT("request_id"),TEXT("does not prove this canonical command at the supplied world time"));
        if (!Transaction.Commit()) return false;
        Already = true; return true;
    }
    FOGNarrativePreview Quote;
    if (!Preview(Catalog,Command,Tick,Quote,Error)) return false;
    if (!Quote.bCanApply || Quote.ConfirmationToken != Token)
        return Fail(Error,TEXT("narrative"),Quote.bCanApply ? TEXT("canonical state, resources or authored content changed; review again") : FString::Join(Quote.MissingRequirements,TEXT("\n")));
    const auto& C = Command.Context;
    const bool IsQuest = QuestCommand(Command.Kind);
    const auto* Q = IsQuest ? Catalog.Quests.FindByPredicate([&](const auto& V){return V.QuestId == Command.ContentId;}) : nullptr;
    const auto* D = IsQuest ? nullptr : Catalog.Dialogues.FindByPredicate([&](const auto& V){return V.DialogueId == Command.ContentId;});
    if ((IsQuest && !Q) || (!IsQuest && !D)) return Fail(Error,TEXT("narrative"),TEXT("validated definition disappeared"));
    FOGNarrativeEffects None; const FOGNarrativeEffects* Effects = &None;
    const FOGNarrativeChoiceDefinition* AppliedChoice = nullptr;
    if (Command.Kind == EOGNarrativeCommand::AcceptQuest) Effects = &Q->AcceptEffects;
    else if (Command.Kind == EOGNarrativeCommand::CompleteQuest) Effects = &Q->CompletionEffects;
    else if (Command.Kind==EOGNarrativeCommand::ResolveQuestOutcome)
    {
        const auto* Outcome=Q->Outcomes.FindByPredicate([&](const auto& O){return O.OutcomeId==Command.ChoiceId;});
        if (!Outcome) return Fail(Error,TEXT("quest outcome"),TEXT("validated outcome disappeared")); Effects=&Outcome->Effects;
    }
    else if (Command.Kind==EOGNarrativeCommand::AbandonQuest) Effects=&Q->AbandonEffects;
    else if (Command.Kind==EOGNarrativeCommand::InterruptDialogue) Effects=&D->InterruptionEffects;
    else if (Command.Kind == EOGNarrativeCommand::ChooseDialogue || Command.Kind==EOGNarrativeCommand::ResolveDialogueDecision)
    {
        for (const auto& N : D->Nodes)
            for (const auto& Choice : N.Choices)
                if (Choice.ChoiceId == Command.ChoiceId) AppliedChoice = &Choice;
        if (!AppliedChoice) return Fail(Error,TEXT("dialogue"),TEXT("validated choice disappeared"));
        Effects = &AppliedChoice->Effects;
    }
    if (!Effects->GameplayEffects.IsEmpty() && (!Gameplay || !Clock || !Clock->IsResolvingGameplayAction() || Clock->GetGameplayObservationTick()!=Tick))
        return Fail(Error,TEXT("narrative effects"),TEXT("canonical gameplay effects require the exact owning World clock transaction"));
    int64 ExecutionSequence=0; FOGProjectRecord PreviousProject; bool PreviousFound=false;
    if (!Store.TryReadProject(ProjectId(C.RulerId,IsQuest?TEXT("quest"):TEXT("dialogue"),Command.ContentId,
        IsQuest?FOGEntityId():C.SubjectId),PreviousFound,PreviousProject,Error)) return false;
    if (PreviousFound)
    {
        FObject PreviousRoot; const FObject* PreviousExecution=nullptr;
        if (!ReadObject(PreviousProject.PayloadJson,PreviousRoot,Error)) return false;
        if (PreviousRoot->TryGetObjectField(TEXT("narrative_execution"),PreviousExecution))
        {
            FString Sequence;
            if (!(*PreviousExecution)->TryGetStringField(TEXT("attempt_ordinal_exact"),Sequence) ||
                !Decimal(Sequence,ExecutionSequence) || ExecutionSequence==MAX_int64)
                return Fail(Error,TEXT("narrative execution"),TEXT("invalid retained command sequence"));
            ++ExecutionSequence;
        }
    }
    // Validate all quoted arithmetic before writing any balance; a late error
    // (including event receipt collision) rolls back every project and resource.
    for (const auto& R : Quote.Resources)
        if (!Store.SetResourceBalance(C.RulerId,R.ResourceId,R.BalanceAfter,Error, Tick)) return false;
    if (Q)
    {
        const auto& State = Quote.Quest; auto Root = Base(Q->QuestId,State.SubjectId,DefinitionHash(*Q),State.bCompleted);
        auto Objectives = MakeShared<FJsonObject>(); auto Baseline = MakeShared<FJsonObject>(); int64 Required = 0, Completed = 0;
        for (const auto& O : Q->Objectives)
        {
            const auto* Credits = State.CreditedEvents.Find(O.ObjectiveId);
            if (!Credits) return Fail(Error,TEXT("quest"),TEXT("missing validated objective state"));
            TArray<FString> Ids; for (const auto& Id : *Credits) Ids.Add(Id.ToString()); Ids.Sort();
            FArray Values; for (const auto& Id : Ids) Values.Add(MakeShared<FJsonValueString>(Id));
            Objectives->SetArrayField(O.ObjectiveId.Value,Values); Required += O.RequiredCount; Completed += Credits->Num();
            TArray<FString> Before; for (const auto& Id : State.AcceptanceBaseline.FindRef(O.ObjectiveId)) Before.Add(Id.ToString()); Before.Sort();
            FArray Prior; for (const auto& Id : Before) Prior.Add(MakeShared<FJsonValueString>(Id));
            Baseline->SetArrayField(O.ObjectiveId.Value,Prior);
        }
        Root->SetObjectField(TEXT("objectives"),Objectives);
        Root->SetObjectField(TEXT("acceptance_baseline"),Baseline);
        const FOGEntityId Accepted=Command.Kind==EOGNarrativeCommand::AcceptQuest ? RequestId : State.AcceptanceEventId;
        if (Accepted.IsValid()) Root->SetStringField(TEXT("acceptance_event_id"),Accepted.ToString());
        if (Command.Kind==EOGNarrativeCommand::CompleteQuest)
            Root->SetStringField(TEXT("completion_event_id"),RequestId.ToString());
        if (Command.Kind==EOGNarrativeCommand::ResolveQuestOutcome || Command.Kind==EOGNarrativeCommand::AbandonQuest)
        {
            Root->SetStringField(TEXT("outcome_event_id"),RequestId.ToString()); Root->SetStringField(TEXT("outcome_id"),State.OutcomeId.ToString());
            Root->SetStringField(TEXT("outcome_state"),State.OutcomeState.ToString());
        }
        if (Command.Kind==EOGNarrativeCommand::AdvanceQuest || Command.Kind==EOGNarrativeCommand::CompleteQuest ||
            Command.Kind==EOGNarrativeCommand::ResolveQuestOutcome || Command.Kind==EOGNarrativeCommand::AbandonQuest)
            Root->SetStringField(TEXT("quest_credit_event_id"),RequestId.ToString());
        const int32 Progress = State.bCompleted ? 10000 : static_cast<int32>(Completed * 10000 / Required);
        if (!Save(Store,C,TEXT("quest"),Q->QuestId,FOGEntityId(),Root,Tick,State.bCompleted,Progress,Error)) return false;
        if (State.bFailed || State.bResolvedByWorld)
        {
            bool Found=false; FOGProjectRecord Terminal;
            if (!Store.TryReadProject(ProjectId(C.RulerId,TEXT("quest"),Q->QuestId),Found,Terminal,Error) || !Found) return false;
            Terminal.Status=State.bFailed?EOGProjectStatus::Failed:EOGProjectStatus::Cancelled;
            if (!Store.UpsertProject(Terminal,Terminal.StartWorldTick,Error)) return false;
        }
    }
    else
    {
        auto Root = Base(D->DialogueId,C.SubjectId,DefinitionHash(*D),Quote.Dialogue.bCompleted);
        Root->SetStringField(TEXT("node_id"),Quote.Dialogue.NodeId.Value);
        Root->SetStringField(TEXT("transition_event_id"),RequestId.ToString());
        if (Quote.Dialogue.bInterrupted) Root->SetBoolField(TEXT("interrupted"),true);
        if (!Save(Store,C,TEXT("dialogue"),D->DialogueId,C.SubjectId,Root,Tick,Quote.Dialogue.bCompleted,Quote.Dialogue.bCompleted ? 10000 : 0,Error)) return false;
        if (Quote.Dialogue.bInterrupted)
        {
            bool Found=false; FOGProjectRecord Terminal;
            if (!Store.TryReadProject(ProjectId(C.RulerId,TEXT("dialogue"),D->DialogueId,C.SubjectId),Found,Terminal,Error) || !Found) return false;
            Terminal.Status=EOGProjectStatus::Failed; if (!Store.UpsertProject(Terminal,Terminal.StartWorldTick,Error)) return false;
        }
    }
    FArray BranchChanges;
    if (!Effects->BranchLocks.IsEmpty())
    {
        FLocks Locks; bool Exists = false; FOGProjectRecord P;
        FObject Origins;
        if (!LoadLocks(Store,C.RulerId,Locks,Exists,P,Error,&Origins)) return false;
        for (const auto& Lock : Effects->BranchLocks)
        {
            if (const auto* Previous = Locks.Find(Lock.BranchId))
            {
                if (*Previous != Lock.ValueId) return Fail(Error,TEXT("branch"),TEXT("cannot overwrite a prior choice"));
                continue;
            }
            Locks.Add(Lock.BranchId,Lock.ValueId);
            Origins->SetStringField(Lock.BranchId.Value,RequestId.ToString());
            auto Change = MakeShared<FJsonObject>();
            Change->SetStringField(TEXT("branch_id"), Lock.BranchId.Value);
            Change->SetStringField(TEXT("value_id"), Lock.ValueId.Value);
            BranchChanges.Add(MakeShared<FJsonValueObject>(Change));
        }
        if (Locks.Num() > 4096) return Fail(Error,TEXT("branches"),TEXT("narrative lock map exceeds supported capacity"));
        auto Root = MakeShared<FJsonObject>(); Root->SetStringField(TEXT("schema"),StateSchema);
        auto Values = MakeShared<FJsonObject>(); TArray<FOGContentId> Keys; Locks.GetKeys(Keys);
        Keys.Sort([](const auto& A,const auto& B){return A.Value < B.Value;});
        for (const auto& Key : Keys) Values->SetStringField(Key.Value,Locks.FindRef(Key).Value);
        Root->SetObjectField(TEXT("locks"),Values);
        Root->SetObjectField(TEXT("lock_receipts"),Origins);
        FOGNarrativeContext LedgerContext = C;
        if (!Exists && Q)
        {
            // Remote turn-in keeps the accepted quest's existing location;
            // it does not create a new canonical observation or move anyone.
            FOGProjectRecord Accepted; bool AcceptedFound = false;
            if (!Store.TryReadProject(ProjectId(C.RulerId,TEXT("quest"),Command.ContentId),AcceptedFound,Accepted,Error)) return false;
            if (!AcceptedFound) return Fail(Error,TEXT("branches"),TEXT("no accepted project location for remote completion"));
            LedgerContext.LocationId = Accepted.LocationId;
        }
        if (!Save(Store,LedgerContext,TEXT("branches"),BranchContent,FOGEntityId(),Root,Tick,false,0,Error)) return false;
    }
    auto Receipt = MakeShared<FJsonObject>(); Receipt->SetStringField(TEXT("schema"),NarrativeCommandReceiptSchema);
    if (!OriginName.IsEmpty()) Receipt->SetStringField(TEXT("command_origin"),OriginName);
    if (!Command.EvidenceEventIds.IsEmpty())
    {
        // The command hash commits to the actual ordered evidence batch,
        // not an unordered approximation of all previously credited events.
        FArray Submitted;
        for (const auto& Id:Command.EvidenceEventIds) Submitted.Add(MakeShared<FJsonValueString>(Id.ToString()));
        Receipt->SetArrayField(TEXT("submitted_evidence"),MoveTemp(Submitted));
    }
    if (Q)
    {
        const auto& State=Quote.Quest;
        const FString Status=State.bAbandoned?TEXT("abandoned"):State.bFailed?TEXT("failed"):
            State.bResolvedByWorld?TEXT("world_resolved"):State.bCompleted?TEXT("completed"):TEXT("active");
        Receipt->SetStringField(TEXT("settled_quest_status"),Status);
        FArray Progress;
        for (const auto& Objective:Q->Objectives)
        {
            const auto* Credited=State.CreditedEvents.Find(Objective.ObjectiveId);
            if (!Credited) return Fail(Error,TEXT("quest"),TEXT("settled objective has no retained evidence set"));
            auto Row=MakeShared<FJsonObject>();
            Row->SetStringField(TEXT("objective_id"),Objective.ObjectiveId.Value);
            Row->SetNumberField(TEXT("credited"),Credited->Num());
            Progress.Add(MakeShared<FJsonValueObject>(Row));
        }
        Receipt->SetArrayField(TEXT("settled_objective_credits"),MoveTemp(Progress));
    }
    // Remember only the authored labels visible when this decision committed.
    Receipt->SetStringField(TEXT("display_name"),Quote.DisplayName);
    if (AppliedChoice) Receipt->SetStringField(TEXT("choice_text"),AppliedChoice->Text);
    Receipt->SetStringField(TEXT("command_hash"),CommandHash(Command)); Receipt->SetStringField(TEXT("confirmation_token"),Token);
    Receipt->SetStringField(TEXT("content_id"),Command.ContentId.Value); Receipt->SetStringField(TEXT("choice_id"),Command.ChoiceId.Value);
    Receipt->SetStringField(TEXT("kind"),LexToString(static_cast<int32>(Command.Kind)));
    if (Command.Kind==EOGNarrativeCommand::ResolveQuestOutcome || Command.Kind==EOGNarrativeCommand::AbandonQuest)
    {
        Receipt->SetStringField(TEXT("quest_outcome_id"),Quote.Quest.OutcomeId.ToString());
        Receipt->SetStringField(TEXT("quest_outcome_state"),Quote.Quest.OutcomeState.ToString());
        if (Q && Command.Kind==EOGNarrativeCommand::ResolveQuestOutcome)
            if (const auto* Outcome=Q->Outcomes.FindByPredicate([&](const auto& O){return O.OutcomeId==Command.ChoiceId;}))
            {
                Receipt->SetStringField(TEXT("outcome_summary"),Outcome->Summary);
                if (!Outcome->ChoiceText.IsEmpty()) Receipt->SetStringField(TEXT("choice_text"),Outcome->ChoiceText);
            }
    }
    if (Command.Kind==EOGNarrativeCommand::CompleteQuest)
        Receipt->SetStringField(TEXT("completed_quest_subject_id"),Quote.Quest.SubjectId.ToString());
    if (D)
    {
        Receipt->SetStringField(TEXT("dialogue_result_node_id"),Quote.Dialogue.NodeId.ToString());
        Receipt->SetBoolField(TEXT("dialogue_result_terminal"),Quote.Dialogue.bCompleted);
        Receipt->SetBoolField(TEXT("dialogue_interrupted"),Quote.Dialogue.bInterrupted);
    }
    if (Command.Kind==EOGNarrativeCommand::AcceptQuest)
        Receipt->SetStringField(TEXT("acceptance_baseline_hash"),AcceptanceBaselineFingerprint(Quote.Quest));
    if (Command.Kind==EOGNarrativeCommand::AdvanceQuest || Command.Kind==EOGNarrativeCommand::CompleteQuest ||
        Command.Kind==EOGNarrativeCommand::ResolveQuestOutcome || Command.Kind==EOGNarrativeCommand::AbandonQuest)
    {
        Receipt->SetStringField(TEXT("quest_credit_subject_id"),Quote.Quest.SubjectId.ToString());
        Receipt->SetStringField(TEXT("quest_credit_hash"),QuestCreditFingerprint(Quote.Quest));
    }
    FArray Changes;
    for (const auto& R : Quote.Resources)
    {
        auto Change = MakeShared<FJsonObject>(); Change->SetStringField(TEXT("resource_id"),R.ResourceId.Value);
        Change->SetStringField(TEXT("cost"),LexToString(R.Cost)); Change->SetStringField(TEXT("reward"),LexToString(R.Reward));
        Change->SetStringField(TEXT("balance_before"),LexToString(R.BalanceBefore)); Change->SetStringField(TEXT("balance_after"),LexToString(R.BalanceAfter));
        Changes.Add(MakeShared<FJsonValueObject>(Change));
    }
    Receipt->SetArrayField(TEXT("resources"),Changes);
    FArray WitnessedFacts;
    TArray<FOGNarrativeSubjectFact> ChangedWitnessedFacts;
    const auto& Counterpart=C.InteractorEntityId.IsValid()?C.InteractorEntityId:C.RulerId;
    for (const auto& Fact : Effects->WitnessedFacts)
    {
        FOGKnowledgeFactRecord Previous;
        FOGContentId OldValue;
        bool bAlreadyKnown=false;
        if (!ReadWitnessedFact(Store,C.SubjectId,Counterpart,Fact.FactId,Tick,bAlreadyKnown,OldValue,Previous,Error,EWitnessFactAccess::CheckWrite))
            return false;
        if (bAlreadyKnown && OldValue == Fact.ValueId) continue;
        ChangedWitnessedFacts.Add(Fact);
        auto Witnessed = MakeShared<FJsonObject>();
        Witnessed->SetStringField(TEXT("fact_id"),Fact.FactId.Value);
        Witnessed->SetStringField(TEXT("value_id"),Fact.ValueId.Value);
        Witnessed->SetStringField(TEXT("witness_id"),C.SubjectId.ToString());
        Witnessed->SetStringField(TEXT("counterpart_id"),Counterpart.ToString());
        WitnessedFacts.Add(MakeShared<FJsonValueObject>(Witnessed));
    }
    Receipt->SetArrayField(TEXT("witnessed_facts"),MoveTemp(WitnessedFacts));
    const bool bRemoteTurnInAllowed = Q && ((Command.Kind == EOGNarrativeCommand::CompleteQuest &&
        Q->bAllowRemoteCompletion) || Command.Kind==EOGNarrativeCommand::ResolveQuestOutcome || Command.Kind==EOGNarrativeCommand::AbandonQuest);
    const FOGEntityId Source = Q ? (bRemoteTurnInAllowed ? FOGEntityId() : Quote.Quest.SubjectId) : C.SubjectId;
    // Attest only discoveries and author-confirmed improvements that
    // actually commit. Repeats and weaker reports do not rewrite history.
    TArray<FOGNarrativeDiscovery> EffectiveDiscoveries;
    for (const auto& Discovery : Effects->Discoveries)
    {
        bool bUpdate = false;
        FOGKnowledgeFactRecord PreviousFact;
        if (!ReviewDiscoveryUpdate(Store,C.RulerId,Discovery,Tick,bUpdate,PreviousFact,Error)) return false;
        if (bUpdate) EffectiveDiscoveries.Add(Discovery);
    }
    FArray DiscoveryFingerprints;
    for (const auto& Discovery : EffectiveDiscoveries)
        DiscoveryFingerprints.Add(MakeShared<FJsonValueString>(DiscoveryFingerprint(Discovery,Source)));
    Receipt->SetArrayField(TEXT("discovery_fingerprints"),MoveTemp(DiscoveryFingerprints));
    if (!Quote.LanguageTeaching.IsEmpty())
    {
        FArray Lessons;
        for (const auto& Lesson:Quote.LanguageTeaching)
        {
            auto Row=MakeShared<FJsonObject>();
            Row->SetStringField(TEXT("learner_id"),Lesson.EntityId.ToString());
            Row->SetStringField(TEXT("language_id"),Lesson.LanguageId.ToString());
            Row->SetNumberField(TEXT("spoken_proficiency_bps"),Lesson.SpokenProficiencyBps);
            Row->SetNumberField(TEXT("written_proficiency_bps"),Lesson.WrittenProficiencyBps);
            Lessons.Add(MakeShared<FJsonValueObject>(Row));
        }
        Receipt->SetArrayField(TEXT("language_teaching"),MoveTemp(Lessons));
    }
    if (!BranchChanges.IsEmpty())
        Receipt->SetArrayField(TEXT("branch_changes"), MoveTemp(BranchChanges));
    auto ExecutionContext=MakeShared<FJsonObject>();
    ExecutionContext->SetStringField(TEXT("ruler_id"),C.RulerId.ToString());
    ExecutionContext->SetStringField(TEXT("interactor_id"),C.InteractorEntityId.ToString());
    ExecutionContext->SetStringField(TEXT("subject_id"),C.SubjectId.ToString());
    ExecutionContext->SetStringField(TEXT("location_id"),C.LocationId.ToString());
    Receipt->SetObjectField(TEXT("execution_context"),ExecutionContext);
    Receipt->SetStringField(TEXT("definition_hash"),Q?DefinitionHash(*Q):DefinitionHash(*D));
    auto EffectContext=NarrativeRuleContext(C,Tick,Q?QuestFacts(*Q,Quote.Quest,Tick):FObject());
    if (Command.Kind==EOGNarrativeCommand::ResolveDialogueDecision) EffectContext.ActorId=C.SubjectId;
    Receipt->SetStringField(TEXT("actor_id"),EffectContext.ActorId.ToString()); Receipt->SetStringField(TEXT("subject_id"),EffectContext.SubjectId.ToString());
    Receipt->SetStringField(TEXT("target_id"),EffectContext.TargetId.ToString()); Receipt->SetStringField(TEXT("location_id"),EffectContext.LocationId.ToString());
    if (C.LocationId.IsValid() && !FOGTerritoryControlService(Store).FindUniqueEffectiveTerritoryAtLocation(
        C.LocationId,C.RulerId,Tick,EffectContext.TerritoryId,Error)) return false;
    FArray AppliedEffects;
    for (const auto& Effect:Effects->GameplayEffects)
    {
        FObject Payload;
        if (!ReadObject(Effect.PayloadJson,Payload,Error)) return false;
        auto EffectRow=MakeShared<FJsonObject>(); EffectRow->SetStringField(TEXT("kind"),Effect.Kind.ToString());
        EffectRow->SetObjectField(TEXT("payload"),Payload); AppliedEffects.Add(MakeShared<FJsonValueObject>(EffectRow));
        if (Effect.Kind==TEXT("territorial_outcomes") || Effect.Kind==TEXT("facility_outcomes") || Effect.Kind==TEXT("geography_outcomes") ||
            Effect.Kind==TEXT("individual_origins") || Effect.Kind==TEXT("individual_origin"))
        {
            const FArray* Authored=nullptr; FArray Resolved,Combined,One;
            const FString Field=Effect.Kind==TEXT("individual_origin")?FString(TEXT("individual_origins")):Effect.Kind.ToString();
            if (Effect.Kind==TEXT("individual_origin")) { One.Add(MakeShared<FJsonValueObject>(Payload)); Authored=&One; }
            else if (!Payload->TryGetArrayField(TEXT("outcomes"),Authored))
                return Fail(Error,TEXT("narrative effects"),TEXT("receipt consequences require their authored outcome array"));
            FString Text; FJsonSerializer::Serialize(*Authored,TJsonWriterFactory<>::Create(&Text));
            if (!FOGStrategicOutcomeScope::ResolveArray(Text,EffectContext,Resolved,Error)) return false;
            const FArray* Previous=nullptr;
            if (Receipt->TryGetArrayField(Field,Previous)) Combined=*Previous;
            Combined.Append(Resolved); Receipt->SetArrayField(Field,Combined);
        }
    }
    Receipt->SetArrayField(TEXT("gameplay_effects"),AppliedEffects);
    Receipt->SetBoolField(TEXT("effects_applied"),true);
    FOGWorldEvent Event; Event.EventId = RequestId; Event.EventType = NarrativeReceiptType; Event.PrimaryEntity = C.RulerId;
    if (C.SubjectId.IsValid()) Event.RelatedEntities.Add(C.SubjectId);
    if (C.InteractorEntityId.IsValid() && C.InteractorEntityId != C.RulerId) Event.RelatedEntities.AddUnique(C.InteractorEntityId);
    Event.WorldTick = Tick; Event.PayloadJson = Write(Receipt); Event.bChronicleEligible = true;
    if (!Store.AppendWorldEvent(Event,Error)) return false;
    if (!Effects->GameplayEffects.IsEmpty())
    {
        bool Succeeded=false; FString Reason;
        if (!Gameplay(Effects->GameplayEffects,EffectContext,RequestId,Succeeded,Reason,Error)) return false;
        if (!Succeeded)
        {
            if (GameplayBlocked) *GameplayBlocked=true;
            Error=Reason.IsEmpty()?TEXT("The authored narrative consequence could not occur in the canonical World state."):Reason;
            return false;
        }
    }
    for (auto Teaching:Quote.LanguageTeaching)
    {
        FObject State;
        if (!ReadObject(Teaching.StateJson,State,Error)) return false;
        State->SetStringField(TEXT("language_teaching_event_id"),RequestId.ToString());
        Teaching.StateJson=Write(State);
        if (!Store.UpsertEntityLanguage(Teaching,Error)) return false;
    }
    if (!RecordDiscoveries(Store,EffectiveDiscoveries,C.RulerId,Source,RequestId,Tick,Error) ||
        !RecordWitnessedFacts(Store,C,ChangedWitnessedFacts,RequestId,Tick,Error) ||
        !ConfigureLifecycle(Catalog,Command,RequestId,Tick,ExecutionSequence,Error)) return false;
    if (Command.Kind==EOGNarrativeCommand::ResolveQuestOutcome || Command.Kind==EOGNarrativeCommand::AbandonQuest ||
        Command.Kind==EOGNarrativeCommand::CompleteQuest || Command.Kind==EOGNarrativeCommand::ResolveDialogueDecision ||
        Command.Kind==EOGNarrativeCommand::InterruptDialogue)
    {
        auto Report=MakeShared<FJsonObject>(); Report->SetStringField(TEXT("content_id"),Command.ContentId.ToString());
        Report->SetStringField(TEXT("display_name"),Quote.DisplayName);
        Report->SetStringField(TEXT("source_event_id"),RequestId.ToString());
        Report->SetStringField(TEXT("outcome"),Q?Quote.Quest.OutcomeState.ToString():Quote.Dialogue.bInterrupted?TEXT("interrupted"):Quote.Dialogue.NodeId.ToString());
        if (Q && Command.Kind==EOGNarrativeCommand::ResolveQuestOutcome)
            if (const auto* Outcome=Q->Outcomes.FindByPredicate([&](const auto& O){return O.OutcomeId==Command.ChoiceId;}))
                Report->SetStringField(TEXT("summary"),Outcome->Summary);
        FOGEntityId ReportId;
        if (!FOGReportService(Store).CreateReport(C.RulerId,RequestId,TEXT("narrative"),
            Effects->bProtectedCatastrophicOutcome?FOGReportService::UrgentPriority:0,Tick,Write(Report),ReportId,Error)) return false;
    }
    return Transaction.Commit();
}

bool FOGNarrativeService::InspectLoadedDialogue(const FOGNarrativeDialogueDefinition& D,
    const FOGNarrativeContext& C,int64 Tick,FOGNarrativeDialogueState& State,
    const FOGNarrativeNodeDefinition*& Node,TArray<FString>& Missing,FString& Error) const
{
    State={}; Node=nullptr; Missing.Reset(); Error.Reset();
    if (Tick<0 || !Store.IsOpen()) return false;
    FString Stamp;
    if (!ContextCheck(Store,C,true,Tick,Stamp,Missing,Error) ||
        !SubjectCheck(Store,D.Subject,C,true,Tick,Stamp,Missing,Error)) return false;
    if (!Missing.IsEmpty()) return true;
    FLocks Locks; bool LockFound = false; FOGProjectRecord BranchProject;
    if (!LoadLocks(Store,C.RulerId,Locks,LockFound,BranchProject,Error) ||
        !Conditions(Store,D.Conditions,C,Locks,Tick,Stamp,Missing,Error)) return false;
    if (!Missing.IsEmpty()) return true;
    FOGProjectRecord P; FString Hash;
    if (!LoadDialogue(Store,C,D.DialogueId,State,P,Hash,Error)) return false;
    if (State.bExists && Hash != DefinitionHash(D))
    { Missing.Add(TEXT("Content changed; explicit save migration required.")); return true; }
    const auto NodeId = State.bExists ? State.NodeId : D.EntryNodeId;
    Node = D.Nodes.FindByPredicate([&](const auto& V){return V.NodeId == NodeId;});
    if (!Node) Missing.Add(TEXT("Saved node is missing."));
    else if (State.bExists && (State.bCompleted != Node->bTerminal || Tick < State.UpdatedWorldTick))
        Missing.Add(TEXT("Saved node/status or world tick mismatch."));
    return true;
}

bool FOGNarrativeService::ListVisibleDialogues(const FOGNarrativeCatalog& Catalog,
    const FOGNarrativeContext& C, int64 Tick, TArray<FOGNarrativeDialogueMenuEntry>& Out,
    FString& Error) const
{
    Out.Reset(); Error.Reset();
    if (Tick < 0 || !FOGNarrativeCatalog::Validate(Catalog,Error)) return false;
    TArray<FOGNarrativeDialogueMenuEntry> Visible;
    for (const FOGNarrativeDialogueDefinition& D : Catalog.Dialogues)
    {
        FOGNarrativeDialogueState State;
        const FOGNarrativeNodeDefinition* Node = nullptr;
        TArray<FString> Missing;
        if (!InspectLoadedDialogue(D,C,Tick,State,Node,Missing,Error)) return false;
        if (!Missing.IsEmpty()) continue;
        if (!State.bExists)
        {
            FOGNarrativeCommand Command;
            Command.Context = C; Command.ContentId = D.DialogueId;
            Command.Kind = EOGNarrativeCommand::StartDialogue;
            FOGNarrativePreview Quote; FString PreviewError;
            if (!PreviewLoaded(nullptr,&D,Command,Tick,Quote,PreviewError) || !Quote.bCanApply) continue;
        }
        Visible.Add({D.DialogueId, D.DisplayName});
    }
    Out = MoveTemp(Visible);
    return true;
}

bool FOGNarrativeService::GetConversation(const FOGNarrativeCatalog& Catalog, const FOGNarrativeContext& C,
    const FOGContentId& Id, int64 Tick, FOGNarrativeConversationView& Out, FString& Error) const
{
    Out = FOGNarrativeConversationView(); Error.Reset();
    if (Tick < 0 || !FOGNarrativeCatalog::Validate(Catalog,Error)) return false;
    const auto* D = Catalog.Dialogues.FindByPredicate([&](const auto& V){return V.DialogueId == Id;});
    if (!D) return Fail(Error,TEXT("dialogue"),TEXT("unknown authored conversation"));
    TArray<FString> Missing;
    const FOGNarrativeNodeDefinition* N = nullptr;
    if (!InspectLoadedDialogue(*D,C,Tick,Out.State,N,Missing,Error)) return false;
    if (!Missing.IsEmpty()) return Fail(Error,TEXT("dialogue"),FString::Join(Missing,TEXT("\n")));
    Out.DisplayName = D->DisplayName; Out.Text = N->Text;
    if (!Out.State.bExists || Out.State.bCompleted || Out.State.bInterrupted || N->bSubjectDecides) return true;
    for (const auto& Choice : N->Choices)
    {
        FOGNarrativeCommand Command; Command.Context = C; Command.Kind = EOGNarrativeCommand::ChooseDialogue;
        Command.ContentId = Id; Command.ChoiceId = Choice.ChoiceId; FOGNarrativePreview Quote;
        if (!PreviewLoaded(nullptr,D,Command,Tick,Quote,Error)) return false;
        FOGNarrativeChoiceView V; V.ChoiceId = Choice.ChoiceId; V.Text = Choice.Text;
        V.bEligible = Quote.bCanApply; V.ConfirmationToken = Quote.ConfirmationToken; V.MissingRequirements = Quote.MissingRequirements;
        Out.Choices.Add(MoveTemp(V));
    }
    return true;
}
