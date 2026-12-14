#include "Combat/OGPlayerTurnTactics.h"
#include "Combat/OGNativeBattleCommands.h"
#include "Intelligence/OGCombatCandidateEvaluation.h"
#include "Content/OGDefinitionLibrary.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonSerializer.h"
#include "JsonObjectConverter.h"
#include "Persistence/OGWorldStore.h"
#include <initializer_list>

namespace
{
using FObject=TSharedPtr<FJsonObject>;
struct FAdaptiveDecision
{
    FOGEntityId Participant,Focus;
    FName ModelKey;
    FOGNativeMechanicalCondition Condition;
    TArray<FOGCombatCandidateScenario> Scenarios;
    TMap<FName,int32> MinimumSteps;
};

bool Id(const FObject& O,const TCHAR* Key,FOGEntityId& Out)
{
    FString Text; FGuid Guid;
    if (!O || !O->TryGetStringField(Key,Text) || !FGuid::Parse(Text,Guid) || !Guid.IsValid()) return false;
    Out=FOGEntityId(Guid); return true;
}
bool Token(const FObject& O,const TCHAR* Key,FName& Out)
{
    FString Text;
    if (!O || !O->TryGetStringField(Key,Text) || Text.IsEmpty() || Text.Len()>=NAME_SIZE || Text.TrimStartAndEnd()!=Text) return false;
    Out=FName(*Text); return !Out.IsNone();
}
bool Rows(const FObject& O,const TCHAR* Key,const TArray<TSharedPtr<FJsonValue>>*& Out)
{ return O && O->TryGetArrayField(Key,Out) && Out && !Out->IsEmpty(); }
bool Keys(const FObject& O,std::initializer_list<const TCHAR*> Allowed)
{
    if (!O) return false;
    for (const auto& Pair:O->Values)
    {
        bool Found=false;
        for (const auto* Key:Allowed) if (Pair.Key==Key) { Found=true; break; }
        if (!Found) return false;
    }
    return true;
}
FObject Object(const TSharedPtr<FJsonValue>& Row)
{ return Row && Row->Type==EJson::Object?Row->AsObject():nullptr; }
bool ReadIntent(const FObject& O,FOGCombatCandidateIntent& Intent)
{
    FString Skill; const TArray<TSharedPtr<FJsonValue>>* Targets=nullptr;
    if (!Keys(O,{TEXT("source_unit_id"),TEXT("skill_id"),TEXT("target_unit_ids")}) ||
        !Id(O,TEXT("source_unit_id"),Intent.SourceUnitId) ||
        !O->TryGetStringField(TEXT("skill_id"),Skill) || !O->TryGetArrayField(TEXT("target_unit_ids"),Targets) || !Targets) return false;
    Intent.SkillId=FOGContentId(Skill);
    if (!Intent.SkillId.IsValid()) return false;
    for (const auto& Value:*Targets)
    {
        FString Text; FGuid Guid;
        if (!Value || !Value->TryGetString(Text) || !FGuid::Parse(Text,Guid) || !Guid.IsValid() ||
            Intent.TargetUnitIds.Contains(FOGEntityId(Guid))) return false;
        Intent.TargetUnitIds.Add(FOGEntityId(Guid));
    }
    return true;
}
bool Decode(const FString& Json,TArray<FAdaptiveDecision>& Out,FString& Error)
{
    Out.Reset();
    if (Json.IsEmpty()) return true;
    const auto Fail=[&](){if (Error.IsEmpty()) Error=TEXT("Invalid explicit player adaptive Turn plan."); Out.Reset(); return false;};
    FObject Root; FString Schema; const TArray<TSharedPtr<FJsonValue>>* Decisions=nullptr;
    if (!UOGDefinitionLibrary::ValidateUnambiguousJson(Json,Error) ||
        !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json),Root) ||
        !Keys(Root,{TEXT("schema"),TEXT("decisions")}) ||
        !Root->TryGetStringField(TEXT("schema"),Schema) || Schema!=TEXT("noworld.player-adaptive-turn.v1") ||
        !Rows(Root,TEXT("decisions"),Decisions)) return Fail();
    for (const auto& DecisionRow:*Decisions)
    {
        const auto D=Object(DecisionRow);
        FAdaptiveDecision Decision; const TArray<TSharedPtr<FJsonValue>>* Scenarios=nullptr;
        if (!Keys(D,{TEXT("participant_id"),TEXT("focus_id"),TEXT("model_fact_key"),TEXT("condition"),TEXT("scenarios")}) ||
            !Id(D,TEXT("participant_id"),Decision.Participant) || !Id(D,TEXT("focus_id"),Decision.Focus) ||
            !Token(D,TEXT("model_fact_key"),Decision.ModelKey) || !Rows(D,TEXT("scenarios"),Scenarios)) return Fail();
        if (D->HasField(TEXT("condition")))
        {
            const FObject* Condition=nullptr;
            if (!D->TryGetObjectField(TEXT("condition"),Condition) || !Condition || !Condition->IsValid() ||
                !FJsonObjectConverter::JsonObjectToUStruct(Condition->ToSharedRef(),FOGNativeMechanicalCondition::StaticStruct(),&Decision.Condition,0,0) ||
                !Decision.Condition.Validate(Error)) return Fail();
        }
        TSet<FName> Names;
        for (const auto& ScenarioRow:*Scenarios)
        {
            const auto S=Object(ScenarioRow); FOGCombatCandidateScenario Scenario;
            const TArray<TSharedPtr<FJsonValue>>* Steps=nullptr;
            if (!Keys(S,{TEXT("id"),TEXT("sample_id"),TEXT("plan"),TEXT("minimum_conditional_steps")}) ||
                !Token(S,TEXT("id"),Scenario.Id) || Names.Contains(Scenario.Id) ||
                !Id(S,TEXT("sample_id"),Scenario.SampleId) || !Rows(S,TEXT("plan"),Steps)) return Fail();
            Names.Add(Scenario.Id);
            double Minimum=1;
            if (S->HasField(TEXT("minimum_conditional_steps")) &&
                (!S->TryGetNumberField(TEXT("minimum_conditional_steps"),Minimum) || !FMath::IsFinite(Minimum) ||
                 Minimum<1 || Minimum>Steps->Num() || Minimum!=FMath::FloorToDouble(Minimum))) return Fail();
            Decision.MinimumSteps.Add(Scenario.Id,static_cast<int32>(Minimum));
            for (const auto& StepRow:*Steps)
            {
                const auto Step=Object(StepRow); const TArray<TSharedPtr<FJsonValue>>* Alternatives=nullptr;
                if (!Keys(Step,{TEXT("alternatives")}) || !Rows(Step,TEXT("alternatives"),Alternatives)) return Fail();
                FOGCombatCandidatePlanStep Parsed;
                for (const auto& IntentRow:*Alternatives)
                {
                    FOGCombatCandidateIntent Intent;
                    if (!ReadIntent(Object(IntentRow),Intent) || (Scenario.Plan.IsEmpty() && Intent.SourceUnitId!=Decision.Participant))
                        return Fail();
                    Parsed.Alternatives.Add(MoveTemp(Intent));
                }
                Scenario.Plan.Add(MoveTemp(Parsed));
            }
            Decision.Scenarios.Add(MoveTemp(Scenario));
        }
        Out.Add(MoveTemp(Decision));
    }
    return true;
}
}

bool FOGPlayerTurnTactics::ValidateAdaptivePlan(const FString& Json,FString& Error)
{
    TArray<FAdaptiveDecision> Decisions;
    return Decode(Json,Decisions,Error);
}
bool FOGAdaptiveTurnDecisionWitness::Matches(const FOGTurnBattle& Live,const FOGEntityId& Receipt,
    const FOGResolvedCombatAction& Requested) const
{
    return Policy.IsValid() && Battle==Live.GetState().BattleId && Participant==Requested.SourceUnitId &&
        Action==Requested.ActionId && Action.IsValid() && PriorReceipt.IsValid() && PriorReceipt==Receipt &&
        Skill.IsValid() && Skill==Requested.SkillId && Targets==Requested.TargetUnitIds &&
        Resolution==Requested.ResolutionJson && Delay==Requested.ActionDelay && Requested.InterruptPriority==0 &&
        ObservationReceipt.IsValid() && Sample.IsValid() && !ModelFactKey.IsNone() && !Scenario.IsNone() &&
        !ModelFingerprint.IsEmpty() && Alternative>=0 && Sequence==Live.GetLog().GetNextSequence() &&
        AbilityRevision==Live.GetNativeAbilityRevision();
}
bool FOGAdaptiveTurnDecisionWitness::Annotate(FJsonObject& Payload) const
{
    if (!Action.IsValid() || !PriorReceipt.IsValid() || !ObservationReceipt.IsValid() || Alternative<0) return false;
    auto Context=MakeShared<FJsonObject>();
    Context->SetStringField(TEXT("schema"),TEXT("noworld.adaptive-turn-selection.v1"));
    Context->SetBoolField(TEXT("conditional_selection_only"),true);
    Context->SetBoolField(TEXT("simulation_is_canonical_outcome"),false);
    Context->SetStringField(TEXT("policy_id"),Policy.ToString(EGuidFormats::DigitsWithHyphensLower));
    Context->SetStringField(TEXT("participant_id"),Participant.ToString());
    Context->SetStringField(TEXT("actual_action_id"),Action.ToString());
    Context->SetStringField(TEXT("decision_prior_receipt_id"),PriorReceipt.ToString());
    Context->SetStringField(TEXT("model_observation_receipt_id"),ObservationReceipt.ToString());
    Context->SetStringField(TEXT("model_fact_key"),ModelFactKey.ToString());
    Context->SetStringField(TEXT("model_fingerprint"),ModelFingerprint);
    Context->SetStringField(TEXT("scenario_id"),Scenario.ToString());
    Context->SetStringField(TEXT("sample_id"),Sample.ToString());
    Context->SetNumberField(TEXT("selected_alternative"),Alternative);
    Context->SetStringField(TEXT("decision_sequence_exact"),LexToString(Sequence));
    Context->SetStringField(TEXT("decision_ability_revision_exact"),LexToString(AbilityRevision));
    Payload.SetObjectField(TEXT("adaptive_selection_context"),Context);
    return true;
}
bool FOGPlayerTurnTactics::SelectKnownAdaptiveAction(IOGWorldStore& Store,const FOGTurnBattle& Battle,
    const FOGCombatUnitState& Source,const TArray<FOGEntityId>& Team,const FOGNativeBattleCommandSet& Commands,
    int64 Tick,const FOGEntityId& PriorReceipt,FOGResolvedCombatAction& Out,FOGAdaptiveTurnDecisionWitness& Witness,FString& Error) const
{
    Out={}; Witness={}; Error.Reset();
    const auto& State=Battle.GetState();
    const int32 Acting=Battle.SelectNextActingUnitIndex();
    if (!IsInGameThread() || Store.IsWriteTransactionActive() || Tick<0 || !PriorReceipt.IsValid() ||
        State.Status!=EOGTurnBattleStatus::Running || State.ExecutionMode!=EOGCombatExecutionMode::Turn ||
        !State.Units.IsValidIndex(Acting) || State.Units[Acting].UnitEntityId!=Source.UnitEntityId) return true;
    bool Failed=false;
    ApplicablePolicies(Team,[&](const FOGPlayerTurnPolicy& Policy)
    {
        if (Failed || Out.ActionId.IsValid() || Policy.AdaptivePlanJson.IsEmpty()) return;
        TArray<FAdaptiveDecision> Decisions;
        if (!Decode(Policy.AdaptivePlanJson,Decisions,Error)) { Failed=true; return; }
        for (const auto& Decision:Decisions)
        {
            if (Decision.Participant!=Source.UnitEntityId) continue;
            const auto* Focus=State.Units.FindByPredicate([&](const auto& U){return U.UnitEntityId==Decision.Focus;});
            if (!Focus) continue;
            bool Pass=false;
            if (!Battle.EvaluateNativeMechanicalCondition(Decision.Condition,Source,*Focus,Pass,Error)) { Failed=true; return; }
            if (!Pass) continue;
            FOGCombatCandidateEvaluationResult Evaluation;
            // The grant is a computation allowance, not a limit on the
            // real participant's skills or gameplay. No knowledge is acquired here.
            if (!FOGCombatCandidateEvaluation::EvaluateKnown(Store,Battle,Source.UnitEntityId,Decision.ModelKey,Tick,
                Decision.Scenarios,FOGCombatCandidateGrant{},Evaluation,Error)) { Failed=true; return; }
            if (Evaluation.Availability!=EOGCombatCandidateAvailability::Available) continue;
            for (const auto& Outcome:Evaluation.Outcomes)
            {
                const int32* Minimum=Decision.MinimumSteps.Find(Outcome.ScenarioId);
                if (!Minimum || Outcome.ResolvedActions<*Minimum || Outcome.ResolvedIntents.IsEmpty()) continue;
                const auto* Selection=Outcome.ConsideredAlternatives.FindByPredicate([](const auto& S)
                { return S.StepIndex==0 && S.bLegal; });
                if (!Selection || Selection->Intent.SourceUnitId!=Source.UnitEntityId) continue;
                const auto& Intent=Selection->Intent;
                const FOGNativeBattleCommand* Command=nullptr;
                for (const auto& C:Commands.Commands)
                    if (C.SkillId==Intent.SkillId && C.Branch.IsNone() && C.Mode.IsNone())
                    {
                        if (Command) { Command=nullptr; break; }
                        Command=&C;
                    }
                if (!Command) continue; // detached ordinary intents grant no native branch authority
                FOGResolvedCombatAction Fresh,Expanded;
                Command->BuildAction(Source,Intent.TargetUnitIds,Fresh);
                Fresh.ActionId=FOGEntityId::NewId();
                bool AuthorityFailed=false;
                if (!Battle.ValidateResolvedAction(Fresh,Expanded,Error,&AuthorityFailed))
                { if (AuthorityFailed) { Failed=true; return; } continue; }
                const auto& Conditional=Outcome.ResolvedIntents[0];
                if (Expanded.SourceUnitId!=Conditional.SourceUnitId || Expanded.SkillId!=Conditional.SkillId ||
                    Expanded.TargetUnitIds!=Conditional.TargetUnitIds) continue;
                Witness.Policy=Policy.Id; Witness.Battle=State.BattleId; Witness.Participant=Source.UnitEntityId;
                Witness.Action=Expanded.ActionId; Witness.PriorReceipt=PriorReceipt;
                Witness.Skill=Expanded.SkillId; Witness.Targets=Expanded.TargetUnitIds;
                Witness.Resolution=Expanded.ResolutionJson; Witness.Delay=Expanded.ActionDelay;
                Witness.ObservationReceipt=Evaluation.ModelKnowledge.SourceEventId;
                Witness.ModelFactKey=Decision.ModelKey; Witness.ModelFingerprint=Evaluation.ModelFingerprint;
                Witness.Scenario=Outcome.ScenarioId; Witness.Sample=Outcome.SampleId; Witness.Alternative=Selection->AlternativeIndex;
                Witness.Sequence=Battle.GetLog().GetNextSequence(); Witness.AbilityRevision=Battle.GetNativeAbilityRevision();
                if (!Witness.Matches(Battle,PriorReceipt,Expanded))
                { Error=TEXT("Adaptive selection lost its exact live authority."); Failed=true; return; }
                Out=MoveTemp(Expanded); return;
            }
        }
    });
    if (Failed) { Out={}; Witness={}; return false; }
    Error.Reset(); return true;
}
