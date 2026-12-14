#include "Intelligence/OGDispatchCandidateEvaluation.h"
#include "Intelligence/OGIntelligenceContentAdmissionService.h"
#include "World/OGGatheringDispatch.h"
#include "World/OGDispatchService.h"
#include "World/OGStrategicRuleExecution.h"
#include "World/OGTerritoryControlService.h"
#include "World/OGSharedWorldStateService.h"
#include "Persistence/OGWorldStore.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonSerializer.h"

namespace
{
using FObject=TSharedPtr<FJsonObject>;
bool Ruler(IOGWorldStore& Store,const FOGEntityId& Id,int64 Tick,FString& Error)
{
    bool Found=false; FName Kind; FString State; int64 Revision=0;
    if (!Store.TryReadEntity(Id,Found,Kind,State,Revision,Error)) return false;
    if (!Found || Kind!=TEXT("ruler") || Tick<0)
    { Error=TEXT("Owned Dispatch inquiry requires the actual current canonical Ruler."); return false; }
    return true;
}
TArray<TSharedPtr<FJsonValue>> Ids(const TArray<FOGEntityId>& Values)
{ TArray<TSharedPtr<FJsonValue>> Out; for (const auto& Id:Values) Out.Add(MakeShared<FJsonValueString>(Id.ToString())); return Out; }
FString Status(EOGDispatchStatus Value)
{
    switch (Value)
    {
    case EOGDispatchStatus::Planned:return TEXT("planned");
    case EOGDispatchStatus::Active:return TEXT("active");
    case EOGDispatchStatus::Succeeded:return TEXT("succeeded");
    case EOGDispatchStatus::Failed:return TEXT("failed");
    case EOGDispatchStatus::Cancelled:return TEXT("cancelled");
    }
    return TEXT("unavailable");
}
bool WithinBytes(const FObject& Object,int32 Limit)
{
    FString Text; if (!FJsonSerializer::Serialize(Object.ToSharedRef(),TJsonWriterFactory<>::Create(&Text))) return false;
    FTCHARToUTF8 Bytes(*Text); return Bytes.Length()<=Limit;
}
}

bool FOGDispatchCandidateEvaluation::Evaluate(IOGWorldStore& Store,FOGOptionalPackageHost* Host,
    const FOGStrategicRuleContext& C,const FObject& Context,const TArray<FOGDispatchCandidate>& Candidates,
    const FOGDispatchInquiryGrant& Grant,FObject& Out,FString& Error)
{
    Out.Reset(); Error.Reset(); FString Actor;
    if (!IsInGameThread() || !Context || !Context->TryGetStringField(TEXT("perspective_id"),Actor) || Actor!=C.ActorId.ToString() ||
        C.WorldTick<0 || Grant.MaximumCandidates<=0 || Grant.MaximumParticipantSelections<=0 || Grant.MaximumEvidenceBytes<=0 ||
        Candidates.IsEmpty() || Candidates.Num()>Grant.MaximumCandidates)
    { Error=TEXT("Dispatch inquiry lacks its exact perspective, canonical clock or positive candidate/evidence grant."); return false; }
    if (!Ruler(Store,C.ActorId,C.WorldTick,Error)) return false;
    const TArray<TSharedPtr<FJsonValue>>* People=nullptr; const TArray<TSharedPtr<FJsonValue>>* Content=nullptr;
    if (!Context->TryGetArrayField(TEXT("participants"),People) || !Context->TryGetArrayField(TEXT("installed_content"),Content))
    { Error=TEXT("Dispatch inquiry requires the actual prepared participant and source projection."); return false; }
    TSet<FString> Known;
    for (const auto& Value:*People)
    {
        FString Id;
        if (Value && Value->Type==EJson::Object && Value->AsObject()->TryGetStringField(TEXT("id"),Id)) Known.Add(Id);
    }
    auto Evidence=MakeShared<FJsonObject>(); Evidence->SetStringField(TEXT("schema"),TEXT("noworld.dispatch-candidate-evidence.v1"));
    Evidence->SetStringField(TEXT("owner_id"),C.ActorId.ToString()); Evidence->SetStringField(TEXT("world_tick_exact"),LexToString(C.WorldTick));
    Evidence->SetStringField(TEXT("kind"),TEXT("current_owned_command_admission"));
    Evidence->SetBoolField(TEXT("mission_outcome_simulated"),false); Evidence->SetBoolField(TEXT("success_probability_estimated"),false);
    Evidence->SetBoolField(TEXT("mission_started"),false); Evidence->SetBoolField(TEXT("future_objectives_evaluated"),false);
    Evidence->SetStringField(TEXT("execution_authority"),TEXT("existing_dispatch_preview_then_fresh_canonical_start"));
    TSet<FName> Names; int64 Selections=0; TArray<TSharedPtr<FJsonValue>> Rows;
    FOGIntelligenceContentAdmissionService Admissions(Store,Host); FOGGatheringDispatch Dispatch(Store);
    for (const auto& Candidate:Candidates)
    {
        if (Candidate.Id.IsNone() || Names.Contains(Candidate.Id) || !Candidate.ContentAdmissionId.IsValid() ||
            !Candidate.TerritoryId.IsValid() || !Known.Contains(Candidate.TerritoryId.ToString()) || Candidate.Participants.IsEmpty() ||
            Candidate.Participants.Num()>Grant.MaximumParticipantSelections-Selections)
        { Error=TEXT("A Dispatch alternative exceeds the known participant or admitted work contract."); return false; }
        Names.Add(Candidate.Id); Selections+=Candidate.Participants.Num(); TSet<FOGEntityId> Unique;
        for (const auto& Participant:Candidate.Participants)
        {
            if (!Participant.IsValid() || !Known.Contains(Participant.ToString()) || Unique.Contains(Participant))
            { Error=TEXT("A Dispatch alternative selected an unknown or duplicate actual participant."); return false; }
            Unique.Add(Participant);
        }
        const auto* Value=Content->FindByPredicate([&](const auto& Entry)
        {
            FString Id,System;
            return Entry && Entry->Type==EJson::Object && Entry->AsObject()->TryGetStringField(TEXT("admission_id"),Id) &&
                Id==Candidate.ContentAdmissionId.ToString() && Entry->AsObject()->TryGetStringField(TEXT("definition_system"),System) &&
                System==TEXT("gathering_dispatch");
        });
        if (!Value) { Error=TEXT("The alternative has no discovered source-bound Dispatch definition in its retained context."); return false; }
        const auto Entry=(*Value)->AsObject(); FString Revision;
        if (!Entry->TryGetStringField(TEXT("semantic_revision"),Revision) || Revision.IsEmpty())
        { Error=TEXT("The candidate's retained Dispatch source has no exact semantic revision."); return false; }
        FOGContentId DefinitionId;
        if (!Admissions.ResolveOperand(Candidate.ContentAdmissionId,Revision,false,C,DefinitionId,Error)) return false;
        const auto* Definition=FOGGatheringDispatch::FindDefinition(DefinitionId);
        if (!Definition) { Error=TEXT("The admitted Dispatch source is no longer installed."); return false; }
        auto Row=MakeShared<FJsonObject>(); Row->SetStringField(TEXT("candidate_id"),Candidate.Id.ToString());
        Row->SetStringField(TEXT("admission_id"),Candidate.ContentAdmissionId.ToString()); Row->SetStringField(TEXT("semantic_revision"),Revision);
        Row->SetStringField(TEXT("definition_id"),DefinitionId.ToString()); Row->SetStringField(TEXT("territory_id"),Candidate.TerritoryId.ToString());
        Row->SetArrayField(TEXT("participant_ids"),Ids(Candidate.Participants));
        bool Access=false;
        // Establish access before PreviewParty can read stock. A candidate
        // cannot turn a foreign holding into a resource/roster oracle.
        if (!FOGTerritoryControlService(Store).HasSecuredControlAtLocation(Definition->LocationId,C.ActorId,
            Candidate.TerritoryId,C.WorldTick,Access,Error)) return false;
        bool TargetKnown=true; EOGLocationKnowledgeLevel Level=EOGLocationKnowledgeLevel::Unknown;
        if (Access && Definition->DispatchType!=EOGDispatchType::Gathering && Definition->TargetLocationId!=Definition->LocationId)
            if (!FOGSharedWorldStateService(Store).TryReadLocationKnowledge(C.ActorId,Definition->TargetLocationId,
                TargetKnown,Level,Error,C.WorldTick)) return false;
        if (!Access || !TargetKnown || (Definition->DispatchType!=EOGDispatchType::Gathering &&
            Definition->TargetLocationId!=Definition->LocationId && Level==EOGLocationKnowledgeLevel::Unknown))
        {
            Row->SetBoolField(TEXT("can_start_now"),false); Row->SetBoolField(TEXT("complete_launch_admission"),false);
            Row->SetStringField(TEXT("reason"),TEXT("The current perspective cannot establish an authorized known mission scope."));
        }
        else
        {
            bool MayCommand=true;
            for (const auto& Participant:Candidate.Participants)
            {
                if (!FOGGatheringDispatch::CanCommandMember(Store,C.ActorId,Participant,C.WorldTick,MayCommand,Error))
                    return false;
                if (!MayCommand) break;
            }
            if (!MayCommand)
            {
                Row->SetBoolField(TEXT("can_start_now"),false); Row->SetBoolField(TEXT("complete_launch_admission"),false);
                Row->SetStringField(TEXT("reason"),TEXT("The current perspective has no Dispatch authority over this selected party."));
            }
            else
            {
                FOGGatheringDispatchQuote Quote;
                if (!Dispatch.PreviewParty(*Definition,C.ActorId,Candidate.TerritoryId,Candidate.Participants,C.WorldTick,Quote,Error)) return false;
                Row->SetBoolField(TEXT("can_start_now"),Quote.bVisible && Quote.bCanStart);
                Row->SetBoolField(TEXT("complete_launch_admission"),Quote.bVisible);
                Row->SetStringField(TEXT("reason"),Quote.bVisible?Quote.Reason:TEXT("This mission is not visible to the issuing perspective."));
                if (Quote.bVisible)
                {
                    Row->SetStringField(TEXT("quote_token"),Quote.Token); Row->SetStringField(TEXT("mission_name"),Quote.Name);
                    Row->SetStringField(TEXT("briefing"),Quote.Briefing); Row->SetStringField(TEXT("risk_description"),Quote.RiskDescription);
                    Row->SetStringField(TEXT("origin_location_id"),Quote.LocationId.ToString());
                    Row->SetStringField(TEXT("target_location_id"),Quote.TargetLocationId.ToString());
                    Row->SetStringField(TEXT("duration_world_ticks_exact"),LexToString(Quote.Duration));
                    Row->SetStringField(TEXT("participant_recovery_world_ticks_exact"),LexToString(Definition->ParticipantRecoveryWorldTicks));
                    Row->SetStringField(TEXT("resource_id"),Quote.ResourceId.ToString()); Row->SetStringField(TEXT("required_amount_exact"),LexToString(Quote.Amount));
                    // A completed quote can witness actual stock or the separate yield of a surveyed ecology source.
                    if (Quote.bCanStart && Quote.Amount>0)
                        Row->SetStringField(Definition->EcologySourceId.IsEmpty()?TEXT("available_owned_stock_exact"):
                            TEXT("available_surveyed_collection_exact"),LexToString(Quote.Available));
                    Row->SetBoolField(TEXT("all_launch_prerequisites_examined"),Quote.bCanStart);
                    Row->SetNumberField(TEXT("authored_risk_bps"),Quote.Risk); Row->SetNumberField(TEXT("authorized_risk_tolerance_bps"),Quote.RiskTolerance);
                    Row->SetNumberField(TEXT("minimum_party_size"),Quote.MinimumPartySize); Row->SetNumberField(TEXT("maximum_party_size"),Quote.MaximumPartySize);
                    TArray<TSharedPtr<FJsonValue>> Objectives;
                    for (int32 Index=0;Index<Definition->Objectives.Num();++Index)
                    {
                        const auto& Objective=Definition->Objectives[Index]; auto O=MakeShared<FJsonObject>();
                        O->SetStringField(TEXT("objective_id"),Objective.ObjectiveId.ToString()); O->SetStringField(TEXT("name"),Objective.DisplayName.ToString());
                        O->SetBoolField(TEXT("mandatory"),Objective.bMandatory); O->SetNumberField(TEXT("priority"),Objective.Priority);
                        O->SetStringField(TEXT("completion_stage_id"),Objective.CompletionStageId.ToString());
                        O->SetNumberField(TEXT("minimum_qualified_participants"),Objective.MinimumQualifiedParticipants);
                        O->SetBoolField(TEXT("completion_claimed"),false); Objectives.Add(MakeShared<FJsonValueObject>(O));
                    }
                    Row->SetArrayField(TEXT("authored_objectives"),Objectives);
                }
            }
        }
        Rows.Add(MakeShared<FJsonValueObject>(Row)); Evidence->SetArrayField(TEXT("alternatives"),Rows);
        if (!WithinBytes(Evidence,Grant.MaximumEvidenceBytes))
        { Error=TEXT("Dispatch inquiry evidence exceeds its exact serialized byte grant."); return false; }
    }
    Out=MoveTemp(Evidence);
    return true;
}

bool FOGDispatchCandidateEvaluation::ProjectOwnedOrders(IOGWorldStore& Store,const FOGEntityId& Owner,int64 Tick,
    int32 MaximumOrders,FObject& Out,FString& Error)
{
    Out.Reset();
    if (Tick<0 || MaximumOrders<=0 || !Ruler(Store,Owner,Tick,Error)) return false;
    TArray<FOGEntityId> OrderIds;
    if (!Store.ListDispatchIds(Owner,false,OrderIds,Error)) return false;
    // Current commands take precedence over past reports under a limited
    // context grant. Preserve the store's newest-first order within each group.
    TArray<FOGEntityId> Active;
    if (!Store.ListDispatchIds(Owner,true,Active,Error)) return false;
    TSet<FOGEntityId> Pending;
    for (const auto& Id:Active) Pending.Add(Id);
    OrderIds.StableSort([&](const auto& A,const auto& B){return Pending.Contains(A) && !Pending.Contains(B);});
    Out=MakeShared<FJsonObject>(); Out->SetStringField(TEXT("schema"),TEXT("noworld.owned-dispatch-context.v1"));
    Out->SetStringField(TEXT("owner_id"),Owner.ToString());
    // Relevant retained records determine context identity. Merely advancing
    // the query clock must not stale every asynchronous intelligence response.
    Out->SetStringField(TEXT("clock_policy"),TEXT("retained_records_visible_at_current_canonical_tick"));
    Out->SetBoolField(TEXT("complete"),OrderIds.Num()<=MaximumOrders);
    TArray<TSharedPtr<FJsonValue>> Rows; int32 Examined=0;
    for (const auto& Id:OrderIds)
    {
        if (Examined++>=MaximumOrders) { Out->SetStringField(TEXT("first_unexamined_order_id"),Id.ToString()); break; }
        bool Found=false; FOGDispatchRecord Order;
        if (!Store.TryReadDispatch(Id,Found,Order,Error)) return false;
        if (!Found || Order.OwnerEntityId!=Owner || Order.StartWorldTick>Tick) continue;
        FString Name,Report;
        auto Row=MakeShared<FJsonObject>(); Row->SetStringField(TEXT("dispatch_id"),Id.ToString());
        if (FOGDispatchService::IsOwnedAuthoredDispatchPolicy(Order.AbortPolicyJson))
        {
            FOGDispatchReview Review;
            if (!FOGGatheringDispatch(Store).ReviewOrder(Owner,Id,Tick,Review,Error)) return false;
            Name=Review.Name; Report=Review.Outcome;
            Row->SetBoolField(TEXT("returning"),Review.bReturning);
            if (Review.NextMilestone>=0) Row->SetStringField(TEXT("next_milestone_tick_exact"),LexToString(Review.NextMilestone));
            if (Review.RecoveryUntil>=0) Row->SetStringField(TEXT("recovering_until_tick_exact"),LexToString(Review.RecoveryUntil));
            TArray<TSharedPtr<FJsonValue>> Milestones;
            for (const auto& Summary:Review.Milestones) Milestones.Add(MakeShared<FJsonValueString>(Summary));
            Row->SetArrayField(TEXT("committed_milestones"),Milestones);
        }
        // The issuing party may be exploring a place not yet discovered.
        // Owning an order does not grant hidden destination knowledge.
        bool Visible=Order.Type==EOGDispatchType::Gathering;
        if (!Visible && Order.TargetEntityId.IsValid())
        {
            bool Known=false; EOGLocationKnowledgeLevel Level=EOGLocationKnowledgeLevel::Unknown;
            if (!FOGSharedWorldStateService(Store).TryReadLocationKnowledge(Owner,Order.TargetEntityId,Known,Level,Error,Tick))
                return false;
            Visible=Known && Level!=EOGLocationKnowledgeLevel::Unknown;
        }
        if (Visible && Order.TargetEntityId.IsValid()) Row->SetStringField(TEXT("target_id"),Order.TargetEntityId.ToString());
        Row->SetArrayField(TEXT("participant_ids"),Ids(Order.ParticipantEntityIds));
        Row->SetStringField(TEXT("status"),Status(Order.Status)); Row->SetStringField(TEXT("outcome_state"),Order.OutcomeState.ToString());
        Row->SetStringField(TEXT("name"),Name); Row->SetStringField(TEXT("actual_report_summary"),Report);
        Row->SetStringField(TEXT("start_world_tick_exact"),LexToString(Order.StartWorldTick));
        Row->SetStringField(TEXT("resolve_world_tick_exact"),LexToString(Order.ResolveWorldTick));
        if (Order.bHasDelayUntilWorldTick) Row->SetStringField(TEXT("delay_until_world_tick_exact"),LexToString(Order.DelayUntilWorldTick));
        Row->SetNumberField(TEXT("issued_risk_bps"),Order.RiskBps); Row->SetNumberField(TEXT("authorized_risk_tolerance_bps"),Order.RiskToleranceBps);
        Row->SetBoolField(TEXT("outcome_predicted"),false); Rows.Add(MakeShared<FJsonValueObject>(Row));
    }
    Out->SetArrayField(TEXT("orders"),Rows); return true;
}

bool FOGDispatchCandidateEvaluation::ProjectOwnedParticipants(IOGWorldStore& Store,const FOGEntityId& Owner,int64 Tick,
    int32 MaximumParticipants,FObject& Out,FString& Error)
{
    Out.Reset();
    if (Tick<0 || MaximumParticipants<=0 || !Ruler(Store,Owner,Tick,Error)) return false;
    TArray<FOGCharacterManifestationRecord> Copies;
    if (!Store.ListCharacterManifestationsByOwner(Owner,Copies,Error)) return false;
    TArray<FOGDispatchMember> CommandRoster;
    if (!FOGGatheringDispatch::ReadCommandRoster(Store,Owner,Tick,CommandRoster,Error)) return false;
    TMap<FOGEntityId,const FOGCharacterManifestationRecord*> Direct;
    TMap<FOGEntityId,const FOGDispatchMember*> Members;
    TArray<FOGEntityId> People;
    for (const auto& Copy:Copies)
        if (Copy.OwningRulerId==Owner && Copy.AcquisitionWorldTick>=0 && Copy.AcquisitionWorldTick<=Tick)
        {
            Direct.Add(Copy.ManifestationId,&Copy);
            People.Add(Copy.ManifestationId);
        }
    for (const auto& Member:CommandRoster)
    {
        Members.Add(Member.EntityId,&Member);
        if (!Direct.Contains(Member.EntityId)) People.Add(Member.EntityId);
    }
    const auto Ready=[&](const FOGEntityId& Id)
    {
        const auto* Member=Members.FindRef(Id);
        return Member && !Member->bAssigned && !Member->bLocked;
    };
    People.Sort([&](const auto& A,const auto& B)
    { return Ready(A)!=Ready(B)?Ready(A):A.ToString()<B.ToString(); });
    Out=MakeShared<FJsonObject>(); Out->SetStringField(TEXT("schema"),TEXT("noworld.owned-dispatch-roster.v1"));
    Out->SetStringField(TEXT("owner_id"),Owner.ToString()); Out->SetBoolField(TEXT("complete"),People.Num()<=MaximumParticipants);
    TArray<TSharedPtr<FJsonValue>> Rows,Contracts; int32 Examined=0;
    for (const auto& Person:People)
    {
        const auto* Copy=Direct.FindRef(Person);
        if (Examined++>=MaximumParticipants)
        {
            Out->SetStringField(Copy?TEXT("first_unexamined_manifestation_id"):TEXT("first_unexamined_contract_id"),Person.ToString());
            break;
        }
        auto Row=MakeShared<FJsonObject>();
        Row->SetBoolField(TEXT("commandable_now"),Members.Contains(Person));
        Row->SetBoolField(TEXT("available_for_review"),Ready(Person));
        Row->SetBoolField(TEXT("launch_availability_evaluated"),false);
        if (!Copy)
        {
            // A subordinate's contract grants command, never ownership,
            // private build details or an owned-manifestation operand.
            Row->SetStringField(TEXT("participant_id"),Person.ToString());
            Contracts.Add(MakeShared<FJsonValueObject>(Row));
            continue;
        }
        Row->SetStringField(TEXT("manifestation_id"),Person.ToString());
        Row->SetStringField(TEXT("identity_id"),Copy->IdentityId.ToString());
        Row->SetStringField(TEXT("active_version_id"),Copy->ActiveVersionId.ToString());
        Row->SetStringField(TEXT("lifecycle"),Copy->LifecycleState.ToString()); Row->SetStringField(TEXT("build_label"),Copy->BuildLabel);
        Row->SetStringField(TEXT("acquisition_world_tick_exact"),LexToString(Copy->AcquisitionWorldTick));
        Rows.Add(MakeShared<FJsonValueObject>(Row));
    }
    Out->SetArrayField(TEXT("manifestations"),Rows);
    Out->SetArrayField(TEXT("dispatch_contracts"),Contracts);
    return true;
}
