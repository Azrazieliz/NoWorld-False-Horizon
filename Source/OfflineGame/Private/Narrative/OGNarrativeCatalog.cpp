#include "Content/OGDefinitionLibrary.h"
#include "Narrative/OGNarrativeService.h"
#include "Narrative/OGNarrativeJson.h"
#include "Narrative/OGNarrativeFingerprint.h"
#include "Narrative/OGNarrativeSources.h"
#include "Narrative/OGNarrativeKnowledge.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "World/OGStrategicRuleExecution.h"
#include "World/OGStrategicOutcomeScope.h"
#include "Serialization/JsonSerializer.h"

namespace
{
using namespace OGNarrative;
bool Child(const FObject& O, const TCHAR* Key, FObject& Out, const FString& At, FString& Error)
{
    const auto* V = O->Values.Find(Key);
    return V && Object(*V, Out, At + TEXT(".") + Key, Error);
}
bool Predicate(const FObject& O,const TCHAR* Key,FString& Out,const FString& At,FString& Error)
{
    if (!O->HasField(Key)) return true;
    FObject Rule;
    if (!Child(O,Key,Rule,At,Error)) return false;
    Out=Write(Rule); return FOGStrategicRuleExecution::ValidatePredicate(Out,Error);
}
bool Duration(const FObject& O,const TCHAR* Key,int64& Out,const FString& At,FString& Error)
{
    if (!O->HasField(Key)) return true;
    FString Text;
    return (String(O,Key,Text,At,Error) && Decimal(Text,Out)) ||
        Fail(Error,At,TEXT("narrative duration requires an exact nonnegative canonical tick string"));
}
bool ReadSubject(const FObject& O, FOGNarrativeSubjectRule& Out, const FString& At, FString& Error)
{
    if (!Fields(O, {TEXT("entity_kind"),TEXT("actor_id"),TEXT("identity_id"),TEXT("lifecycle_state"),TEXT("state_equals")}, At, Error) ||
        !Name(O,TEXT("entity_kind"),Out.EntityKind,At,Error) ||
        !Id(O,TEXT("actor_id"),Out.ActorId,At,Error,false) || !Id(O,TEXT("identity_id"),Out.IdentityId,At,Error,false) ||
        !Name(O,TEXT("lifecycle_state"),Out.LifecycleState,At,Error,false)) return false;
    if (O->HasField(TEXT("state_equals")))
    {
        FObject M; if (!Child(O,TEXT("state_equals"),M,At,Error) || !StringMap(M,Out.StateEquals,At,Error)) return false;
    }
    return true;
}
bool ReadEvent(const FObject& O, FOGNarrativeEventRule& Out, const FString& At, FString& Error)
{
    FString Subject;
    if (!Name(O,TEXT("event_type"),Out.EventType,At,Error) || !String(O,TEXT("subject"),Subject,At,Error)) return false;
    if (!Subject.Equals(TEXT("ruler"),ESearchCase::CaseSensitive) && !Subject.Equals(TEXT("subject"),ESearchCase::CaseSensitive))
        return Fail(Error,At,TEXT("subject must be ruler or subject"));
    Out.bSubjectIsRuler = Subject.Equals(TEXT("ruler"),ESearchCase::CaseSensitive);
    if (!Boolean(O,TEXT("require_primary_subject"),Out.bRequirePrimarySubject,At,Error)) return false;
    if (O->HasField(TEXT("payload_string_equals")))
    {
        FObject Payload;
        if (!Child(O,TEXT("payload_string_equals"),Payload,At,Error) ||
            !StringMap(Payload,Out.PayloadStringEquals,At,Error)) return false;
    }
    return true;
}
bool ValidEventPayload(const FOGNarrativeEventRule& Rule)
{
    if (Rule.PayloadStringEquals.Num()>64 ||
        (Rule.EventType.IsNone() && (!Rule.PayloadStringEquals.IsEmpty() || Rule.bRequirePrimarySubject))) return false;
    for (const auto& Pair:Rule.PayloadStringEquals)
        if (!Token(Pair.Key) || Pair.Value.IsEmpty()) return false;
    return true;
}
bool ReadBranches(const FObject& O, const TCHAR* Key, TArray<FOGNarrativeBranch>& Out, const FString& At, FString& Error)
{
    const FArray* A = nullptr; if (!Array(O,Key,A,At,Error,false,64)) return false;
    for (const auto& V : *A)
    {
        FObject B; FOGNarrativeBranch R;
        if (!Object(V,B,At,Error) || !Fields(B,{TEXT("branch_id"),TEXT("value_id")},At,Error) ||
            !Id(B,TEXT("branch_id"),R.BranchId,At,Error) || !Id(B,TEXT("value_id"),R.ValueId,At,Error)) return false;
        Out.Add(MoveTemp(R));
    }
    return true;
}
bool ReadSubjectFacts(const FObject& O, const TCHAR* Key, TArray<FOGNarrativeSubjectFact>& Out,
    const FString& At, FString& Error)
{
    const FArray* Values = nullptr;
    if (!Array(O,Key,Values,At,Error,false,64)) return false;
    for (const auto& Value : *Values)
    {
        FObject ObjectValue;
        FOGNarrativeSubjectFact Fact;
        if (!Object(Value,ObjectValue,At,Error) ||
            !Fields(ObjectValue,{TEXT("fact_id"),TEXT("value_id")},At,Error) ||
            !Id(ObjectValue,TEXT("fact_id"),Fact.FactId,At,Error) ||
            !Id(ObjectValue,TEXT("value_id"),Fact.ValueId,At,Error)) return false;
        Out.Add(MoveTemp(Fact));
    }
    return true;
}

bool ValidSubjectFacts(const TArray<FOGNarrativeSubjectFact>& Facts, bool bHasSubject,
    const FString& At, FString& Error)
{
    if (Facts.Num() > 64 || (!bHasSubject && !Facts.IsEmpty()))
        return Fail(Error,At,TEXT("resident facts require a bound subject and at most 64 entries"));
    TSet<FOGContentId> Keys;
    for (const auto& Fact : Facts)
    {
        if (!Fact.FactId.IsValid() || Fact.FactId.Value.Len() > 256 || !Fact.ValueId.IsValid() ||
            Fact.FactId.Value.StartsWith(TEXT("diagnostic:")) || Fact.ValueId.Value.StartsWith(TEXT("diagnostic:")) ||
            Keys.Contains(Fact.FactId))
            return Fail(Error,At,TEXT("invalid or duplicate resident fact"));
        Keys.Add(Fact.FactId);
    }
    return true;
}

bool ReadConditions(const FObject& O, FOGNarrativeConditions& Out, const FString& At, FString& Error)
{
    if (!Fields(O,{TEXT("completed_quests"),TEXT("required_events"),TEXT("excluded_events"),TEXT("required_branches"),
        TEXT("required_discoveries"),TEXT("interactor_state_equals"),TEXT("required_subject_facts"),TEXT("required_languages"),TEXT("predicate")},At,Error) ||
        !ReadSubjectFacts(O,TEXT("required_subject_facts"),Out.RequiredSubjectFacts,At,Error) ||
        !Predicate(O,TEXT("predicate"),Out.PredicateJson,At,Error)) return false;
    const FArray* Languages=nullptr;
    if (!Array(O,TEXT("required_languages"),Languages,At,Error,false,64)) return false;
    for (const auto& Value:*Languages)
    {
        FObject Rule; FString Channel; FOGNarrativeLanguageCondition Language;
        if (!Object(Value,Rule,At,Error) ||
            !Fields(Rule,{TEXT("language_id"),TEXT("channel"),TEXT("minimum_proficiency_bps")},At,Error) ||
            !Id(Rule,TEXT("language_id"),Language.LanguageId,At,Error) ||
            !String(Rule,TEXT("channel"),Channel,At,Error) ||
            (Channel!=TEXT("spoken") && Channel!=TEXT("written")) ||
            !Integer(Rule,TEXT("minimum_proficiency_bps"),Language.MinimumProficiencyBps,At,Error,0,10000))
            return Fail(Error,At,TEXT("language condition needs an exact ID, channel and authored proficiency"));
        Language.bWritten=Channel==TEXT("written");
        Out.RequiredLanguages.Add(MoveTemp(Language));
    }
    const FArray* A = nullptr; if (!Array(O,TEXT("completed_quests"),A,At,Error,false,64)) return false;
    for (const auto& V : *A)
    {
        FString S; if (!V.IsValid() || V->Type != EJson::String || !V->TryGetString(S) || !FOGContentId(S).IsValid())
            return Fail(Error,At,TEXT("completed_quests requires content ID strings"));
        Out.CompletedQuests.Emplace(S);
    }
    for (int32 Index = 0; Index < 2; ++Index)
    {
        if (!Array(O,Index == 0 ? TEXT("required_events") : TEXT("excluded_events"),A,At,Error,false,64)) return false;
        for (const auto& V : *A)
        {
            FObject E; FOGNarrativeEventRule R;
            if (!Object(V,E,At,Error) || !Fields(E,{TEXT("event_type"),TEXT("subject"),TEXT("payload_string_equals"),TEXT("require_primary_subject")},At,Error) || !ReadEvent(E,R,At,Error)) return false;
            (Index == 0 ? Out.RequiredEvents : Out.ExcludedEvents).Add(MoveTemp(R));
        }
    }
    if (!ReadBranches(O,TEXT("required_branches"),Out.RequiredBranches,At,Error) ||
        !Array(O,TEXT("required_discoveries"),A,At,Error,false,64)) return false;
    for (const auto& Value : *A)
    {
        FString IdText;
        if (!Value.IsValid() || Value->Type != EJson::String || !Value->TryGetString(IdText))
            return Fail(Error,At,TEXT("required_discoveries requires content ID strings"));
        Out.RequiredDiscoveries.Emplace(MoveTemp(IdText));
    }
    if (O->HasField(TEXT("interactor_state_equals")))
    {
        FObject State;
        if (!Child(O,TEXT("interactor_state_equals"),State,At,Error) ||
            !StringMap(State,Out.InteractorStateEquals,At,Error)) return false;
    }
    return true;
}
bool ReadEffects(const FObject& O, FOGNarrativeEffects& Out, const FString& At, FString& Error)
{
    if (!Fields(O,{TEXT("costs"),TEXT("rewards"),TEXT("branch_locks"),TEXT("discoveries"),TEXT("witnessed_facts"),TEXT("language_teaching"),
        TEXT("gameplay_effects"),TEXT("requested_loss_bps"),TEXT("maximum_offline_loss_bps"),TEXT("protected_catastrophic_outcome")},At,Error) ||
        !ReadSubjectFacts(O,TEXT("witnessed_facts"),Out.WitnessedFacts,At,Error) ||
        !Integer(O,TEXT("requested_loss_bps"),Out.RequestedIrreversibleLossBps,At,Error,0,10000) ||
        !Integer(O,TEXT("maximum_offline_loss_bps"),Out.MaximumOfflineLossBps,At,Error,0,10000) ||
        !Boolean(O,TEXT("protected_catastrophic_outcome"),Out.bProtectedCatastrophicOutcome,At,Error)) return false;
    const FArray* Gameplay=nullptr;
    if (!Array(O,TEXT("gameplay_effects"),Gameplay,At,Error,false)) return false;
    for (const auto& Value:*Gameplay)
    {
        FObject Effect,Payload; FOGWorldStrategicEventEffect Operation;
        if (!Object(Value,Effect,At,Error) || !Fields(Effect,{TEXT("kind"),TEXT("payload")},At,Error) ||
            !Name(Effect,TEXT("kind"),Operation.Kind,At,Error) || !Child(Effect,TEXT("payload"),Payload,At,Error)) return false;
        Operation.PayloadJson=Write(Payload); Out.GameplayEffects.Add(MoveTemp(Operation));
    }
    for (int32 Index = 0; Index < 2; ++Index)
    {
        const FArray* A = nullptr;
        if (!Array(O,Index == 0 ? TEXT("costs") : TEXT("rewards"),A,At,Error,false,64)) return false;
        for (const auto& V : *A)
        {
            FObject E; FOGNarrativeResource R; FString Amount;
            if (!Object(V,E,At,Error) || !Fields(E,{TEXT("resource_id"),TEXT("display_name"),TEXT("amount")},At,Error) ||
                !Id(E,TEXT("resource_id"),R.ResourceId,At,Error) || !String(E,TEXT("display_name"),R.DisplayName,At,Error) ||
                !String(E,TEXT("amount"),Amount,At,Error)) return false;
            if (!Decimal(Amount,R.Amount,true)) return Fail(Error,At,TEXT("amount must be a positive exact int64 decimal string"));
            (Index == 0 ? Out.Costs : Out.Rewards).Add(MoveTemp(R));
        }
    }
    if (!ReadBranches(O,TEXT("branch_locks"),Out.BranchLocks,At,Error)) return false;
    const FArray* Teaching=nullptr;
    if (!Array(O,TEXT("language_teaching"),Teaching,At,Error,false,64)) return false;
    for (const auto& Value:*Teaching)
    {
        FObject Lesson; FOGNarrativeLanguageTeaching Rule;
        if (!Object(Value,Lesson,At,Error) ||
            !Fields(Lesson,{TEXT("language_id"),TEXT("spoken_proficiency_bps"),TEXT("written_proficiency_bps")},At,Error) ||
            !Id(Lesson,TEXT("language_id"),Rule.LanguageId,At,Error) ||
            !Integer(Lesson,TEXT("spoken_proficiency_bps"),Rule.AuthoredSpokenBps,At,Error,0,10000) ||
            !Integer(Lesson,TEXT("written_proficiency_bps"),Rule.AuthoredWrittenBps,At,Error,0,10000)) return false;
        Out.LanguageTeaching.Add(MoveTemp(Rule));
    }
    const FArray* Discoveries = nullptr;
    if (!Array(O,TEXT("discoveries"),Discoveries,At,Error,false,64)) return false;
    for (const auto& Value : *Discoveries)
    {
        FObject ObjectValue;
        FOGNarrativeDiscovery Discovery;
        const FString DiscoveryAt = At + TEXT(".discoveries");
        if (!Object(Value,ObjectValue,DiscoveryAt,Error) ||
            !Fields(ObjectValue,{TEXT("entry_id"),TEXT("category"),TEXT("display_name"),TEXT("summary"),
                TEXT("belief_state"),TEXT("confidence_bps")},DiscoveryAt,Error) ||
            !Id(ObjectValue,TEXT("entry_id"),Discovery.EntryId,DiscoveryAt,Error) ||
            !Name(ObjectValue,TEXT("category"),Discovery.Category,DiscoveryAt,Error) ||
            !String(ObjectValue,TEXT("display_name"),Discovery.DisplayName,DiscoveryAt,Error) ||
            !String(ObjectValue,TEXT("summary"),Discovery.Summary,DiscoveryAt,Error) ||
            !Name(ObjectValue,TEXT("belief_state"),Discovery.BeliefState,DiscoveryAt,Error) ||
            !Integer(ObjectValue,TEXT("confidence_bps"),Discovery.ConfidenceBps,DiscoveryAt,Error,0,10000))
            return false;
        Out.Discoveries.Add(MoveTemp(Discovery));
    }
    return true;
}
template<typename T, typename Reader>
bool Optional(const FObject& O, const TCHAR* Key, T& Out, Reader Read, const FString& At, FString& Error)
{
    if (!O->HasField(Key)) return true;
    FObject C; return Child(O,Key,C,At,Error) && Read(C,Out,At + TEXT(".") + Key,Error);
}
bool ValidSubject(const FOGNarrativeSubjectRule& R, bool Required, const FString& At, FString& Error)
{
    const bool HasActor = !R.ActorId.IsEmpty(), HasIdentity = !R.IdentityId.IsEmpty();
    if (!Required && !HasActor && !HasIdentity && R.EntityKind.IsNone() && R.LifecycleState.IsNone() && R.StateEquals.IsEmpty()) return true;
    if (!Token(R.EntityKind.ToString()) || HasActor == HasIdentity ||
        (HasActor && (!R.ActorId.IsValid() || R.ActorId.Value.StartsWith(TEXT("diagnostic:")))) ||
        (HasIdentity && (!R.IdentityId.IsValid() || R.IdentityId.Value.StartsWith(TEXT("diagnostic:")))) || R.StateEquals.Num() > 64)
        return Fail(Error,At,TEXT("subject requires an exact entity_kind and exactly one valid actor_id or identity_id"));
    if (HasActor && (!R.LifecycleState.IsNone() ||
        (!R.StateEquals.Contains(TEXT("life_state")) && !R.StateEquals.Contains(TEXT("lifecycle_state")))))
        return Fail(Error,At,TEXT("actor subjects require canonical life_state/lifecycle_state in state_equals"));
    if (HasIdentity && !Token(R.LifecycleState.ToString()))
        return Fail(Error,At,TEXT("manifestation subjects require an exact lifecycle_state"));
    for (const auto& P : R.StateEquals)
        if (!Token(P.Key) || P.Value.IsEmpty()) return Fail(Error,At,TEXT("invalid state_equals string predicate"));
    return true;
}
bool ValidBranches(const TArray<FOGNarrativeBranch>& Values, const FString& At, FString& Error)
{
    if (Values.Num() > 64) return Fail(Error,At,TEXT("too many branches"));
    TSet<FOGContentId> Seen;
    for (const auto& V : Values)
    {
        if (!V.BranchId.IsValid() || !V.ValueId.IsValid() || Seen.Contains(V.BranchId)) return Fail(Error,At,TEXT("invalid or duplicate branch ID"));
        Seen.Add(V.BranchId);
    }
    return true;
}
bool ValidConditions(const FOGNarrativeConditions& C, bool HasSubject, const FString& At, FString& Error)
{
    if (!C.PredicateJson.IsEmpty() && !FOGStrategicRuleExecution::ValidatePredicate(C.PredicateJson,Error)) return false;
    if (!ValidSubjectFacts(C.RequiredSubjectFacts,HasSubject,At,Error)) return false;
    if (C.CompletedQuests.Num() > 64 || C.RequiredEvents.Num() > 64 || C.ExcludedEvents.Num() > 64 ||
        C.RequiredDiscoveries.Num() > 64 || C.InteractorStateEquals.Num() > 64 ||
        !ValidBranches(C.RequiredBranches,At,Error)) return Fail(Error,At,TEXT("invalid or oversized conditions"));
    TSet<FString> Languages;
    if (C.RequiredLanguages.Num()>64) return Fail(Error,At,TEXT("too many authored language requirements"));
    for (const auto& Language:C.RequiredLanguages)
    {
        const FString Key=Language.LanguageId.ToString()+(Language.bWritten?TEXT("|written"):TEXT("|spoken"));
        if (!Language.LanguageId.IsValid() || Languages.Contains(Key) ||
            Language.MinimumProficiencyBps<0 || Language.MinimumProficiencyBps>10000)
            return Fail(Error,At,TEXT("invalid or duplicate exact language requirement"));
        Languages.Add(Key);
    }
    TSet<FOGContentId> Discoveries;
    for (const FOGContentId& Id : C.RequiredDiscoveries)
    {
        if (!IsNarrativeDiscoveryId(Id) || Discoveries.Contains(Id))
            return Fail(Error,At,TEXT("invalid or duplicate required discovery"));
        Discoveries.Add(Id);
    }
    for (const auto& Predicate : C.InteractorStateEquals)
        if (!Token(Predicate.Key) || Predicate.Value.IsEmpty())
            return Fail(Error,At,TEXT("invalid canonical interactor state predicate"));
    TSet<FOGContentId> Quests;
    for (const auto& Q : C.CompletedQuests)
    {
        if (!Q.IsValid() || Quests.Contains(Q)) return Fail(Error,At,TEXT("invalid or duplicate completed quest"));
        Quests.Add(Q);
    }
    TSet<FString> Required;
    for (int32 Index = 0; Index < 2; ++Index)
    {
        TSet<FString> Seen;
        for (const auto& E : Index == 0 ? C.RequiredEvents : C.ExcludedEvents)
        {
            FString Key = FString(E.bSubjectIsRuler ? TEXT("ruler:") : TEXT("subject:")) + E.EventType.ToString().ToLower();
            TArray<FString> Fields;
            Key+=E.bRequirePrimarySubject ? TEXT("|primary") : TEXT("|participant");
            E.PayloadStringEquals.GetKeys(Fields); Fields.Sort();
            for (const FString& Field:Fields)
            {
                const FString& Value=E.PayloadStringEquals.FindChecked(Field);
                Key+=TEXT("|")+LexToString(Field.Len())+TEXT(":")+Field+LexToString(Value.Len())+TEXT(":")+Value;
            }
            if (!Token(E.EventType.ToString()) || !ValidEventPayload(E) ||
                (!E.bSubjectIsRuler && !HasSubject) || Seen.Contains(Key) || (Index == 1 && Required.Contains(Key)))
                return Fail(Error,At,TEXT("invalid, duplicate, unbound or contradictory event condition"));
            Seen.Add(Key);
        }
        if (Index == 0) Required = MoveTemp(Seen);
    }
    return true;
}
bool ValidEffects(const FOGNarrativeEffects& E, const FOGNarrativeConditions& C, const FString& At, FString& Error)
{
    if (E.RequestedIrreversibleLossBps<0 || E.RequestedIrreversibleLossBps>10000 ||
        E.MaximumOfflineLossBps<0 || E.MaximumOfflineLossBps>10000) return Fail(Error,At,TEXT("invalid authored consequence assessment"));
    for (const auto& Effect:E.GameplayEffects)
    {
        FObject Payload;
        if (Effect.Kind.IsNone() || !ReadObject(Effect.PayloadJson,Payload,Error)) return false;
        if (Effect.Kind==TEXT("territorial_outcomes") || Effect.Kind==TEXT("facility_outcomes"))
        {
            const FArray* Outcomes=nullptr;
            if (!Array(Payload,TEXT("outcomes"),Outcomes,At,Error,true)) return false;
            FString Json; FJsonSerializer::Serialize(*Outcomes,TJsonWriterFactory<>::Create(&Json));
            bool Destructive=false;
            if (!FOGStrategicOutcomeScope::HasDestructiveOutcome(Json,Destructive,Error)) return false;
            if (Destructive && E.RequestedIrreversibleLossBps==0)
                return Fail(Error,At,TEXT("destructive narrative effects require authored offline loss assessment"));
        }
    }
    if (!ValidBranches(E.BranchLocks,At,Error) || !ValidateDiscoveries(E.Discoveries,At,Error)) return false;
    TSet<FOGContentId> Taught;
    if (E.LanguageTeaching.Num()>64) return Fail(Error,At,TEXT("too many authored language lessons"));
    for (const auto& Lesson:E.LanguageTeaching)
    {
        if (!Lesson.LanguageId.IsValid() || Taught.Contains(Lesson.LanguageId) ||
            Lesson.AuthoredSpokenBps<0 || Lesson.AuthoredSpokenBps>10000 ||
            Lesson.AuthoredWrittenBps<0 || Lesson.AuthoredWrittenBps>10000 ||
            (Lesson.AuthoredSpokenBps==0 && Lesson.AuthoredWrittenBps==0))
            return Fail(Error,At,TEXT("language lesson needs distinct exact language and explicit effective proficiency"));
        Taught.Add(Lesson.LanguageId);
    }
    for (const auto* List : {&E.Costs,&E.Rewards})
    {
        if (List->Num() > 64) return Fail(Error,At,TEXT("too many resources"));
        TSet<FOGContentId> Seen;
        for (const auto& R : *List)
        {
            if (!R.ResourceId.IsValid() || R.DisplayName.TrimStartAndEnd().IsEmpty() || R.Amount <= 0 || Seen.Contains(R.ResourceId)) return Fail(Error,At,TEXT("invalid, unlabeled, nonpositive or duplicate canonical resource"));
            Seen.Add(R.ResourceId);
        }
    }
    for (const auto& Cost : E.Costs)
        for (const auto& Reward : E.Rewards)
            if (Cost.ResourceId == Reward.ResourceId && !Cost.DisplayName.Equals(Reward.DisplayName,ESearchCase::CaseSensitive))
                return Fail(Error,At,TEXT("cost/reward labels for the same resource must agree"));
    for (const auto& Lock : E.BranchLocks)
        for (const auto& Need : C.RequiredBranches)
            if (Lock.BranchId == Need.BranchId && Lock.ValueId != Need.ValueId) return Fail(Error,At,TEXT("effects contradict required immutable branch"));
    return true;
}
}

bool FOGNarrativeCatalog::LoadInstalled(FOGNarrativeCatalog& Out, FString& Error)
{
    Out = FOGNarrativeCatalog(); Error.Reset(); FString Json;
    const FString Path = FPaths::Combine(FPaths::ProjectContentDir(),TEXT("NoWorld/Narrative/NarrativeCatalog.json"));
    FFileHelper::LoadFileToString(Json, *Path);
    FString Merged;
    if (!UOGDefinitionLibrary::LoadCatalog(TEXT("narrative"),Json,Merged,Error)) return false;
    Json=MoveTemp(Merged);
    if (!Parse(Json,Out,Error)) { Error = Path + TEXT(": ") + Error; return false; }
    return true;
}
namespace
{
// Parse the same strict source fields in both paths. A single package is
// not necessarily a self-contained playable catalog: its prerequisites
// can legitimately be defined by an already installed dependency.
bool ParseNarrativeEntries(const FString& Json,FOGNarrativeCatalog& Out,FString& Error)
{
    using namespace OGNarrative;
    Out = FOGNarrativeCatalog(); Error.Reset(); FObject Root; FString Schema;
    if (!ReadObject(Json,Root,Error) || !Fields(Root,{TEXT("schema"),TEXT("quests"),TEXT("dialogues")},TEXT("catalog"),Error) ||
        !String(Root,TEXT("schema"),Schema,TEXT("catalog"),Error)) return false;
    if (!Schema.Equals(TEXT("noworld.narrative.v1"),ESearchCase::CaseSensitive)) return Fail(Error,TEXT("schema"),TEXT("expected noworld.narrative.v1"));
    FOGNarrativeCatalog Parsed; const FArray* A = nullptr;
    if (!Array(Root,TEXT("quests"),A,TEXT("catalog"),Error,true)) return false;
    for (const auto& V : *A)
    {
        FObject O; FOGNarrativeQuestDefinition Q;
        const FString At = TEXT("quest");
        if (!Object(V,O,At,Error) || !Fields(O,{TEXT("quest_id"),TEXT("display_name"),TEXT("description"),TEXT("subject"),TEXT("allow_remote_completion"),TEXT("conditions"),TEXT("accept_effects"),TEXT("completion_effects"),TEXT("objectives"),TEXT("expires_on"),TEXT("guidance"),
            TEXT("automatic_progress"),TEXT("automatic_completion"),TEXT("review_world_ticks"),TEXT("deadline_world_ticks"),TEXT("deadline_outcome_id"),TEXT("outcomes"),TEXT("allow_abandon"),TEXT("abandon_effects"),TEXT("allow_standard_completion")},At,Error) ||
            !Id(O,TEXT("quest_id"),Q.QuestId,At,Error) || !String(O,TEXT("display_name"),Q.DisplayName,At,Error) ||
            !String(O,TEXT("description"),Q.Description,At,Error,false,true) ||
            !Boolean(O,TEXT("allow_remote_completion"),Q.bAllowRemoteCompletion,At,Error) ||
            !Optional(O,TEXT("subject"),Q.Subject,ReadSubject,At,Error) || !Optional(O,TEXT("conditions"),Q.Conditions,ReadConditions,At,Error) ||
            !Optional(O,TEXT("accept_effects"),Q.AcceptEffects,ReadEffects,At,Error) || !Optional(O,TEXT("completion_effects"),Q.CompletionEffects,ReadEffects,At,Error) ||
            !Optional(O,TEXT("abandon_effects"),Q.AbandonEffects,ReadEffects,At,Error) ||
            !Boolean(O,TEXT("automatic_progress"),Q.bAutomaticProgress,At,Error) ||
            !Boolean(O,TEXT("automatic_completion"),Q.bAutomaticCompletion,At,Error) ||
            !Boolean(O,TEXT("allow_abandon"),Q.bAllowAbandon,At,Error) ||
            !Boolean(O,TEXT("allow_standard_completion"),Q.bAllowStandardCompletion,At,Error) ||
            !Duration(O,TEXT("review_world_ticks"),Q.AutomaticReviewWorldTicks,At,Error) ||
            !Duration(O,TEXT("deadline_world_ticks"),Q.DeadlineWorldTicks,At,Error) ||
            !Id(O,TEXT("deadline_outcome_id"),Q.DeadlineOutcomeId,At,Error,false)) return false;
        const FArray* Outcomes=nullptr;
        if (!Array(O,TEXT("outcomes"),Outcomes,At,Error,false)) return false;
        for (const auto& Value:*Outcomes)
        {
            FObject Row; FOGNarrativeQuestOutcome Outcome;
            if (!Object(Value,Row,At,Error) || !Fields(Row,{TEXT("outcome_id"),TEXT("status"),TEXT("summary"),TEXT("choice_text"),TEXT("priority"),
                TEXT("automatic"),TEXT("require_mandatory_objectives"),TEXT("conditions"),TEXT("effects")},At,Error) ||
                !Id(Row,TEXT("outcome_id"),Outcome.OutcomeId,At,Error) || !Name(Row,TEXT("status"),Outcome.Status,At,Error) ||
                !String(Row,TEXT("summary"),Outcome.Summary,At,Error) || !Integer(Row,TEXT("priority"),Outcome.Priority,At,Error,MIN_int32,MAX_int32) ||
                !String(Row,TEXT("choice_text"),Outcome.ChoiceText,At,Error,false) ||
                !Boolean(Row,TEXT("automatic"),Outcome.bAutomatic,At,Error) ||
                !Boolean(Row,TEXT("require_mandatory_objectives"),Outcome.bRequireMandatoryObjectives,At,Error) ||
                !Optional(Row,TEXT("conditions"),Outcome.Conditions,ReadConditions,At,Error) ||
                !Optional(Row,TEXT("effects"),Outcome.Effects,ReadEffects,At,Error)) return false;
            Q.Outcomes.Add(MoveTemp(Outcome));
        }
        if (O->HasField(TEXT("guidance")))
        {
            FObject Guidance;
            FString LocationText; FGuid Location;
            const FString GuidanceAt=At+TEXT(".guidance");
            if (!Child(O,TEXT("guidance"),Guidance,At,Error) ||
                !Fields(Guidance,{TEXT("location_id"),TEXT("known_location_label"),TEXT("clue")},GuidanceAt,Error) ||
                !String(Guidance,TEXT("location_id"),LocationText,GuidanceAt,Error) ||
                !FGuid::ParseExact(LocationText,EGuidFormats::DigitsWithHyphens,Location) || !Location.IsValid() ||
                !String(Guidance,TEXT("known_location_label"),Q.Guidance.ExactLocationLabel,GuidanceAt,Error) ||
                !String(Guidance,TEXT("clue"),Q.Guidance.Clue,GuidanceAt,Error))
                return Fail(Error,GuidanceAt,TEXT("valid exact Location and separate authored clue/known label required"));
            Q.Guidance.ExactLocationId=FOGEntityId(Location);
        }
        if (O->HasField(TEXT("expires_on")))
        {
            FObject Expiration;
            const FString ExpirationAt = At + TEXT(".expires_on");
            if (!Child(O,TEXT("expires_on"),Expiration,At,Error) ||
                !Fields(Expiration,{TEXT("event_type"),TEXT("subject"),TEXT("outcome"),TEXT("payload_string_equals"),TEXT("require_primary_subject")},ExpirationAt,Error) ||
                !ReadEvent(Expiration,Q.ExpirationEvent,ExpirationAt,Error)) return false;
            if (Expiration->HasField(TEXT("outcome")))
            {
                FString Outcome;
                if (!String(Expiration,TEXT("outcome"),Outcome,ExpirationAt,Error) ||
                    Outcome!=TEXT("resolved_by_world"))
                    return Fail(Error,ExpirationAt,TEXT("unsupported authored closure outcome"));
                Q.bWorldResolvesOnExpiration=true;
            }
        }
        const FArray* Objectives = nullptr; if (!Array(O,TEXT("objectives"),Objectives,At,Error,true,64)) return false;
        for (const auto& Item : *Objectives)
        {
            FObject R; FOGNarrativeObjective Objective;
            if (!Object(Item,R,At,Error) || !Fields(R,{TEXT("objective_id"),TEXT("display_name"),TEXT("event_type"),TEXT("subject"),TEXT("required_count"),TEXT("allow_historical_events"),TEXT("payload_string_equals"),TEXT("require_primary_subject"),TEXT("optional"),TEXT("requires_objectives"),TEXT("eligibility")},At,Error) ||
                !Id(R,TEXT("objective_id"),Objective.ObjectiveId,At,Error) || !String(R,TEXT("display_name"),Objective.DisplayName,At,Error) ||
                !ReadEvent(R,Objective.Event,At,Error) || !Integer(R,TEXT("required_count"),Objective.RequiredCount,At,Error,1,1000) ||
                !Boolean(R,TEXT("allow_historical_events"),Objective.bAllowHistoricalEvents,At,Error) ||
                !Boolean(R,TEXT("optional"),Objective.bOptional,At,Error) || !Predicate(R,TEXT("eligibility"),Objective.EligibilityJson,At,Error)) return false;
            const FArray* Earlier=nullptr;
            if (!Array(R,TEXT("requires_objectives"),Earlier,At,Error,false,64)) return false;
            for (const auto& Value:*Earlier)
            { FString Id; if (!Value->TryGetString(Id) || !FOGContentId(Id).IsValid()) return false; Objective.RequiredEarlierObjectives.Add(FOGContentId(Id)); }
            Q.Objectives.Add(MoveTemp(Objective));
        }
        Parsed.Quests.Add(MoveTemp(Q));
    }
    if (!Array(Root,TEXT("dialogues"),A,TEXT("catalog"),Error,true)) return false;
    for (const auto& V : *A)
    {
        FObject O; FOGNarrativeDialogueDefinition D; const FString At = TEXT("dialogue");
        if (!Object(V,O,At,Error) || !Fields(O,{TEXT("dialogue_id"),TEXT("display_name"),TEXT("subject"),TEXT("conditions"),TEXT("entry_node_id"),TEXT("nodes"),TEXT("interrupted_when"),TEXT("interruption_effects"),TEXT("review_world_ticks")},At,Error) ||
            !Id(O,TEXT("dialogue_id"),D.DialogueId,At,Error) || !String(O,TEXT("display_name"),D.DisplayName,At,Error) ||
            !Optional(O,TEXT("subject"),D.Subject,ReadSubject,At,Error) || !Optional(O,TEXT("conditions"),D.Conditions,ReadConditions,At,Error) ||
            !Id(O,TEXT("entry_node_id"),D.EntryNodeId,At,Error) || !Predicate(O,TEXT("interrupted_when"),D.InterruptedWhenJson,At,Error) ||
            !Optional(O,TEXT("interruption_effects"),D.InterruptionEffects,ReadEffects,At,Error) ||
            !Duration(O,TEXT("review_world_ticks"),D.AutomaticReviewWorldTicks,At,Error)) return false;
        const FArray* Nodes = nullptr; if (!Array(O,TEXT("nodes"),Nodes,At,Error,true,128)) return false;
        for (const auto& Item : *Nodes)
        {
            FObject R; FOGNarrativeNodeDefinition N;
            if (!Object(Item,R,At,Error) || !Fields(R,{TEXT("node_id"),TEXT("text"),TEXT("terminal"),TEXT("choices"),TEXT("subject_decides"),TEXT("decision_delay_world_ticks"),TEXT("retry_decision_world_ticks")},At,Error) ||
                !Id(R,TEXT("node_id"),N.NodeId,At,Error) || !String(R,TEXT("text"),N.Text,At,Error) || !Boolean(R,TEXT("terminal"),N.bTerminal,At,Error) ||
                !Boolean(R,TEXT("subject_decides"),N.bSubjectDecides,At,Error) ||
                !Duration(R,TEXT("decision_delay_world_ticks"),N.DecisionDelayWorldTicks,At,Error) ||
                !Duration(R,TEXT("retry_decision_world_ticks"),N.RetryDecisionWorldTicks,At,Error)) return false;
            const FArray* Choices = nullptr; if (!Array(R,TEXT("choices"),Choices,At,Error,true,64)) return false;
            for (const auto& ItemChoice : *Choices)
            {
                FObject C; FOGNarrativeChoiceDefinition Choice;
                if (!Object(ItemChoice,C,At,Error) || !Fields(C,{TEXT("choice_id"),TEXT("text"),TEXT("next_node_id"),TEXT("conditions"),TEXT("effects"),TEXT("autonomous_when"),TEXT("autonomous_priority")},At,Error) ||
                    !Id(C,TEXT("choice_id"),Choice.ChoiceId,At,Error) || !String(C,TEXT("text"),Choice.Text,At,Error) ||
                    !Id(C,TEXT("next_node_id"),Choice.NextNodeId,At,Error) || !Optional(C,TEXT("conditions"),Choice.Conditions,ReadConditions,At,Error) ||
                    !Optional(C,TEXT("effects"),Choice.Effects,ReadEffects,At,Error) ||
                    !Predicate(C,TEXT("autonomous_when"),Choice.AutonomousWhenJson,At,Error) ||
                    !Integer(C,TEXT("autonomous_priority"),Choice.AutonomousPriority,At,Error,MIN_int32,MAX_int32)) return false;
                N.Choices.Add(MoveTemp(Choice));
            }
            D.Nodes.Add(MoveTemp(N));
        }
        Parsed.Dialogues.Add(MoveTemp(D));
    }
    Out = MoveTemp(Parsed); return true;
}
}

bool FOGNarrativeCatalog::Parse(const FString& Json,FOGNarrativeCatalog& Out,FString& Error)
{
    Out={};
    FOGNarrativeCatalog Parsed;
    if (!ParseNarrativeEntries(Json,Parsed,Error) || !Validate(Parsed,Error)) return false;
    Out=MoveTemp(Parsed); return true;
}

bool OGNarrative::LoadNarrativeSources(FOGNarrativeCatalog& Merged,
    TMap<FOGContentId,FInstalledNarrativeSource>& Sources,FString& Error)
{
    Merged={}; Sources.Reset();
    // LoadInstalled validates the entire merged dependency graph including
    // uniqueness, branch constraints and completed-quest prerequisites.
    if (!FOGNarrativeCatalog::LoadInstalled(Merged,Error)) return false;
    auto* Registry=UOGDefinitionLibrary::Get();
    if (!Registry) return true;
    const auto Revision=Registry->GetRevision();
    TArray<FOGPublishedCatalogFragment> Fragments;
    Registry->ListPublishedCatalogFragments(TEXT("narrative"),Fragments);
    if (Fragments.IsEmpty()) return Revision==Registry->GetRevision();
    TMap<FOGContentId,const FOGNarrativeQuestDefinition*> Quests;
    TMap<FOGContentId,const FOGNarrativeDialogueDefinition*> Dialogues;
    for (const auto& Q:Merged.Quests) Quests.Add(Q.QuestId,&Q);
    for (const auto& D:Merged.Dialogues) Dialogues.Add(D.DialogueId,&D);
    for (const auto& Fragment:Fragments)
    {
        FOGNarrativeCatalog Rows;
        if (!ParseNarrativeEntries(Fragment.Json,Rows,Error)) return false;
        const FString DigestOfSource=Digest(Fragment.Json);
        auto Bind=[&](const FOGContentId& Id,const auto& Row,const auto* Installed)
        {
            if (!Installed || Sources.Contains(Id) || DefinitionHash(*Installed)!=DefinitionHash(Row))
                return Fail(Error,TEXT("narrative"),TEXT("a source member does not match its unique installed definition"));
            auto& Address=Sources.Add(Id);
            Address.Definition=DefinitionHash(Row);
            Address.Owner=Fragment.Owner.ToString();
            Address.Fragment=DigestOfSource;
            return true;
        };
        for (const auto& Row:Rows.Quests)
            if (!Bind(Row.QuestId,Row,Quests.FindRef(Row.QuestId))) return false;
        for (const auto& Row:Rows.Dialogues)
            if (!Bind(Row.DialogueId,Row,Dialogues.FindRef(Row.DialogueId))) return false;
    }
    if (Registry!=UOGDefinitionLibrary::Get() || Registry->GetRevision()!=Revision)
        return Fail(Error,TEXT("narrative"),TEXT("published narrative sources changed during review"));
    return true;
}

bool FOGNarrativeCatalog::Validate(const FOGNarrativeCatalog& Catalog, FString& Error)
{
    using namespace OGNarrative;
    Error.Reset();
    if (Catalog.Quests.Num() > 1000 || Catalog.Dialogues.Num() > 1000) return Fail(Error,TEXT("catalog"),TEXT("too many definitions"));
    TMap<FOGContentId,const FOGNarrativeQuestDefinition*> Quests; TSet<FOGContentId> ContentIds;
    for (const auto& Q : Catalog.Quests)
    {
        const FString At = Q.QuestId.Value;
        const bool HasSubject = !Q.Subject.ActorId.IsEmpty() || !Q.Subject.IdentityId.IsEmpty();
        if (!Q.QuestId.IsValid() || Q.DisplayName.TrimStartAndEnd().IsEmpty() || ContentIds.Contains(Q.QuestId) ||
            Q.Objectives.IsEmpty() || Q.Objectives.Num() > 64) return Fail(Error,At,TEXT("quest needs a unique ID, name and 1..64 objectives"));
        if (!ValidSubject(Q.Subject,false,At,Error) || !ValidConditions(Q.Conditions,HasSubject,At,Error) ||
            !ValidSubjectFacts(Q.AcceptEffects.WitnessedFacts,HasSubject,At,Error) ||
            !ValidSubjectFacts(Q.CompletionEffects.WitnessedFacts,HasSubject && !Q.bAllowRemoteCompletion,At,Error) ||
            !ValidEffects(Q.AcceptEffects,Q.Conditions,At,Error) || !ValidEffects(Q.CompletionEffects,Q.Conditions,At,Error)) return false;
        if (Q.AutomaticReviewWorldTicks<0 || Q.DeadlineWorldTicks<0 ||
            ((Q.DeadlineWorldTicks>0)!=Q.DeadlineOutcomeId.IsValid()) ||
            !ValidEffects(Q.AbandonEffects,FOGNarrativeConditions(),At,Error) ||
            !ValidSubjectFacts(Q.AbandonEffects.WitnessedFacts,false,At,Error))
            return Fail(Error,At,TEXT("automatic quests require authored review/deadline timing and explicit terminal outcomes"));
        if (!Q.bAllowStandardCompletion && (Q.bAutomaticCompletion || Q.Outcomes.IsEmpty()))
            return Fail(Error,At,TEXT("alternative-only quests require explicit resolutions, not ordinary automatic completion"));
        TSet<FOGContentId> OutcomeIds;
        TSet<FString> PublicChoices;
        for (const auto& Outcome:Q.Outcomes)
        {
            if (!Outcome.OutcomeId.IsValid() || OutcomeIds.Contains(Outcome.OutcomeId) || Outcome.Summary.IsEmpty() ||
                (Outcome.Status!=TEXT("completed") && Outcome.Status!=TEXT("failed") && Outcome.Status!=TEXT("resolved_by_world")) ||
                !ValidConditions(Outcome.Conditions,HasSubject,At,Error) ||
                !ValidEffects(Outcome.Effects,Outcome.Conditions,At,Error) ||
                !ValidSubjectFacts(Outcome.Effects.WitnessedFacts,false,At,Error))
                return Fail(Error,At,TEXT("quest outcome requires distinct identity, actual conditions, status and authored effects"));
            if (!Outcome.ChoiceText.IsEmpty())
            {
                const FString Label=Outcome.ChoiceText.TrimStartAndEnd();
                if (Label.IsEmpty() || Outcome.bAutomatic || Outcome.OutcomeId==Q.DeadlineOutcomeId ||
                    PublicChoices.Contains(Label))
                    return Fail(Error,At,TEXT("public quest actions require distinct player choices, not automatic outcomes"));
                PublicChoices.Add(Label);
            }
            OutcomeIds.Add(Outcome.OutcomeId);
        }
        if (Q.DeadlineOutcomeId.IsValid() && !OutcomeIds.Contains(Q.DeadlineOutcomeId))
            return Fail(Error,At,TEXT("quest deadline refers to an absent authored outcome"));
        if (Q.Guidance.ExactLocationId.IsValid() ?
                (Q.Guidance.ExactLocationLabel.TrimStartAndEnd().IsEmpty() || Q.Guidance.Clue.TrimStartAndEnd().IsEmpty()) :
                (!Q.Guidance.ExactLocationLabel.IsEmpty() || !Q.Guidance.Clue.IsEmpty()))
            return Fail(Error,Q.QuestId.Value,TEXT("quest guidance requires a real Location and distinct clue/known-label authoring"));
        if (Q.bWorldResolvesOnExpiration && Q.ExpirationEvent.EventType.IsNone())
            return Fail(Error,Q.QuestId.Value,TEXT("a World resolution requires its actual canonical cause rule"));
        if (!ValidEventPayload(Q.ExpirationEvent) ||
            (!Q.ExpirationEvent.EventType.IsNone() &&
             (!Token(Q.ExpirationEvent.EventType.ToString()) || (!Q.ExpirationEvent.bSubjectIsRuler && !HasSubject))))
            return Fail(Error,At,TEXT("expiration event needs an exact event type and bound subject"));
        for (const auto& A : Q.AcceptEffects.BranchLocks)
            for (const auto& B : Q.CompletionEffects.BranchLocks)
                if (A.BranchId == B.BranchId && A.ValueId != B.ValueId) return Fail(Error,At,TEXT("acceptance and completion lock incompatible branches"));
        TSet<FOGContentId> Objectives;
        for (const auto& O : Q.Objectives)
        {
            if (!O.ObjectiveId.IsValid() || O.DisplayName.TrimStartAndEnd().IsEmpty() || !Token(O.Event.EventType.ToString()) ||
                !ValidEventPayload(O.Event) || (!O.Event.bSubjectIsRuler && !HasSubject) || O.RequiredCount < 1 || O.RequiredCount > 1000 || Objectives.Contains(O.ObjectiveId))
                return Fail(Error,At,TEXT("invalid or duplicate objective; event subject must be bound"));
            if (!O.EligibilityJson.IsEmpty() && !FOGStrategicRuleExecution::ValidatePredicate(O.EligibilityJson,Error)) return false;
            TSet<FOGContentId> Earlier;
            for (const auto& Need:O.RequiredEarlierObjectives)
            {
                if (!Objectives.Contains(Need) || Earlier.Contains(Need))
                    return Fail(Error,At,TEXT("objective prerequisites must identify distinct earlier authored objectives"));
                Earlier.Add(Need);
            }
            Objectives.Add(O.ObjectiveId);
        }
        ContentIds.Add(Q.QuestId); Quests.Add(Q.QuestId,&Q);
    }
    auto Refs = [&](const FOGNarrativeConditions& C, const FString& At)
    {
        for (const auto& Id : C.CompletedQuests)
            if (!Quests.Contains(Id)) return Fail(Error,At,TEXT("unknown completed quest reference: ") + Id.Value);
        return true;
    };
    TMap<FOGContentId,int32> Pending; TMap<FOGContentId,TArray<FOGContentId>> Children; TArray<FOGContentId> Ready;
    for (const auto& Q : Catalog.Quests)
    {
        if (!Refs(Q.Conditions,Q.QuestId.Value)) return false;
        for (const auto& Outcome:Q.Outcomes) if (!Refs(Outcome.Conditions,Q.QuestId.Value)) return false;
        Pending.Add(Q.QuestId,Q.Conditions.CompletedQuests.Num());
        if (Q.Conditions.CompletedQuests.IsEmpty()) Ready.Add(Q.QuestId);
        for (const auto& Id : Q.Conditions.CompletedQuests) Children.FindOrAdd(Id).Add(Q.QuestId);
    }
    for (int32 I = 0; I < Ready.Num(); ++I)
        if (const auto* List = Children.Find(Ready[I]))
            for (const auto& Id : *List) if (--Pending.FindChecked(Id) == 0) Ready.Add(Id);
    if (Ready.Num() != Catalog.Quests.Num()) return Fail(Error,TEXT("quests"),TEXT("completed_quests prerequisite cycle"));
    for (const auto& D : Catalog.Dialogues)
    {
        const FString At = D.DialogueId.Value;
        if (!D.DialogueId.IsValid() || ContentIds.Contains(D.DialogueId) || D.DisplayName.TrimStartAndEnd().IsEmpty() ||
            D.Nodes.IsEmpty() || D.Nodes.Num() > 128 || !ValidSubject(D.Subject,true,At,Error) ||
            !ValidConditions(D.Conditions,true,At,Error) || !Refs(D.Conditions,At)) return Fail(Error,At,TEXT("invalid dialogue definition or subject/conditions"));
        if (D.AutomaticReviewWorldTicks<0 ||
            (!D.InterruptedWhenJson.IsEmpty() && !FOGStrategicRuleExecution::ValidatePredicate(D.InterruptedWhenJson,Error)) ||
            !ValidEffects(D.InterruptionEffects,FOGNarrativeConditions(),At,Error) ||
            !ValidSubjectFacts(D.InterruptionEffects.WitnessedFacts,false,At,Error)) return false;
        ContentIds.Add(D.DialogueId);
        TMap<FOGContentId,const FOGNarrativeNodeDefinition*> Nodes; TSet<FOGContentId> Choices;
        for (const auto& N : D.Nodes)
        {
            if (!N.NodeId.IsValid() || Nodes.Contains(N.NodeId) || N.Text.TrimStartAndEnd().IsEmpty() ||
                N.Choices.Num() > 64 || (N.bTerminal ? !N.Choices.IsEmpty() : N.Choices.IsEmpty())) return Fail(Error,At,TEXT("invalid node, duplicate node or terminal/choices mismatch"));
            if (N.DecisionDelayWorldTicks<0 || N.RetryDecisionWorldTicks<0 ||
                (N.bTerminal && N.bSubjectDecides) ||
                (!N.bSubjectDecides && (N.DecisionDelayWorldTicks!=0 || N.RetryDecisionWorldTicks!=0)))
                return Fail(Error,At,TEXT("automatic narrative decisions require an actual nonterminal deciding subject"));
            Nodes.Add(N.NodeId,&N);
            for (const auto& C : N.Choices)
            {
                if (!C.ChoiceId.IsValid() || Choices.Contains(C.ChoiceId) || C.Text.TrimStartAndEnd().IsEmpty() ||
                    !C.NextNodeId.IsValid() || !ValidConditions(C.Conditions,true,At,Error) ||
                    !ValidSubjectFacts(C.Effects.WitnessedFacts,true,At,Error) ||
                    !ValidEffects(C.Effects,C.Conditions,At,Error) || !Refs(C.Conditions,At))
                    return Fail(Error,At,TEXT("invalid or duplicate dialogue choice"));
                if ((!C.AutonomousWhenJson.IsEmpty() && !FOGStrategicRuleExecution::ValidatePredicate(C.AutonomousWhenJson,Error)) ||
                    (N.bSubjectDecides && C.AutonomousWhenJson.IsEmpty()))
                    return Fail(Error,At,TEXT("subject decisions require explicit canonical eligibility for each authored choice"));
                Choices.Add(C.ChoiceId);
                for (const auto& Required : D.Conditions.RequiredBranches)
                    for (const auto& Lock : C.Effects.BranchLocks)
                        if (Required.BranchId == Lock.BranchId && Required.ValueId != Lock.ValueId) return Fail(Error,At,TEXT("choice contradicts dialogue branch condition"));
            }
        }
        if (!Nodes.Contains(D.EntryNodeId)) return Fail(Error,At,TEXT("missing entry node"));
        TArray<FOGContentId> Reachable{D.EntryNodeId}; TSet<FOGContentId> Seen; Seen.Add(D.EntryNodeId);
        TMap<FOGContentId,int32> InDegree;
        for (const auto& N : D.Nodes) InDegree.Add(N.NodeId,0);
        for (const auto& N : D.Nodes)
            for (const auto& C : N.Choices)
            {
                int32* Degree = InDegree.Find(C.NextNodeId);
                if (!Degree) return Fail(Error,At,TEXT("choice references an unknown next node"));
                ++*Degree;
            }
        for (int32 I = 0; I < Reachable.Num(); ++I)
            for (const auto& C : Nodes.FindChecked(Reachable[I])->Choices)
                if (!Seen.Contains(C.NextNodeId)) { Seen.Add(C.NextNodeId); Reachable.Add(C.NextNodeId); }
        if (Seen.Num() != Nodes.Num()) return Fail(Error,At,TEXT("unreachable dialogue node"));
        TArray<FOGContentId> Roots;
        for (const auto& P : InDegree) if (P.Value == 0) Roots.Add(P.Key);
        for (int32 I = 0; I < Roots.Num(); ++I)
            for (const auto& C : Nodes.FindChecked(Roots[I])->Choices)
                if (--InDegree.FindChecked(C.NextNodeId) == 0) Roots.Add(C.NextNodeId);
        if (Roots.Num() != Nodes.Num()) return Fail(Error,At,TEXT("dialogue cycles are unsupported; single-run branches cannot farm rewards"));
    }
    return true;
}
