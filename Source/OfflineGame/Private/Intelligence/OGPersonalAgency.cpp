#include "OGPersonalAgency.h"
#include "OGGroundedKnowledge.h"
#include "Intelligence/OGIntelligenceService.h"
#include "Intelligence/OGIntelligenceDefinition.h"
#include "Narrative/OGNarrativeFingerprint.h"
#include "Runtime/OGGate12LocalRulerBootstrap.h"
#include "World/OGCharacterWorldStateService.h"
#include "World/OGIndividualAutonomyService.h"
#include "World/OGIndividualDecisionPolicy.h"
#include "World/OGIndividualProvenance.h"
#include "World/OGMilitaryLogisticsInternal.h"
#include "Misc/SecureHash.h"

namespace OGPersonalAgency
{
namespace
{
using namespace OGMilitaryLogistics;
using FRows=TArray<TSharedPtr<FJsonValue>>;
using FActivity=OGIndividualDecision::FPolicy::FActivity;
FString Field(const FDocument& Object,const TCHAR* Key)
{ FString Value; if (Object) Object->TryGetStringField(Key,Value); return Value; }
FDocument Child(const FDocument& Object,const TCHAR* Key)
{
    const FDocument* Value=nullptr;
    return Object && Object->TryGetObjectField(Key,Value) && Value?*Value:FDocument();
}
bool Unpack(const FString& Text,FDocument& Out,FString& Error)
{ return UOGDefinitionLibrary::ValidateUnambiguousJson(Text,Error) && Parse(Text,Out,Error); }

bool Authorized(const UOGIntelligenceDefinition& D)
{
    const auto* Producer=D.OperativeRoles.FindByPredicate([](const auto& R){return R.Role==TEXT("psychology_author");});
    const auto* Critic=D.OperativeRoles.FindByPredicate([](const auto& R){return R.Role==TEXT("psychology_critic");});
    return D.Perspective==EOGIntelligencePerspective::Individual && D.Responsibility==TEXT("character_psychology") &&
        D.ExportedOperation==TEXT("noworld.character_psychology.propose") && Producer && Critic &&
        Producer->Interface==TEXT("noworld.creative-problem.v1") && Critic->Interface==TEXT("noworld.creative-criticism.v1") &&
        (Producer->Namespace!=Critic->Namespace || Producer->Revision!=Critic->Revision || Producer->Operation!=Critic->Operation);
}

bool Independent(IOGWorldStore& Store,const FOGEntityId& Person,bool& Out,FString& Error)
{
    Out=false;
    bool Found=false; FOGEntityId Local,Body;
    if (!FOGGate12LocalRulerBootstrap::TryLoad(Store,Found,Local,Error,&Body)) return false;
    Out=Person.IsValid() && (!Found || (Person!=Local && Person!=Body));
    return true;
}

// Only an opaque join key crosses to the worker. It cannot inspect a
// hidden profile, its predicates, effect authority, owner or life binding.
// Beginning a different activity, a change of place, identity, continuity
// or control invalidates a contemplated action before it can influence play.
bool Basis(IOGWorldStore& Store,const FDocument& Profile,const FOGStrategicRuleContext& Context,
    FString& Out,FString& Error)
{
    Out.Reset();
    bool Allowed=false;
    const auto Actor=Context.ActorId;
    if (!Independent(Store,Actor,Allowed,Error)) return false;
    if (!Allowed || Id(Profile,TEXT("actor_id"))!=Actor ||
        !Id(Profile,TEXT("enrollment_receipt_id")).IsValid() ||
        Context.SubjectId!=FOGIndividualAutonomyService::RuntimeIdFor(Actor)) return true;
    FOGWorldIndividualView View;
    if (!FOGCharacterWorldStateService::ReadIndividualAt(Store,Actor,Context.WorldTick,View,Error)) return false;
    if (!View.bAvailable || View.EntityId!=Actor || !View.LifeId.IsValid() ||
        (View.EntityKind!=TEXT("npc") && View.EntityKind!=TEXT("character_manifestation") && View.EntityKind!=TEXT("ruler"))) return true;
    FString Parts;
    for (const auto& Part:{Actor.ToString(),View.LifeId.ToString(),View.ContractRulerId.ToString(),
        Context.LocationId.ToString(),Id(Profile,TEXT("enrollment_receipt_id")).ToString(),
        Id(Profile,TEXT("action_request_id")).ToString(),Field(Profile,TEXT("definition_id")),
        Field(Profile,TEXT("definition_fingerprint")),Field(Profile,TEXT("personal_psychology_id"))})
        OGNarrative::Part(Parts,Part);
    if (View.EntityKind==TEXT("character_manifestation"))
    {
        FOGCharacterManifestationRecord Copy; bool Found=false;
        if (!Store.TryReadCharacterManifestation(Actor,Found,Copy,Error)) return false;
        if (!Found || Copy.ManifestationId!=Actor || !Copy.IsLiveLifecycle() ||
            !Copy.ActiveVersionId.IsValid() || !Copy.IdentityId.IsValid() ||
            Copy.AcquisitionWorldTick<0 || Copy.AcquisitionWorldTick>Context.WorldTick) return true;
        OGNarrative::Part(Parts,Copy.IdentityId.ToString());
        OGNarrative::Part(Parts,Copy.ActiveVersionId.ToString());
    }
    Out=OGNarrative::Digest(Parts);
    return true;
}

FString ActivityKey(const FActivity& Activity,const FOGEntityId& Target)
{
    FString Parts;
    OGNarrative::Part(Parts,Activity.Psychology.ToString());
    OGNarrative::Part(Parts,Activity.Key);
    OGNarrative::Part(Parts,Target.ToString());
    return OGNarrative::Digest(Parts);
}

bool Aware(IOGWorldStore& Store,const FActivity& Activity,const FOGStrategicRuleContext& Context,
    const FOGEntityId& Target,bool& Allowed,FString& Error)
{
    auto Personal=Context;
    Personal.TargetId=Target;
    Personal.Bindings.Add(TEXT("target"),Target);
    Personal.Evidence.Reset();
    Personal.Facts=MakeShared<FJsonObject>();
    if (Context.Facts) Personal.Facts->Values=Context.Facts->Values;
    if (const auto Feedback=Child(Personal.Facts,TEXT("decision_feedback")))
        Personal.Facts->SetBoolField(TEXT("same_feedback_target"),Id(Feedback,TEXT("target_id"))==Target);
    return FOGStrategicRuleExecution::Evaluate(Store,Activity.ConsiderWhen,Personal,Allowed,Error);
}
}

using namespace OGMilitaryLogistics;

bool Enrollment(IOGWorldStore& Store,const UOGIntelligenceDefinition& D,const FOGWorldEvent& Event,
    int64 At,FOGEntityId& Actor,FString& Error)
{
    Actor={};
    if (!Authorized(D) || Event.EventType!=TEXT("individual.objectives_admitted") || !Event.EventId.IsValid() ||
        !D.ObservedEventTypes.Contains(Event.EventType) || Event.WorldTick<0 || Event.WorldTick>At) return true;
    bool Found=false; FOGWorldEvent Actual;
    if (!Store.TryReadWorldEvent(Event.EventId,Found,Actual,Error)) return false;
    if (!Found || Actual.EventId!=Event.EventId || Actual.PrimaryEntity!=Event.PrimaryEntity ||
        Actual.RelatedEntities!=Event.RelatedEntities || Actual.PayloadJson!=Event.PayloadJson ||
        Actual.WorldTick!=Event.WorldTick || Actual.EventType!=Event.EventType || Actual.bChronicleEligible) return true;
    FDocument Data;
    if (!Unpack(Actual.PayloadJson,Data,Error)) return false;
    const auto Person=Id(Data,TEXT("individual_id"));
    if (!Person.IsValid() || !Actual.RelatedEntities.Contains(Person) ||
        Actual.PrimaryEntity!=FOGIndividualAutonomyService::RuntimeIdFor(Person) ||
        (!D.PerspectiveEntities.IsEmpty() && !D.PerspectiveEntities.Contains(Person))) return true;
    FName Kind; FString Raw; int64 Revision=0;
    if (!Store.TryReadEntity(Actual.PrimaryEntity,Found,Kind,Raw,Revision,Error)) return false;
    if (!Found || Kind!=TEXT("individual_autonomy")) return true;
    FDocument Profile;
    if (!Unpack(Raw,Profile,Error)) return false;
    const auto Initiator=Id(Profile,TEXT("initiator_id")),Cause=Id(Profile,TEXT("cause_event_id"));
    const auto Admission=Child(Data,TEXT("source_provenance")),Stored=Child(Profile,TEXT("provenance"));
    if (Field(Profile,TEXT("schema"))!=TEXT("individual_autonomy.v1") ||
        Id(Profile,TEXT("enrollment_receipt_id"))!=Actual.EventId || Id(Profile,TEXT("actor_id"))!=Person ||
        Field(Profile,TEXT("created_tick"))!=LexToString(Actual.WorldTick) ||
        Field(Profile,TEXT("personal_psychology_id"))!=D.DefinitionId.ToString() ||
        Field(Data,TEXT("definition_id")).IsEmpty() || Field(Data,TEXT("definition_id"))!=Field(Profile,TEXT("definition_id")) ||
        !Cause.IsValid() || Cause!=Id(Data,TEXT("cause_event_id")) || !Initiator.IsValid() ||
        !Actual.RelatedEntities.Contains(Initiator) || !Actual.RelatedEntities.Contains(Cause) ||
        !Admission || !Stored || !OGIndividualProvenance::Same(Admission,Stored)) return true;
    bool Comparable=false,Prior=false,Permitted=false;
    if (!Store.WasEventAppendedBefore(Cause,Actual.EventId,Comparable,Prior,Error) ||
        !Independent(Store,Person,Permitted,Error)) return false;
    if (Comparable && Prior && Permitted) Actor=Person;
    return true;
}

bool Project(IOGWorldStore& Store,const UOGIntelligenceDefinition& Psychology,const FOGEntityId& Actor,
    int64 At,FOGOptionalPackageHost* Host,const FDocument& Snapshot,FString& Error)
{
    if (!Authorized(Psychology) || !Snapshot || Id(Snapshot,TEXT("perspective_id"))!=Actor) return true;
    FOGStrategicRuleContext Context;
    FDocument Profile;
    UOGIndividualAutonomyDefinition* Definition=nullptr;
    if (!OpenProfile(Store,Psychology,Actor,At,Host,Definition,Profile,Context,Error)) return false;
    if (!Definition) return true;
    bool Found=false; FOGWorldEvent Admitted; FOGEntityId Person;
    if (!Store.TryReadWorldEvent(Id(Profile,TEXT("enrollment_receipt_id")),Found,Admitted,Error)) return false;
    if (!Found) return true;
    if (!Enrollment(Store,Psychology,Admitted,At,Person,Error)) return false;
    if (Person!=Actor) return true;
    FString Binding;
    if (!Basis(Store,Profile,Context,Binding,Error)) return false;
    if (Binding.IsEmpty()) return true;
    const FRows* Known=nullptr;
    if (!Snapshot->TryGetArrayField(TEXT("knowledge"),Known) || !Known) return false;
    const auto Cause=Id(Child(Snapshot,TEXT("cause")),TEXT("event_id"));
    if (!Cause.IsValid()) return false;
    struct FConsidered
    {
        const FOGIndividualActionChoice* Action=nullptr;
        FActivity Activity;
    };
    TArray<FConsidered> Vocabulary;
    for (const auto& Goal:Definition->Objectives)
        for (const auto& Action:Goal.Actions)
        {
            OGIndividualDecision::FPolicy Policy;
            if (!Policy.Read(Action.RequirementsJson,Error)) return false;
            if (Policy.Activity.Psychology==Psychology.DefinitionId)
                Vocabulary.Add(FConsidered{&Action,MoveTemp(Policy.Activity)});
        }
    if (Vocabulary.IsEmpty()) return true;

    FRows Options; TSet<FString> Chosen;
    bool Complete=true; int64 Bytes=0;
    const int64 ByteGrant=FMath::Min(Psychology.ExecutionReadBytes,Psychology.ExecutionMemoryBytes);
    // Deal one accessible evidence row to each enabled activity in turn.
    // Restrict the worker to information it already has. Neither the actual
    // goal/eligibility conditions nor effectiveness of any course, absent
    // target existence or missing knowledge, is disclosed by a nomination.
    const uint32 Seed=GetTypeHash(Cause);
    for (int32 Round=-1;Round<Known->Num();++Round)
    {
        FDocument Fact;
        if (Round>=0)
        {
            const auto& Row=(*Known)[Round];
            if (!Row || Row->Type!=EJson::Object) return false;
            Fact=Row->AsObject();
        }
        for (int32 I=0;I<Vocabulary.Num();++I)
        {
            const auto& Description=Vocabulary[(static_cast<int64>(Seed)+I)%Vocabulary.Num()];
            const auto& Activity=Description.Activity;
            const auto& Action=*Description.Action;
            if ((Round<0)!=(Action.TargetSelection==TEXT("self"))) continue;
            FOGEntityId Target=Actor;
            FString Key;
            if (Fact)
            {
                Key=Field(Fact,TEXT("key"));
                Target=Id(Fact,TEXT("subject"));
                if (Action.TargetSelection!=TEXT("known") || !Target.IsValid() || !Id(Fact,TEXT("source_event")).IsValid() ||
                    Key.IsEmpty() || Key.Len()>=NAME_SIZE || Key==TEXT("combat.model") ||
                    (!Action.KnowledgeFactKeys.IsEmpty() && !Action.KnowledgeFactKeys.Contains(FName(*Key)))) continue;
            }
            const auto Address=ActivityKey(Activity,Target);
            if (Chosen.Contains(Address)) continue;
            bool Allowed=false;
            if (!Aware(Store,Activity,Context,Target,Allowed,Error)) return false;
            if (!Allowed) continue;
            auto Option=MakeShared<FJsonObject>();
            Option->SetStringField(TEXT("candidate_id"),Address);
            Option->SetStringField(TEXT("aim"),Activity.Aim);
            Option->SetStringField(TEXT("approach"),Activity.Approach);
            Put(Option,TEXT("target_id"),Target);
            Option->SetStringField(TEXT("basis"),Fact?TEXT("belief"):TEXT("self"));
            if (Fact)
            {
                Option->SetStringField(TEXT("fact_key"),Key);
                Put(Option,TEXT("fact_source_event_id"),Id(Fact,TEXT("source_event")));
                Option->SetStringField(TEXT("fact_updated_tick"),Field(Fact,TEXT("updated_tick")));
            }
            const int64 Size=FTCHARToUTF8(*Json(Option)).Length()+1;
            if (Size>ByteGrant-Bytes) { Complete=false; continue; }
            Options.Add(MakeShared<FJsonValueObject>(Option)); Chosen.Add(Address); Bytes+=Size;
            if (Options.Num()>=Psychology.MaximumContextFacts) { Complete=false; break; }
        }
        if (Options.Num()>=Psychology.MaximumContextFacts) break;
    }
    if (Options.IsEmpty()) return true;
    auto Agency=MakeShared<FJsonObject>();
    Agency->SetStringField(TEXT("schema"),TEXT("noworld.personal-agency.v1"));
    Agency->SetStringField(TEXT("basis_id"),Binding);
    Put(Agency,TEXT("actor_id"),Actor); Put(Agency,TEXT("cause_event_id"),Cause);
    Agency->SetArrayField(TEXT("activities"),Options);
    Agency->SetBoolField(TEXT("complete_within_perception"),Complete && Snapshot->GetBoolField(TEXT("context_complete")));
    Agency->SetBoolField(TEXT("execution_qualified"),false);
    Agency->SetBoolField(TEXT("override_permitted"),false);
    Snapshot->SetObjectField(TEXT("personal_agency"),Agency);
    return true;
}

namespace
{
FOGEntityId Address(const FString& Text)
{
    FGuid Guid;
    FGuid::ParseExact(FMD5::HashAnsiString(*Text),EGuidFormats::Digits,Guid);
    return FOGEntityId(Guid);
}
FOGEntityId Active(const FOGEntityId& Actor)
{ return Address(TEXT("noworld:personal-intention:")+Actor.ToString()); }
FOGEntityId Used(const FOGEntityId& Receipt)
{ return Address(TEXT("noworld:personal-considered:")+Receipt.ToString()); }
FOGEntityId Applied(const FOGEntityId& Action)
{ return Address(TEXT("noworld:personal-enacted:")+Action.ToString()); }

bool ReadIndex(IOGWorldStore& Store,const FOGEntityId& Key,FName Expected,const FOGEntityId& Actor,
    FDocument& Out,FString& Error)
{
    Out.Reset(); bool Found=false; FName Kind; FString Raw; int64 Revision=0;
    if (!Store.TryReadEntity(Key,Found,Kind,Raw,Revision,Error)) return false;
    if (!Found) return true;
    if (Kind!=Expected || !Unpack(Raw,Out,Error) || Id(Out,TEXT("actor_id"))!=Actor ||
        Field(Out,TEXT("schema"))!=TEXT("noworld.private-intent-address.v1") ||
        !Id(Out,TEXT("settlement_id")).IsValid() || !Id(Out,TEXT("cause_id")).IsValid())
    { if (Error.IsEmpty()) Error=TEXT("The retained personal decision has an incompatible address."); return false; }
    return true;
}

bool Earlier(IOGWorldStore& Store,const FOGEntityId& First,const FOGEntityId& Second,bool& Before,FString& Error)
{
    Before=false;
    bool Comparable=false,Prior=false;
    if (!Store.WasEventAppendedBefore(First,Second,Comparable,Prior,Error)) return false;
    Before=Comparable && Prior;
    return true;
}

bool ValidIntention(const FDocument& Decision)
{
    if (!Decision || Decision->Values.Num()!=11 || Field(Decision,TEXT("basis_id")).IsEmpty() ||
        Field(Decision,TEXT("selected_id")).IsEmpty() || Field(Decision,TEXT("alternative_id")).IsEmpty() ||
        Field(Decision,TEXT("selected_id"))==Field(Decision,TEXT("alternative_id")) ||
        Field(Decision,TEXT("proposal_digest")).IsEmpty() || Field(Decision,TEXT("critic_digest")).IsEmpty() ||
        !Id(Decision,TEXT("cause_event_id")).IsValid()) return false;
    for (const auto* Key:{TEXT("motivation"),TEXT("anticipated_change"),TEXT("tradeoff"),TEXT("reconsider_if")})
        if (Field(Decision,Key).TrimStartAndEnd().IsEmpty()) return false;
    const auto Forecast=Field(Decision,TEXT("forecast"));
    return Forecast==TEXT("success") || Forecast==TEXT("failure") || Forecast==TEXT("abort");
}
}

bool Bind(IOGWorldStore& Store,const FOGIntelligencePreparedJob& Job,const FDocument& Current,
    const FDocument& Proposal,const FDocument& State,int64 At,FString& Error)
{
    if (!Proposal->HasField(TEXT("personal_intent"))) return true;
    const auto Agency=Child(Current,TEXT("personal_agency"));
    const auto Decision=Child(Proposal,TEXT("personal_intent"));
    const auto Settlement=Id(State,TEXT("settlement_receipt_id"));
    const FRows* Activities=nullptr;
    bool Fallback=true;
    if (!Store.IsWriteTransactionActive() || !Authorized(*Job.Definition) || !Agency ||
        Field(Agency,TEXT("schema"))!=TEXT("noworld.personal-agency.v1") ||
        !ValidIntention(Decision) || Id(Agency,TEXT("actor_id"))!=Job.PerspectiveId ||
        Id(Agency,TEXT("cause_event_id"))!=Job.SourceEventId || Id(Decision,TEXT("cause_event_id"))!=Job.SourceEventId ||
        Field(Agency,TEXT("basis_id"))!=Field(Decision,TEXT("basis_id")) ||
        !Agency->TryGetArrayField(TEXT("activities"),Activities) || !Activities ||
        !Proposal->GetArrayField(TEXT("nodes")).IsEmpty() || Proposal->HasField(TEXT("authorship")) ||
        Proposal->HasField(TEXT("formal_evidence")) || Proposal->HasField(TEXT("turn_preference")) ||
        !State->TryGetBoolField(TEXT("deterministic_fallback"),Fallback) || Fallback ||
        Field(State,TEXT("status"))!=TEXT("no_action") || !Settlement.IsValid())
    { Error=TEXT("A personal intention only compares reviewed private possibilities. It cannot command gameplay."); return false; }
    FDocument Selected,Alternative;
    for (const auto& Row:*Activities)
    {
        if (!Row || Row->Type!=EJson::Object) return false;
        const auto Activity=Row->AsObject();
        if (Field(Activity,TEXT("candidate_id"))==Field(Decision,TEXT("selected_id")))
        { if (Selected) return false; Selected=Activity; }
        if (Field(Activity,TEXT("candidate_id"))==Field(Decision,TEXT("alternative_id")))
        { if (Alternative) return false; Alternative=Activity; }
    }
    if (!Selected || !Alternative || !Id(Selected,TEXT("target_id")).IsValid() || !Id(Alternative,TEXT("target_id")).IsValid())
    { Error=TEXT("Both considered alternatives must be personally grounded in the current perspective."); return false; }
    FOGWorldIndividualView Self;
    if (!FOGCharacterWorldStateService::ReadIndividualAt(Store,Job.PerspectiveId,At,Self,Error) ||
        !Self.bAvailable || Self.EntityId!=Job.PerspectiveId || !Self.LifeId.IsValid()) return false;
    Put(State,TEXT("reviewed_life_id"),Self.LifeId);
    State->SetObjectField(TEXT("reviewed_activity"),Selected);
    State->SetObjectField(TEXT("reviewed_alternative"),Alternative);

    FDocument Old;
    if (!ReadIndex(Store,Active(Job.PerspectiveId),TEXT("intelligence_personal_intent"),Job.PerspectiveId,Old,Error)) return false;
    if (Old)
    {
        // A slower answer to an earlier cause never overtakes a later one,
        // even when they share a World tick or the later one was consumed.
        bool Prior=false;
        if (!Earlier(Store,Id(Old,TEXT("cause_id")),Job.SourceEventId,Prior,Error)) return false;
        if (!Prior) return true;
    }
    auto Index=MakeShared<FJsonObject>();
    Index->SetStringField(TEXT("schema"),TEXT("noworld.private-intent-address.v1"));
    Put(Index,TEXT("actor_id"),Job.PerspectiveId); Put(Index,TEXT("settlement_id"),Settlement);
    Put(Index,TEXT("cause_id"),Job.SourceEventId);
    return Store.UpsertEntity(Active(Job.PerspectiveId),TEXT("intelligence_personal_intent"),At,Json(Index),Error);
}

namespace
{
// The address is not proof. Reopen its immutable, same-person, same-thread
// settlement and the exact original invocation accepted by the native bridge.
bool Reopen(IOGWorldStore& Store,const FDocument& Entry,const FOGEntityId& Actor,int64 At,
    FDocument& Settlement,FDocument& Decision,int64& Settled,FString& Error)
{
    Settlement.Reset(); Decision.Reset(); Settled=-1;
    const auto ReceiptId=Id(Entry,TEXT("settlement_id")),CauseId=Id(Entry,TEXT("cause_id"));
    bool Found=false; FOGWorldEvent Actual;
    if (!Store.TryReadWorldEvent(ReceiptId,Found,Actual,Error)) return false;
    if (!Found || Actual.EventType!=TEXT("intelligence.plan_settled") || Actual.EventId!=ReceiptId ||
        Actual.PrimaryEntity!=Actor || Actual.WorldTick<0 || Actual.WorldTick>At || Actual.bChronicleEligible ||
        !Actual.RelatedEntities.Contains(CauseId)) return true;
    FDocument Work;
    if (!Unpack(Actual.PayloadJson,Work,Error)) return false;
    const auto Proposal=Child(Work,TEXT("accepted_proposal")),Intent=Child(Proposal,TEXT("personal_intent"));
    const auto Job=Id(Proposal,TEXT("job_id")),Thread=Id(Work,TEXT("thread_id"));
    const auto Definition=Field(Work,TEXT("definition_id"));
    const FRows* Nodes=nullptr;
    bool Fallback=true;
    if (!ValidIntention(Intent) || !Job.IsValid() || !Thread.IsValid() || Definition.IsEmpty() ||
        Field(Work,TEXT("status"))!=TEXT("no_action") || !Work->TryGetBoolField(TEXT("deterministic_fallback"),Fallback) || Fallback ||
        Field(Work,TEXT("native_invocation_json")).IsEmpty() || Field(Work,TEXT("definition_fingerprint")).IsEmpty() ||
        Field(Work,TEXT("settled_tick"))!=LexToString(Actual.WorldTick) ||
        Id(Work,TEXT("settlement_receipt_id"))!=ReceiptId || Id(Work,TEXT("perspective_id"))!=Actor ||
        Id(Work,TEXT("source_event_id"))!=CauseId || Id(Intent,TEXT("cause_event_id"))!=CauseId ||
        Address(TEXT("noworld:intelligence:job:")+Definition+TEXT(":")+Actor.ToString()+TEXT(":")+CauseId.ToString())!=Job ||
        Address(TEXT("noworld:intelligence:thread:")+Definition+TEXT(":")+Actor.ToString())!=Thread ||
        Address(Job.ToString()+TEXT(":settled"))!=ReceiptId ||
        !Actual.RelatedEntities.Contains(Job) || !Actual.RelatedEntities.Contains(Thread) ||
        !Proposal->TryGetArrayField(TEXT("nodes"),Nodes) || !Nodes || !Nodes->IsEmpty() ||
        Proposal->HasField(TEXT("authorship")) || Proposal->HasField(TEXT("turn_preference")) ||
        Proposal->HasField(TEXT("formal_evidence")) ||
        Field(Child(Work,TEXT("reviewed_activity")),TEXT("candidate_id"))!=Field(Intent,TEXT("selected_id")) ||
        Field(Child(Work,TEXT("reviewed_alternative")),TEXT("candidate_id"))!=Field(Intent,TEXT("alternative_id"))) return true;
    FDocument Invocation;
    if (!Unpack(Field(Work,TEXT("native_invocation_json")),Invocation,Error)) return false;
    const auto Accepted=Child(Invocation,TEXT("result")),Proposed=Child(Accepted,TEXT("personal_intent"));
    if (!ValidIntention(Proposed) || Id(Accepted,TEXT("job_id"))!=Job ||
        Field(Proposal,TEXT("context_stamp")).IsEmpty() ||
        Field(Accepted,TEXT("context_stamp"))!=Field(Proposal,TEXT("context_stamp")) ||
        Field(Accepted,TEXT("context_stamp"))!=Field(Work,TEXT("context_stamp"))) return true;
    for (const auto& Pair:Intent->Values)
        if (Field(Proposed,*Pair.Key)!=Field(Intent,*Pair.Key)) return true;
    bool Prior=false;
    if (!Earlier(Store,CauseId,ReceiptId,Prior,Error)) return false;
    if (!Prior) return true;
    Settlement=Work; Decision=Intent; Settled=Actual.WorldTick;
    return true;
}
}

bool ReadPreference(IOGWorldStore& Store,const FDocument& Profile,const FOGStrategicRuleContext& Context,
    FConsideration& Out,FString& Error)
{
    Out={};
    const auto Channel=Field(Profile,TEXT("personal_psychology_id"));
    if (Channel.IsEmpty()) return true;
    const auto Actor=Context.ActorId;
    FDocument Entry,Considered;
    if (!ReadIndex(Store,Active(Actor),TEXT("intelligence_personal_intent"),Actor,Entry,Error)) return false;
    if (!Entry) return true;
    const auto Settlement=Id(Entry,TEXT("settlement_id"));
    if (!ReadIndex(Store,Used(Settlement),TEXT("intelligence_personal_considered"),Actor,Considered,Error)) return false;
    if (Considered) return true;
    Out.Actor=Actor; Out.Receipt=Settlement;
    FDocument Work,Decision;
    if (!Reopen(Store,Entry,Actor,Context.WorldTick,Work,Decision,Out.SettledTick,Error)) return false;
    if (!Work || !Decision || Field(Work,TEXT("definition_id"))!=Channel) return true;
    FString Binding; bool Current=false;
    if (!Basis(Store,Profile,Context,Binding,Error)) return false;
    if (Binding.IsEmpty() || Binding!=Field(Decision,TEXT("basis_id"))) return true;
    if (!CurrentSource(Work,Context.PackageHost,Current,Error)) return false;
    if (Current) Out.Candidate=Child(Work,TEXT("reviewed_activity"));
    return true;
}

bool Matches(IOGWorldStore& Store,const FConsideration& Preference,const FOGIndividualActionChoice& Action,
    const OGIndividualDecision::FPolicy& Policy,const FOGStrategicRuleContext& Context,bool& Preferred,FString& Error)
{
    Preferred=false;
    const auto& Activity=Policy.Activity;
    const auto& Candidate=Preference.Candidate;
    if (!Candidate || !Activity.Psychology.IsValid() || Preference.Actor!=Context.ActorId ||
        Preference.SettledTick<0 || Preference.SettledTick>Context.WorldTick ||
        Context.WorldTick-Preference.SettledTick>=Activity.ValidForTicks ||
        Id(Candidate,TEXT("target_id"))!=Context.TargetId ||
        Field(Candidate,TEXT("candidate_id"))!=ActivityKey(Activity,Context.TargetId) ||
        Field(Candidate,TEXT("aim"))!=Activity.Aim || Field(Candidate,TEXT("approach"))!=Activity.Approach) return true;
    if (Action.TargetSelection==TEXT("self"))
    {
        if (Context.ActorId!=Context.TargetId || Field(Candidate,TEXT("basis"))!=TEXT("self")) return true;
    }
    else
    {
        const auto Key=Field(Candidate,TEXT("fact_key"));
        if (Action.TargetSelection!=TEXT("known") || Field(Candidate,TEXT("basis"))!=TEXT("belief") ||
            Key.IsEmpty() || Key.Len()>=NAME_SIZE || Key==TEXT("combat.model") ||
            (!Action.KnowledgeFactKeys.IsEmpty() && !Action.KnowledgeFactKeys.Contains(FName(*Key)))) return true;
        FOGKnowledgeFactRecord Fact; bool Found=false,Visible=false;
        if (!Store.TryReadKnowledgeFact(Context.ActorId,FName(*Key),Context.TargetId,Found,Fact,Error)) return false;
        if (!Found || Fact.OwnerEntityId!=Context.ActorId || Fact.SubjectEntityId!=Context.TargetId ||
            Fact.FactKey!=FName(*Key) || Fact.SourceEventId!=Id(Candidate,TEXT("fact_source_event_id")) ||
            LexToString(Fact.UpdatedWorldTick)!=Field(Candidate,TEXT("fact_updated_tick")) ||
            Fact.UpdatedWorldTick>Context.WorldTick || Fact.LearnedWorldTick>Context.WorldTick ||
            Fact.BeliefState==TEXT("unavailable")) return true;
        if (!OGGroundedKnowledge::Verify(Store,Fact,Context.WorldTick,Visible,Error)) return false;
        if (!Visible) return true;
    }
    return Aware(Store,Activity,Context,Context.TargetId,Preferred,Error);
}

bool Consume(IOGWorldStore& Store,const FConsideration& Preference,int64 At,
    const FOGWorldEvent* ChosenStart,FString& Error)
{
    if (!Preference.Receipt.IsValid()) return true;
    if (!Store.IsWriteTransactionActive() || !Preference.Actor.IsValid()) return false;
    FDocument Entry,Seen;
    if (!ReadIndex(Store,Active(Preference.Actor),TEXT("intelligence_personal_intent"),Preference.Actor,Entry,Error) ||
        !ReadIndex(Store,Used(Preference.Receipt),TEXT("intelligence_personal_considered"),Preference.Actor,Seen,Error)) return false;
    if (!Entry || Seen || Id(Entry,TEXT("settlement_id"))!=Preference.Receipt)
    { Error=TEXT("The current personal decision changed while starting the activity."); return false; }
    PutTick(Entry,TEXT("considered_tick"),At);
    if (!Store.UpsertEntity(Used(Preference.Receipt),TEXT("intelligence_personal_considered"),At,Json(Entry),Error)) return false;
    // Expiry, ineligibility, a higher-priority duty and a blocked start all
    // consume the suggestion without inventing lived experience.
    if (!ChosenStart) return true;
    if (!Preference.Candidate || ChosenStart->EventType!=TEXT("individual.action_resolved") ||
        ChosenStart->PrimaryEntity!=FOGIndividualAutonomyService::RuntimeIdFor(Preference.Actor) ||
        ChosenStart->WorldTick!=At || !ChosenStart->RelatedEntities.Contains(Preference.Actor) ||
        !ChosenStart->RelatedEntities.Contains(Id(Preference.Candidate,TEXT("target_id")))) return false;
    FDocument Start;
    if (!Unpack(ChosenStart->PayloadJson,Start,Error) || Field(Start,TEXT("stage"))!=TEXT("start") ||
        Id(Start,TEXT("individual_id"))!=Preference.Actor || Id(Start,TEXT("target_id"))!=Id(Preference.Candidate,TEXT("target_id"))) return false;
    bool Prior=false;
    if (!Earlier(Store,Preference.Receipt,ChosenStart->EventId,Prior,Error) || !Prior) return false;
    Put(Entry,TEXT("start_id"),ChosenStart->EventId);
    Entry->SetStringField(TEXT("candidate_id"),Field(Preference.Candidate,TEXT("candidate_id")));
    FOGWorldEvent Witness; Witness.EventId=Applied(ChosenStart->EventId);
    Witness.EventType=TEXT("intelligence.personal_intent_enacted"); Witness.PrimaryEntity=Preference.Actor;
    Witness.RelatedEntities={Preference.Receipt,ChosenStart->EventId}; Witness.WorldTick=At;
    Witness.bChronicleEligible=false; Witness.PayloadJson=Json(Entry);
    return Store.AppendWorldEvent(Witness,Error);
}

bool Compare(IOGWorldStore& Store,const FOGWorldEvent& Action,const FOGEntityId& Actor,
    const FOGEntityId& Thread,int64 At,const FDocument& Feedback,FString& Error)
{
    if (!Feedback || Action.EventType!=TEXT("individual.action_resolved") || !Actor.IsValid() ||
        Action.PrimaryEntity!=FOGIndividualAutonomyService::RuntimeIdFor(Actor) || Action.WorldTick>At) return true;
    const auto Stage=Field(Feedback,TEXT("stage"));
    if (Stage!=TEXT("success") && Stage!=TEXT("failure") && Stage!=TEXT("abort")) return true;
    FDocument Outcome;
    if (!Unpack(Action.PayloadJson,Outcome,Error)) return false;
    const auto StartId=Id(Outcome,TEXT("parent_action_id"));
    if (!StartId.IsValid() || Id(Outcome,TEXT("individual_id"))!=Actor || Field(Outcome,TEXT("stage"))!=Stage) return true;
    bool Found=false; FOGWorldEvent Link;
    if (!Store.TryReadWorldEvent(Applied(StartId),Found,Link,Error)) return false;
    if (!Found || Link.EventId!=Applied(StartId) || Link.EventType!=TEXT("intelligence.personal_intent_enacted") ||
        Link.PrimaryEntity!=Actor || Link.WorldTick<0 || Link.WorldTick>Action.WorldTick || Link.bChronicleEligible ||
        !Link.RelatedEntities.Contains(StartId)) return true;
    FDocument Entry;
    if (!Unpack(Link.PayloadJson,Entry,Error)) return false;
    const auto Receipt=Id(Entry,TEXT("settlement_id"));
    if (Field(Entry,TEXT("schema"))!=TEXT("noworld.private-intent-address.v1") ||
        !Link.RelatedEntities.Contains(Receipt) || Id(Entry,TEXT("actor_id"))!=Actor ||
        Id(Entry,TEXT("start_id"))!=StartId || Field(Entry,TEXT("considered_tick"))!=LexToString(Link.WorldTick)) return true;
    FDocument Work,Decision; int64 Settled=-1;
    if (!Reopen(Store,Entry,Actor,At,Work,Decision,Settled,Error)) return false;
    if (!Decision || Id(Work,TEXT("thread_id"))!=Thread || Settled>Link.WorldTick ||
        Field(Decision,TEXT("selected_id"))!=Field(Entry,TEXT("candidate_id")) ||
        Id(Child(Work,TEXT("reviewed_activity")),TEXT("target_id"))!=Id(Outcome,TEXT("target_id"))) return true;
    FOGWorldIndividualView Current;
    if (!FOGCharacterWorldStateService::ReadIndividualAt(Store,Actor,At,Current,Error)) return false;
    if (!Current.LifeId.IsValid() || Current.LifeId!=Id(Work,TEXT("reviewed_life_id"))) return true;
    bool Prior=false,Between=false,Terminal=false;
    if (!Earlier(Store,Receipt,StartId,Prior,Error) || !Earlier(Store,StartId,Link.EventId,Between,Error) ||
        !Earlier(Store,Link.EventId,Action.EventId,Terminal,Error)) return false;
    if (!Prior || !Between || !Terminal) return true;
    // No private target history, previous reasoning or discarded alternatives
    // can leak through the outcome. A comparison is not a causal attribution.
    auto Result=MakeShared<FJsonObject>();
    Result->SetStringField(TEXT("candidate_id"),Field(Decision,TEXT("selected_id")));
    Result->SetStringField(TEXT("forecast"),Field(Decision,TEXT("forecast")));
    Result->SetStringField(TEXT("actual"),Stage);
    Result->SetBoolField(TEXT("matched"),Field(Decision,TEXT("forecast"))==Stage);
    Result->SetBoolField(TEXT("causation_established"),false);
    Put(Result,TEXT("outcome_event_id"),Action.EventId);
    Feedback->SetObjectField(TEXT("lived_comparison"),Result);
    return true;
}
}
