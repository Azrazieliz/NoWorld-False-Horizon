#include "World/OGDispatchService.h"
#include "World/OGGatheringDispatch.h"

#include "Dom/JsonObject.h"
#include "Events/OGWorldEvent.h"
#include "Misc/ScopeExit.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"

FName FOGDispatchService::AuthoredResolverKey() { return TEXT("noworld.gathering_dispatch.v1"); }

FOGContentId FOGDispatchService::AuthoredDueContentId(const FOGEntityId& DispatchId)
{
    return FOGContentId(TEXT("gathering_dispatch:due/") + DispatchId.ToString());
}

bool FOGDispatchService::IsOwnedAuthoredDispatchPolicy(const FString& Text)
{
    TSharedPtr<FJsonObject> Policy;
    FString Schema;
    return FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text),Policy) && Policy &&
        Policy->TryGetStringField(TEXT("schema"),Schema) && FName(*Schema)==FOGDispatchService::AuthoredResolverKey();
}

namespace
{
TSharedRef<FJsonObject> EncodeAdmittedDispatchPolicy(const FOGDispatchRecord& Dispatch,
    const TArray<FOGDispatchObjectiveRecord>& Objectives,const TArray<FOGDispatchConstraintRecord>& Constraints)
{
    auto Policy=MakeShared<FJsonObject>();
    Policy->SetStringField(TEXT("schema"),TEXT("noworld.dispatch.admitted_policy.v1"));
    Policy->SetStringField(TEXT("dispatch_id"),Dispatch.DispatchId.ToString());
    Policy->SetStringField(TEXT("owner_id"),Dispatch.OwnerEntityId.ToString());
    if (Dispatch.TargetEntityId.IsValid())
        Policy->SetStringField(TEXT("target_id"),Dispatch.TargetEntityId.ToString());
    Policy->SetNumberField(TEXT("type"),static_cast<uint8>(Dispatch.Type));
    Policy->SetNumberField(TEXT("status"),static_cast<uint8>(Dispatch.Status));
    Policy->SetStringField(TEXT("start_world_tick_exact"),LexToString(Dispatch.StartWorldTick));
    Policy->SetStringField(TEXT("due_world_tick_exact"),LexToString(Dispatch.ResolveWorldTick));
    Policy->SetStringField(TEXT("resolution_seed_exact"),LexToString(Dispatch.ResolutionSeed));
    Policy->SetNumberField(TEXT("risk_bps"),Dispatch.RiskBps);
    Policy->SetNumberField(TEXT("risk_tolerance_bps"),Dispatch.RiskToleranceBps);
    Policy->SetStringField(TEXT("abort_policy_json"),Dispatch.AbortPolicyJson);
    Policy->SetStringField(TEXT("prior_outcome"),Dispatch.OutcomeState.ToString());
    Policy->SetStringField(TEXT("prior_result_json"),Dispatch.ResultJson);
    if (Dispatch.bHasDelayUntilWorldTick)
        Policy->SetStringField(TEXT("delay_until_world_tick_exact"),LexToString(Dispatch.DelayUntilWorldTick));
    TArray<TSharedPtr<FJsonValue>> Members,ObjectiveRows,ConstraintRows;
    for (const auto& Member:Dispatch.ParticipantEntityIds)
        Members.Add(MakeShared<FJsonValueString>(Member.ToString()));
    for (const auto& Objective:Objectives)
    {
        auto Row=MakeShared<FJsonObject>();
        Row->SetStringField(TEXT("id"),Objective.ObjectiveId.ToString());
        Row->SetNumberField(TEXT("priority"),Objective.Priority);
        Row->SetBoolField(TEXT("mandatory"),Objective.bMandatory);
        if (Objective.TargetEntityId.IsValid())
            Row->SetStringField(TEXT("target_id"),Objective.TargetEntityId.ToString());
        Row->SetStringField(TEXT("state_json"),Objective.StateJson);
        ObjectiveRows.Add(MakeShared<FJsonValueObject>(Row));
    }
    for (const auto& Constraint:Constraints)
    {
        auto Row=MakeShared<FJsonObject>();
        Row->SetStringField(TEXT("id"),Constraint.ConstraintId.ToString());
        Row->SetStringField(TEXT("state_json"),Constraint.StateJson);
        ConstraintRows.Add(MakeShared<FJsonValueObject>(Row));
    }
    Policy->SetArrayField(TEXT("participants"),MoveTemp(Members));
    Policy->SetArrayField(TEXT("objectives"),MoveTemp(ObjectiveRows));
    Policy->SetArrayField(TEXT("hard_constraints"),MoveTemp(ConstraintRows));
    return Policy;
}
}

bool FOGDispatchService::VerifyAuthoredClockOwnership(
    IOGWorldStore& Store, const FOGWorldDirectorScheduleRecord& Schedule,
    FName Key, const FOGEntityId& ScopeId, FString& Error)
{
    const bool bAuthoredDeadline = Schedule.ContentId.ToString().StartsWith(TEXT("gathering_dispatch:due/"), ESearchCase::CaseSensitive);
    if (!bAuthoredDeadline && Key != AuthoredResolverKey()) return true;
    if (!bAuthoredDeadline || Key != AuthoredResolverKey() || !ScopeId.IsValid())
    {
        Error = TEXT("Authored Dispatch deadlines require their own canonical resolver and scope.");
        return false;
    }

    TSharedPtr<FJsonObject> Provenance;
    FString DispatchText;
    FOGEntityId DispatchId;
    if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Schedule.DecisionProvenanceJson), Provenance) ||
        !Provenance || !Provenance->TryGetStringField(TEXT("dispatch_id"), DispatchText) ||
        !FGuid::Parse(DispatchText, DispatchId.Value) || !DispatchId.IsValid() ||
        Schedule.ContentId != AuthoredDueContentId(DispatchId))
    {
        Error = TEXT("Authored Dispatch deadline does not identify its canonical order.");
        return false;
    }

    bool bFound = false;
    FOGDispatchRecord Dispatch;
    if (!Store.TryReadDispatch(DispatchId, bFound, Dispatch, Error)) return false;
    if (!bFound || Dispatch.DispatchId != DispatchId || Dispatch.OwnerEntityId != ScopeId ||
        !Schedule.bHasScheduledStartWorldTick || Dispatch.ResolveWorldTick != Schedule.ScheduledStartWorldTick ||
        Dispatch.ResolutionSeed != Schedule.ResolutionSeed || !IsOwnedAuthoredDispatchPolicy(Dispatch.AbortPolicyJson))
    {
        Error = TEXT("Authored Dispatch clock scope, deadline or seed disagrees with the canonical owner order.");
        return false;
    }
    return FOGGatheringDispatch::VerifyIssuedDeadline(Store, Dispatch, Schedule, Error);
}

bool FOGDispatchService::StartDispatch(
    const FOGEntityId& OwnerEntityId,
    const FOGEntityId& TargetEntityId,
    EOGDispatchType Type,
    const TArray<FOGEntityId>& ParticipantEntityIds,
    int64 StartWorldTick,
    int64 ResolveWorldTick,
    int32 RiskBps,
    int64 ResolutionSeed,
    FOGEntityId& OutDispatchId,
    FString& OutError)
{
    return StartDispatch(
        OwnerEntityId,
        TargetEntityId,
        Type,
        ParticipantEntityIds,
        StartWorldTick,
        ResolveWorldTick,
        RiskBps,
        5000,
        TEXT("{}"),
        {},
        {},
        ResolutionSeed,
        OutDispatchId,
        OutError);
}

bool FOGDispatchService::StartDispatch(
    const FOGEntityId& OwnerEntityId,
    const FOGEntityId& TargetEntityId,
    EOGDispatchType Type,
    const TArray<FOGEntityId>& ParticipantEntityIds,
    int64 StartWorldTick,
    int64 ResolveWorldTick,
    int32 RiskBps,
    int32 RiskToleranceBps,
    const FString& AbortPolicyJson,
    const TArray<FOGDispatchObjectiveRecord>& Objectives,
    const TArray<FOGDispatchConstraintRecord>& Constraints,
    int64 ResolutionSeed,
    FOGEntityId& OutDispatchId,
    FString& OutError)
{
    return StartDispatchWithAuthority(OwnerEntityId,TargetEntityId,Type,ParticipantEntityIds,StartWorldTick,
        ResolveWorldTick,RiskBps,RiskToleranceBps,AbortPolicyJson,Objectives,Constraints,
        ResolutionSeed,false,OutDispatchId,OutError);
}

bool FOGDispatchService::StartDispatchWithAuthority(const FOGEntityId& OwnerEntityId,const FOGEntityId& TargetEntityId,
    EOGDispatchType Type,const TArray<FOGEntityId>& ParticipantEntityIds,int64 StartWorldTick,int64 ResolveWorldTick,
    int32 RiskBps,int32 RiskToleranceBps,const FString& AbortPolicyJson,const TArray<FOGDispatchObjectiveRecord>& Objectives,
    const TArray<FOGDispatchConstraintRecord>& Constraints,int64 ResolutionSeed,bool bAuthoredOwner,
    FOGEntityId& OutDispatchId,FString& OutError)
{
    OutDispatchId =
        FOGEntityId();
    OutError.Reset();

    if (IsOwnedAuthoredDispatchPolicy(AbortPolicyJson)!=bAuthoredOwner ||
        (bAuthoredOwner && !Store.IsWriteTransactionActive()))
    { OutError=TEXT("Authored Dispatch issuance requires its owning World order and deadline transaction."); return false; }

    if (!OwnerEntityId.IsValid() ||
        ResolveWorldTick <
            StartWorldTick ||
        RiskBps < 0 ||
        RiskBps > 10000 ||
        RiskToleranceBps < 0 ||
        RiskToleranceBps > 10000)
    {
        OutError =
            TEXT("Dispatch definition is invalid.");
        return false;
    }

    TSet<FOGEntityId> UniqueParticipants;
    for (const FOGEntityId& ParticipantId :
         ParticipantEntityIds)
    {
        if (!ParticipantId.IsValid() ||
            UniqueParticipants.Contains(
                ParticipantId))
        {
            OutError =
                TEXT("Dispatch contains invalid or duplicate participants.");
            return false;
        }

        UniqueParticipants.Add(
            ParticipantId);
    }

    TSet<FOGContentId> ObjectiveIds;
    for (const FOGDispatchObjectiveRecord& Objective :
         Objectives)
    {
        if (!Objective.ObjectiveId.IsValid() ||
            ObjectiveIds.Contains(
                Objective.ObjectiveId))
        {
            OutError =
                TEXT("Dispatch contains invalid or duplicate objectives.");
            return false;
        }
        ObjectiveIds.Add(
            Objective.ObjectiveId);
    }

    TSet<FOGContentId> ConstraintIds;
    for (const FOGDispatchConstraintRecord& Constraint :
         Constraints)
    {
        if (!Constraint.ConstraintId.IsValid() ||
            ConstraintIds.Contains(
                Constraint.ConstraintId))
        {
            OutError =
                TEXT("Dispatch contains invalid or duplicate constraints.");
            return false;
        }
        ConstraintIds.Add(
            Constraint.ConstraintId);
    }

    FOGDispatchRecord Dispatch;
    Dispatch.DispatchId =
        FOGEntityId::NewId();
    Dispatch.OwnerEntityId =
        OwnerEntityId;
    Dispatch.TargetEntityId =
        TargetEntityId;
    Dispatch.Type =
        Type;
    Dispatch.Status =
        EOGDispatchStatus::Active;
    Dispatch.ParticipantEntityIds =
        ParticipantEntityIds;
    Dispatch.StartWorldTick =
        StartWorldTick;
    Dispatch.ResolveWorldTick =
        ResolveWorldTick;
    Dispatch.RiskBps =
        RiskBps;
    Dispatch.RiskToleranceBps =
        RiskToleranceBps;
    Dispatch.AbortPolicyJson =
        AbortPolicyJson.IsEmpty()
            ? TEXT("{}")
            : AbortPolicyJson;
    Dispatch.ResolutionSeed =
        ResolutionSeed;

    if (!Store.BeginTransaction(
            OutError))
    {
        return false;
    }

    const FOGDispatchWriteAuthority Authority;
    if (!Store.UpsertDispatch(
            Dispatch,
            StartWorldTick,
            OutError, bAuthoredOwner ? &Authority : nullptr))
    {
        FString RollbackError;
        Store.RollbackTransaction(
            RollbackError);
        return false;
    }

    for (FOGDispatchObjectiveRecord Objective :
         Objectives)
    {
        Objective.DispatchId =
            Dispatch.DispatchId;

        if (!Store.UpsertDispatchObjective(
                Objective,
                OutError))
        {
            FString RollbackError;
            Store.RollbackTransaction(
                RollbackError);
            return false;
        }
    }

    for (FOGDispatchConstraintRecord Constraint :
         Constraints)
    {
        Constraint.DispatchId =
            Dispatch.DispatchId;

        if (!Store.UpsertDispatchConstraint(
                Constraint,
                OutError))
        {
            FString RollbackError;
            Store.RollbackTransaction(
                RollbackError);
            return false;
        }
    }

    if (!Store.CommitTransaction(
            OutError))
    {
        FString RollbackError;
        Store.RollbackTransaction(
            RollbackError);
        return false;
    }

    OutDispatchId =
        Dispatch.DispatchId;
    return true;
}

bool FOGDispatchService::ResolveDispatch(
    const FOGEntityId& DispatchId,
    int64 CurrentWorldTick,
    bool bSucceeded,
    const FString& ResultJson,
    FOGDispatchRecord& OutDispatch,
    FString& OutError)
{
    return ResolveDispatchWithPolicy(
        DispatchId,
        CurrentWorldTick,
        [bSucceeded, ResultJson](
            const FOGDispatchResolutionContext& Context,
            FOGDispatchResolutionResult& OutResult,
            FString& Error)
        {
            Error.Reset();
            if (!Context.MandatoryObjectives.IsEmpty() || !Context.SecondaryObjectives.IsEmpty() ||
                !Context.HardConstraints.IsEmpty() ||
                (!Context.AbortPolicyJson.IsEmpty() && Context.AbortPolicyJson!=TEXT("{}")))
            {
                Error = TEXT("Policy-bearing Dispatch must use ResolveDispatchWithPolicy.");
                return false;
            }
            OutResult.bSucceeded =
                bSucceeded;
            OutResult.bMandatoryObjectivesEvaluated =
                true;
            OutResult.bHardConstraintsEvaluated =
                true;
            OutResult.bSurvivalAbortPolicyEvaluated =
                true;
            OutResult.OutcomeState =
                bSucceeded
                    ? FName(TEXT("success"))
                    : FName(TEXT("failure"));
            OutResult.ResultJson =
                ResultJson.IsEmpty()
                    ? TEXT("{}")
                    : ResultJson;
            return true;
        },
        OutDispatch,
        OutError);
}

bool FOGDispatchService::ResolveDispatchWithPolicy(
    const FOGEntityId& DispatchId,
    int64 CurrentWorldTick,
    const FOGDispatchResolver& Resolver,
    FOGDispatchRecord& OutDispatch,
    FString& OutError)
{
    return ResolveDispatchWithAuthority(DispatchId,CurrentWorldTick,Resolver,false,OutDispatch,OutError);
}

bool FOGDispatchService::ResolveDispatchWithAuthority(const FOGEntityId& DispatchId,int64 CurrentWorldTick,
    const FOGDispatchResolver& Resolver,bool bAuthoredOwner,FOGDispatchRecord& OutDispatch,FString& OutError)
{
    OutDispatch =
        FOGDispatchRecord();
    OutError.Reset();

    if (!DispatchId.IsValid() ||
        CurrentWorldTick < 0 ||
        !Resolver)
    {
        OutError =
            TEXT("Dispatch resolution request is invalid.");
        return false;
    }

    if (bAuthoredOwner && !Store.IsWriteTransactionActive())
    { OutError=TEXT("Authored Dispatch resolution requires its owning World settlement transaction."); return false; }

    // A resolver can apply actual World changes (stock, ecology, etc.). Its
    // authoritative inputs, outcome row and audit evidence must settle together.
    if (!Store.BeginTransaction(OutError))
    {
        return false;
    }
    bool bCommitted = false;
    ON_SCOPE_EXIT
    {
        if (!bCommitted)
        {
            FString RollbackError;
            if (!Store.RollbackTransaction(RollbackError))
            {
                OutError += TEXT(" | Rollback error: ") + RollbackError;
            }
        }
    };

    bool bFound = false;
    if (!Store.TryReadDispatch(
            DispatchId,
            bFound,
            OutDispatch,
            OutError))
    {
        return false;
    }

    if (!bFound)
    {
        OutError =
            TEXT("Dispatch does not exist.");
        return false;
    }

    if (IsOwnedAuthoredDispatchPolicy(OutDispatch.AbortPolicyJson)!=bAuthoredOwner)
    { OutError=TEXT("This Dispatch belongs to its original authored World resolver."); return false; }

    if (OutDispatch.Status !=
        EOGDispatchStatus::Active)
    {
        OutError =
            TEXT("Dispatch is not active.");
        return false;
    }

    if (OutDispatch.bHasDelayUntilWorldTick &&
        OutDispatch.DelayUntilWorldTick != OutDispatch.ResolveWorldTick)
    {
        OutError = TEXT("Dispatch delay and resolution deadline disagree; no consequences were applied.");
        return false;
    }

    if (CurrentWorldTick <
        OutDispatch.ResolveWorldTick)
    {
        OutError =
            TEXT("Dispatch has not reached its resolution tick.");
        return false;
    }

    TArray<FOGDispatchObjectiveRecord> Objectives;
    TArray<FOGDispatchConstraintRecord> Constraints;
    if (!Store.ListDispatchObjectives(
            DispatchId,
            Objectives,
            OutError) ||
        !Store.ListDispatchConstraints(
            DispatchId,
            Constraints,
            OutError))
    {
        return false;
    }

    FOGDispatchResolutionContext Context;
    Context.RiskToleranceBps =
        OutDispatch.RiskToleranceBps;
    Context.AbortPolicyJson =
        OutDispatch.AbortPolicyJson;
    Context.HardConstraints =
        Constraints;

    for (const FOGDispatchObjectiveRecord& Objective :
         Objectives)
    {
        if (Objective.bMandatory)
        {
            Context.MandatoryObjectives.Add(
                Objective);
        }
        else
        {
            Context.SecondaryObjectives.Add(
                Objective);
        }
    }

    const auto AdmittedPolicy=EncodeAdmittedDispatchPolicy(OutDispatch,Objectives,Constraints);
    FString AdmittedJson;
    if (!FJsonSerializer::Serialize(AdmittedPolicy,TJsonWriterFactory<>::Create(&AdmittedJson)))
    { OutError=TEXT("Could not encode the admitted Dispatch policy."); return false; }
    FOGDispatchResolutionResult Resolution;
    if (!Resolver(
            Context,
            Resolution,
            OutError))
    {
        return false;
    }

    if (!Resolution.bMandatoryObjectivesEvaluated ||
        !Resolution.bHardConstraintsEvaluated ||
        !Resolution.bSurvivalAbortPolicyEvaluated)
    {
        OutError =
            TEXT("Dispatch resolver violated mandatory objective/constraint/abort evaluation order.");
        return false;
    }

    if (Resolution.OutcomeState.IsNone())
    {
        OutError =
            TEXT("Dispatch resolver must provide an explicit outcome state.");
        return false;
    }

    // A resolver may mutate other canonical state, but it may not settle
    // using a mission header, party or policy that changed inside its callback.
    FOGDispatchRecord Current; bool bUnchanged=false;
    TArray<FOGDispatchObjectiveRecord> CurrentObjectives;
    TArray<FOGDispatchConstraintRecord> CurrentConstraints;
    if (!Store.TryReadDispatch(DispatchId,bUnchanged,Current,OutError) || !bUnchanged ||
        !Store.ListDispatchObjectives(DispatchId,CurrentObjectives,OutError) ||
        !Store.ListDispatchConstraints(DispatchId,CurrentConstraints,OutError))
    { if (OutError.IsEmpty()) OutError=TEXT("The admitted Dispatch disappeared during resolution."); return false; }
    FString ReloadedJson;
    if (!FJsonSerializer::Serialize(EncodeAdmittedDispatchPolicy(Current,CurrentObjectives,CurrentConstraints),
            TJsonWriterFactory<>::Create(&ReloadedJson)) || !AdmittedJson.Equals(ReloadedJson,ESearchCase::CaseSensitive))
    { OutError=TEXT("The admitted Dispatch or its policy changed during resolution."); return false; }

    const int64 PreviousDueWorldTick = OutDispatch.ResolveWorldTick;
    auto PersistResolution = [&](bool bDelayed)
    {
        const FOGDispatchWriteAuthority Authority;
        if (!Store.UpsertDispatch(OutDispatch, OutDispatch.StartWorldTick, OutError,
                bAuthoredOwner ? &Authority : nullptr))
        {
            return false;
        }

        FOGWorldEvent Receipt;
        Receipt.EventId = FOGEntityId::NewId();
        Receipt.EventType = bDelayed ? TEXT("dispatch.lifecycle_delayed") : TEXT("dispatch.lifecycle_resolved");
        Receipt.WorldTick = CurrentWorldTick;
        Receipt.PrimaryEntity = DispatchId;
        Receipt.RelatedEntities.Add(OutDispatch.OwnerEntityId);
        // Specialized Dispatch services own player-facing reports and Chronicle entries.
        Receipt.bChronicleEligible = false;
        auto Payload = MakeShared<FJsonObject>();
        Payload->SetStringField(TEXT("outcome"), OutDispatch.OutcomeState.ToString());
        Payload->SetStringField(TEXT("due_world_tick_exact"), LexToString(PreviousDueWorldTick));
        Payload->SetObjectField(TEXT("admitted_policy"),AdmittedPolicy);
        if (bDelayed)
        {
            Payload->SetStringField(TEXT("next_world_tick_exact"), LexToString(OutDispatch.ResolveWorldTick));
        }
        else
        {
            Payload->SetBoolField(TEXT("succeeded"), Resolution.bSucceeded);
        }
        if (!FJsonSerializer::Serialize(Payload, TJsonWriterFactory<>::Create(&Receipt.PayloadJson)))
        {
            OutError = TEXT("Dispatch lifecycle receipt could not be serialized.");
            return false;
        }
        if (!Store.AppendWorldEvent(Receipt, OutError) ||
            !Store.CommitTransaction(OutError))
        {
            return false;
        }
        bCommitted = true;
        return true;
    };

    if (Resolution.bDelay)
    {
        if (Resolution.DelayUntilWorldTick <=
            CurrentWorldTick)
        {
            OutError =
                TEXT("Delayed Dispatch must move to a future world tick.");
            return false;
        }

        OutDispatch.bHasDelayUntilWorldTick =
            true;
        OutDispatch.DelayUntilWorldTick =
            Resolution.DelayUntilWorldTick;
        OutDispatch.ResolveWorldTick =
            Resolution.DelayUntilWorldTick;
        OutDispatch.OutcomeState =
            Resolution.OutcomeState;
        OutDispatch.ResultJson =
            Resolution.ResultJson.IsEmpty()
                ? TEXT("{}")
                : Resolution.ResultJson;

        return PersistResolution(true);
    }

    OutDispatch.Status =
        Resolution.bSucceeded
            ? EOGDispatchStatus::Succeeded
            : EOGDispatchStatus::Failed;
    OutDispatch.OutcomeState =
        Resolution.OutcomeState;
    OutDispatch.bHasDelayUntilWorldTick =
        false;
    OutDispatch.DelayUntilWorldTick = 0;
    OutDispatch.ResultJson =
        Resolution.ResultJson.IsEmpty()
            ? TEXT("{}")
            : Resolution.ResultJson;

    return PersistResolution(false);
}
