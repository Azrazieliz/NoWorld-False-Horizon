#include "OGGroundedTurnPreference.h"
#include "Intelligence/OGIntelligenceService.h"
#include "Intelligence/OGCombatCandidateEvaluation.h"
#include "Combat/OGCombatIntentKnowledge.h"
#include "Content/OGDefinitionLibrary.h"
#include "Dom/JsonObject.h"
#include "Misc/SecureHash.h"
#include "Serialization/JsonSerializer.h"

namespace OGGroundedTurnPreference
{
using FObject=TSharedPtr<FJsonObject>;
FString Field(const FObject& O,const TCHAR* K)
{ FString S; if (O) O->TryGetStringField(K,S); return S; }
FOGEntityId Id(const FObject& O,const TCHAR* K)
{
    FGuid G;
    return FGuid::Parse(Field(O,K),G) && G.IsValid()?FOGEntityId(G):FOGEntityId();
}
FObject Child(const FObject& O,const TCHAR* K)
{
    const FObject* Value=nullptr;
    return O && O->TryGetObjectField(K,Value) && Value?*Value:FObject();
}
bool Parse(const FString& Text,FObject& Out,FString& Error)
{
    if (UOGDefinitionLibrary::ValidateUnambiguousJson(Text,Error) &&
        FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text),Out) && Out) return true;
    if (Error.IsEmpty()) Error=TEXT("A retained tactical receipt is not a readable object.");
    return false;
}
FOGEntityId Stable(const FString& Key)
{
    FGuid G; FGuid::ParseExact(FMD5::HashAnsiString(*Key),EGuidFormats::Digits,G); return FOGEntityId(G);
}
FOGEntityId Address(const FOGEntityId& Battle,const FOGEntityId& Person,const FOGEntityId& Prior)
{
    return Stable(TEXT("noworld:turn_preference:v1:")+Battle.ToString()+TEXT(":")+Person.ToString()+TEXT(":")+Prior.ToString());
}
bool Boundary(IOGWorldStore& Store,const FOGEntityId& Prior,const FOGEntityId& Battle,int64 Tick,bool& IsReal,FString& Error)
{
    IsReal=false; bool Found=false; FOGWorldEvent Receipt;
    if (!Prior.IsValid()) return true;
    if (!Store.TryReadWorldEvent(Prior,Found,Receipt,Error)) return false;
    if (!Found || Receipt.EventId!=Prior || Receipt.WorldTick<0 || Receipt.WorldTick>Tick ||
        !Receipt.RelatedEntities.Contains(Battle) || !Receipt.PrimaryEntity.IsValid()) return true;
    const auto Type=Receipt.EventType;
    if (Type!=TEXT("combat.encounter_started") && Type!=TEXT("combat.turn_action_resolved") &&
        Type!=TEXT("combat.ruler_command") && Type!=TEXT("combat.native_fields_observed") &&
        Type!=TEXT("combat.earned_kits_admitted") && Type!=TEXT("combat.world_mode_changed")) return true;
    FObject O; if (!Parse(Receipt.PayloadJson,O,Error)) return false;
    IsReal=Id(O,TEXT("battle_id"))==Battle; return true;
}
bool DistinctCompetences(const UOGIntelligenceDefinition& D)
{
    const auto* Producer=D.OperativeRoles.FindByPredicate([](const auto& R){return R.Role==TEXT("tactical_reasoner");});
    const auto* Critic=D.OperativeRoles.FindByPredicate([](const auto& R){return R.Role==TEXT("tactical_critic");});
    return D.Perspective==EOGIntelligencePerspective::Individual && D.Responsibility==TEXT("combat_tactics") &&
        D.ExportedOperation==TEXT("noworld.combat_tactics.propose") && Producer && Critic &&
        Producer->Interface==TEXT("noworld.tactical-problem.v1") && Critic->Interface==TEXT("noworld.tactical-criticism.v1") &&
        (Producer->Namespace!=Critic->Namespace || Producer->Revision!=Critic->Revision || Producer->Operation!=Critic->Operation);
}
bool Ordinary(const FOGResolvedCombatAction& Action)
{
    if (Action.ResolutionJson.IsEmpty()) return true;
    FObject O; FString Ignored;
    if (!Parse(Action.ResolutionJson,O,Ignored)) return false;
    for (const TCHAR* Key:{TEXT("branch"),TEXT("mode")})
        if (O->HasField(Key) && (!O->HasTypedField<EJson::String>(Key) || !FName(*Field(O,Key)).IsNone())) return false;
    return true;
}

bool AttachFrontier(IOGWorldStore& Store,const FOGIntelligencePreparedJob& Job,const FOGWorldEvent& Cause,
    const FOGTurnBattle& Battle,const FOGCombatCandidateEvaluationResult& Evaluation,const FObject& Feedback,FString& Error)
{
    const auto& State=Battle.GetState();
    if (Evaluation.Availability!=EOGCombatCandidateAvailability::Available ||
        !DistinctCompetences(*Job.Definition) || State.Status!=EOGTurnBattleStatus::Running ||
        State.ExecutionMode!=EOGCombatExecutionMode::Turn || Cause.EventType!=TEXT("knowledge.belief_resolved") ||
        Cause.PrimaryEntity!=Job.PerspectiveId || Cause.EventId!=Evaluation.ModelKnowledge.SourceEventId ||
        Evaluation.ModelKnowledge.OwnerEntityId!=Job.PerspectiveId ||
        Evaluation.ModelKnowledge.SubjectEntityId!=State.BattleId) return true;
    const int32 Index=Battle.SelectNextActingUnitIndex();
    if (!State.Units.IsValidIndex(Index) || State.Units[Index].UnitEntityId!=Job.PerspectiveId) return true;
    FObject Observation;
    if (!Parse(Cause.PayloadJson,Observation,Error)) return false;
    const auto Prior=Id(Observation,TEXT("root_source_event_id"));
    bool Actual=false;
    if (!Boundary(Store,Prior,State.BattleId,Cause.WorldTick,Actual,Error)) return false;
    if (!Actual) return true;
    TArray<TSharedPtr<FJsonValue>> Rows;
    for (const auto& Outcome:Evaluation.Outcomes)
    {
        if (Outcome.ResolvedActions<=0 || Outcome.ResolvedIntents.IsEmpty()) continue;
        const auto& First=Outcome.ResolvedIntents[0];
        if (First.SourceUnitId!=Job.PerspectiveId || !First.SkillId.IsValid() || !Ordinary(First)) continue;
        int32 Alternative=0;
        if (!Outcome.ConsideredAlternatives.IsEmpty())
        {
            const auto* Chosen=Outcome.ConsideredAlternatives.FindByPredicate([](const auto& S){return S.StepIndex==0 && S.bLegal;});
            if (!Chosen || Chosen->AlternativeIndex<0 || Chosen->Intent.SourceUnitId!=First.SourceUnitId ||
                Chosen->Intent.SkillId!=First.SkillId) continue;
            Alternative=Chosen->AlternativeIndex;
        }
        auto Row=MakeShared<FJsonObject>();
        Row->SetStringField(TEXT("scenario_id"),Outcome.ScenarioId.ToString());
        Row->SetStringField(TEXT("sample_id"),Outcome.SampleId.ToString());
        Row->SetNumberField(TEXT("selected_alternative"),Alternative);
        Row->SetStringField(TEXT("participant_id"),Job.PerspectiveId.ToString());
        Row->SetStringField(TEXT("battle_id"),State.BattleId.ToString());
        Row->SetStringField(TEXT("decision_prior_receipt_id"),Prior.ToString());
        Row->SetStringField(TEXT("decision_sequence_exact"),LexToString(Battle.GetLog().GetNextSequence()));
        Row->SetStringField(TEXT("decision_ability_revision_exact"),LexToString(Battle.GetNativeAbilityRevision()));
        Row->SetStringField(TEXT("model_observation_receipt_id"),Cause.EventId.ToString());
        Row->SetStringField(TEXT("model_fact_key"),Evaluation.ModelKnowledge.FactKey.ToString());
        Row->SetStringField(TEXT("model_fingerprint"),Evaluation.ModelFingerprint);
        Row->SetStringField(TEXT("skill_id"),First.SkillId.ToString());
        TArray<TSharedPtr<FJsonValue>> Targets;
        for (const auto& Target:First.TargetUnitIds) Targets.Add(MakeShared<FJsonValueString>(Target.ToString()));
        Row->SetArrayField(TEXT("target_unit_ids"),Targets);
        Row->SetNumberField(TEXT("resolved_steps"),Outcome.ResolvedActions);
        Row->SetBoolField(TEXT("whole_plan_resolved"),Outcome.bEntireSequenceResolved);
        Rows.Add(MakeShared<FJsonValueObject>(Row));
    }
    if (!Rows.IsEmpty()) Feedback->SetArrayField(TEXT("turn_frontier"),Rows);
    return true;
}

// The index is only an address into an immutable settlement. Another source
// recommending something at the same live boundary cannot overwrite the first
// or create an ordering-dependent tie-breaker.
bool Index(IOGWorldStore& Store,const FOGEntityId& Battle,const FOGEntityId& Person,const FOGEntityId& Prior,
    FObject& Out,bool& Found,FString& Error)
{
    FName Kind; FString Text; int64 Revision=0;
    if (!Store.TryReadEntity(Address(Battle,Person,Prior),Found,Kind,Text,Revision,Error)) return false;
    if (!Found) return true;
    if (Kind==TEXT("intelligence_turn_preference") && Parse(Text,Out,Error) &&
        Field(Out,TEXT("schema"))==TEXT("noworld.turn-preference-index.v1") && Id(Out,TEXT("battle_id"))==Battle &&
        Id(Out,TEXT("participant_id"))==Person && Id(Out,TEXT("prior_receipt_id"))==Prior &&
        Id(Out,TEXT("settlement_receipt_id")).IsValid() && Out->HasTypedField<EJson::Boolean>(TEXT("contested"))) return true;
    Error=TEXT("A tactical recommendation index lost its encounter or participant scope."); return false;
}

bool Bind(IOGWorldStore& Store,const FOGIntelligencePreparedJob& Job,const FObject& Current,const FObject& Proposal,
    const FObject& State,int64 Tick,FString& Error)
{
    if (!Proposal->HasField(TEXT("turn_preference"))) return true;
    const auto Choice=Child(Proposal,TEXT("turn_preference")),Feedback=Child(Current,TEXT("last_combat_inquiry"));
    const auto& D=*Job.Definition;
    const TArray<TSharedPtr<FJsonValue>>* Frontier=nullptr;
    if (!Store.IsWriteTransactionActive() || !DistinctCompetences(D) || !Choice || !Feedback ||
        !Proposal->GetArrayField(TEXT("nodes")).IsEmpty() || Proposal->HasField(TEXT("authorship")) ||
        Proposal->HasField(TEXT("continuity")) || Proposal->HasField(TEXT("formal_evidence")) ||
        Choice->Values.Num()!=5 || Field(Choice,TEXT("proposal_digest")).IsEmpty() || Field(Choice,TEXT("critic_digest")).IsEmpty() ||
        Field(Choice,TEXT("scenario_id")).IsEmpty() || !Id(Choice,TEXT("sample_id")).IsValid() ||
        Field(Feedback,TEXT("availability"))!=TEXT("conditional_results") ||
        Field(Feedback,TEXT("grounding_stamp"))!=Job.GroundingStamp || Id(Feedback,TEXT("job_id"))!=Job.JobId ||
        Field(Feedback,TEXT("source_revision"))!=Job.Invocation.Source.Revision ||
        Field(Feedback,TEXT("inquiry_index_exact"))!=Field(Choice,TEXT("inquiry_index_exact")) ||
        !Feedback->TryGetArrayField(TEXT("turn_frontier"),Frontier) || !Frontier)
    { Error=TEXT("A Turn preference must only select a reviewed, currently grounded conditional inquiry."); return false; }
    FObject Selected;
    for (const auto& Row:*Frontier)
    {
        if (!Row || Row->Type!=EJson::Object) return false;
        const auto O=Row->AsObject();
        if (Field(O,TEXT("scenario_id"))!=Field(Choice,TEXT("scenario_id")) || Id(O,TEXT("sample_id"))!=Id(Choice,TEXT("sample_id"))) continue;
        if (Selected) { Error=TEXT("The tactical selection is ambiguous."); return false; }
        Selected=O;
    }
    const auto Battle=Id(Selected,TEXT("battle_id")),Prior=Id(Selected,TEXT("decision_prior_receipt_id"));
    if (!Selected || !Battle.IsValid() || !Prior.IsValid() || Id(Selected,TEXT("participant_id"))!=Job.PerspectiveId ||
        Id(Selected,TEXT("model_observation_receipt_id"))!=Job.SourceEventId ||
        !D.CombatModelFactKeys.Contains(FName(*Field(Selected,TEXT("model_fact_key")))))
    { Error=TEXT("The selected conditional step is not attributable to the acting individual."); return false; }
    auto Grant=MakeShared<FJsonObject>();
    Grant->SetNumberField(TEXT("maximum_model_bytes"),D.MaximumCombatModelBytes);
    Grant->SetStringField(TEXT("maximum_expansion_units_exact"),LexToString(D.MaximumCombatExpansionUnits));
    Grant->SetNumberField(TEXT("maximum_outcome_bytes"),D.MaximumCombatOutcomeBytes);
    Grant->SetNumberField(TEXT("maximum_log_events"),D.MaximumCombatLogEvents);
    State->SetObjectField(TEXT("turn_model_grant"),Grant);
    State->SetObjectField(TEXT("reviewed_turn_step"),Selected);
    const auto Settlement=Id(State,TEXT("settlement_receipt_id"));
    if (!Settlement.IsValid()) return false;
    FObject Entry; bool Found=false;
    if (!Index(Store,Battle,Job.PerspectiveId,Prior,Entry,Found,Error)) return false;
    if (Found)
    {
        if (Id(Entry,TEXT("settlement_receipt_id"))==Settlement) return true;
        Entry->SetBoolField(TEXT("contested"),true);
    }
    else
    {
        Entry=MakeShared<FJsonObject>();
        Entry->SetStringField(TEXT("schema"),TEXT("noworld.turn-preference-index.v1"));
        Entry->SetStringField(TEXT("battle_id"),Battle.ToString());
        Entry->SetStringField(TEXT("participant_id"),Job.PerspectiveId.ToString());
        Entry->SetStringField(TEXT("prior_receipt_id"),Prior.ToString());
        Entry->SetStringField(TEXT("settlement_receipt_id"),Settlement.ToString());
        Entry->SetBoolField(TEXT("contested"),false);
    }
    FString Encoded;
    return FJsonSerializer::Serialize(Entry.ToSharedRef(),TJsonWriterFactory<>::Create(&Encoded)) &&
        Store.UpsertEntity(Address(Battle,Job.PerspectiveId,Prior),TEXT("intelligence_turn_preference"),Tick,Encoded,Error);
}
}

namespace OGGroundedTurnPreference
{
bool Read(IOGWorldStore& Store,const FOGTurnBattle& Battle,const FOGEntityId& Participant,
    const FOGEntityId& PriorReceipt,int64 Tick,const TArray<FOGResolvedCombatAction>& Preflighted,
    FOGEntityId& Preferred,FString& DecisionJson,FString& Error)
{
    Preferred={}; DecisionJson.Reset(); Error.Reset();
    const auto& State=Battle.GetState();
    if (!IsInGameThread() || Store.IsWriteTransactionActive() || Tick<0 || !PriorReceipt.IsValid() ||
        !Participant.IsValid() || Preflighted.IsEmpty() || State.Status!=EOGTurnBattleStatus::Running ||
        State.ExecutionMode!=EOGCombatExecutionMode::Turn) return true;
    const auto Acting=Battle.SelectNextActingUnitIndex();
    if (!State.Units.IsValidIndex(Acting) || State.Units[Acting].UnitEntityId!=Participant) return true;
    FObject Entry; bool Found=false;
    if (!Index(Store,State.BattleId,Participant,PriorReceipt,Entry,Found,Error)) return false;
    if (!Found || Entry->GetBoolField(TEXT("contested"))) return true;
    const auto SettlementId=Id(Entry,TEXT("settlement_receipt_id"));
    FOGWorldEvent Receipt;
    if (!Store.TryReadWorldEvent(SettlementId,Found,Receipt,Error)) return false;
    if (!Found || Receipt.EventId!=SettlementId || Receipt.EventType!=TEXT("intelligence.plan_settled") ||
        Receipt.WorldTick<0 || Receipt.WorldTick>Tick || Receipt.PrimaryEntity!=Participant) return true;
    FObject Work; if (!Parse(Receipt.PayloadJson,Work,Error)) return false;
    const auto Proposal=Child(Work,TEXT("accepted_proposal")),Choice=Child(Proposal,TEXT("turn_preference"));
    const auto Step=Child(Work,TEXT("reviewed_turn_step")),Grant=Child(Work,TEXT("turn_model_grant"));
    const auto Job=Id(Proposal,TEXT("job_id")),Observation=Id(Step,TEXT("model_observation_receipt_id"));
    bool Fallback=true;
    if (!Step || !Grant || !Choice || !Observation.IsValid() || !Job.IsValid() ||
        !Receipt.RelatedEntities.Contains(Job) || !Receipt.RelatedEntities.Contains(Observation) ||
        Stable(Job.ToString()+TEXT(":settled"))!=SettlementId || Id(Work,TEXT("settlement_receipt_id"))!=SettlementId ||
        Field(Work,TEXT("status"))!=TEXT("no_action") || !Work->TryGetBoolField(TEXT("deterministic_fallback"),Fallback) || Fallback ||
        Id(Work,TEXT("perspective_id"))!=Participant || Id(Work,TEXT("source_event_id"))!=Observation ||
        Id(Step,TEXT("participant_id"))!=Participant || Id(Step,TEXT("battle_id"))!=State.BattleId ||
        Id(Step,TEXT("decision_prior_receipt_id"))!=PriorReceipt ||
        Field(Step,TEXT("decision_sequence_exact"))!=LexToString(Battle.GetLog().GetNextSequence()) ||
        Field(Step,TEXT("decision_ability_revision_exact"))!=LexToString(Battle.GetNativeAbilityRevision()) ||
        Field(Step,TEXT("scenario_id"))!=Field(Choice,TEXT("scenario_id")) ||
        Id(Step,TEXT("sample_id"))!=Id(Choice,TEXT("sample_id"))) return true;
    const TArray<TSharedPtr<FJsonValue>>* Targets=nullptr;
    if (!Step->TryGetArrayField(TEXT("target_unit_ids"),Targets) || !Targets) return true;
    const FOGResolvedCombatAction* Match=nullptr;
    for (const auto& Action:Preflighted)
    {
        if (Action.SourceUnitId!=Participant || !Action.ActionId.IsValid() || !Action.SkillId.IsValid() ||
            Action.SkillId.ToString()!=Field(Step,TEXT("skill_id")) || Targets->Num()!=Action.TargetUnitIds.Num() ||
            !Ordinary(Action)) continue;
        bool Exact=true;
        for (int32 I=0;I<Targets->Num();++I)
        {
            FString IdText;
            if (!(*Targets)[I] || !(*Targets)[I]->TryGetString(IdText) || IdText!=Action.TargetUnitIds[I].ToString())
            { Exact=false; break; }
        }
        if (!Exact) continue;
        if (Match) return true; // never select by roster order under ambiguous authority
        Match=&Action;
    }
    if (!Match) return true;
    for (const auto& Action:Preflighted)
        if (&Action!=Match && Action.ActionId==Match->ActionId) return true;
    bool Actual=false;
    if (!Boundary(Store,PriorReceipt,State.BattleId,Receipt.WorldTick,Actual,Error)) return false;
    if (!Actual) return true;
    FOGCombatCandidateGrant G;
    const auto Units=Field(Grant,TEXT("maximum_expansion_units_exact"));
    const auto Key=Field(Step,TEXT("model_fact_key")),Fingerprint=Field(Step,TEXT("model_fingerprint"));
    if (!Grant->TryGetNumberField(TEXT("maximum_model_bytes"),G.MaximumModelBytes) ||
        !Grant->TryGetNumberField(TEXT("maximum_outcome_bytes"),G.MaximumOutcomeBytes) ||
        !Grant->TryGetNumberField(TEXT("maximum_log_events"),G.MaximumLogEvents) ||
        !LexTryParseString(G.MaximumExpansionUnits,*Units) || Units!=LexToString(G.MaximumExpansionUnits) ||
        Key.IsEmpty() || Key.Len()>=NAME_SIZE || Fingerprint.IsEmpty()) return true;
    bool Current=false;
    if (!FOGCombatCandidateEvaluation::IsCurrentKnownModel(Store,Battle,Participant,FName(*Key),Observation,Fingerprint,Tick,G,Current,Error)) return false;
    if (!Current) return true;
    auto Decision=MakeShared<FJsonObject>();
    Decision->SetStringField(TEXT("schema"),TEXT("noworld.grounded-turn-preference.v1"));
    Decision->SetStringField(TEXT("job_id"),Job.ToString());
    Decision->SetStringField(TEXT("recommendation_receipt_id"),SettlementId.ToString());
    Decision->SetStringField(TEXT("actual_action_id"),Match->ActionId.ToString());
    Decision->SetBoolField(TEXT("conditional_selection_only"),true);
    Decision->SetBoolField(TEXT("simulation_is_canonical_outcome"),false);
    for (const TCHAR* Name:{TEXT("participant_id"),TEXT("decision_prior_receipt_id"),TEXT("decision_sequence_exact"),
        TEXT("decision_ability_revision_exact"),TEXT("model_observation_receipt_id"),TEXT("model_fact_key"),
        TEXT("model_fingerprint"),TEXT("scenario_id"),TEXT("sample_id"),TEXT("selected_alternative")})
    {
        const auto* Value=Step->Values.Find(Name); if (!Value) return true;
        Decision->SetField(Name,*Value);
    }
    if (!FJsonSerializer::Serialize(Decision,TJsonWriterFactory<>::Create(&DecisionJson)))
    { Error=TEXT("Could not retain the exact reviewed tactical selection."); return false; }
    Preferred=Match->ActionId; return true;
}
}

bool OGCombatIntentKnowledge::TryRecommendKnownTurn(IOGWorldStore& Store,const FOGTurnBattle& Battle,
    const FOGEntityId& Participant,const FOGEntityId& PriorReceipt,int64 Tick,
    const TArray<FOGResolvedCombatAction>& Preflighted,FOGEntityId& Preferred,FString& DecisionJson,FString& Error)
{
    return OGGroundedTurnPreference::Read(Store,Battle,Participant,PriorReceipt,Tick,Preflighted,Preferred,DecisionJson,Error);
}
