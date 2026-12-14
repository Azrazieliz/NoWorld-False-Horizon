#include "World/OGDispatchAuthored.h"
#include "OGDispatchJourney.h"

#include "Dom/JsonObject.h"
#include "Progression/OGCharacterProgressionService.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "World/OGSharedWorldStateService.h"
#include "World/OGStrategicRuleExecution.h"
#include "World/OGStrategicOutcomeScope.h"
#include "World/OGTerritoryControlService.h"

namespace
{
bool DispatchError(FString& Error,const TCHAR* Message)
{ Error=Message; return false; }

bool ReadDispatchObject(const FString& Text,TSharedPtr<FJsonObject>& Out)
{
    return FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text),Out) && Out.IsValid();
}

FString WriteDispatchObject(const TSharedRef<FJsonObject>& Object)
{
    FString Out;
    FJsonSerializer::Serialize(Object,TJsonWriterFactory<>::Create(&Out));
    return Out;
}

bool ReadDispatchId(const FJsonObject& Json,const TCHAR* Key,FOGEntityId& Out)
{
    FString Text;
    FGuid Guid;
    if (!Json.TryGetStringField(Key,Text) || !FGuid::Parse(Text,Guid) || !Guid.IsValid()) return false;
    Out=FOGEntityId(Guid);
    return true;
}

bool ReadExactDispatchInt32(const FJsonObject& Json,const TCHAR* Key,int32& Out)
{
    const auto* Value=Json.Values.Find(Key);
    double Number=0.0;
    if (!Value || !Value->IsValid() || (*Value)->Type!=EJson::Number || !(*Value)->TryGetNumber(Number) ||
        !FMath::IsFinite(Number) || Number<MIN_int32 || Number>MAX_int32 ||
        Number!=static_cast<int32>(Number)) return false;
    Out=static_cast<int32>(Number);
    return true;
}

bool IsDispatchLocationKnowledgeLevel(int32 Level)
{
    return Level>=static_cast<int32>(EOGLocationKnowledgeLevel::Rumored) &&
        Level<=static_cast<int32>(EOGLocationKnowledgeLevel::Explored);
}

bool IsDispatchKnowledgeEffect(FName Key,bool bHasSummary,FName Belief,int32 Confidence)
{
    return Key.IsNone() || (bHasSummary && Key!=FOGSharedWorldStateService::LocationKnowledgeFactKey() &&
        (Belief==TEXT("confirmed") || Belief==TEXT("estimated") || Belief==TEXT("rumor")) &&
        Confidence>=0 && Confidence<=10000);
}

bool HasDispatchSkill(IOGWorldStore& Store,const FOGEntityId& Participant,const FOGContentId& Skill,
    FName State,int64 AsOf,bool& Qualified,FString& Error)
{
    Qualified=true;
    if (Skill.IsEmpty()) return true;
    TArray<FOGEntitySkillRecord> Skills;
    if (!Store.ListEntitySkills(Participant,Skills,Error)) return false;
    const auto* Row=Skills.FindByPredicate([&](const FOGEntitySkillRecord& Candidate)
        { return Candidate.OwnerEntityId==Participant && Candidate.SkillId==Skill; });
    Qualified=false;
    return !Row || FOGCharacterProgressionService(Store).ReadSkillStateAt(*Row,State,AsOf,Qualified,Error);
}

bool ReadQualifiedDispatchParty(IOGWorldStore& Store,const TArray<FOGEntityId>& Participants,
    const TArray<FOGEntityId>& Unavailable,const FOGContentId& Skill,FName State,int64 AsOf,
    TArray<FOGEntityId>& Qualified,FString& Error)
{
    Qualified.Reset();
    if (Skill.IsEmpty()) return true;
    for (const auto& Participant:Participants)
    {
        if (Unavailable.Contains(Participant)) continue;
        bool bQualified=false;
        if (!HasDispatchSkill(Store,Participant,Skill,State,AsOf,bQualified,Error)) return false;
        if (bQualified) Qualified.Add(Participant);
    }
    return true;
}

TArray<TSharedPtr<FJsonValue>> AuthoredPartyJson(const TArray<FOGEntityId>& Participants)
{
    TArray<TSharedPtr<FJsonValue>> Ids;
    for (const auto& Id:Participants) Ids.Add(MakeShared<FJsonValueString>(Id.ToString()));
    return Ids;
}

bool FindDispatchEvidence(IOGWorldStore& Store,const FOGDispatchRecord& Order,FName Type,bool bPrior,
    FOGEntityId& Evidence,FString& Error,const TSet<FOGEntityId>* LaunchBaseline)
{
    Evidence=FOGEntityId();
    if (Type.IsNone()) return true;
    FOGWorldEventCursor Cursor;
    while (true)
    {
        TArray<FOGWorldEvent> Events;
        FOGWorldEventCursor Next;
        if (!Store.ListWorldEventsPage(Order.TargetEntityId,Type,false,64,Cursor,Events,Next,Error)) return false;
        for (const auto& Event:Events)
        {
            if (Event.WorldTick>Order.ResolveWorldTick) continue;
            if (!bPrior && (Event.WorldTick<Order.StartWorldTick ||
                (Event.WorldTick==Order.StartWorldTick && !LaunchBaseline))) return true;
            if (!bPrior && Event.WorldTick==Order.StartWorldTick && LaunchBaseline &&
                LaunchBaseline->Contains(Event.EventId)) continue;
            if (Event.EventType==Type &&
                (Event.PrimaryEntity==Order.TargetEntityId || Event.RelatedEntities.Contains(Order.TargetEntityId)))
            {
                Evidence=Event.EventId;
                return true;
            }
        }
        if (!Next.EventId.IsValid()) return true;
        if (Cursor.EventId.IsValid() && (Next.WorldTick>Cursor.WorldTick ||
            (Next.WorldTick==Cursor.WorldTick && Next.EventId.ToString()>=Cursor.EventId.ToString())))
            return DispatchError(Error,TEXT("Dispatch evidence history did not advance."));
        Cursor=Next;
    }
}

bool EvaluateDispatchObjectives(IOGWorldStore& Store,const FOGDispatchRecord& Order,
    const TArray<FOGDispatchObjectiveRecord>& Objectives,TOptional<bool> Accessible,bool& AllMet,
    TArray<TSharedPtr<FJsonValue>>& Outcomes,FString& Error,const TSet<FOGEntityId>* LaunchBaseline,
    const FOGStrategicRuleContext& Execution,const TArray<FOGEntityId>& Unavailable)
{
    AllMet=true;
    for (const auto& Objective:Objectives)
    {
        TSharedPtr<FJsonObject> Spec;
        FString Name,EventType;
        bool bNeedsAccess=false,bPrior=false;
        if (Objective.TargetEntityId!=Order.TargetEntityId || !ReadDispatchObject(Objective.StateJson,Spec) ||
            !Spec->TryGetStringField(TEXT("name"),Name) ||
            !Spec->TryGetStringField(TEXT("target_event"),EventType) ||
            !Spec->TryGetBoolField(TEXT("requires_access"),bNeedsAccess) ||
            !Spec->TryGetBoolField(TEXT("allow_prior"),bPrior))
            return DispatchError(Error,TEXT("The dispatch has an unreadable authored objective."));
        FOGEntityId Evidence;
        const FName RequiredEvent(*EventType);
        if (!FindDispatchEvidence(Store,Order,RequiredEvent,bPrior,Evidence,Error,LaunchBaseline)) return false;
        const bool bHasRequiredEvidence=RequiredEvent.IsNone() || Evidence.IsValid();
        if (bHasRequiredEvidence && bNeedsAccess && !Accessible.IsSet())
            return DispatchError(Error,TEXT("Newer target geometry cannot establish accessibility at the Dispatch deadline."));
        bool bMet=bHasRequiredEvidence && (!bNeedsAccess || Accessible.Get(false));
        FOGEntityId StageReceipt;
        FString Predicate,StageId,ParticipantRequirement;
        if (Spec->TryGetStringField(TEXT("completion_predicate"),Predicate) && !Predicate.IsEmpty())
        {
            bool Condition=false;
            if (!FOGStrategicRuleExecution::Evaluate(Store,Predicate,Execution,Condition,Error)) return false;
            bMet &= Condition;
        }
        if (Spec->TryGetStringField(TEXT("completion_stage_id"),StageId) && !StageId.IsEmpty())
        {
            const TSharedPtr<FJsonObject>* OutcomesById=nullptr;
            const TSharedPtr<FJsonObject>* Stage=nullptr;
            bool Completed=false;
            if (Execution.Facts && Execution.Facts->TryGetObjectField(TEXT("stage_outcomes"),OutcomesById) &&
                OutcomesById && (*OutcomesById)->TryGetObjectField(StageId,Stage) && Stage)
            {
                if (!(*Stage)->TryGetBoolField(TEXT("completed"),Completed) ||
                    !ReadDispatchId(**Stage,TEXT("receipt_event_id"),StageReceipt)) return false;
            }
            bMet &= Completed;
        }
        if (Spec->TryGetStringField(TEXT("participant_requirement"),ParticipantRequirement) && !ParticipantRequirement.IsEmpty())
        {
            int32 Minimum=0,Qualified=0;
            if (!Spec->TryGetNumberField(TEXT("minimum_qualified"),Minimum) || Minimum<=0) return false;
            for (const auto& Participant:Order.ParticipantEntityIds)
            {
                if (Unavailable.Contains(Participant)) continue;
                auto ParticipantContext=Execution; ParticipantContext.ActorId=Participant;
                bool Capable=false;
                if (!FOGStrategicRuleExecution::Evaluate(Store,ParticipantRequirement,ParticipantContext,Capable,Error)) return false;
                if (Capable) ++Qualified;
            }
            bMet &= Qualified>=Minimum;
        }
        AllMet &= bMet;
        auto Result=MakeShared<FJsonObject>();
        Result->SetStringField(TEXT("objective_id"),Objective.ObjectiveId.Value);
        Result->SetStringField(TEXT("name"),Name);
        Result->SetBoolField(TEXT("mandatory"),Objective.bMandatory);
        Result->SetBoolField(TEXT("met"),bMet);
        if (StageReceipt.IsValid()) Result->SetStringField(TEXT("stage_receipt_event_id"),StageReceipt.ToString());
        if (Evidence.IsValid()) Result->SetStringField(TEXT("evidence_event_id"),Evidence.ToString());
        Outcomes.Add(MakeShared<FJsonValueObject>(Result));
    }
    return true;
}
}

bool OGDispatchAuthored::Validate(const UOGGatheringDispatchDefinition& D,FString& Error)
{
    const bool bSupported=D.DispatchType==EOGDispatchType::Exploration ||
        D.DispatchType==EOGDispatchType::Reconnaissance || D.DispatchType==EOGDispatchType::Espionage ||
        D.DispatchType==EOGDispatchType::Support || D.DispatchType==EOGDispatchType::Other;
    if (!bSupported || !D.TargetLocationId.IsValid() || D.Briefing.IsEmpty() ||
        D.RiskDescription.IsEmpty() || D.SuccessSummary.IsEmpty() || D.RiskBps<0 || D.RiskBps>10000 ||
        D.RiskToleranceBps<0 || D.RiskToleranceBps>10000 ||
        D.MinimumPartySize<1 || D.MaximumPartySize<D.MinimumPartySize ||
        D.MinimumQualifiedParticipants<1 || D.MinimumQualifiedParticipants>D.MaximumPartySize ||
        (!D.RequiredParticipantSkillId.IsEmpty() && !D.RequiredParticipantSkillId.IsValid()) ||
        (D.RequiredParticipantSkillId.IsEmpty()!=D.RequiredParticipantSkillState.IsNone()) ||
        (D.bTransferHoldingStock && (D.DispatchType!=EOGDispatchType::Support || D.TargetLocationId==D.LocationId ||
            !D.ResourceId.IsValid() || D.ResourceName.IsEmpty() || D.Amount<=0)))
        return DispatchError(Error,TEXT("Dispatch requires an original target, briefing, risk policy, valid party limits and success effects."));
    if (D.bRevealLocation && !IsDispatchLocationKnowledgeLevel(static_cast<int32>(D.RevealedLocationLevel)))
        return DispatchError(Error,TEXT("Dispatch has an invalid authored location knowledge level."));
    if (!IsDispatchKnowledgeEffect(D.KnowledgeFactKey,!D.KnowledgeSummary.IsEmpty(),
        D.KnowledgeBeliefState,D.KnowledgeConfidenceBps))
        return DispatchError(Error,TEXT("Dispatch knowledge needs its own fact key, authored summary, belief and confidence."));

    if (D.ParticipantRecoveryWorldTicks<0 ||
        (!D.HardConstraintsJson.IsEmpty() && !FOGStrategicRuleExecution::ValidatePredicate(D.HardConstraintsJson,Error)) ||
        (!D.AbortWhenJson.IsEmpty() && !FOGStrategicRuleExecution::ValidatePredicate(D.AbortWhenJson,Error))) return false;
    TSet<FOGContentId> Ids;
    bool bMandatory=false;
    for (const auto& Objective:D.Objectives)
    {
        if (!Objective.ObjectiveId.IsValid() || Objective.DisplayName.IsEmpty() || Ids.Contains(Objective.ObjectiveId) ||
            (!Objective.bRequireAccessibleTarget && Objective.TargetEventType.IsNone() &&
                Objective.CompletionPredicateJson.IsEmpty() && !Objective.CompletionStageId.IsValid()))
            return DispatchError(Error,TEXT("Dispatch objectives need distinct IDs and a canonical target predicate."));
        Ids.Add(Objective.ObjectiveId);
        bMandatory |= Objective.bMandatory;
        if ((!Objective.CompletionPredicateJson.IsEmpty() &&
                !FOGStrategicRuleExecution::ValidatePredicate(Objective.CompletionPredicateJson,Error)) ||
            (!Objective.ParticipantRequirementJson.IsEmpty() &&
                (!FOGStrategicRuleExecution::ValidatePredicate(Objective.ParticipantRequirementJson,Error) ||
                 Objective.MinimumQualifiedParticipants<=0 || Objective.MinimumQualifiedParticipants>D.MaximumPartySize))) return false;
    }
    TSet<FOGContentId> Stages;
    for (const auto& Stage:D.MissionStages)
    {
        const auto* Objective=D.Objectives.FindByPredicate([&](const auto& O){return O.ObjectiveId==Stage.ObjectiveId;});
        if (!Stage.StageId.IsValid() || Stages.Contains(Stage.StageId) || !Objective ||
            Stage.OffsetWorldTicks<=0 || Stage.OffsetWorldTicks>=D.DurationTicks || Stage.RiskBps < -1 || Stage.RiskBps>10000 ||
            !FOGStrategicRuleExecution::ValidatePredicate(Stage.RequirementsJson,Error) ||
            (!Stage.AbortWhenJson.IsEmpty() && !FOGStrategicRuleExecution::ValidatePredicate(Stage.AbortWhenJson,Error)) ||
            (!Objective->bMandatory && !FOGStrategicRuleExecution::ValidatePredicate(Stage.CompatibleWithPrimaryWhenJson,Error)))
            return DispatchError(Error,TEXT("Mission stages require actual objectives, canonical requirements and dates before final resolution."));
        Stages.Add(Stage.StageId);
        bool TerritorialLoss=false,FacilityLoss=false;
        if (!FOGStrategicOutcomeScope::HasDestructiveOutcome(Stage.TerritorialOutcomesJson,TerritorialLoss,Error) ||
            !FOGStrategicOutcomeScope::HasDestructiveOutcome(Stage.FacilityOutcomesJson,FacilityLoss,Error) ||
            Stage.RequestedIrreversibleLossBps<0 || Stage.RequestedIrreversibleLossBps>10000 ||
            Stage.MaximumOfflineLossBps<0 || Stage.MaximumOfflineLossBps>10000 ||
            ((TerritorialLoss || FacilityLoss) && Stage.RequestedIrreversibleLossBps==0))
            return DispatchError(Error,TEXT("Destructive mission stages require their authored consequence governor assessment."));
        for (const auto& Transfer:Stage.ResourceTransfers)
            if (Transfer.SourceBinding.IsNone() || Transfer.DestinationBinding.IsNone() ||
                !Transfer.ResourceId.IsValid() || Transfer.Amount<=0 || Transfer.SourceBinding==Transfer.DestinationBinding)
                return DispatchError(Error,TEXT("Dispatch resource movement requires distinct real stores and a positive authored amount."));
        for (const auto* Text:{&Stage.TerritorialOutcomesJson,&Stage.FacilityOutcomesJson})
        {
            TArray<TSharedPtr<FJsonValue>> Rows;
            if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(*Text),Rows))
                return DispatchError(Error,TEXT("Mission consequences must be authored consequence arrays."));
        }
    }
    for (const auto& Objective:D.Objectives)
        if (Objective.CompletionStageId.IsValid() && !Stages.Contains(Objective.CompletionStageId))
            return DispatchError(Error,TEXT("An objective references a missing executed mission stage."));
    if (!bMandatory) return DispatchError(Error,TEXT("Dispatch needs an authored mandatory objective."));
    FPartyShape Shape;
    return DescribePartyShape(D,Shape,Error);
}

bool OGDispatchAuthored::Prepare(IOGWorldStore& Store,const UOGGatheringDispatchDefinition& D,
    FOGGatheringDispatchQuote& Quote,int64 Tick,FString& Error)
{
    bool bRulerFound=false;
    FName RulerKind;
    FString RulerState;
    int64 RulerRevision=0;
    if (!Store.TryReadEntity(Quote.RulerId,bRulerFound,RulerKind,RulerState,RulerRevision,Error)) return false;
    if (!bRulerFound || RulerKind!=TEXT("ruler") || RulerState.Contains(TEXT("\"diagnosticFixture\"")))
        return DispatchError(Error,TEXT("Production dispatch requires a canonical Ruler."));
    Quote.TargetLocationId=D.TargetLocationId;
    Quote.Risk=D.RiskBps;
    Quote.RiskTolerance=D.RiskToleranceBps;
    FPartyShape Shape;
    if (!DescribePartyShape(D,Shape,Error)) return false;
    Quote.MinimumPartySize=Shape.Minimum;
    Quote.Briefing=D.Briefing.ToString();
    Quote.RiskDescription=D.RiskDescription.ToString();
    if (D.bRequireKnownTarget)
    {
        bool bKnown=false;
        EOGLocationKnowledgeLevel Level=EOGLocationKnowledgeLevel::Rumored;
        if (!FOGSharedWorldStateService(Store).TryReadLocationKnowledge(Quote.RulerId,D.TargetLocationId,bKnown,Level,Error,Tick))
            return false;
        if (!bKnown || Level==EOGLocationKnowledgeLevel::Unknown)
        {
            Quote.bVisible=false;
            Quote.Name.Reset();
            Quote.Reason=TEXT("This dispatch target is unknown.");
            return true;
        }
    }
    FOGLocationRecord Target;
    bool bFound=false;
    if (!Store.TryReadLocation(D.TargetLocationId,bFound,Target,Error)) return false;
    if (!bFound || Target.CreatedWorldTick>Tick) Quote.Reason=TEXT("The original dispatch target is unavailable.");
    if (!Quote.Reason.IsEmpty()) return true;

    auto Plan=MakeShared<FJsonObject>();
    Plan->SetStringField(TEXT("origin"),D.LocationId.ToString());
    Plan->SetStringField(TEXT("target"),D.TargetLocationId.ToString());
    Plan->SetNumberField(TEXT("type"),static_cast<int32>(D.DispatchType));
    Plan->SetStringField(TEXT("briefing"),Quote.Briefing);
    Plan->SetStringField(TEXT("risk_description"),Quote.RiskDescription);
    Plan->SetStringField(TEXT("source_reference"),D.OriginalSourceReference);
    Plan->SetStringField(TEXT("skill_id"),D.RequiredParticipantSkillId.Value);
    Plan->SetStringField(TEXT("skill_state"),D.RequiredParticipantSkillState.ToString());
    Plan->SetNumberField(TEXT("minimum_party_size"),D.MinimumPartySize);
    Plan->SetNumberField(TEXT("maximum_party_size"),D.MaximumPartySize);
    Plan->SetNumberField(TEXT("minimum_qualified_participants"),D.MinimumQualifiedParticipants);
    Plan->SetStringField(TEXT("summary"),D.SuccessSummary.ToString());
    Plan->SetBoolField(TEXT("transfer"),D.bTransferHoldingStock);
    Plan->SetStringField(TEXT("resource"),D.ResourceId.Value);
    Plan->SetStringField(TEXT("resource_name"),D.ResourceName.ToString());
    Plan->SetStringField(TEXT("amount"),LexToString(D.Amount));
    Plan->SetBoolField(TEXT("reveal_location"),D.bRevealLocation);
    Plan->SetNumberField(TEXT("knowledge_level"),static_cast<int32>(D.RevealedLocationLevel));
    Plan->SetStringField(TEXT("knowledge_fact"),D.KnowledgeFactKey.ToString());
    Plan->SetStringField(TEXT("knowledge_summary"),D.KnowledgeSummary.ToString());
    Plan->SetStringField(TEXT("knowledge_belief"),D.KnowledgeBeliefState.ToString());
    Plan->SetNumberField(TEXT("knowledge_confidence"),D.KnowledgeConfidenceBps);
    Plan->SetStringField(TEXT("hard_constraints_json"),D.HardConstraintsJson);
    Plan->SetStringField(TEXT("abort_when_json"),D.AbortWhenJson);
    Plan->SetStringField(TEXT("recovery_world_ticks_exact"),LexToString(D.ParticipantRecoveryWorldTicks));
    TArray<TSharedPtr<FJsonValue>> Stages;
    for (const auto& Stage:D.MissionStages)
    {
        auto Row=MakeShared<FJsonObject>();
        Row->SetStringField(TEXT("stage_id"),Stage.StageId.ToString());
        Row->SetStringField(TEXT("objective_id"),Stage.ObjectiveId.ToString());
        Row->SetStringField(TEXT("offset_world_ticks_exact"),LexToString(Stage.OffsetWorldTicks));
        Row->SetStringField(TEXT("requirements_json"),Stage.RequirementsJson);
        Row->SetStringField(TEXT("abort_when_json"),Stage.AbortWhenJson);
        Row->SetStringField(TEXT("compatible_with_primary_json"),Stage.CompatibleWithPrimaryWhenJson);
        Row->SetNumberField(TEXT("risk_bps"),Stage.RiskBps);
        Row->SetBoolField(TEXT("abort_on_failure"),Stage.bAbortOnFailure);
        Row->SetNumberField(TEXT("requested_loss_bps"),Stage.RequestedIrreversibleLossBps);
        Row->SetNumberField(TEXT("maximum_loss_bps"),Stage.MaximumOfflineLossBps);
        Row->SetBoolField(TEXT("protected_collapse"),Stage.bProtectedCatastrophicOutcome);
        Row->SetStringField(TEXT("exceptional_event_kind"),Stage.ExceptionalEventKind.ToString());
        Row->SetStringField(TEXT("territorial_outcomes_json"),Stage.TerritorialOutcomesJson);
        Row->SetStringField(TEXT("facility_outcomes_json"),Stage.FacilityOutcomesJson);
        TArray<TSharedPtr<FJsonValue>> Transfers;
        for (const auto& Transfer:Stage.ResourceTransfers)
        {
            auto Move=MakeShared<FJsonObject>();
            Move->SetStringField(TEXT("source"),Transfer.SourceBinding.ToString());
            Move->SetStringField(TEXT("destination"),Transfer.DestinationBinding.ToString());
            Move->SetStringField(TEXT("resource_id"),Transfer.ResourceId.ToString());
            Move->SetStringField(TEXT("amount_exact"),LexToString(Transfer.Amount));
            Transfers.Add(MakeShared<FJsonValueObject>(Move));
        }
        Row->SetArrayField(TEXT("resource_transfers"),Transfers);
        Stages.Add(MakeShared<FJsonValueObject>(Row));
    }
    Plan->SetArrayField(TEXT("mission_stages"),Stages);
    if (const auto* Journey=Cast<UOGDispatchJourneyDefinition>(&D))
        if (!FOGDispatchJourney::Quote(Store,*Journey,Quote,Tick,Plan,Error)) return false;
    Quote.AuthoredPlanJson=WriteDispatchObject(Plan);

    for (const auto& Objective:D.Objectives)
    {
        FOGDispatchObjectiveRecord& Row=Quote.Objectives.AddDefaulted_GetRef();
        Row.ObjectiveId=Objective.ObjectiveId;
        Row.bMandatory=Objective.bMandatory;
        Row.Priority=Objective.Priority;
        Row.TargetEntityId=D.TargetLocationId;
        auto Spec=MakeShared<FJsonObject>();
        Spec->SetStringField(TEXT("name"),Objective.DisplayName.ToString());
        Spec->SetStringField(TEXT("target_event"),Objective.TargetEventType.ToString());
        Spec->SetBoolField(TEXT("requires_access"),Objective.bRequireAccessibleTarget);
        Spec->SetBoolField(TEXT("allow_prior"),Objective.bAllowPriorEvidence);
        Spec->SetStringField(TEXT("completion_predicate"),Objective.CompletionPredicateJson);
        Spec->SetStringField(TEXT("completion_stage_id"),Objective.CompletionStageId.ToString());
        Spec->SetStringField(TEXT("participant_requirement"),Objective.ParticipantRequirementJson);
        Spec->SetNumberField(TEXT("minimum_qualified"),Objective.MinimumQualifiedParticipants);
        Row.StateJson=WriteDispatchObject(Spec);
        Quote.ObjectiveNames.Add(Objective.DisplayName.ToString()+
            (Objective.bMandatory?TEXT(" (required)"):TEXT(" (secondary)")));
    }
    FOGDispatchConstraintRecord& Constraint=Quote.Constraints.AddDefaulted_GetRef();
    Constraint.ConstraintId=D.DefinitionId;
    Constraint.StateJson=Quote.AuthoredPlanJson;
    return true;
}

bool OGDispatchAuthored::BuildContext(IOGWorldStore& Store,const FOGEntityId& Issuer,
    const FOGEntityId& Territory,const FOGEntityId& Origin,const FOGEntityId& Target,
    const TArray<FOGEntityId>& Participants,int64 Tick,FOGStrategicRuleContext& Context,FString& Error)
{
    Context={};
    Context.ActorId=Issuer; Context.TargetId=Target; Context.LocationId=Target;
    Context.TerritoryId=Territory; Context.WorldTick=Tick;
    Context.Bindings.Add(TEXT("issuer"),Issuer);
    Context.Bindings.Add(TEXT("origin"),Origin);
    for (int32 Index=0;Index<Participants.Num();++Index)
        Context.Bindings.Add(FName(*FString::Printf(TEXT("participant_%d"),Index)),Participants[Index]);
    TArray<FOGTerritoryClaimRecord> Claims;
    if (!FOGTerritoryControlService(Store).ListActiveClaimsForLocation(Target,Claims,Error,Tick)) return false;
    TSet<FOGEntityId> Territories;
    for (const auto& Claim:Claims) Territories.Add(Claim.TerritoryId);
    if (Territories.Num()==1)
        for (const auto& Id:Territories) Context.Bindings.Add(TEXT("target_territory"),Id);
    return true;
}

bool OGDispatchAuthored::BindMissionEvidence(IOGWorldStore& Store,const FOGDispatchRecord& Order,
    const FJsonObject& Plan,const TSharedPtr<FJsonObject>& Mission,int64 Tick,FString& Error)
{
    if (!Plan.HasField(TEXT("mission_stages"))) return !Mission ||
        DispatchError(Error,TEXT("A legacy order cannot acquire unissued mission stages."));
    const TArray<TSharedPtr<FJsonValue>>* Stages=nullptr;
    const TSharedPtr<FJsonObject>* Saved=nullptr;
    bool Aborted=false;
    if (!Mission || !Plan.TryGetArrayField(TEXT("mission_stages"),Stages) || !Stages ||
        !Mission->TryGetObjectField(TEXT("stage_outcomes"),Saved) || !Saved || !Saved->IsValid() ||
        !Mission->TryGetBoolField(TEXT("aborted"),Aborted))
        return DispatchError(Error,TEXT("The issued mission has lost its milestone record."));
    auto Verified=MakeShared<FJsonObject>();
    TSet<FString> Seen;
    bool HasAbortReceipt=false;
    for (const auto& Value:*Stages)
    {
        const auto Stage=Value.IsValid()?Value->AsObject():nullptr;
        FString StageId,ObjectiveId,OffsetText; int64 Offset=0;
        if (!Stage || !Stage->TryGetStringField(TEXT("stage_id"),StageId) || StageId.IsEmpty() || Seen.Contains(StageId) ||
            !Stage->TryGetStringField(TEXT("objective_id"),ObjectiveId) || ObjectiveId.IsEmpty() ||
            !Stage->TryGetStringField(TEXT("offset_world_ticks_exact"),OffsetText) ||
            !LexTryParseString(Offset,*OffsetText) || LexToString(Offset)!=OffsetText ||
            Offset<=0 || Offset>=Order.ResolveWorldTick-Order.StartWorldTick)
            return DispatchError(Error,TEXT("The issued mission has an invalid milestone binding."));
        Seen.Add(StageId);
        const int64 StageTick=Order.StartWorldTick+Offset;
        if (!(*Saved)->HasField(StageId))
        {
            if (!Aborted && StageTick<Tick)
                return DispatchError(Error,TEXT("A prior mission milestone has not been settled."));
            continue;
        }
        const TSharedPtr<FJsonObject>* SavedStage=nullptr;
        FOGEntityId ReceiptId;
        if (StageTick>Tick || !(*Saved)->TryGetObjectField(StageId,SavedStage) || !SavedStage ||
            !SavedStage->IsValid() || !ReadDispatchId(**SavedStage,TEXT("receipt_event_id"),ReceiptId))
            return DispatchError(Error,TEXT("A mission milestone lacks its exact receipt."));
        bool Found=false;
        FOGWorldEvent Event;
        if (!Store.TryReadWorldEvent(ReceiptId,Found,Event,Error)) return false;
        TSharedPtr<FJsonObject> Payload;
        FString System,BoundStage,BoundObjective,When;
        FOGEntityId BoundReceipt;
        bool Completed=false,Returned=false;
        if (!Found || Event.EventId!=ReceiptId || Event.EventType!=TEXT("world.strategic_resolved") ||
            Event.PrimaryEntity!=Order.OwnerEntityId || Event.WorldTick!=StageTick ||
            !Event.RelatedEntities.Contains(Order.DispatchId) || !Event.RelatedEntities.Contains(Order.TargetEntityId) ||
            !ReadDispatchObject(Event.PayloadJson,Payload) || !Payload->TryGetStringField(TEXT("system"),System) ||
            System!=TEXT("dispatch") || !Payload->TryGetStringField(TEXT("stage_id"),BoundStage) || BoundStage!=StageId ||
            !Payload->TryGetStringField(TEXT("objective_id"),BoundObjective) || BoundObjective!=ObjectiveId ||
            !Payload->TryGetStringField(TEXT("world_tick_exact"),When) || When!=LexToString(StageTick) ||
            !ReadDispatchId(*Payload,TEXT("receipt_event_id"),BoundReceipt) || BoundReceipt!=ReceiptId ||
            !Payload->TryGetBoolField(TEXT("completed"),Completed) || !Payload->TryGetBoolField(TEXT("aborted"),Returned) ||
            (Completed && Returned))
            return DispatchError(Error,TEXT("The milestone receipt does not belong to this order and objective."));
        for (const auto& Participant:Order.ParticipantEntityIds)
            if (!Event.RelatedEntities.Contains(Participant))
                return DispatchError(Error,TEXT("The milestone receipt belongs to a different party."));
        HasAbortReceipt |= Returned;
        Verified->SetObjectField(StageId,Payload);
    }
    if (Aborted!=HasAbortReceipt || Verified->Values.Num()!=(*Saved)->Values.Num())
        return DispatchError(Error,TEXT("The mission contains an unissued outcome or an unproven return."));
    if (Plan.HasField(TEXT("journey_v1")) && !FOGDispatchJourney::VerifyMilestones(Store,Order,Verified,Tick,Error)) return false;
    // The entity retains a lookup index; only the committed journal payload may
    // satisfy the next stage's fact predicate or a final objective.
    Mission->SetObjectField(TEXT("stage_outcomes"),Verified);
    Mission->SetArrayField(TEXT("stages"),*Stages);
    return true;
}

bool OGDispatchAuthored::ReadIssuedQualification(IOGWorldStore& Store,const FOGDispatchRecord& Order,
    const FJsonObject& Plan,const TArray<FOGEntityId>& Unavailable,int64 Tick,
    bool& Qualified,TArray<FOGEntityId>& Skilled,FString& Error)
{
    Qualified=false;
    FString Skill,SkillState;
    if (!Plan.TryGetStringField(TEXT("skill_id"),Skill) || !Plan.TryGetStringField(TEXT("skill_state"),SkillState) ||
        (Skill.IsEmpty()!=FName(*SkillState).IsNone()) || (!Skill.IsEmpty() && !FOGContentId(Skill).IsValid()))
        return DispatchError(Error,TEXT("The saved dispatch capability requirement is unreadable."));
    // Previously persisted authored orders had exactly one participant.
    int32 Minimum=1,Maximum=1,MinimumQualified=1;
    if (Plan.HasField(TEXT("minimum_party_size")) &&
        (!ReadExactDispatchInt32(Plan,TEXT("minimum_party_size"),Minimum) ||
            !ReadExactDispatchInt32(Plan,TEXT("maximum_party_size"),Maximum) ||
            !ReadExactDispatchInt32(Plan,TEXT("minimum_qualified_participants"),MinimumQualified)))
        return DispatchError(Error,TEXT("The saved dispatch party contract is unreadable."));
    const int32 PartySize=Order.ParticipantEntityIds.Num();
    if (Minimum<1 || Maximum<Minimum || MinimumQualified<1 || MinimumQualified>Maximum ||
        PartySize<Minimum || PartySize>Maximum)
        return DispatchError(Error,TEXT("The saved dispatch party does not match its authored limits."));

    if (!ReadQualifiedDispatchParty(Store,Order.ParticipantEntityIds,Unavailable,
        FOGContentId(Skill),FName(*SkillState),Tick,Skilled,Error)) return false;
    Qualified=Skill.IsEmpty() || Skilled.Num()>=MinimumQualified;
    return true;
}

bool OGDispatchAuthored::CheckQualification(IOGWorldStore& Store,const UOGGatheringDispatchDefinition& D,
    const FOGGatheringDispatchQuote& Quote,int64 Tick,bool& Qualified,FString& Error,FString* Missing)
{
    if (Missing) Missing->Reset();
    const auto& Participants=Quote.ParticipantIds;
    TArray<FOGEntityId> Skilled;
    if (!ReadQualifiedDispatchParty(Store,Participants,{},D.RequiredParticipantSkillId,
        D.RequiredParticipantSkillState,Tick,Skilled,Error)) return false;
    Qualified=D.RequiredParticipantSkillId.IsEmpty() || Skilled.Num()>=D.MinimumQualifiedParticipants;
    if (!Qualified && Missing)
        *Missing=FString::Printf(TEXT("Required skill: %d of %d qualified."),Skilled.Num(),D.MinimumQualifiedParticipants);
    FOGStrategicRuleContext Context;
    if (!BuildContext(Store,Quote.RulerId,Quote.TerritoryId,D.LocationId,D.TargetLocationId,
        Participants,Tick,Context,Error)) return false;
    for (const auto& Objective:D.Objectives)
    {
        if (!Objective.bMandatory || Objective.ParticipantRequirementJson.IsEmpty()) continue;
        int32 Capable=0;
        for (const auto& Participant:Participants)
        {
            Context.ActorId=Participant;
            bool Meets=false;
            if (!FOGStrategicRuleExecution::Evaluate(Store,Objective.ParticipantRequirementJson,Context,Meets,Error)) return false;
            if (Meets) ++Capable;
        }
        if (Capable<Objective.MinimumQualifiedParticipants)
        {
            Qualified=false;
            if (Missing && Missing->IsEmpty())
                *Missing=FString::Printf(TEXT("%s: %d of %d qualified. Check the party order."),
                    *Objective.DisplayName.ToString(),Capable,Objective.MinimumQualifiedParticipants);
        }
    }
    return true;
}

bool OGDispatchAuthored::CaptureLaunchEvidence(IOGWorldStore& Store, const UOGGatheringDispatchDefinition& Definition,
    int64 Tick, TArray<FOGEntityId>& BeforeLaunch, FString& Error)
{
    BeforeLaunch.Reset();
    if (!Store.IsWriteTransactionActive() || Tick < 0 || !Definition.TargetLocationId.IsValid())
        return DispatchError(Error, TEXT("Dispatch launch evidence requires its originating World transaction."));
    TSet<FName> Types;
    for (const auto& Objective : Definition.Objectives)
        if (!Objective.bAllowPriorEvidence && !Objective.TargetEventType.IsNone())
            Types.Add(Objective.TargetEventType);
    TSet<FOGEntityId> Seen;
    for (const FName Type : Types)
    {
        FOGWorldEventCursor Cursor;
        bool bReachedOlder = false;
        do
        {
            TArray<FOGWorldEvent> Events;
            FOGWorldEventCursor Next;
            if (!Store.ListWorldEventsPage(Definition.TargetLocationId, Type, false, 64, Cursor, Events, Next, Error))
                return false;
            for (const auto& Event : Events)
            {
                if (Event.WorldTick < Tick) { bReachedOlder = true; break; }
                if (Event.WorldTick != Tick) continue;
                if (!Event.EventId.IsValid() || Event.EventType != Type ||
                    (Event.PrimaryEntity != Definition.TargetLocationId && !Event.RelatedEntities.Contains(Definition.TargetLocationId)))
                    return DispatchError(Error, TEXT("Dispatch launch history returned evidence outside its authored target."));
                Seen.Add(Event.EventId);
            }
            if (Cursor.EventId.IsValid() && Next.EventId.IsValid() &&
                (Next.WorldTick > Cursor.WorldTick ||
                 (Next.WorldTick == Cursor.WorldTick && Next.EventId.ToString() >= Cursor.EventId.ToString())))
                return DispatchError(Error, TEXT("Dispatch launch evidence history did not advance."));
            Cursor = Next;
        } while (!bReachedOlder && Cursor.EventId.IsValid());
    }
    BeforeLaunch = Seen.Array();
    BeforeLaunch.Sort([](const auto& A, const auto& B) { return A.ToString() < B.ToString(); });
    return true;
}

bool OGDispatchAuthored::Evaluate(IOGWorldStore& Store,const FOGDispatchRecord& Order,
    const FOGDispatchResolutionContext& Policy,const FOGEntityId& HoldingOrigin,const FOGEntityId& ReceiptId,int64 Tick,bool bOffline,
    bool bHoldingAccess,const TArray<FOGEntityId>& UnavailableParticipants,
    FOGDispatchResolutionResult& Result,TOptional<EOGLocationKnowledgeLevel>& OutLocationDiscovery,
    TOptional<FOGKnowledgeFactRecord>& OutKnowledgeFact,FString& Error,const TSet<FOGEntityId>* LaunchBaseline)
{
    OutLocationDiscovery.Reset();
    OutKnowledgeFact.Reset();
    TSharedPtr<FJsonObject> Envelope,Plan;
    FString PlanText,DefinitionId,Summary;
    FOGEntityId Origin,Target,Territory;
    int32 Type=0;
    if (!ReadDispatchObject(Policy.AbortPolicyJson,Envelope) ||
        !Envelope->TryGetStringField(TEXT("definition_id"),DefinitionId) ||
        !Envelope->TryGetStringField(TEXT("authored_plan"),PlanText) ||
        Policy.HardConstraints.Num()!=1 || Policy.HardConstraints[0].ConstraintId!=FOGContentId(DefinitionId) ||
        Policy.HardConstraints[0].StateJson!=PlanText || Policy.MandatoryObjectives.IsEmpty() ||
        !ReadDispatchObject(PlanText,Plan) || !ReadDispatchId(*Plan,TEXT("origin"),Origin) || Origin!=HoldingOrigin ||
        !ReadDispatchId(*Plan,TEXT("target"),Target) || Target!=Order.TargetEntityId ||
        !Plan->TryGetNumberField(TEXT("type"),Type) || Type!=static_cast<int32>(Order.Type) ||
        ((Envelope->HasField(TEXT("territory_id")) || Plan->HasField(TEXT("mission_stages"))) &&
            !ReadDispatchId(*Envelope,TEXT("territory_id"),Territory)) ||
        !Plan->TryGetStringField(TEXT("summary"),Summary))
        return DispatchError(Error,TEXT("The authored dispatch no longer matches its saved policy."));

    FOGLocationRecord Location;
    bool bTarget=false,bQualified=false;
    TArray<FOGEntityId> Qualified;
    if (!Store.TryReadLocation(Target,bTarget,Location,Error) ||
        !ReadIssuedQualification(Store,Order,*Plan,UnavailableParticipants,Order.ResolveWorldTick,
            bQualified,Qualified,Error)) return false;
    // An existence test is determinate; prior accessibility is not when its
    // latest observation is newer than the authored objective deadline.
    bTarget = bTarget && Location.CreatedWorldTick <= Order.ResolveWorldTick;
    TOptional<bool> Accessible;
    if (!bTarget || Location.LatestGeometryWorldTick <= Order.ResolveWorldTick)
        Accessible = bTarget && Location.bPhysicallyAccessible;
    const bool bParticipantAvailable=UnavailableParticipants.IsEmpty();
    FOGStrategicRuleContext Execution;
    if (!BuildContext(Store,Order.OwnerEntityId,Territory,Origin,Target,Order.ParticipantEntityIds,
        Order.ResolveWorldTick,Execution,Error)) return false;
    Execution.SubjectId=Order.DispatchId;
    bool StateFound=false; FName StateKind; FString ExecutionState; int64 ExecutionRevision=0;
    if (!Store.TryReadEntity(Order.DispatchId,StateFound,StateKind,ExecutionState,ExecutionRevision,Error)) return false;
    TSharedPtr<FJsonObject> SavedExecution; const TSharedPtr<FJsonObject>* Mission=nullptr;
    if (StateFound && (StateKind!=TEXT("dispatch") || !ReadDispatchObject(ExecutionState,SavedExecution)))
        return DispatchError(Error,TEXT("Dispatch execution state has changed identity."));
    if (SavedExecution && SavedExecution->TryGetObjectField(TEXT("mission_execution"),Mission) && Mission)
        Execution.Facts=*Mission;
    if (!BindMissionEvidence(Store,Order,*Plan,Execution.Facts,Order.ResolveWorldTick,Error)) return false;
    auto Outcome=MakeShared<FJsonObject>();
    TArray<TSharedPtr<FJsonValue>> ObjectiveResults;
    bool bMandatory=false,bSecondary=true;
    if (!EvaluateDispatchObjectives(Store,Order,Policy.MandatoryObjectives,Accessible,
        bMandatory,ObjectiveResults,Error,LaunchBaseline,Execution,UnavailableParticipants)) return false;
    Result.bMandatoryObjectivesEvaluated=true;
    bool bHardConstraints=bHoldingAccess && bTarget && bQualified;
    FString AdditionalConstraints,AbortRule;
    if (Plan->TryGetStringField(TEXT("hard_constraints_json"),AdditionalConstraints) && !AdditionalConstraints.IsEmpty())
    {
        bool Met=false;
        if (!FOGStrategicRuleExecution::Evaluate(Store,AdditionalConstraints,Execution,Met,Error)) return false;
        bHardConstraints &= Met;
    }
    Result.bHardConstraintsEvaluated=true;
    bool bAbort=false;
    if (Plan->TryGetStringField(TEXT("abort_when_json"),AbortRule) && !AbortRule.IsEmpty() &&
        !FOGStrategicRuleExecution::Evaluate(Store,AbortRule,Execution,bAbort,Error)) return false;
    if (Execution.Facts)
    { bool Aborted=false; Execution.Facts->TryGetBoolField(TEXT("aborted"),Aborted); bAbort |= Aborted; }
    const bool bWithinTolerance=Order.RiskBps<=Policy.RiskToleranceBps && !bAbort;
    Result.bSurvivalAbortPolicyEvaluated=true;

    bool bSuccess=bMandatory && bHardConstraints && bParticipantAvailable && bWithinTolerance;
    const TCHAR* Failure=!bParticipantAvailable?TEXT("A member of the assigned party is no longer available."):
        !bHardConstraints?TEXT("A target, capability or holding requirement changed."):
        !bWithinTolerance?TEXT("The order returned under its authored risk policy."):
        TEXT("The required objectives were not met by the deadline.");
    const bool bSecondaryEvaluated=bSuccess;
    if (bSecondaryEvaluated && !EvaluateDispatchObjectives(Store,Order,Policy.SecondaryObjectives,
        Accessible,bSecondary,ObjectiveResults,Error,LaunchBaseline,Execution,UnavailableParticipants)) return false;

    bool bTransfer=false,bReveal=false;
    FString Resource,ResourceName,AmountText,FactKey,KnowledgeSummary,Belief;
    int32 KnowledgeLevel=0,Confidence=0;
    if (!Plan->TryGetBoolField(TEXT("transfer"),bTransfer) ||
        !Plan->TryGetBoolField(TEXT("reveal_location"),bReveal) ||
        !Plan->TryGetStringField(TEXT("resource"),Resource) ||
        !Plan->TryGetStringField(TEXT("resource_name"),ResourceName) ||
        !Plan->TryGetStringField(TEXT("amount"),AmountText) ||
        !ReadExactDispatchInt32(*Plan,TEXT("knowledge_level"),KnowledgeLevel) ||
        !Plan->TryGetStringField(TEXT("knowledge_fact"),FactKey) ||
        !Plan->TryGetStringField(TEXT("knowledge_summary"),KnowledgeSummary) ||
        !Plan->TryGetStringField(TEXT("knowledge_belief"),Belief) ||
        !ReadExactDispatchInt32(*Plan,TEXT("knowledge_confidence"),Confidence))
        return DispatchError(Error,TEXT("Dispatch success effects are unreadable."));

    const FName KnowledgeKey(*FactKey), BeliefState(*Belief);
    // Inactive effects retain the original unset defaults (including
    // confidence -1). Active effects obey the same contract as authored input.
    if ((bReveal && !IsDispatchLocationKnowledgeLevel(KnowledgeLevel)) ||
        !IsDispatchKnowledgeEffect(KnowledgeKey,!KnowledgeSummary.IsEmpty(),BeliefState,Confidence))
        return DispatchError(Error,TEXT("The saved Dispatch knowledge effect is invalid."));

    int64 Delivered=0;
    if (bSuccess && bTransfer)
    {
        int64 Amount=0,Stock=0,Destination=0;
        bool bSourceFound=false,bDestinationFound=false;
        const FOGContentId ResourceId(Resource);
        if (Order.Type!=EOGDispatchType::Support || Origin==Target || !ResourceId.IsValid() ||
            !LexTryParseString(Amount,*AmountText) || AmountText!=LexToString(Amount) || Amount<=0)
            return DispatchError(Error,TEXT("Invalid saved support transfer."));
        if (!Store.TryReadResourceBalance(Origin,ResourceId,bSourceFound,Stock,Error, Tick)) return false;
        if (bSourceFound && Stock >= Amount &&
            !Store.TryReadResourceBalance(Target,ResourceId,bDestinationFound,Destination,Error, Tick)) return false;
        if (!bDestinationFound) Destination=0;
        if (!bSourceFound || Stock<Amount || Destination<0 || Destination>MAX_int64-Amount)
        {
            bSuccess=false;
            Failure=TEXT("The source stock or receiving capacity changed before delivery.");
        }
        else
        {
            if (!Store.SetResourceBalance(Origin,ResourceId,Stock-Amount,Error, Tick) ||
                !Store.SetResourceBalance(Target,ResourceId,Destination+Amount,Error, Tick)) return false;
            Delivered=Amount;
            Summary+=TEXT(" ")+FText::AsNumber(Delivered).ToString()+TEXT(" ")+ResourceName+TEXT(" delivered.");
            Outcome->SetStringField(TEXT("resource_id"),Resource);
            Outcome->SetStringField(TEXT("source_remaining_exact"),LexToString(Stock-Amount));
            Outcome->SetStringField(TEXT("target_balance_exact"),LexToString(Destination+Amount));
        }
    }
    if (bSuccess && bReveal)
    {
        FOGSharedWorldStateService Knowledge(Store);
        const auto Level=static_cast<EOGLocationKnowledgeLevel>(KnowledgeLevel);
        bool bKnown=false;
        EOGLocationKnowledgeLevel Prior=EOGLocationKnowledgeLevel::Unknown;
        if (!Knowledge.TryReadLocationKnowledge(Order.OwnerEntityId,Target,bKnown,Prior,Error,Tick)) return false;
        OutLocationDiscovery = Level;
        Outcome->SetStringField(TEXT("revealed_location_id"),Target.ToString());
        Outcome->SetNumberField(TEXT("reported_location_knowledge_level"),KnowledgeLevel);
        Outcome->SetNumberField(TEXT("location_knowledge_level"),
            bKnown ? FMath::Max(KnowledgeLevel,static_cast<int32>(Prior)) : KnowledgeLevel);
    }
    if (bSuccess && !KnowledgeKey.IsNone())
    {
        bool bFound=false;
        FOGKnowledgeFactRecord Fact;
        if (!Store.TryReadKnowledgeFact(Order.OwnerEntityId,KnowledgeKey,Target,bFound,Fact,Error)) return false;
        if (!bFound)
        {
            Fact=FOGKnowledgeFactRecord();
            Fact.OwnerEntityId=Order.OwnerEntityId;
            Fact.SubjectEntityId=Target;
            Fact.FactKey=KnowledgeKey;
            auto Value=MakeShared<FJsonObject>();
            Value->SetStringField(TEXT("summary"),KnowledgeSummary);
            Fact.ValueJson=WriteDispatchObject(Value);
            Fact.BeliefState=BeliefState;
            Fact.ConfidenceBps=Confidence;
            Fact.LearnedWorldTick=Tick;
            Fact.UpdatedWorldTick=Tick;
            Fact.SourceEntityId=Qualified.Num()==1?Qualified[0]:
                Order.ParticipantEntityIds.Num()==1?Order.ParticipantEntityIds[0]:Order.DispatchId;
            Fact.SourceEventId=ReceiptId;
            Fact.bHasEvidenceWorldTick=true;
            Fact.EvidenceWorldTick=Tick;
            auto Evidence=MakeShared<FJsonObject>();
            Evidence->SetStringField(TEXT("key"),Fact.FactKey.ToString());
            Evidence->SetStringField(TEXT("subject_id"),Fact.SubjectEntityId.ToString());
            Evidence->SetStringField(TEXT("source_id"),Fact.SourceEntityId.ToString());
            Evidence->SetStringField(TEXT("belief_state"),Fact.BeliefState.ToString());
            Evidence->SetNumberField(TEXT("confidence_bps"),Fact.ConfidenceBps);
            Evidence->SetStringField(TEXT("value_json"),Fact.ValueJson);
            Outcome->SetStringField(TEXT("recorded_fact_key"),FactKey);
            Outcome->SetObjectField(TEXT("recorded_fact"),Evidence);
            // The outer canonical settlement owns publication of both the
            // actual event and its joined fact. Evaluation cannot publish it.
            OutKnowledgeFact = MoveTemp(Fact);
            Summary+=TEXT(" ")+KnowledgeSummary;
        }
    }

    Result.bSucceeded=bSuccess;
    bool AnyObjectiveMet=false;
    for (const auto& ObjectiveResult:ObjectiveResults)
    { bool Met=false; if (ObjectiveResult->AsObject()->TryGetBoolField(TEXT("met"),Met)) AnyObjectiveMet |= Met; }
    Result.OutcomeState=bSuccess?(bSecondary?TEXT("completed"):TEXT("partial_success")):
        bAbort?TEXT("aborted"):AnyObjectiveMet?TEXT("partial_success"):TEXT("failed");
    Outcome->SetStringField(TEXT("definition_id"),DefinitionId);
    Outcome->SetStringField(TEXT("outcome"),Result.OutcomeState.ToString());
    Outcome->SetNumberField(TEXT("dispatch_type"),static_cast<int32>(Order.Type));
    Outcome->SetStringField(TEXT("summary"),bSuccess?Summary:FString(Failure));
    Outcome->SetStringField(TEXT("delivered_exact"),LexToString(Delivered));
    Outcome->SetBoolField(TEXT("offline"),bOffline);
    Outcome->SetBoolField(TEXT("hard_constraints_met"),bHardConstraints);
    Outcome->SetBoolField(TEXT("participant_available"),bParticipantAvailable);
    Outcome->SetArrayField(TEXT("participant_ids"),AuthoredPartyJson(Order.ParticipantEntityIds));
    Outcome->SetArrayField(TEXT("unavailable_participant_ids"),AuthoredPartyJson(UnavailableParticipants));
    Outcome->SetArrayField(TEXT("qualified_participant_ids"),AuthoredPartyJson(Qualified));
    Outcome->SetBoolField(TEXT("within_risk_policy"),bWithinTolerance);
    Outcome->SetBoolField(TEXT("secondary_evaluated"),bSecondaryEvaluated);
    Outcome->SetArrayField(TEXT("objectives"),ObjectiveResults);
    Result.ResultJson=WriteDispatchObject(Outcome);
    return true;
}
