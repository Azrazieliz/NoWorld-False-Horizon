#include "World/OGWorldDirectorService.h"

#include "Dom/JsonObject.h"
#include "Events/OGWorldEvent.h"
#include "Random/OGDeterministicRng.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "Misc/ScopeExit.h"

namespace
{
constexpr const TCHAR* DirectorPlacementRules = TEXT("director.splitmix64_window.v1");

int64 ResolveDirectorPlacementV1(int64 PreferredStart, int64 PreferredEnd, int64 Seed)
{
    const uint64 Span = static_cast<uint64>(PreferredEnd - PreferredStart);
    FOGDeterministicRng Rng(static_cast<uint64>(Seed));
    const uint64 Offset = Span == 0 ? 0 : Rng.NextUInt64() % (Span + 1ull);
    return PreferredStart + static_cast<int64>(Offset);
}

bool ReadDirectorReceiptInteger(const FJsonObject& Receipt, const TCHAR* Field, int64& Value)
{
    FString Exact;
    return Receipt.TryGetStringField(Field, Exact) && LexTryParseString(Value, *Exact) &&
        Exact == LexToString(Value);
}
}


bool FOGWorldDirectorService::ValidateJsonObject(
    const FString& Json,
    FString& OutError)
{
    TSharedPtr<FJsonObject> Object;
    const TSharedRef<TJsonReader<>> Reader =
        TJsonReaderFactory<>::Create(Json);

    if (!FJsonSerializer::Deserialize(
            Reader,
            Object) ||
        !Object.IsValid())
    {
        OutError =
            TEXT("World Director JSON must be a valid object.");
        return false;
    }

    return true;
}

namespace
{
bool ReadAuthoredResolver(const FString& DecisionJson,TSharedPtr<FJsonObject>& Provenance,
    FName& Resolver,FString& Error)
{
    if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(DecisionJson),Provenance) || !Provenance)
    { Error=TEXT("Director action has no valid authored decision provenance."); return false; }
    FString Key;
    if (Provenance->HasField(TEXT("resolver_key")) && !Provenance->TryGetStringField(TEXT("resolver_key"),Key))
    { Error=TEXT("Director action resolver key is malformed."); return false; }
    Resolver=FName(*Key); return true;
}

}

bool FOGWorldDirectorService::ValidateDecisionProvenance(
    const FString& Json,
    bool bComposedTemplate,
    FString& OutError,
    TArray<FOGContentId>* OutParticipants)
{
    if (OutParticipants) OutParticipants->Reset();
    TSharedPtr<FJsonObject> Object;
    const TSharedRef<TJsonReader<>> Reader =
        TJsonReaderFactory<>::Create(Json);

    if (!FJsonSerializer::Deserialize(
            Reader,
            Object) ||
        !Object.IsValid())
    {
        OutError =
            TEXT("World Director decision provenance must be valid JSON.");
        return false;
    }

    FString AuditReason;
    const TSharedPtr<FJsonObject>* Inputs = nullptr;
    const TSharedPtr<FJsonObject>* Versions = nullptr;
    if (!Object->TryGetStringField(
            TEXT("audit_reason"),
            AuditReason) ||
        AuditReason.TrimStartAndEnd().IsEmpty() ||
        !Object->TryGetObjectField(TEXT("world_state_inputs"), Inputs) ||
        !Object->TryGetObjectField(TEXT("package_versions"), Versions))
    {
        OutError =
            TEXT("World Director provenance requires audit_reason, world_state_inputs and package_versions.");
        return false;
    }

    if (bComposedTemplate)
    {
        const TArray<TSharedPtr<FJsonValue>>* Participants = nullptr;
        if (!Object->TryGetArrayField(TEXT("participating_content_ids"), Participants) || Participants->IsEmpty())
        {
            OutError = TEXT("Composed World Director content requires participating content IDs in its provenance.");
            return false;
        }
        for (const auto& Participant : *Participants)
        {
            FString Id;
            if (!Participant.IsValid() || !Participant->TryGetString(Id) || !FOGContentId(Id).IsValid())
            {
                OutError = TEXT("A composed World Director participant has an invalid content ID.");
                return false;
            }
            if (OutParticipants) OutParticipants->Emplace(MoveTemp(Id));
        }
    }

    return true;
}

bool FOGWorldDirectorService::ScheduleEligibleContent(
    const FOGWorldDirectorScheduleRequest& Request,
    FOGWorldDirectorScheduleRecord& OutSchedule,
    FString& OutError)
{
    OutSchedule =
        FOGWorldDirectorScheduleRecord();
    OutError.Reset();

    const bool bHasPreferred = Request.PreferredStartWorldTick.IsSet();
    const int64 PreferredStart = bHasPreferred ? Request.PreferredStartWorldTick.GetValue() : Request.EarliestStartWorldTick;
    const int64 PreferredEnd = Request.PreferredEndWorldTick.IsSet() ? Request.PreferredEndWorldTick.GetValue() : Request.LatestStartWorldTick;
    if (!Request.ContentId.IsValid() ||
        (!Request.TemplateId.IsEmpty() && !Request.TemplateId.IsValid()) ||
        Request.EligibleSinceWorldTick < 0 ||
        Request.EarliestStartWorldTick <
            Request.EligibleSinceWorldTick ||
        Request.LatestStartWorldTick <
            Request.EarliestStartWorldTick ||
        bHasPreferred != Request.PreferredEndWorldTick.IsSet() ||
        PreferredStart < Request.EarliestStartWorldTick ||
        PreferredEnd < PreferredStart ||
        PreferredEnd > Request.LatestStartWorldTick ||
        !ValidateDecisionProvenance(
            Request.DecisionProvenanceJson,
            Request.TemplateId.IsValid(),
            OutError))
    {
        if (OutError.IsEmpty())
        {
            OutError =
                TEXT("World Director scheduling request is invalid.");
        }
        return false;
    }

    const int64 ScheduledStart =
        ResolveDirectorPlacementV1(PreferredStart, PreferredEnd, Request.ResolutionSeed);

    FOGWorldDirectorScheduleRecord Schedule;
    Schedule.ScheduleId =
        FOGEntityId::NewId();
    Schedule.ContentId =
        Request.ContentId;
    Schedule.TemplateId =
        Request.TemplateId;
    Schedule.Status =
        FName(TEXT("scheduled"));
    Schedule.bHasEligibleSinceWorldTick =
        true;
    Schedule.EligibleSinceWorldTick =
        Request.EligibleSinceWorldTick;
    Schedule.bHasScheduledStartWorldTick =
        true;
    Schedule.ScheduledStartWorldTick =
        ScheduledStart;
    Schedule.bHasLatestStartWorldTick =
        true;
    Schedule.LatestStartWorldTick =
        Request.LatestStartWorldTick;
    Schedule.ResolutionSeed =
        Request.ResolutionSeed;
    Schedule.DecisionProvenanceJson =
        Request.DecisionProvenanceJson;

    if (!Store.BeginTransaction(
            OutError))
    {
        return false;
    }

    const FOGDirectorLifecycleWriteAuthority AdmissionAuthority;
    if (!Store.UpsertWorldDirectorSchedule(
            Schedule,
            Request.EligibleSinceWorldTick,
            OutError, FOGEntityId(), &AdmissionAuthority))
    {
        FString RollbackError;
        Store.RollbackTransaction(
            RollbackError);
        return false;
    }

    bool bUnlockFound = false;
    FOGContentUnlockStateRecord Unlock;
    if (!Store.TryReadContentUnlockState(
            Request.ContentId,
            bUnlockFound,
            Unlock,
            OutError))
    {
        FString RollbackError;
        Store.RollbackTransaction(
            RollbackError);
        return false;
    }

    if (!bUnlockFound ||
        Unlock.State ==
            FName(TEXT("sealed")))
    {
        Unlock.ContentId =
            Request.ContentId;
        Unlock.State =
            FName(TEXT("eligible"));
        Unlock.bHasEligibleWorldTick =
            true;
        Unlock.EligibleWorldTick =
            Request.EligibleSinceWorldTick;

        if (!Store.UpsertContentUnlockState(
                Unlock,
                OutError, &AdmissionAuthority))
        {
            FString RollbackError;
            Store.RollbackTransaction(
                RollbackError);
            return false;
        }
    }

    FOGWorldEvent Event;
    Event.EventId =
        FOGEntityId::NewId();
    Event.EventType =
        FName(TEXT("world_director.scheduled"));
    Event.WorldTick =
        Request.EligibleSinceWorldTick;
    Event.PrimaryEntity =
        Schedule.ScheduleId;
    Event.bChronicleEligible =
        false;
    Event.PayloadJson = FString::Printf(
        TEXT("{\"content\":\"%s\",\"template\":\"%s\",\"earliest_start\":%lld,\"preferred_start\":%lld,\"preferred_end\":%lld,\"scheduled_start\":%lld,\"latest_start\":%lld,\"seed\":%lld,\"rules_version\":\"%s\",\"decision_epoch_i64\":\"%lld\",\"earliest_start_i64\":\"%lld\",\"preferred_start_i64\":\"%lld\",\"preferred_end_i64\":\"%lld\",\"scheduled_start_i64\":\"%lld\",\"latest_start_i64\":\"%lld\",\"seed_i64\":\"%lld\",\"provenance\":%s}"),
        *Request.ContentId.ToString(),
        *Request.TemplateId.ToString(),
        static_cast<long long>(Request.EarliestStartWorldTick),
        static_cast<long long>(PreferredStart),
        static_cast<long long>(PreferredEnd),
        static_cast<long long>(
            ScheduledStart),
        static_cast<long long>(
            Request.LatestStartWorldTick),
        static_cast<long long>(
            Request.ResolutionSeed),
        DirectorPlacementRules,
        static_cast<long long>(Request.EligibleSinceWorldTick),
        static_cast<long long>(Request.EarliestStartWorldTick),
        static_cast<long long>(PreferredStart),
        static_cast<long long>(PreferredEnd),
        static_cast<long long>(ScheduledStart),
        static_cast<long long>(Request.LatestStartWorldTick),
        static_cast<long long>(Request.ResolutionSeed),
        *Request.DecisionProvenanceJson);

    if (!Store.AppendWorldEvent(
            Event,
            OutError))
    {
        FString RollbackError;
        Store.RollbackTransaction(
            RollbackError);
        return false;
    }

    if (!Store.CommitTransaction(
            OutError))
    {
        FString RollbackError;
        Store.RollbackTransaction(
            RollbackError);
        return false;
    }

    OutSchedule =
        Schedule;
    return true;
}

bool FOGWorldDirectorService::ReplayInitialScheduleStart(
    const FOGEntityId& ScheduleId,
    int64& OutScheduledStart,
    FString& OutError) const
{
    OutScheduledStart = 0;
    OutError.Reset();
    bool bFound = false;
    FOGWorldDirectorScheduleRecord Schedule;
    if (!Store.TryReadWorldDirectorSchedule(ScheduleId, bFound, Schedule, OutError)) return false;
    TArray<FOGWorldEvent> Receipts;
    if (!Store.ListWorldEvents(ScheduleId, TEXT("world_director.scheduled"), false, 2, Receipts, OutError)) return false;

    TSharedPtr<FJsonObject> Receipt;
    FString Rules, ContentId, TemplateId;
    int64 Epoch = 0, Earliest = 0, PreferredStart = 0, PreferredEnd = 0, RecordedStart = 0, Latest = 0, Seed = 0;
    if (!bFound || Receipts.Num() != 1 || Receipts[0].PrimaryEntity != ScheduleId ||
        !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Receipts[0].PayloadJson), Receipt) || !Receipt.IsValid() ||
        !Receipt->TryGetStringField(TEXT("rules_version"), Rules) || Rules != DirectorPlacementRules ||
        !Receipt->TryGetStringField(TEXT("content"), ContentId) || ContentId != Schedule.ContentId.ToString() ||
        !Receipt->TryGetStringField(TEXT("template"), TemplateId) || TemplateId != Schedule.TemplateId.ToString() ||
        !ReadDirectorReceiptInteger(*Receipt, TEXT("decision_epoch_i64"), Epoch) ||
        !ReadDirectorReceiptInteger(*Receipt, TEXT("earliest_start_i64"), Earliest) ||
        !ReadDirectorReceiptInteger(*Receipt, TEXT("preferred_start_i64"), PreferredStart) ||
        !ReadDirectorReceiptInteger(*Receipt, TEXT("preferred_end_i64"), PreferredEnd) ||
        !ReadDirectorReceiptInteger(*Receipt, TEXT("scheduled_start_i64"), RecordedStart) ||
        !ReadDirectorReceiptInteger(*Receipt, TEXT("latest_start_i64"), Latest) ||
        !ReadDirectorReceiptInteger(*Receipt, TEXT("seed_i64"), Seed) ||
        Epoch < 0 || Epoch != Receipts[0].WorldTick || !Schedule.bHasEligibleSinceWorldTick ||
        Epoch != Schedule.EligibleSinceWorldTick || Earliest < Epoch || PreferredStart < Earliest ||
        PreferredEnd < PreferredStart || Latest < PreferredEnd || Seed != Schedule.ResolutionSeed ||
        !Schedule.bHasLatestStartWorldTick || Latest != Schedule.LatestStartWorldTick ||
        !Schedule.bHasScheduledStartWorldTick || Schedule.ScheduledStartWorldTick < RecordedStart)
    {
        OutError = TEXT("Director schedule has no unique, supported exact initial decision receipt.");
        return false;
    }

    const int64 Replayed = ResolveDirectorPlacementV1(PreferredStart, PreferredEnd, Seed);
    if (Replayed != RecordedStart)
    {
        OutError = TEXT("Director placement replay disagrees with the canonical receipt.");
        return false;
    }
    OutScheduledStart = Replayed;
    return true;
}

bool FOGWorldDirectorService::ReadInitialComposition(
    const FOGWorldDirectorScheduleRecord& Schedule,
    FString& OutProvenance,
    TArray<FOGContentId>& OutParticipants,
    FString& OutError) const
{
    TArray<FOGWorldEvent> Receipts;
    if (!Store.ListWorldEvents(Schedule.ScheduleId, TEXT("world_director.scheduled"), false, 2, Receipts, OutError))
        return false;
    TSharedPtr<FJsonObject> Receipt;
    FString Rules, Content, Template;
    int64 Seed = 0, Epoch = 0;
    const TSharedPtr<FJsonObject>* Basis = nullptr;
    if (Receipts.Num() != 1 || Receipts[0].PrimaryEntity != Schedule.ScheduleId ||
        !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Receipts[0].PayloadJson), Receipt) || !Receipt ||
        !Receipt->TryGetStringField(TEXT("rules_version"), Rules) || Rules != DirectorPlacementRules ||
        !Receipt->TryGetStringField(TEXT("content"), Content) || Content != Schedule.ContentId.ToString() ||
        !Receipt->TryGetStringField(TEXT("template"), Template) || Template != Schedule.TemplateId.ToString() ||
        !ReadDirectorReceiptInteger(*Receipt, TEXT("seed_i64"), Seed) || Seed != Schedule.ResolutionSeed ||
        !Schedule.bHasEligibleSinceWorldTick || !ReadDirectorReceiptInteger(*Receipt, TEXT("decision_epoch_i64"), Epoch) ||
        Epoch != Receipts[0].WorldTick || Epoch != Schedule.EligibleSinceWorldTick ||
        !Receipt->TryGetObjectField(TEXT("provenance"), Basis) || !Basis || !Basis->IsValid() ||
        !FJsonSerializer::Serialize(Basis->ToSharedRef(), TJsonWriterFactory<>::Create(&OutProvenance)))
    {
        OutError = TEXT("Composed Director content needs its unique original composition receipt.");
        return false;
    }
    return ValidateDecisionProvenance(OutProvenance, true, OutError, &OutParticipants);
}

bool FOGWorldDirectorService::DelayScheduleWithinAuthoredBound(
    const FOGEntityId& ScheduleId,
    int64 NewStartWorldTick,
    int64 DecisionWorldTick,
    const FString& DecisionProvenanceJson,
    FString& OutError)
{
    OutError.Reset();

    if (!ScheduleId.IsValid() ||
        NewStartWorldTick < 0 ||
        DecisionWorldTick < 0)
    {
        OutError =
            TEXT("World Director delay request is invalid.");
        return false;
    }

    // Hold authoritative lifecycle and event reads in the same savepoint as mutation.
    if (!Store.BeginTransaction(OutError)) return false;
    bool bCommitted = false;
    ON_SCOPE_EXIT
    {
        if (!bCommitted)
        {
            FString RollbackError;
            if (!Store.RollbackTransaction(RollbackError)) OutError += TEXT(" | Rollback: ") + RollbackError;
        }
    };
    bool bFound = false;
    FOGWorldDirectorScheduleRecord Schedule;
    if (!Store.TryReadWorldDirectorSchedule(
            ScheduleId,
            bFound,
            Schedule,
            OutError))
    {
        return false;
    }

    if (!bFound ||
        Schedule.Status !=
            FName(TEXT("scheduled")) ||
        !Schedule.bHasScheduledStartWorldTick ||
        !Schedule.bHasLatestStartWorldTick)
    {
        OutError =
            TEXT("Only an existing bounded scheduled decision can be delayed.");
        return false;
    }

    TSharedPtr<FJsonObject> PreviousPolicy,DelayDecision;
    FName PreviousResolver,ProposedResolver;
    if (!ReadAuthoredResolver(Schedule.DecisionProvenanceJson,PreviousPolicy,PreviousResolver,OutError) ||
        !ReadAuthoredResolver(DecisionProvenanceJson,DelayDecision,ProposedResolver,OutError)) return false;
    if (!ProposedResolver.IsNone() && ProposedResolver != PreviousResolver)
    { OutError=TEXT("A timing decision cannot reassign the canonical execution resolver."); return false; }

    FString InitialProvenance;
    TArray<FOGContentId> ProposedParticipants;
    if (!ValidateDecisionProvenance(DecisionProvenanceJson, Schedule.TemplateId.IsValid(),
            OutError, &ProposedParticipants)) return false;
    if (Schedule.TemplateId.IsValid())
    {
        TArray<FOGContentId> InitialParticipants;
        if (!ReadInitialComposition(Schedule, InitialProvenance, InitialParticipants, OutError)) return false;
        if (ProposedParticipants != InitialParticipants)
        {
            OutError = TEXT("A timing decision cannot replace the original composed participants.");
            return false;
        }
    }

    if ((Schedule.bHasEligibleSinceWorldTick && DecisionWorldTick < Schedule.EligibleSinceWorldTick) ||
        DecisionWorldTick >= Schedule.ScheduledStartWorldTick ||
        NewStartWorldTick <
            Schedule.ScheduledStartWorldTick ||
        NewStartWorldTick >
            Schedule.LatestStartWorldTick)
    {
        OutError =
            TEXT("A Director delay must be recorded before the prior due tick and stay within the authored bounds.");
        return false;
    }

    TArray<FOGWorldEvent> PriorDelays;
    if (!Store.ListWorldEvents(ScheduleId, TEXT("world_director.delayed"), false, 1, PriorDelays, OutError)) return false;
    if (!PriorDelays.IsEmpty() && DecisionWorldTick < PriorDelays[0].WorldTick)
    {
        OutError = TEXT("A Director delay cannot predate its last canonical decision.");
        return false;
    }

    const int64 PreviousStart =
        Schedule.ScheduledStartWorldTick;
    Schedule.ScheduledStartWorldTick =
        NewStartWorldTick;
    // Timing provenance belongs to its own receipt. Composed activation
    // can still recover older born evidence without rewriting this row.
    FOGWorldEvent Event;
    Event.EventId =
        FOGEntityId::NewId();
    Event.EventType =
        FName(TEXT("world_director.delayed"));
    Event.WorldTick =
        DecisionWorldTick;
    Event.PrimaryEntity =
        Schedule.ScheduleId;
    Event.bChronicleEligible =
        false;
    Event.PayloadJson = FString::Printf(
        TEXT("{\"previous_start\":%lld,\"new_start\":%lld,\"latest_start\":%lld,\"decision_tick_i64\":\"%lld\",\"previous_start_i64\":\"%lld\",\"new_start_i64\":\"%lld\",\"latest_start_i64\":\"%lld\",\"provenance\":%s}"),
        static_cast<long long>(
            PreviousStart),
        static_cast<long long>(
            NewStartWorldTick),
        static_cast<long long>(
            Schedule.LatestStartWorldTick),
        static_cast<long long>(DecisionWorldTick),
        static_cast<long long>(PreviousStart),
        static_cast<long long>(NewStartWorldTick),
        static_cast<long long>(Schedule.LatestStartWorldTick),
        *DecisionProvenanceJson);

    if (!Store.AppendWorldEvent(Event, OutError) ||
        !Store.UpsertWorldDirectorSchedule(Schedule, DecisionWorldTick, OutError, Event.EventId))
    {
        return false;
    }

    if (!Store.CommitTransaction(
            OutError))
    {
        return false;
    }

    bCommitted = true;
    return true;
}

bool FOGWorldDirectorService::ActivateDueContent(
    const FOGEntityId& ScheduleId,
    int64 ObservedWorldTick,
    FString& OutError,
    bool bActivateAtObservation)
{
    return ActivateDueContentWithAuthority(ScheduleId, ObservedWorldTick, OutError,
        bActivateAtObservation, NAME_None, false);
}

bool FOGWorldDirectorService::ActivateDueContentWithAuthority(const FOGEntityId& ScheduleId,
    int64 ObservedWorldTick, FString& OutError, bool bActivateAtObservation,
    FName AuthorityResolver, bool bPhysicalOwner)
{
    OutError.Reset();
    if (!AuthorityResolver.IsNone() && !Store.IsWriteTransactionActive())
    { OutError = TEXT("Authored activation requires the owning World execution transaction."); return false; }

    if (!ScheduleId.IsValid() ||
        ObservedWorldTick < 0)
    {
        OutError =
            TEXT("World Director activation request is invalid.");
        return false;
    }

    // Hold authoritative lifecycle and event reads in the same savepoint as mutation.
    if (!Store.BeginTransaction(OutError)) return false;
    bool bCommitted = false;
    ON_SCOPE_EXIT
    {
        if (!bCommitted)
        {
            FString RollbackError;
            if (!Store.RollbackTransaction(RollbackError)) OutError += TEXT(" | Rollback: ") + RollbackError;
        }
    };
    bool bFound = false;
    FOGWorldDirectorScheduleRecord Schedule;
    if (!Store.TryReadWorldDirectorSchedule(
            ScheduleId,
            bFound,
            Schedule,
            OutError))
    {
        return false;
    }

    if (!bFound ||
        Schedule.Status !=
            FName(TEXT("scheduled")) ||
        !Schedule.bHasScheduledStartWorldTick)
    {
        OutError =
            TEXT("Director content is not in a scheduled state.");
        return false;
    }

    if (ObservedWorldTick <
        Schedule.ScheduledStartWorldTick)
    {
        OutError =
            TEXT("Director content is not due yet.");
        return false;
    }

    TSharedPtr<FJsonObject> InitialPolicy;
    FName Resolver;
    if (!ReadAuthoredResolver(Schedule.DecisionProvenanceJson, InitialPolicy, Resolver, OutError)) return false;
    if ((!Resolver.IsNone() && Resolver != AuthorityResolver) ||
        bPhysicalOwner != (Resolver == NativeNavigationResolverKey()))
    { OutError = TEXT("Only the owning World executor can activate this authored Director action."); return false; }

    FString ActivationProvenance = Schedule.DecisionProvenanceJson;
    if (Schedule.TemplateId.IsValid())
    {
        TArray<FOGContentId> InitialParticipants;
        // A legacy timing write may have overwritten the row's provenance.
        // The committed initial receipt is still the evidence for activation.
        if (!ReadInitialComposition(Schedule, ActivationProvenance, InitialParticipants, OutError)) return false;
    }

    if (!ValidateJsonObject(ActivationProvenance,OutError)) return false;
    const int64 EffectiveStartTick =
        bActivateAtObservation ? ObservedWorldTick : Schedule.ScheduledStartWorldTick;
    auto Evidence=MakeShared<FJsonObject>();
    Evidence->SetStringField(TEXT("schema"),TEXT("noworld.director.activation.v1"));
    Evidence->SetStringField(TEXT("scheduled_tick_i64"),LexToString(Schedule.ScheduledStartWorldTick));
    Evidence->SetStringField(TEXT("effective_tick_i64"),LexToString(EffectiveStartTick));
    Evidence->SetStringField(TEXT("observed_tick_i64"),LexToString(ObservedWorldTick));
    Evidence->SetStringField(TEXT("seed_i64"),LexToString(Schedule.ResolutionSeed));
    Evidence->SetStringField(TEXT("template_content_id"),Schedule.TemplateId.ToString());
    Evidence->SetBoolField(TEXT("at_observation"),bActivateAtObservation);
    FString ExactEvidence;
    if (!FJsonSerializer::Serialize(Evidence,TJsonWriterFactory<>::Create(&ExactEvidence)))
    { OutError=TEXT("Cannot encode exact Director activation evidence."); return false; }
    Schedule.Status =
        FName(TEXT("active"));

    FOGContentUnlockStateRecord Unlock;
    bool bUnlockFound = false;
    if (!Store.TryReadContentUnlockState(
            Schedule.ContentId,
            bUnlockFound,
            Unlock,
            OutError))
    {
        return false;
    }

    Unlock.ContentId =
        Schedule.ContentId;
    Unlock.State =
        FName(TEXT("released"));
    if (!Unlock.bHasEligibleWorldTick &&
        Schedule.bHasEligibleSinceWorldTick)
    {
        Unlock.bHasEligibleWorldTick =
            true;
        Unlock.EligibleWorldTick =
            Schedule.EligibleSinceWorldTick;
    }
    if (!Unlock.bHasReleasedWorldTick)
    {
        Unlock.bHasReleasedWorldTick = true;
        Unlock.ReleasedWorldTick = EffectiveStartTick;
    }

    const FOGDirectorLifecycleWriteAuthority LifecycleAuthority;
    if (!Store.UpsertWorldDirectorSchedule(
            Schedule,
            EffectiveStartTick,
            OutError, FOGEntityId(), &LifecycleAuthority) ||
        !Store.UpsertContentUnlockState(
            Unlock,
            OutError, &LifecycleAuthority))
    {
        return false;
    }

    FOGWorldEvent Event;
    Event.EventId =
        FOGEntityId::NewId();
    Event.EventType =
        FName(TEXT("world_director.activated"));
    Event.WorldTick =
        EffectiveStartTick;
    Event.PrimaryEntity =
        Schedule.ScheduleId;
    Event.bChronicleEligible =
        true;
    Event.PayloadJson = FString::Printf(
        TEXT("{\"content\":\"%s\",\"effective_start\":%lld,\"observed_tick\":%lld,\"seed\":%lld,\"provenance\":%s,\"activation_evidence\":%s}"),
        *Schedule.ContentId.ToString(),
        static_cast<long long>(
            EffectiveStartTick),
        static_cast<long long>(
            ObservedWorldTick),
        static_cast<long long>(
            Schedule.ResolutionSeed),
        *ActivationProvenance,
        *ExactEvidence);

    if (!Store.AppendWorldEvent(
            Event,
            OutError))
    {
        return false;
    }

    if (!Store.CommitTransaction(
            OutError))
    {
        return false;
    }

    bCommitted = true;
    return true;
}

bool FOGWorldDirectorService::ReadCanonicalActivation(
    const FOGWorldDirectorScheduleRecord& Schedule,
    int64 ObservedWorldTick, FOGWorldEvent& OutActivation, FString& OutError,bool bAllowCompleted) const
{
    OutActivation = FOGWorldEvent();
    OutError.Reset();
    const bool bActivated = Schedule.Status==TEXT("active") ||
        (bAllowCompleted && Schedule.Status==TEXT("completed"));
    if (!Schedule.ScheduleId.IsValid() || !bActivated ||
        !Schedule.bHasScheduledStartWorldTick || Schedule.ScheduledStartWorldTick<0 ||
        ObservedWorldTick < Schedule.ScheduledStartWorldTick)
    {
        OutError = TEXT("Director activation proof needs a due canonical active schedule.");
        return false;
    }

    TArray<FOGWorldEvent> Activation;
    if (!Store.ListWorldEvents(Schedule.ScheduleId, TEXT("world_director.activated"), false, 2, Activation, OutError))
        return false;
    TSharedPtr<FJsonObject> ActivationProof;
    FString ActivatedContent;
    if (Activation.Num() != 1 || Activation[0].PrimaryEntity != Schedule.ScheduleId ||
        Activation[0].WorldTick < Schedule.ScheduledStartWorldTick || ObservedWorldTick < Activation[0].WorldTick ||
        !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Activation[0].PayloadJson), ActivationProof) ||
        !ActivationProof.IsValid() || !ActivationProof->TryGetStringField(TEXT("content"), ActivatedContent) ||
        ActivatedContent != Schedule.ContentId.ToString())
    {
        OutError = TEXT("Director requires one direct, causal activation receipt for the scheduled content.");
        return false;
    }

    // Existing receipts establish their effective tick from the retained
    // integer World event. Their numeric JSON summaries are not exact proof.
    if (ActivationProof->HasField(TEXT("activation_evidence")))
    {
        const TSharedPtr<FJsonObject>* Evidence=nullptr;
        FString Schema,Template;
        int64 Scheduled=0,Effective=0,Observed=0,Seed=0;
        bool bAtObservation=false;
        if (!ActivationProof->TryGetObjectField(TEXT("activation_evidence"),Evidence) || !Evidence || !Evidence->IsValid() ||
            !(*Evidence)->TryGetStringField(TEXT("schema"),Schema) || Schema!=TEXT("noworld.director.activation.v1") ||
            !ReadDirectorReceiptInteger(*Evidence->Get(),TEXT("scheduled_tick_i64"),Scheduled) ||
            !ReadDirectorReceiptInteger(*Evidence->Get(),TEXT("effective_tick_i64"),Effective) ||
            !ReadDirectorReceiptInteger(*Evidence->Get(),TEXT("observed_tick_i64"),Observed) ||
            !ReadDirectorReceiptInteger(*Evidence->Get(),TEXT("seed_i64"),Seed) ||
            !(*Evidence)->TryGetStringField(TEXT("template_content_id"),Template) || Template!=Schedule.TemplateId.ToString() ||
            !(*Evidence)->HasTypedField<EJson::Boolean>(TEXT("at_observation")) ||
            !(*Evidence)->TryGetBoolField(TEXT("at_observation"),bAtObservation) ||
            Scheduled!=Schedule.ScheduledStartWorldTick || Effective!=Activation[0].WorldTick ||
            Observed<Scheduled || Seed!=Schedule.ResolutionSeed || Effective!=(bAtObservation?Observed:Scheduled))
        {
            OutError=TEXT("Director activation does not match its saved exact clock, seed and authored placement.");
            return false;
        }
    }

    OutActivation = MoveTemp(Activation[0]);
    return true;
}

FName FOGWorldDirectorService::NativeNavigationResolverKey() { return TEXT("foundation.world_body.navigation"); }
FName FOGWorldDirectorService::NativeNavigationArrivalType() { return TEXT("world.simulation.arrived"); }

namespace
{
bool ReadDirectorEntityId(const FJsonObject& Json,const TCHAR* Field,FOGEntityId& Out)
{
    FString Text;
    return Json.TryGetStringField(Field,Text) && FGuid::Parse(Text,Out.Value) && Out.IsValid();
}
}

bool FOGWorldDirectorService::VerifyNativeNavigationArrival(const FOGWorldDirectorScheduleRecord& Schedule,int64 Tick,
    const FJsonObject& Outcome,const FJsonObject& Provenance,FString& OutError) const
{
    FOGEntityId Subject,Location; FString Definition;
    if (!ReadDirectorEntityId(Provenance,TEXT("subject_id"),Subject) ||
        !ReadDirectorEntityId(Provenance,TEXT("location_id"),Location) ||
        !Provenance.TryGetStringField(TEXT("definition_id"),Definition) || !FOGContentId(Definition).IsValid())
    { OutError=TEXT("Native navigation completion has no exact authored body, Location and definition."); return false; }

    TArray<FOGWorldEvent> Arrivals;
    if (!Store.ListWorldEvents(Schedule.ScheduleId,NativeNavigationArrivalType(),false,2,Arrivals,OutError)) return false;
    TSharedPtr<FJsonObject> Arrival;
    const auto ReadPhysicalOutcome=[&](const FJsonObject& Json,FVector& Position)
    {
        FOGEntityId ScheduleId,LocationId; FString DefinitionId;
        return ReadDirectorEntityId(Json,TEXT("schedule_id"),ScheduleId) && ScheduleId==Schedule.ScheduleId &&
            ReadDirectorEntityId(Json,TEXT("location_id"),LocationId) && LocationId==Location &&
            Json.TryGetStringField(TEXT("definition_id"),DefinitionId) && DefinitionId==Definition &&
            Json.TryGetNumberField(TEXT("local_x"),Position.X) &&
            Json.TryGetNumberField(TEXT("local_y"),Position.Y) &&
            Json.TryGetNumberField(TEXT("local_z"),Position.Z) && !Position.ContainsNaN();
    };
    FVector Arrived,Completed;
    if (Arrivals.Num()!=1 || Arrivals[0].PrimaryEntity!=Subject || Arrivals[0].WorldTick!=Tick ||
        !Arrivals[0].RelatedEntities.Contains(Schedule.ScheduleId) ||
        !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Arrivals[0].PayloadJson),Arrival) || !Arrival ||
        !ReadPhysicalOutcome(*Arrival,Arrived) || !ReadPhysicalOutcome(Outcome,Completed) || Arrived!=Completed)
    { OutError=TEXT("Native navigation completion needs its unique measured arrival in the same canonical outcome."); return false; }
    return true;
}

bool FOGWorldDirectorService::ReadCanonicalCompletion(
    const FOGWorldDirectorScheduleRecord& Schedule, int64 ObservedWorldTick,
    FOGWorldEvent& OutCompletion, FString& OutError) const
{
    OutCompletion = FOGWorldEvent();
    OutError.Reset();
    if (Schedule.Status != TEXT("completed"))
    {
        OutError = TEXT("Director completion proof needs a canonical completed schedule.");
        return false;
    }
    FOGWorldEvent Activation;
    if (!ReadCanonicalActivation(Schedule, ObservedWorldTick, Activation, OutError, true)) return false;
    TArray<FOGWorldEvent> Completion;
    if (!Store.ListWorldEvents(Schedule.ScheduleId, TEXT("world_director.completed"), false, 2, Completion, OutError))
        return false;
    TSharedPtr<FJsonObject> Proof;
    const TSharedPtr<FJsonObject>* Outcome = nullptr;
    FString Content;
    if (Completion.Num() != 1 || Completion[0].PrimaryEntity != Schedule.ScheduleId ||
        Completion[0].WorldTick < Activation.WorldTick || Completion[0].WorldTick > ObservedWorldTick ||
        !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Completion[0].PayloadJson), Proof) || !Proof ||
        !Proof->TryGetStringField(TEXT("content"), Content) || Content != Schedule.ContentId.ToString() ||
        !Proof->TryGetObjectField(TEXT("outcome"), Outcome) || !Outcome || !Outcome->IsValid())
    {
        OutError = TEXT("Director requires one direct, causal completion receipt for the scheduled content.");
        return false;
    }

    // Early receipts persisted content/outcome only. Their actual activation
    // and completion events supply chronology without fabricating a payload.
    const bool bHasActivationId = Proof->HasField(TEXT("activation_event_id"));
    const bool bHasActivationTick = Proof->HasField(TEXT("activation_tick_i64"));
    if (bHasActivationId || bHasActivationTick)
    {
        FString ActivatedId, ActivatedTick;
        if (!Proof->TryGetStringField(TEXT("activation_event_id"), ActivatedId) ||
            !Proof->TryGetStringField(TEXT("activation_tick_i64"), ActivatedTick) ||
            ActivatedId != Activation.EventId.ToString() || ActivatedTick != LexToString(Activation.WorldTick))
        {
            OutError = TEXT("Director completion does not match the retained exact activation evidence.");
            return false;
        }
    }

    TSharedPtr<FJsonObject> Provenance; FName Resolver;
    if (!ReadAuthoredResolver(Schedule.DecisionProvenanceJson,Provenance,Resolver,OutError)) return false;
    if (Resolver==NativeNavigationResolverKey() &&
        !VerifyNativeNavigationArrival(Schedule, Completion[0].WorldTick, *Outcome->Get(),*Provenance,OutError)) return false;

    OutCompletion = MoveTemp(Completion[0]);
    return true;
}

bool FOGWorldDirectorService::HasCanonicalFirstReleaseWitness(const FOGContentId& ContentId,int64 ReleaseTick,
    int64 WorldTick,FString& OutError) const
{
    if (!ContentId.IsValid() || ReleaseTick<0 || ReleaseTick>WorldTick || Store.IsWriteTransactionActive())
    { OutError=TEXT("Director first-release witness requires a committed causal lookup."); return false; }
    TArray<FOGWorldDirectorScheduleRecord> Schedules;
    if (!Store.ListWorldDirectorSchedulesByContent(ContentId,Schedules,OutError)) return false;
    for (const auto& Schedule:Schedules)
    {
        if (Schedule.ContentId!=ContentId || !Schedule.bHasScheduledStartWorldTick ||
            Schedule.ScheduledStartWorldTick>ReleaseTick ||
            (Schedule.Status!=TEXT("active") && Schedule.Status!=TEXT("completed"))) continue;
        FOGWorldEvent Activation;
        FString ProofError;
        if (ReadCanonicalActivation(Schedule, WorldTick, Activation, ProofError, true) &&
            Activation.WorldTick==ReleaseTick) return true;
    }
    OutError=TEXT("No committed Director activation matches the exact first-release record.");
    return false;
}

bool FOGWorldDirectorService::CompleteSchedule(
    const FOGEntityId& ScheduleId,
    int64 WorldTick,
    const FString& OutcomeJson,
    FString& OutError)
{
    return CompleteScheduleWithAuthority(ScheduleId,WorldTick,OutcomeJson,false,OutError);
}

bool FOGWorldDirectorService::CompleteScheduleWithAuthority(const FOGEntityId& ScheduleId,int64 WorldTick,
    const FString& OutcomeJson,bool bPhysicalOwner,FString& OutError,FName HeadlessResolver)
{
    OutError.Reset();

    if ((bPhysicalOwner || !HeadlessResolver.IsNone()) && !Store.IsWriteTransactionActive())
    { OutError=TEXT("Authored completion requires the originating World execution transaction."); return false; }
    if (!ScheduleId.IsValid() ||
        WorldTick < 0 ||
        !ValidateJsonObject(
            OutcomeJson,
            OutError))
    {
        if (OutError.IsEmpty())
        {
            OutError =
                TEXT("World Director completion request is invalid.");
        }
        return false;
    }

    // Hold authoritative lifecycle and event reads in the same savepoint as mutation.
    if (!Store.BeginTransaction(OutError)) return false;
    bool bCommitted = false;
    ON_SCOPE_EXIT
    {
        if (!bCommitted)
        {
            FString RollbackError;
            if (!Store.RollbackTransaction(RollbackError)) OutError += TEXT(" | Rollback: ") + RollbackError;
        }
    };
    bool bFound = false;
    FOGWorldDirectorScheduleRecord Schedule;
    if (!Store.TryReadWorldDirectorSchedule(
            ScheduleId,
            bFound,
            Schedule,
            OutError))
    {
        return false;
    }

    if (!bFound || Schedule.Status != FName(TEXT("active")) ||
        !Schedule.bHasScheduledStartWorldTick || WorldTick < Schedule.ScheduledStartWorldTick)
    {
        OutError =
            TEXT("Only active Director content can complete at or after its scheduled start.");
        return false;
    }

    FOGWorldEvent Activation;
    if (!ReadCanonicalActivation(Schedule, WorldTick, Activation, OutError)) return false;

    TSharedPtr<FJsonObject> Provenance; FName Resolver;
    if (!ReadAuthoredResolver(Schedule.DecisionProvenanceJson,Provenance,Resolver,OutError)) return false;
    const bool bPhysical=Resolver==NativeNavigationResolverKey();
    if (bPhysical!=bPhysicalOwner)
    { OutError=TEXT("Only the native body checkpoint can complete authored physical navigation."); return false; }
    // Unkeyed legacy/generic content can still complete on its old pathway.
    // Keyed headless effects are committed only by the clock that ran that
    // exact registered resolver, not by a generic outcome-only caller.
    if (!bPhysical && !Resolver.IsNone() && Resolver != HeadlessResolver)
    { OutError=TEXT("Only the registered canonical resolver can complete this authored Director action."); return false; }
    if (bPhysical)
    {
        TSharedPtr<FJsonObject> Outcome;
        if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(OutcomeJson),Outcome) || !Outcome)
        { OutError=TEXT("Native navigation completion outcome is unreadable."); return false; }
        if (!VerifyNativeNavigationArrival(Schedule,WorldTick,*Outcome,*Provenance,OutError)) return false;
    }

    Schedule.Status =
        FName(TEXT("completed"));

    const FOGDirectorLifecycleWriteAuthority LifecycleAuthority;
    if (!Store.UpsertWorldDirectorSchedule(
            Schedule,
            WorldTick,
            OutError, FOGEntityId(), &LifecycleAuthority))
    {
        return false;
    }

    FOGWorldEvent Event;
    Event.EventId =
        FOGEntityId::NewId();
    Event.EventType =
        FName(TEXT("world_director.completed"));
    Event.WorldTick =
        WorldTick;
    Event.PrimaryEntity =
        Schedule.ScheduleId;
    Event.bChronicleEligible =
        true;
    Event.PayloadJson = FString::Printf(
        TEXT("{\"content\":\"%s\",\"activation_event_id\":\"%s\",\"activation_tick_i64\":\"%lld\",\"outcome\":%s}"),
        *Schedule.ContentId.ToString(),
        *Activation.EventId.ToString(),
        static_cast<long long>(Activation.WorldTick),
        *OutcomeJson);

    if (!Store.AppendWorldEvent(
            Event,
            OutError))
    {
        return false;
    }

    if (!Store.CommitTransaction(
            OutError))
    {
        return false;
    }

    bCommitted = true;
    return true;
}

bool FOGWorldDirectorService::SetContentUnlockState(
    const FOGContentUnlockStateRecord& State,
    FString& OutError)
{
    return Store.UpsertContentUnlockState(
        State,
        OutError);
}

bool FOGWorldDirectorService::RecordActiveSessionBoundary(
    const FOGEntityId& ScopeEntityId,
    int64 WorldTick,
    FString& OutError)
{
    OutError.Reset();

    if (!ScopeEntityId.IsValid() ||
        WorldTick < 0)
    {
        OutError =
            TEXT("Active-session boundary requires a valid scope and world tick.");
        return false;
    }

    if (!Store.BeginTransaction(OutError)) return false;
    auto Rollback = [&]()
    {
        FString Failure;
        if (!Store.RollbackTransaction(Failure)) OutError += TEXT(" | Rollback: ") + Failure;
        return false;
    };
    bool bFound = false;
    FOGOfflineSimulationStateRecord State;
    if (!Store.TryReadOfflineSimulationState(
            ScopeEntityId,
            bFound,
            State,
            OutError))
    {
        return Rollback();
    }

    if (!bFound)
    {
        State.ScopeEntityId =
            ScopeEntityId;
        State.LastActiveWorldTick =
            WorldTick;
        State.LastCatchupWorldTick =
            WorldTick;
    }
    else
    {
        if (WorldTick <
                State.LastActiveWorldTick ||
            WorldTick <
                State.LastCatchupWorldTick)
        {
            OutError =
                TEXT("Active-session boundary cannot move canonical history backward.");
            return Rollback();
        }

        State.LastActiveWorldTick =
            WorldTick;
    }

    if (!Store.UpsertOfflineSimulationState(State, OutError) || !Store.CommitTransaction(OutError)) return Rollback();
    return true;
}

bool FOGWorldDirectorService::EvaluateOfflineCatchupGovernor(
    const FOGOfflineCatchupGovernorRequest& Request,
    FOGOfflineCatchupGovernorResult& OutResult,
    FString& OutError)
{
    OutResult =
        FOGOfflineCatchupGovernorResult();
    OutError.Reset();

    if (!Request.ScopeEntityId.IsValid() ||
        Request.CatchupWorldTick < 0 ||
        (Request.CatchupIntervalSequence.IsSet() && Request.CatchupIntervalSequence.GetValue() < 0) ||
        Request.RequestedNewIrreversibleLossBps < 0 ||
        Request.RequestedNewIrreversibleLossBps > 10000 ||
        Request.MaxNewIrreversibleLossBps < 0 ||
        Request.MaxNewIrreversibleLossBps > 10000 ||
        !ValidateJsonObject(
            Request.DecisionStateJson,
            OutError))
    {
        if (OutError.IsEmpty())
        {
            OutError =
                TEXT("Offline catch-up governor request is invalid.");
        }
        return false;
    }

    if (!Store.BeginTransaction(OutError)) return false;
    auto Rollback = [&]()
    {
        FString Failure;
        if (!Store.RollbackTransaction(Failure)) OutError += TEXT(" | Rollback: ") + Failure;
        return false;
    };
    bool bFound = false;
    FOGOfflineSimulationStateRecord State;
    if (!Store.TryReadOfflineSimulationState(
            Request.ScopeEntityId,
            bFound,
            State,
            OutError))
    {
        return Rollback();
    }

    if (!bFound)
    {
        OutError =
            TEXT("Offline catch-up requires a previously recorded active-session boundary.");
        return Rollback();
    }

    if (Request.CatchupWorldTick <
            State.LastActiveWorldTick ||
        Request.CatchupWorldTick <
            State.LastCatchupWorldTick)
    {
        OutError =
            TEXT("Offline catch-up tick cannot move canonical history backward.");
        return Rollback();
    }

    TSharedPtr<FJsonObject> PreviousDecision;
    if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(State.GovernorStateJson), PreviousDecision) ||
        !PreviousDecision.IsValid())
    {
        OutError = TEXT("The persisted offline governor state is not a JSON object.");
        return Rollback();
    }
    const TCHAR* BudgetKey = TEXT("catchup_loss_budgets");
    const FString Interval = Request.CatchupIntervalSequence.IsSet()
        ? LexToString(Request.CatchupIntervalSequence.GetValue())
        : FString(TEXT("world_tick:")) + LexToString(Request.CatchupWorldTick);
    TSharedPtr<FJsonObject> Budgets = MakeShared<FJsonObject>();
    const TSharedPtr<FJsonObject>* PreviousBudgets = nullptr;
    if (PreviousDecision->HasField(BudgetKey))
    {
        if (!PreviousDecision->TryGetObjectField(BudgetKey, PreviousBudgets) || !PreviousBudgets || !PreviousBudgets->IsValid())
        {
            OutError = TEXT("The persisted offline loss budgets are invalid.");
            return Rollback();
        }
        Budgets = *PreviousBudgets;
    }
    if (Request.PendingCatchupIntervals.IsSet() || !Request.CatchupIntervalSequence.IsSet())
    {
        TSet<FString> Retained { Interval };
        if (Request.PendingCatchupIntervals.IsSet())
            for (const int64 Pending : Request.PendingCatchupIntervals.GetValue())
                Retained.Add(LexToString(Pending));
        TArray<FString> Stale;
        for (const auto& Entry : Budgets->Values)
            if (!Retained.Contains(Entry.Key) &&
                (Request.PendingCatchupIntervals.IsSet() || Entry.Key.StartsWith(TEXT("world_tick:")))) Stale.Add(Entry.Key);
        for (const FString& Key : Stale) Budgets->RemoveField(Key);
    }
    int32 Spent = 0;
    int32 Ceiling = Request.MaxNewIrreversibleLossBps;
    if (Budgets->HasField(Interval))
    {
        const TSharedPtr<FJsonObject>* Budget = nullptr;
        double SavedSpent = 0, SavedCeiling = 0;
        if (!Budgets->TryGetObjectField(Interval, Budget) || !Budget || !Budget->IsValid() ||
            !(*Budget)->TryGetNumberField(TEXT("spent_bps"), SavedSpent) ||
            !(*Budget)->TryGetNumberField(TEXT("ceiling_bps"), SavedCeiling) ||
            !FMath::IsFinite(SavedSpent) || !FMath::IsFinite(SavedCeiling) ||
            SavedSpent < 0 || SavedSpent > 10000 || SavedCeiling < 0 || SavedCeiling > 10000 ||
            FMath::FloorToDouble(SavedSpent) != SavedSpent || FMath::FloorToDouble(SavedCeiling) != SavedCeiling)
        {
            OutError = TEXT("The persisted catch-up loss budget is corrupt.");
            return Rollback();
        }
        Spent = static_cast<int32>(SavedSpent);
        Ceiling = FMath::Min(Ceiling, static_cast<int32>(SavedCeiling));
    }

    FOGOfflineCatchupGovernorResult Result;
    if (Request.bCausallyLockedBeforeLogout)
    {
        Result.bApproved = true;
        Result.ApprovedIrreversibleLossBps =
            Request.RequestedNewIrreversibleLossBps;
    }
    else if (
        Request.bWouldCauseProtectedCatastrophicCollapse ||
        Request.RequestedNewIrreversibleLossBps > FMath::Max(0, Ceiling - Spent))
    {
        Result.bDeferred = true;
    }
    else
    {
        Result.bApproved = true;
        Result.ApprovedIrreversibleLossBps =
            Request.RequestedNewIrreversibleLossBps;
        Spent += Result.ApprovedIrreversibleLossBps;
    }
    Result.CumulativeNewIrreversibleLossBps = Spent;
    // A risk-free action or a causally locked effect must not set the cap for newly generated losses.
    if (!Request.bCausallyLockedBeforeLogout && Request.RequestedNewIrreversibleLossBps > 0)
    {
        auto Budget = MakeShared<FJsonObject>();
        Budget->SetNumberField(TEXT("spent_bps"), Spent);
        Budget->SetNumberField(TEXT("ceiling_bps"), Ceiling);
        Budgets->SetObjectField(Interval, Budget);
    }

    auto Decision = MakeShared<FJsonObject>();
    Decision->SetStringField(TEXT("catchup_interval"), Interval);
    Decision->SetNumberField(TEXT("requested_new_loss_bps"), Request.RequestedNewIrreversibleLossBps);
    Decision->SetNumberField(TEXT("max_new_loss_bps"), Ceiling);
    Decision->SetNumberField(TEXT("approved_loss_bps"), Result.ApprovedIrreversibleLossBps);
    Decision->SetNumberField(TEXT("cumulative_new_loss_bps"), Spent);
    Decision->SetBoolField(TEXT("causally_locked"), Request.bCausallyLockedBeforeLogout);
    Decision->SetBoolField(TEXT("protected_catastrophic_collapse"), Request.bWouldCauseProtectedCatastrophicCollapse);
    Decision->SetBoolField(TEXT("deferred"), Result.bDeferred);
    TSharedPtr<FJsonObject> DecisionState;
    FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Request.DecisionStateJson), DecisionState);
    Decision->SetObjectField(TEXT("decision_state"), DecisionState);
    FOGWorldEvent Event;
    Event.EventId = FOGEntityId::NewId();
    Event.EventType = TEXT("world_director.offline_catchup_governed");
    Event.WorldTick = Request.CatchupWorldTick;
    Event.PrimaryEntity = Request.ScopeEntityId;
    FJsonSerializer::Serialize(Decision, TJsonWriterFactory<>::Create(&Event.PayloadJson));
    Decision->SetObjectField(BudgetKey, Budgets);
    State.LastCatchupWorldTick = Request.CatchupWorldTick;
    State.GovernorStateJson.Reset();
    FJsonSerializer::Serialize(Decision, TJsonWriterFactory<>::Create(&State.GovernorStateJson));

    if (!Store.UpsertOfflineSimulationState(State, OutError) || !Store.AppendWorldEvent(Event, OutError) ||
        !Store.CommitTransaction(OutError)) return Rollback();
    Result.DecisionEventId = Event.EventId;
    OutResult = Result;
    return true;
}
