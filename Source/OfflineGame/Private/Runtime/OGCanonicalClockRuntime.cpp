#include "Runtime/OGCanonicalClockRuntime.h"
#include "Math/OGCheckedTimeProjection.h"
#include "Misc/ScopeExit.h"

#include "Dom/JsonObject.h"
#include "Misc/FileHelper.h"
#include "Containers/UnrealString.h"
#include "Runtime/OGReportService.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "World/OGWorldTimeService.h"
#include "World/OGDispatchService.h"
#include "World/OGGatheringDispatch.h"

namespace
{
    bool ParseObject(const FString& Json, TSharedPtr<FJsonObject>& Out, FString& Error)
    {
        if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json), Out) || !Out.IsValid())
        { Error = TEXT("Canonical clock JSON must be an object."); return false; }
        return true;
    }
    // Persist all int64 values as decimal strings: JSON double loses ticks > 2^53.
    bool ReadInteger(const TSharedPtr<FJsonObject>& Object, const TCHAR* Key, int64& Out, FString& Error)
    {
        FString Value;
        if (!Object->TryGetStringField(Key, Value) || Value.IsEmpty())
        { Error = FString::Printf(TEXT("Clock integer field %s must be a decimal string."), Key); return false; }
        for (int32 Index = 0; Index < Value.Len(); ++Index)
        {
            if (!FChar::IsDigit(Value[Index]))
            { Error = FString::Printf(TEXT("Invalid clock integer field %s."), Key); return false; }
        }
        if (!LexTryParseString(Out, *Value) || Out < 0 || LexToString(Out) != Value)
        { Error = FString::Printf(TEXT("Clock integer field %s is noncanonical or out of range."), Key); return false; }
        return true;
    }
    void Integer(const TSharedPtr<FJsonObject>& Object, const TCHAR* Key, int64 Value)
    { Object->SetStringField(Key, LexToString(Value)); }
    bool ReadPolicy(const TSharedPtr<FJsonObject>& Object, FOGCanonicalClockPolicy& Policy, FString& Error)
    {
        FString Calendar;
        int64 MaxDue = 0;
        if (!Object->TryGetStringField(TEXT("policy_id"), Policy.PolicyId) ||
            !Object->TryGetStringField(TEXT("calendar_id"), Calendar) ||
            !ReadInteger(Object, TEXT("version"), Policy.Version, Error) ||
            !ReadInteger(Object, TEXT("rate_denominator"), Policy.RateDenominator, Error) ||
            !ReadInteger(Object, TEXT("world_rate_numerator"), Policy.WorldRateNumerator, Error) ||
            !ReadInteger(Object, TEXT("ruler_rate_numerator"), Policy.RulerRateNumerator, Error) ||
            !ReadInteger(Object, TEXT("offline_rate_numerator"), Policy.OfflineRateNumerator, Error) ||
            !ReadInteger(Object, TEXT("turn_local_rate_divisor"), Policy.TurnLocalRateDivisor, Error) ||
            !ReadInteger(Object, TEXT("max_due_actions_per_pump"), MaxDue, Error) ||
            !ReadInteger(Object, TEXT("local_ticks_per_day"), Policy.LocalTicksPerDay, Error) ||
            !ReadInteger(Object, TEXT("days_per_month"), Policy.DaysPerMonth, Error) || MaxDue > MAX_int32)
        { if (Error.IsEmpty()) Error = TEXT("Clock authored policy is incomplete."); return false; }
        Policy.CalendarId = FOGContentId(Calendar);
        Policy.MaxDueActionsPerPump = static_cast<int32>(MaxDue);
        return Policy.Validate(Error);
    }
    TSharedPtr<FJsonObject> WritePolicy(const FOGCanonicalClockPolicy& Policy)
    {
        auto Object = MakeShared<FJsonObject>();
        Object->SetStringField(TEXT("policy_id"), Policy.PolicyId);
        Object->SetStringField(TEXT("calendar_id"), Policy.CalendarId.ToString());
        Integer(Object, TEXT("version"), Policy.Version);
        Integer(Object, TEXT("rate_denominator"), Policy.RateDenominator);
        Integer(Object, TEXT("world_rate_numerator"), Policy.WorldRateNumerator);
        Integer(Object, TEXT("ruler_rate_numerator"), Policy.RulerRateNumerator);
        Integer(Object, TEXT("offline_rate_numerator"), Policy.OfflineRateNumerator);
        Integer(Object, TEXT("turn_local_rate_divisor"), Policy.TurnLocalRateDivisor);
        Integer(Object, TEXT("max_due_actions_per_pump"), Policy.MaxDueActionsPerPump);
        Integer(Object, TEXT("local_ticks_per_day"), Policy.LocalTicksPerDay);
        Integer(Object, TEXT("days_per_month"), Policy.DaysPerMonth);
        return Object;
    }
    FString Serialize(const TSharedPtr<FJsonObject>& Object)
    {
        FString Result;
        FJsonSerializer::Serialize(Object.ToSharedRef(), TJsonWriterFactory<>::Create(&Result));
        return Result;
    }
    bool ReadId(const TSharedPtr<FJsonObject>& Object, const TCHAR* Key, FOGEntityId& Id, FString& Error)
    {
        FString Value;
        if (!Object->TryGetStringField(Key, Value) || !FGuid::Parse(Value, Id.Value) || !Id.IsValid())
        { Error = FString::Printf(TEXT("Invalid clock registry ID %s."), Key); return false; }
        return true;
    }
    bool CollectConsequenceScopes(const TSharedPtr<FJsonObject>& Provenance,TSet<FOGEntityId>& Scopes,FString& Error)
    {
        const TArray<TSharedPtr<FJsonValue>>* Rows=nullptr;
        if (!Provenance->TryGetArrayField(TEXT("consequence_scopes"),Rows)) return true;
        for (const auto& Row:*Rows)
        {
            FOGEntityId Scope;
            if (!Row || Row->Type!=EJson::Object || !ReadId(Row->AsObject(),TEXT("scope_id"),Scope,Error))
            { if (Error.IsEmpty()) Error=TEXT("A strategic consequence needs its actual sovereign scope."); return false; }
            Scopes.Add(Scope);
        }
        return true;
    }
    bool ValidateDueResolverBinding(IOGWorldStore& Store, const FOGWorldDirectorScheduleRecord& Schedule,
        FName Key, const FOGEntityId& ScopeId, FString& Error)
    {
        TSharedPtr<FJsonObject> Provenance;
        if (!ParseObject(Schedule.DecisionProvenanceJson, Provenance, Error)) return false;
        FString RecordedResolver;
        if (Provenance->HasField(TEXT("resolver_key")) &&
            (!Provenance->TryGetStringField(TEXT("resolver_key"), RecordedResolver) || FName(*RecordedResolver)!=Key))
        { Error=TEXT("Due action resolver disagrees with its authored Director binding."); return false; }
        FOGEntityId RecordedOwner;
        if (Provenance->HasField(TEXT("owner_id")) &&
            (!ReadId(Provenance,TEXT("owner_id"),RecordedOwner,Error) || RecordedOwner!=ScopeId))
        { Error=TEXT("Due action scope disagrees with its authored Director owner."); return false; }
        return FOGDispatchService::VerifyAuthoredClockOwnership(Store, Schedule, Key, ScopeId, Error);
    }

    bool SameDueSchedule(const FOGWorldDirectorScheduleRecord& A, const FOGWorldDirectorScheduleRecord& B)
    {
        return A.ScheduleId==B.ScheduleId && A.ContentId==B.ContentId && A.TemplateId==B.TemplateId &&
            A.Status==B.Status && A.bHasScheduledStartWorldTick==B.bHasScheduledStartWorldTick &&
            A.ScheduledStartWorldTick==B.ScheduledStartWorldTick &&
            A.bHasEligibleSinceWorldTick==B.bHasEligibleSinceWorldTick &&
            A.EligibleSinceWorldTick==B.EligibleSinceWorldTick &&
            A.bHasLatestStartWorldTick==B.bHasLatestStartWorldTick &&
            A.LatestStartWorldTick==B.LatestStartWorldTick &&
            A.ResolutionSeed==B.ResolutionSeed && A.DecisionProvenanceJson==B.DecisionProvenanceJson;
    }

}

bool FOGCanonicalClockPolicy::LoadJsonFile(const FString& Path, FOGCanonicalClockPolicy& OutPolicy, FString& OutError)
{
    OutError.Reset();
    FString Json;
    TSharedPtr<FJsonObject> Object;
    if (!FFileHelper::LoadFileToString(Json, *Path))
    { OutError = FString::Printf(TEXT("Cannot load authored clock policy %s."), *Path); return false; }
    return ParseObject(Json, Object, OutError) && ReadPolicy(Object, OutPolicy, OutError);
}

bool FOGCanonicalClockPolicy::Validate(FString& OutError) const
{
    if (PolicyId.IsEmpty() || Version <= 0 || RateDenominator <= 0 || WorldRateNumerator <= 0 ||
        RulerRateNumerator <= 0 || RulerRateNumerator >= WorldRateNumerator || OfflineRateNumerator <= 0 ||
        TurnLocalRateDivisor <= 1 || MaxDueActionsPerPump <= 0 || !CalendarId.IsValid() ||
        LocalTicksPerDay <= 0 || DaysPerMonth <= 0 || DaysPerMonth > MAX_int64 / LocalTicksPerDay)
    { OutError = TEXT("Authored clock rates/calendar/budget are invalid."); return false; }
    return true;
}

FOGCalendarElapsedResolver FOGCanonicalClockPolicy::MakeCalendarElapsedResolver() const
{
    return FOGWorldTimeService::MakeFixedDayCalendarResolver(CalendarId, LocalTicksPerDay, DaysPerMonth);
}

FOGEntityId FOGCanonicalClockRuntime::ClockEntityId()
{ return FOGEntityId(FGuid(0xC10C0400, 0xF0014000, 0x8A100000, 0x00000001)); }

bool FOGCanonicalClockRuntime::LoadOrCreate(const FOGCanonicalClockPolicy& InPolicy, int64 NowUtcMilliseconds, FString& OutError)
{
    OutError.Reset();
    if (bDrainingDueActions || Store.IsWriteTransactionActive())
    { OutError = TEXT("Clock load requires an independent transaction boundary."); return false; }
    bLoaded = false;
    if (!Store.IsOpen() || NowUtcMilliseconds < 0 || !InPolicy.Validate(OutError)) return false;
    bool bFound = false;
    FName Kind;
    FString Json;
    int64 Created = 0;
    if (!Store.TryReadEntity(ClockEntityId(), bFound, Kind, Json, Created, OutError)) return false;
    Policy = InPolicy;
    DueActions.Reset();
    LastCatchupIntervalSequence = 0;
    bHasOpenCatchupInterval = false;
    State = FOGCanonicalClockState();
    State.RateDenominator = Policy.RateDenominator;
    if (bFound)
    {
        TSharedPtr<FJsonObject> Object;
        int64 Version = 0;
        const TSharedPtr<FJsonObject>* StoredPolicy = nullptr;
        if (Kind != FName(TEXT("runtime.canonical_clock")) || !ParseObject(Json, Object, OutError) ||
            !ReadInteger(Object, TEXT("record_version"), Version, OutError) || Version != 1 ||
            !Object->TryGetObjectField(TEXT("policy"), StoredPolicy) || !ReadPolicy(*StoredPolicy, Policy, OutError) ||
            !ReadInteger(Object, TEXT("world_tick"), State.CurrentWorldTick, OutError) ||
            !ReadInteger(Object, TEXT("fractional_numerator"), State.FractionalNumerator, OutError) ||
            !ReadInteger(Object, TEXT("last_utc_milliseconds"), LastUtcMilliseconds, OutError))
        { if (OutError.IsEmpty()) OutError = TEXT("Persisted canonical clock record is invalid."); return false; }
        if (Object->HasField(TEXT("last_catchup_interval")) || Object->HasField(TEXT("catchup_interval_open")))
        {
            if (!ReadInteger(Object, TEXT("last_catchup_interval"), LastCatchupIntervalSequence, OutError) ||
                !Object->TryGetBoolField(TEXT("catchup_interval_open"), bHasOpenCatchupInterval) ||
                (bHasOpenCatchupInterval && LastCatchupIntervalSequence == 0))
            { if (OutError.IsEmpty()) OutError = TEXT("Invalid canonical catch-up interval state."); return false; }
        }
        // Imported worlds retain their exact authored rates/residue until an explicit migration.
        State.RateDenominator = Policy.RateDenominator;
        if (State.FractionalNumerator >= State.RateDenominator)
        { OutError = TEXT("Persisted canonical clock residue is invalid."); return false; }
        const TArray<TSharedPtr<FJsonValue>>* Actions = nullptr;
        if (!Object->TryGetArrayField(TEXT("due_actions"), Actions))
        { OutError = TEXT("Persisted clock due registry is missing."); return false; }
        TSet<FOGEntityId> Seen;
        for (const auto& Value : *Actions)
        {
            const TSharedPtr<FJsonObject>* Entry = nullptr;
            FDueAction Action;
            FString Key;
            int64 Loss = 0, MaxLoss = 0;
            bool bOfflinePending = false;
            if (!Value->TryGetObject(Entry) || !ReadId(*Entry, TEXT("schedule_id"), Action.ScheduleId, OutError) ||
                !ReadId(*Entry, TEXT("scope_id"), Action.ScopeId, OutError) ||
                !(*Entry)->TryGetStringField(TEXT("resolver_key"), Key) || Key.IsEmpty() ||
                !ReadInteger(*Entry, TEXT("requested_loss_bps"), Loss, OutError) ||
                !ReadInteger(*Entry, TEXT("maximum_loss_bps"), MaxLoss, OutError) || Loss > 10000 || MaxLoss > 10000 ||
                !(*Entry)->TryGetBoolField(TEXT("causally_locked"), Action.bCausallyLocked) ||
                !(*Entry)->TryGetBoolField(TEXT("protected_collapse"), Action.bProtectedCollapse) ||
                !(*Entry)->TryGetBoolField(TEXT("offline_pending"), bOfflinePending) || Seen.Contains(Action.ScheduleId))
            { if (OutError.IsEmpty()) OutError = TEXT("Invalid canonical due registry entry."); return false; }
            if ((*Entry)->HasField(TEXT("deferred_until_active")) &&
                !(*Entry)->TryGetBoolField(TEXT("deferred_until_active"), Action.bDeferredUntilActive))
            { OutError = TEXT("Invalid deferred due action state."); return false; }
            if ((*Entry)->HasField(TEXT("offline_catchup_interval")))
            {
                int64 Interval = 0;
                if (!bOfflinePending || Action.bDeferredUntilActive ||
                    !ReadInteger(*Entry, TEXT("offline_catchup_interval"), Interval, OutError) ||
                    Interval > LastCatchupIntervalSequence)
                { if (OutError.IsEmpty()) OutError = TEXT("Invalid due action catch-up interval."); return false; }
                Action.OfflineCatchupInterval = Interval;
            }
            else if (bOfflinePending)
            {
                if (Action.bDeferredUntilActive)
                { OutError = TEXT("A deferred action cannot still be pending in an offline interval."); return false; }
                // Earlier versions stored only the latest per-action decision. They cannot prove an unused balance.
                Action.OfflineCatchupInterval = 0;
            }
            Seen.Add(Action.ScheduleId);
            Action.ResolverKey = FName(*Key);
            Action.RequestedLossBps = static_cast<int32>(Loss);
            Action.MaximumLossBps = static_cast<int32>(MaxLoss);
            DueActions.Add(Action);
        }
    }
    else
    {
        LastUtcMilliseconds = NowUtcMilliseconds;
        if (!Save(State, LastUtcMilliseconds, OutError)) return false;
    }
    bLoaded = true;
    bHasOnlineAnchor = false;
    bActiveSessionHasAdvanced = false;
    return true;
}

bool FOGCanonicalClockRuntime::PersistClockRecord(const FOGCanonicalClockState& Candidate, int64 UtcAnchor,
    const TArray<FDueAction>& Actions, FString& OutError)
{
    auto Object = MakeShared<FJsonObject>();
    Integer(Object, TEXT("record_version"), 1);
    Integer(Object, TEXT("world_tick"), Candidate.CurrentWorldTick);
    Integer(Object, TEXT("fractional_numerator"), Candidate.FractionalNumerator);
    Integer(Object, TEXT("last_utc_milliseconds"), UtcAnchor);
    Integer(Object, TEXT("last_catchup_interval"), LastCatchupIntervalSequence);
    Object->SetBoolField(TEXT("catchup_interval_open"), bHasOpenCatchupInterval);
    Object->SetObjectField(TEXT("policy"), WritePolicy(Policy));
    TArray<TSharedPtr<FJsonValue>> Entries;
    for (const FDueAction& Action : Actions)
    {
        auto Entry = MakeShared<FJsonObject>();
        Entry->SetStringField(TEXT("schedule_id"), Action.ScheduleId.ToString());
        Entry->SetStringField(TEXT("scope_id"), Action.ScopeId.ToString());
        Entry->SetStringField(TEXT("resolver_key"), Action.ResolverKey.ToString());
        Integer(Entry, TEXT("requested_loss_bps"), Action.RequestedLossBps);
        Integer(Entry, TEXT("maximum_loss_bps"), Action.MaximumLossBps);
        Entry->SetBoolField(TEXT("causally_locked"), Action.bCausallyLocked);
        Entry->SetBoolField(TEXT("protected_collapse"), Action.bProtectedCollapse);
        Entry->SetBoolField(TEXT("offline_pending"), Action.OfflineCatchupInterval.IsSet());
        if (Action.OfflineCatchupInterval.IsSet())
            Integer(Entry, TEXT("offline_catchup_interval"), Action.OfflineCatchupInterval.GetValue());
        Entry->SetBoolField(TEXT("deferred_until_active"), Action.bDeferredUntilActive);
        Entries.Add(MakeShared<FJsonValueObject>(Entry));
    }
    Object->SetArrayField(TEXT("due_actions"), Entries);
    return Store.UpsertEntity(ClockEntityId(), FName(TEXT("runtime.canonical_clock")), 0, Serialize(Object), OutError);
}

bool FOGCanonicalClockRuntime::Save(const FOGCanonicalClockState& Candidate, int64 UtcAnchor, FString& OutError)
{
    if (!Store.BeginTransaction(OutError)) return false;
    if (!PersistClockRecord(Candidate, UtcAnchor, DueActions, OutError) ||
        !Store.CommitTransaction(OutError))
    { FString Rollback; Store.RollbackTransaction(Rollback); return false; }
    State = Candidate;
    LastUtcMilliseconds = UtcAnchor;
    ++CommitRevision;
    return true;
}

void FOGCanonicalClockRuntime::ResetOnlineAnchor(double NowMonotonicSeconds)
{
    bActiveSessionHasAdvanced = false;
    LastMonotonicSeconds = NowMonotonicSeconds;
    bHasOnlineAnchor = FMath::IsFinite(NowMonotonicSeconds) && NowMonotonicSeconds >= 0;
    OnlineFractionalMilliseconds = 0;
}

bool FOGCanonicalClockRuntime::AdvanceSource(int64 Milliseconds, int64 Numerator, int64 UtcAnchor, bool bOffline, FString& OutError)
{
    if (!bLoaded) { OutError = TEXT("Canonical clock is unavailable."); return false; }
    FOGCanonicalClockState Candidate;
    if (!FOGCanonicalClockAccumulator::Advance(State, Milliseconds, Numerator, Candidate, OutError)) return false;
    const int64 NewUtcAnchor = FMath::Max(UtcAnchor, LastUtcMilliseconds);
    const bool bAdvancedActiveWorldTick = !bOffline && Candidate.CurrentWorldTick > State.CurrentWorldTick;
    const TArray<FDueAction> PreviousActions = DueActions;
    const int64 PreviousInterval = LastCatchupIntervalSequence;
    const bool bPreviousOpen = bHasOpenCatchupInterval;
    auto Restore = [&]()
    {
        DueActions = PreviousActions;
        LastCatchupIntervalSequence = PreviousInterval;
        bHasOpenCatchupInterval = bPreviousOpen;
        return false;
    };
    if (bOffline)
    {
        if (!bHasOpenCatchupInterval)
        {
            if (LastCatchupIntervalSequence == MAX_int64)
            { OutError = TEXT("Canonical catch-up interval history is exhausted."); return false; }
            ++LastCatchupIntervalSequence;
            bHasOpenCatchupInterval = true;
        }
        for (auto& Action : DueActions)
        {
            if (Action.OfflineCatchupInterval.IsSet() || Action.bDeferredUntilActive) continue;
            bool bFound = false;
            FOGWorldDirectorScheduleRecord Schedule;
            if (!Store.TryReadWorldDirectorSchedule(Action.ScheduleId, bFound, Schedule, OutError))
                return Restore();
            if (bFound && Schedule.bHasScheduledStartWorldTick && Schedule.ScheduledStartWorldTick <= Candidate.CurrentWorldTick &&
                (Schedule.Status == FName(TEXT("scheduled")) || Schedule.Status == FName(TEXT("active"))))
                Action.OfflineCatchupInterval = LastCatchupIntervalSequence;
        }
    }
    else if (bAdvancedActiveWorldTick) bHasOpenCatchupInterval = false;
    if (!Save(Candidate, NewUtcAnchor, OutError))
        return Restore();
    // Elapsed time is committed once; each due resolution has its own atomic transaction.
    // The pump cap and a changed queue can require another pass in this same
    // active session. Do not require another World tick for that continuation.
    if (bAdvancedActiveWorldTick) bActiveSessionHasAdvanced = true;
    return DrainDueActions(!bOffline && !bPaused && bActiveSessionHasAdvanced, OutError);
}

bool FOGCanonicalClockRuntime::PumpOnline(double NowMonotonicSeconds, int64 NowUtcMilliseconds, FString& OutError)
{
    OutError.Reset();
    if (bDrainingDueActions || Store.IsWriteTransactionActive())
    { OutError = TEXT("Clock pump requires an independent transaction boundary."); return false; }
    if (!bLoaded || !FMath::IsFinite(NowMonotonicSeconds) || NowMonotonicSeconds < 0 || NowUtcMilliseconds < 0)
    { OutError = TEXT("Invalid canonical clock online sample."); return false; }
    if (!bHasOnlineAnchor) { ResetOnlineAnchor(NowMonotonicSeconds); return DrainDueActions(false, OutError); }
    if (NowMonotonicSeconds < LastMonotonicSeconds)
    { OutError = TEXT("Monotonic source moved backward."); return false; }
    const double Milliseconds = (NowMonotonicSeconds - LastMonotonicSeconds) * 1000.0 + OnlineFractionalMilliseconds;
    if (!FMath::IsFinite(Milliseconds) || Milliseconds >= static_cast<double>(MAX_int64))
    { OutError = TEXT("Online elapsed input exceeds integer range."); return false; }
    const int64 WholeMilliseconds = static_cast<int64>(Milliseconds);
    if (WholeMilliseconds == 0) return !bPaused && bActiveSessionHasAdvanced
        ? DrainDueActions(true, OutError) : true;
    const int64 Numerator = bPaused ? 0 : (Mode == EOGCanonicalClockMode::Ruler ? Policy.RulerRateNumerator : Policy.WorldRateNumerator);
    const uint64 BeforeCommit = CommitRevision;
    const bool bResult = AdvanceSource(WholeMilliseconds, Numerator, NowUtcMilliseconds, false, OutError);
    // A resolver can fail after clock commit: elapsed must still be consumed once.
    if (bResult || CommitRevision != BeforeCommit)
    { LastMonotonicSeconds = NowMonotonicSeconds; OnlineFractionalMilliseconds = Milliseconds - WholeMilliseconds; }
    return bResult;
}

bool FOGCanonicalClockRuntime::CatchupOffline(int64 NowUtcMilliseconds, FString& OutError)
{
    OutError.Reset();
    if (bDrainingDueActions || Store.IsWriteTransactionActive())
    { OutError = TEXT("Clock catch-up requires an independent transaction boundary."); return false; }
    if (!bLoaded || NowUtcMilliseconds < 0) { OutError = TEXT("Invalid offline clock sample."); return false; }
    // Backward device time never rewinds canonical history or manufactures elapsed.
    const int64 Elapsed = NowUtcMilliseconds > LastUtcMilliseconds ? NowUtcMilliseconds - LastUtcMilliseconds : 0;
    bHasOnlineAnchor = false;
    bActiveSessionHasAdvanced = false;
    return AdvanceSource(Elapsed, bPaused ? 0 : Policy.OfflineRateNumerator, NowUtcMilliseconds, true, OutError);
}

bool FOGCanonicalClockRuntime::RecordBoundary(int64 NowUtcMilliseconds, FString& OutError)
{
    if (bDrainingDueActions || Store.IsWriteTransactionActive())
    { OutError = TEXT("Clock boundary requires an independent transaction boundary."); return false; }
    if (!bLoaded || NowUtcMilliseconds < 0) { OutError = TEXT("Cannot record unavailable canonical boundary."); return false; }
    // The clock UTC anchor and every registered scope boundary describe the
    // same active-session observation. Publish them as one durable transition.
    const int64 Anchor=FMath::Max(NowUtcMilliseconds,LastUtcMilliseconds);
    const bool bPreviousOpen=bHasOpenCatchupInterval;
    if (!Store.BeginTransaction(OutError)) return false;
    auto Rollback=[&]()
    {
        FString Failure;
        if (!Store.RollbackTransaction(Failure)) OutError+=TEXT("; rollback failed: ")+Failure;
        bHasOpenCatchupInterval=bPreviousOpen;
        return false;
    };
    TSet<FOGEntityId> Scopes;
    for (const auto& Action : DueActions)
    {
        Scopes.Add(Action.ScopeId);
        bool Found=false; FOGWorldDirectorScheduleRecord Schedule; TSharedPtr<FJsonObject> Provenance;
        if (!Store.TryReadWorldDirectorSchedule(Action.ScheduleId,Found,Schedule,OutError) || !Found ||
            !ParseObject(Schedule.DecisionProvenanceJson,Provenance,OutError) ||
            !CollectConsequenceScopes(Provenance,Scopes,OutError)) return Rollback();
    }
    for (const auto& Scope : Scopes)
        if (!Director.RecordActiveSessionBoundary(Scope, State.CurrentWorldTick, OutError)) return Rollback();
    bHasOpenCatchupInterval=false;
    if (!PersistClockRecord(State,Anchor,DueActions,OutError) ||
        !Store.CommitTransaction(OutError)) return Rollback();
    LastUtcMilliseconds=Anchor;
    ++CommitRevision;
    return true;
}

void FOGCanonicalClockRuntime::RegisterResolver(FName Key, FOGCanonicalDueActionResolver Resolver)
{ if (!Key.IsNone() && Resolver) Resolvers.Add(Key, MoveTemp(Resolver)); }

bool FOGCanonicalClockRuntime::StageDueAction(TArray<FDueAction>& Candidate,const FOGEntityId& ScheduleId,FName Key,
    const FOGEntityId& ScopeId,int32 Loss,int32 MaxLoss,bool bLocked,bool bProtected,FString& OutError)
{
    if (!Store.IsWriteTransactionActive() || !bLoaded || !ScheduleId.IsValid() || Key.IsNone() ||
        !ScopeId.IsValid() || Loss<0 || Loss>10000 || MaxLoss<0 || MaxLoss>10000)
    { OutError=TEXT("Invalid canonical due action registration or transaction."); return false; }
    bool bFound=false;
    FOGWorldDirectorScheduleRecord Schedule;
    if (!Store.TryReadWorldDirectorSchedule(ScheduleId,bFound,Schedule,OutError)) return false;
    if (!bFound || !Schedule.bHasScheduledStartWorldTick)
    { OutError=TEXT("Due action requires an existing Director schedule."); return false; }
    if (Schedule.Status==FName(TEXT("completed")))
    {
        if (!ValidateDueResolverBinding(Store,Schedule,Key,ScopeId,OutError)) return false;
        FOGWorldEvent Completion;
        return Director.ReadCanonicalCompletion(Schedule, State.CurrentWorldTick, Completion, OutError);
    }
    if ((Schedule.Status!=TEXT("scheduled") && Schedule.Status!=TEXT("active")) ||
        !ValidateDueResolverBinding(Store,Schedule,Key,ScopeId,OutError))
    { if (OutError.IsEmpty()) OutError=TEXT("Due action requires pending Director content."); return false; }
    for (const auto& Existing:Candidate)
        if (Existing.ScheduleId==ScheduleId)
        {
            if (Existing.ResolverKey==Key && Existing.ScopeId==ScopeId && Existing.RequestedLossBps==Loss &&
                Existing.MaximumLossBps==MaxLoss && Existing.bCausallyLocked==bLocked && Existing.bProtectedCollapse==bProtected) return true;
            OutError=TEXT("Due action registration conflicts with persisted contract."); return false;
        }
    TSet<FOGEntityId> Scopes{ScopeId}; TSharedPtr<FJsonObject> Provenance;
    if (!ParseObject(Schedule.DecisionProvenanceJson,Provenance,OutError) ||
        !CollectConsequenceScopes(Provenance,Scopes,OutError)) return false;
    for (const auto& Scope:Scopes)
    {
        bool bBoundary=false; FOGOfflineSimulationStateRecord Boundary;
        if (!Store.TryReadOfflineSimulationState(Scope,bBoundary,Boundary,OutError)) return false;
        const int64 Origin=(bHasOpenCatchupInterval || (bResolvingGameplayAction && GameplayCatchupInterval.IsSet())) &&
            Schedule.bHasEligibleSinceWorldTick?FMath::Min(State.CurrentWorldTick,Schedule.EligibleSinceWorldTick):State.CurrentWorldTick;
        if (!bBoundary && !Director.RecordActiveSessionBoundary(Scope,Origin,OutError)) return false;
    }
    FDueAction Action;
    Action.ScheduleId=ScheduleId; Action.ResolverKey=Key; Action.ScopeId=ScopeId;
    Action.RequestedLossBps=Loss; Action.MaximumLossBps=MaxLoss;
    Action.bCausallyLocked=bLocked; Action.bProtectedCollapse=bProtected;
    if (!bActiveGameplayTransaction && Schedule.ScheduledStartWorldTick<=State.CurrentWorldTick)
    {
        if (bResolvingGameplayAction && GameplayCatchupInterval.IsSet()) Action.OfflineCatchupInterval=GameplayCatchupInterval;
        else if (bHasOpenCatchupInterval) Action.OfflineCatchupInterval=LastCatchupIntervalSequence;
    }
    Candidate.Add(Action);
    return true;
}

bool FOGCanonicalClockRuntime::RegisterDueAction(const FOGEntityId& ScheduleId,FName Key,
    const FOGEntityId& ScopeId,int32 Loss,int32 MaxLoss,bool bLocked,bool bProtected,FString& OutError)
{
    OutError.Reset();
    if (bDrainingDueActions || Store.IsWriteTransactionActive())
    { OutError=TEXT("Standalone due registration requires its own root transaction."); return false; }
    if (!Store.BeginTransaction(OutError)) return false;
    auto Candidate=DueActions;
    if (!StageDueAction(Candidate,ScheduleId,Key,ScopeId,Loss,MaxLoss,bLocked,bProtected,OutError) ||
        (Candidate.Num()!=DueActions.Num() && !PersistClockRecord(State,LastUtcMilliseconds,Candidate,OutError)) ||
        !Store.CommitTransaction(OutError))
    {
        FString Failure;
        if (!Store.RollbackTransaction(Failure)) OutError+=TEXT("; rollback failed: ")+Failure;
        return false;
    }
    if (Candidate.Num()!=DueActions.Num()) { DueActions=MoveTemp(Candidate); ++CommitRevision; }
    return true;
}

bool FOGCanonicalClockRuntime::CommitTransactionWithDueActions(const TArray<FOGEntityId>& ScheduleIds,
    FName Key,const FOGEntityId& ScopeId,FString& OutError)
{
    OutError.Reset();
    FOGCanonicalReadStamp Stamp;
    if (bDrainingDueActions || !Store.IsWriteTransactionActive() ||
        !Store.TryGetActiveTransactionReadStamp(Stamp) || Stamp.TransactionDepth!=1)
    { OutError=TEXT("Due registration needs the originating root World transaction outside a due resolution."); return false; }

    // Isolate staged boundary/registry writes from the caller's root. A
    // failed batch leaves neither partially published entries nor memory
    // changes; the caller can roll back its own gameplay consequences.
    if (!Store.BeginTransaction(OutError)) return false;
    auto Candidate=DueActions;
    auto RollbackStage=[&]()
    {
        FString Failure;
        if (!Store.RollbackTransaction(Failure)) OutError+=TEXT("; due staging rollback failed: ")+Failure;
        return false;
    };
    for (const FOGEntityId& Id:ScheduleIds)
        if (!StageDueAction(Candidate,Id,Key,ScopeId,0,0,false,false,OutError)) return RollbackStage();
    if (Candidate.Num()!=DueActions.Num() && !PersistClockRecord(State,LastUtcMilliseconds,Candidate,OutError))
        return RollbackStage();
    if (!Store.CommitTransaction(OutError)) return RollbackStage();
    if (!Store.CommitTransaction(OutError)) return false; // caller retains root rollback responsibility
    if (Candidate.Num()!=DueActions.Num()) { DueActions=MoveTemp(Candidate); ++CommitRevision; }
    return true;
}

bool FOGCanonicalClockRuntime::CommitTransactionWithDueActions(
    const TArray<FOGCanonicalDueActionRegistration>& Actions,FString& Error)
{
    FOGCanonicalReadStamp Stamp;
    if (bDrainingDueActions || !Store.TryGetActiveTransactionReadStamp(Stamp) || Stamp.TransactionDepth!=1)
    { Error=TEXT("Strategic schedule publication requires the originating root World transaction."); return false; }
    auto Candidate=bActiveGameplayTransaction?PendingGameplayDueActions:DueActions;
    for (const auto& A:Actions)
        if (!StageDueAction(Candidate,A.ScheduleId,A.ResolverKey,A.ScopeId,A.RequestedLossBps,
                A.MaximumLossBps,A.bCausallyLocked,A.bProtectedCollapse,Error)) return false;
    if (!PersistClockRecord(State,LastUtcMilliseconds,Candidate,Error) || !Store.CommitTransaction(Error)) return false;
    DueActions=MoveTemp(Candidate); ++CommitRevision; return true;
}

bool FOGCanonicalClockRuntime::StageGameplayDueAction(const FOGCanonicalDueActionRegistration& A,FString& Error)
{
    if ((!bDrainingDueActions && !bActiveGameplayTransaction) || !bResolvingGameplayAction || !Store.IsWriteTransactionActive())
    { Error=TEXT("A successor deadline must belong to the active canonical gameplay transaction."); return false; }
    return StageDueAction(PendingGameplayDueActions,A.ScheduleId,A.ResolverKey,A.ScopeId,
        A.RequestedLossBps,A.MaximumLossBps,A.bCausallyLocked,A.bProtectedCollapse,Error);
}

bool FOGCanonicalClockRuntime::CommitNestedTransactionWithDueActions(const TArray<FOGEntityId>& Ids,
    FName Key,const FOGEntityId& Scope,FString& Error)
{
    FOGCanonicalReadStamp Stamp;
    if ((!bDrainingDueActions && !bActiveGameplayTransaction) || !bResolvingGameplayAction ||
        !Store.TryGetActiveTransactionReadStamp(Stamp) || Stamp.TransactionDepth<2)
    { Error=TEXT("A nested strategic issuer must own a savepoint below the clock transaction."); return false; }
    auto Candidate=PendingGameplayDueActions;
    for (const auto& Id:Ids)
        if (!StageDueAction(Candidate,Id,Key,Scope,0,0,false,false,Error)) return false;
    if (!Store.CommitTransaction(Error)) return false;
    PendingGameplayDueActions=MoveTemp(Candidate); return true;
}

bool FOGCanonicalClockRuntime::CommitNestedTransactionWithDueActions(
    const TArray<FOGCanonicalDueActionRegistration>& Actions,FString& Error)
{
    FOGCanonicalReadStamp Stamp;
    if ((!bDrainingDueActions && !bActiveGameplayTransaction) || !bResolvingGameplayAction ||
        !Store.TryGetActiveTransactionReadStamp(Stamp) || Stamp.TransactionDepth<2)
    { Error=TEXT("Nested strategic deadlines require their gameplay issuer savepoint."); return false; }
    auto Candidate=PendingGameplayDueActions;
    for (const auto& A:Actions)
        if (!StageDueAction(Candidate,A.ScheduleId,A.ResolverKey,A.ScopeId,A.RequestedLossBps,
                A.MaximumLossBps,A.bCausallyLocked,A.bProtectedCollapse,Error)) return false;
    if (!Store.CommitTransaction(Error)) return false;
    PendingGameplayDueActions=MoveTemp(Candidate); return true;
}

bool FOGCanonicalClockRuntime::DrainDueActions(bool bCanResolveDeferred, FString& OutError)
{
    if (bDrainingDueActions || Store.IsWriteTransactionActive())
    { OutError = TEXT("Due resolution requires an independent root transaction."); return false; }
    TGuardValue<bool> Draining(bDrainingDueActions, true);
    struct FReady { FDueAction Action; FOGDirectorQueueKey Key; FOGWorldDirectorScheduleRecord Schedule; };
    int32 Processed=0;
    bool IdleRefreshed=false;
    while (Processed<Policy.MaxDueActionsPerPump)
    {
    TArray<FReady> Ready;
    TSet<FOGEntityId> Completed;
    FOGCanonicalReadStamp BeforeKeys;
    TArray<FOGEntityId> Order;
    if (!DueActions.IsEmpty() && Store.TryGetCanonicalReadStamp(BeforeKeys))
    {
        Order.Reserve(DueActions.Num());
        for (const auto& Action : DueActions) Order.Add(Action.ScheduleId);
    }
    auto ReadFull=[&](const FDueAction& Action,FOGWorldDirectorScheduleRecord& Schedule)
    {
        bool bFound=false;
        if (!Store.TryReadWorldDirectorSchedule(Action.ScheduleId,bFound,Schedule,OutError)) return false;
        if (!bFound) { OutError = TEXT("Persisted due action references a missing Director schedule."); return false; }
        return true;
    };
    bool bChanged=false;
    auto Observe=[&](const FDueAction& Action,const FOGDirectorQueueKey& Key,FOGWorldDirectorScheduleRecord* Original)
    {
        if (Key.Status == FName(TEXT("completed")))
        {
            FOGWorldDirectorScheduleRecord Rejoined;
            if (!Original && !ReadFull(Action,Rejoined)) return false;
            const auto& Schedule=Original?*Original:Rejoined;
            if (!Key.Matches(Schedule)) { bChanged=true; return true; }
            FOGWorldEvent Completion;
            if (!ValidateDueResolverBinding(Store,Schedule, Action.ResolverKey, Action.ScopeId, OutError) ||
                !Director.ReadCanonicalCompletion(Schedule, State.CurrentWorldTick, Completion, OutError)) return false;
            Completed.Add(Action.ScheduleId);
        }
        if ((!Action.bDeferredUntilActive || bCanResolveDeferred) &&
            (Key.Status == FName(TEXT("scheduled")) || Key.Status == FName(TEXT("active"))) &&
            Key.bHasStart && Key.Start <= State.CurrentWorldTick)
        {
            // Only the earliest tick can supply this turn. Consequences can
            // move any later work, so it must be observed again next turn.
            if (!Ready.IsEmpty() && Key.Start>Ready[0].Key.Start) return true;
            if (!Ready.IsEmpty() && Key.Start<Ready[0].Key.Start) Ready.Reset();
            FReady Entry; Entry.Action=Action; Ready.Add(Entry);
            Ready.Last().Key=Key;
            if (Original) Ready.Last().Schedule=MoveTemp(*Original);
        }
        return true;
    };
    bool bProjected=false;
    int32 Seen=0;
    if (!Order.IsEmpty() && !Store.VisitDirectorQueueKeys(Order,[&](int32 Index,const FOGDirectorQueueKey& Key)
    {
        if (Index!=Seen || !Order.IsValidIndex(Index) || Key.ScheduleId!=Order[Index])
        { OutError=TEXT("Director schedule key escaped its registered order."); return false; }
        ++Seen;
        return Observe(DueActions[Index],Key,nullptr);
    },bProjected,OutError)) return false;
    if (Seen!=(bProjected?Order.Num():0))
    { OutError=TEXT("Director schedule key read did not cover the registered order."); return false; }
    if (!bProjected)
    {
        // A store without a stable projection retains the original full
        // schedule snapshot, including its exact pre-transaction provenance.
        for (const auto& Action : DueActions)
        {
            FOGWorldDirectorScheduleRecord Schedule;
            if (!ReadFull(Action,Schedule) || !Observe(Action,FOGDirectorQueueKey::From(Schedule),&Schedule)) return false;
        }
    }
    // Equal authored keys retain the persisted due registry's registration
    // order, including across restart. Random schedule IDs are identity only.
    Ready.StableSort([](const FReady& A, const FReady& B)
    {
        if (A.Key.Start!=B.Key.Start) return A.Key.Start<B.Key.Start;
        if (A.Key.ContentId!=B.Key.ContentId) return A.Key.ContentId.Value<B.Key.ContentId.Value;
        return A.Key.Seed<B.Key.Seed;
    });
    if (bProjected)
    {
        if (!Ready.IsEmpty())
        {
            auto& Winner=Ready[0];
            if (!ReadFull(Winner.Action,Winner.Schedule)) return false;
            if (!Winner.Key.Matches(Winner.Schedule)) bChanged=true;
        }
        // Never retire registrations or charge a selection across a change
        // between the order scan and its full pre-transaction proofs.
        FOGCanonicalReadStamp AfterKeys;
        if (!Store.TryGetCanonicalReadStamp(AfterKeys))
        { OutError=TEXT("Director schedule selection lost its canonical read stamp."); return false; }
        if (bChanged || AfterKeys!=BeforeKeys) return true;
    }
    if (!Completed.IsEmpty())
    {
        auto Previous = DueActions;
        DueActions.RemoveAll([&Completed](const FDueAction& Action) { return Completed.Contains(Action.ScheduleId); });
        if (!Save(State, LastUtcMilliseconds, OutError)) { DueActions = MoveTemp(Previous); return false; }
    }
    if (Ready.IsEmpty())
    {
        if (IdleRefreshed || !OnStrategicBoundary) break;
        IdleRefreshed=true;
        if (!Store.BeginTransaction(OutError)) return false;
        PendingGameplayDueActions=DueActions;
        TGuardValue<bool> Resolving(bResolvingGameplayAction,true);
        TGuardValue<int64> Observation(GameplayObservationTick,State.CurrentWorldTick);
        TGuardValue<TOptional<int64>> Catchup(GameplayCatchupInterval,bHasOpenCatchupInterval?TOptional<int64>(LastCatchupIntervalSequence):TOptional<int64>());
        if (!OnStrategicBoundary(GameplayObservationTick,bHasOpenCatchupInterval,OutError) ||
            !PersistClockRecord(State,LastUtcMilliseconds,PendingGameplayDueActions,OutError) ||
            !Store.CommitTransaction(OutError))
        {
            FString Failure;
            while (Store.IsWriteTransactionActive()) if (!Store.RollbackTransaction(Failure)) break;
            PendingGameplayDueActions.Reset(); return false;
        }
        DueActions=MoveTemp(PendingGameplayDueActions); ++CommitRevision;
        continue;
    }
    auto Entry=Ready[0];
    ++Processed;
    {
        if (!Store.BeginTransaction(OutError)) return false;
        auto Rollback = [&]()
        {
            // All nested services must balance their savepoints. Unwind any
            // leaked savepoint as well as our root, retaining the actual error.
            FString Failure;
            if (OutError.IsEmpty()) OutError = TEXT("Due action resolution failed.");
            while (Store.IsWriteTransactionActive())
            {
                if (!Store.RollbackTransaction(Failure))
                { OutError += TEXT("; rollback failed: ") + Failure; break; }
            }
            return false;
        };
        bool bFound = false;
        FOGWorldDirectorScheduleRecord Current;
        if (!Store.TryReadWorldDirectorSchedule(Entry.Action.ScheduleId,bFound,Current,OutError)) return Rollback();
        if (!bFound)
        { OutError = TEXT("Persisted due action references a missing Director schedule."); return Rollback(); }
        if (!SameDueSchedule(Current,Entry.Schedule))
        {
            // Earlier consequences changed the queue. End this pass without
            // charging or advancing it, then rebuild the canonical ordering.
            if (!Store.CommitTransaction(OutError)) return Rollback();
            return true;
        }
        if (!ValidateDueResolverBinding(Store,Current,Entry.Action.ResolverKey,Entry.Action.ScopeId,OutError)) return Rollback();
        const FOGCanonicalDueActionResolver* FoundResolver = Resolvers.Find(Entry.Action.ResolverKey);
        if (!FoundResolver)
        {
            OutError = FString::Printf(TEXT("Missing due action resolver %s."), *Entry.Action.ResolverKey.ToString());
            return Rollback();
        }
        const FOGCanonicalDueActionResolver Resolver = *FoundResolver;
        const bool bGovernOffline = Entry.Action.OfflineCatchupInterval.IsSet();
        TArray<FOGOfflineCatchupGovernorRequest> ApprovedAssessments;
        if (bGovernOffline)
        {
            TSharedPtr<FJsonObject> Provenance;
            if (!ParseObject(Entry.Schedule.DecisionProvenanceJson,Provenance,OutError)) return Rollback();
            FOGCanonicalDueActionRegistration Assessment;
            Assessment.ScheduleId=Entry.Action.ScheduleId; Assessment.ScopeId=Entry.Action.ScopeId;
            Assessment.ResolverKey=Entry.Action.ResolverKey;
            Assessment.RequestedLossBps=Entry.Action.RequestedLossBps; Assessment.MaximumLossBps=Entry.Action.MaximumLossBps;
            Assessment.bCausallyLocked=Entry.Action.bCausallyLocked; Assessment.bProtectedCollapse=Entry.Action.bProtectedCollapse;
            if (OnStrategicConsequenceAssessment && !OnStrategicConsequenceAssessment(Entry.Schedule,
                Entry.Schedule.ScheduledStartWorldTick,Assessment,Provenance,OutError)) return Rollback();
            FOGOfflineCatchupGovernorRequest Request;
            Request.ScopeEntityId = Entry.Action.ScopeId;
            Request.CatchupWorldTick = State.CurrentWorldTick;
            Request.CatchupIntervalSequence = Entry.Action.OfflineCatchupInterval;
            const bool bLegacyCatchupUntracked = Entry.Action.OfflineCatchupInterval.GetValue() == 0;
            TSet<int64> PendingIntervals;
            if (bHasOpenCatchupInterval) PendingIntervals.Add(LastCatchupIntervalSequence);
            for (const auto& Pending:DueActions)
                if (Pending.ScopeId == Entry.Action.ScopeId && Pending.OfflineCatchupInterval.IsSet())
                    PendingIntervals.Add(Pending.OfflineCatchupInterval.GetValue());
            Request.PendingCatchupIntervals = MoveTemp(PendingIntervals);
            Request.RequestedNewIrreversibleLossBps = Assessment.RequestedLossBps;
            Request.MaxNewIrreversibleLossBps = bLegacyCatchupUntracked ? 0 : Assessment.MaximumLossBps;
            Request.bCausallyLockedBeforeLogout = Assessment.bCausallyLocked;
            Request.bWouldCauseProtectedCatastrophicCollapse = Assessment.bProtectedCollapse;
            auto Decision = MakeShared<FJsonObject>();
            Decision->SetStringField(TEXT("schedule_id"), Entry.Action.ScheduleId.ToString());
            Decision->SetStringField(TEXT("resolver"), Entry.Action.ResolverKey.ToString());
            Decision->SetBoolField(TEXT("legacy_budget_untracked"), bLegacyCatchupUntracked);
            const TSharedPtr<FJsonObject>* ActualAssessment=nullptr;
            if (Provenance->TryGetObjectField(TEXT("due_consequence_assessment"),ActualAssessment))
                Decision->SetObjectField(TEXT("due_consequence_assessment"),*ActualAssessment);
            Request.DecisionStateJson = Serialize(Decision);
            // One event may affect several independent sovereigns. Charge all
            // actual authored scopes atomically; a deferred crisis consumes none.
            TArray<FOGOfflineCatchupGovernorRequest> Assessments; Assessments.Add(Request);
            const TArray<TSharedPtr<FJsonValue>>* Extra=nullptr;
            if (Provenance->TryGetArrayField(TEXT("consequence_scopes"),Extra))
            {
                for (const auto& Value:*Extra)
                {
                    if (!Value || Value->Type!=EJson::Object) { OutError=TEXT("Strategic consequence scope is malformed."); return Rollback(); }
                    const auto Object=Value->AsObject();
                    FOGOfflineCatchupGovernorRequest Assessment=Request;
                    if (!ReadId(Object,TEXT("scope_id"),Assessment.ScopeEntityId,OutError)) return Rollback();
                    auto ReadBps=[&](const TCHAR* Key,int32& Out)
                    {
                        double Number=0; FString Text; int64 IntegerValue=0;
                        if (Object->TryGetStringField(Key,Text) && LexTryParseString(IntegerValue,*Text) && Text==LexToString(IntegerValue) && IntegerValue>=0 && IntegerValue<=10000)
                        { Out=static_cast<int32>(IntegerValue); return true; }
                        if (Object->TryGetNumberField(Key,Number) && FMath::IsFinite(Number) && Number>=0 && Number<=10000 && FMath::FloorToDouble(Number)==Number)
                        { Out=static_cast<int32>(Number); return true; }
                        OutError=TEXT("Strategic consequence weights require exact authored basis points."); return false;
                    };
                    if (!ReadBps(TEXT("requested_loss_bps"),Assessment.RequestedNewIrreversibleLossBps) ||
                        !ReadBps(TEXT("maximum_loss_bps"),Assessment.MaxNewIrreversibleLossBps) ||
                        !Object->TryGetBoolField(TEXT("causally_locked"),Assessment.bCausallyLockedBeforeLogout) ||
                        !Object->TryGetBoolField(TEXT("protected_collapse"),Assessment.bWouldCauseProtectedCatastrophicCollapse)) return Rollback();
                    if (bLegacyCatchupUntracked) Assessment.MaxNewIrreversibleLossBps=0;
                    // Keep the shared interval until every pending consequence has
                    // drained, including actions whose primary scope differs.
                    for (const auto& Pending:DueActions) if (Pending.OfflineCatchupInterval.IsSet())
                        Assessment.PendingCatchupIntervals.GetValue().Add(Pending.OfflineCatchupInterval.GetValue());
                    auto* Same=Assessments.FindByPredicate([&](const auto& A){return A.ScopeEntityId==Assessment.ScopeEntityId;});
                    if (Same)
                    {
                        if (Same->RequestedNewIrreversibleLossBps==0) Same->MaxNewIrreversibleLossBps=Assessment.MaxNewIrreversibleLossBps;
                        else if (Assessment.RequestedNewIrreversibleLossBps>0) Same->MaxNewIrreversibleLossBps=FMath::Min(Same->MaxNewIrreversibleLossBps,Assessment.MaxNewIrreversibleLossBps);
                        Same->RequestedNewIrreversibleLossBps=FMath::Max(Same->RequestedNewIrreversibleLossBps,Assessment.RequestedNewIrreversibleLossBps);
                        Same->bWouldCauseProtectedCatastrophicCollapse |= Assessment.bWouldCauseProtectedCatastrophicCollapse;
                        Same->bCausallyLockedBeforeLogout &= Assessment.bCausallyLockedBeforeLogout;
                    }
                    else Assessments.Add(MoveTemp(Assessment));
                }
            }
            if (!Store.BeginTransaction(OutError)) return Rollback();
            FOGOfflineCatchupGovernorResult Result; int32 DeferredAssessment=INDEX_NONE;
            for (int32 I=0;I<Assessments.Num();++I)
            {
                bool BoundaryFound=false; FOGOfflineSimulationStateRecord Boundary;
                if (!Store.TryReadOfflineSimulationState(Assessments[I].ScopeEntityId,BoundaryFound,Boundary,OutError)) return Rollback();
                if (!BoundaryFound)
                {
                    // This scope was discovered by the actual due-state assessment.
                    // It has no evidence of an already locked pre-absence crisis.
                    Assessments[I].bCausallyLockedBeforeLogout=false;
                    const int64 Origin=Entry.Schedule.bHasEligibleSinceWorldTick?Entry.Schedule.EligibleSinceWorldTick:Entry.Schedule.ScheduledStartWorldTick;
                    if (!Director.RecordActiveSessionBoundary(Assessments[I].ScopeEntityId,Origin,OutError)) return Rollback();
                }
                if (!Director.EvaluateOfflineCatchupGovernor(Assessments[I],Result,OutError)) return Rollback();
                if (!Result.bApproved) { DeferredAssessment=I; break; }
            }
            if (DeferredAssessment!=INDEX_NONE)
            {
                if (!Store.RollbackTransaction(OutError)) return Rollback();
                bool BoundaryFound=false; FOGOfflineSimulationStateRecord Boundary;
                const auto& Denied=Assessments[DeferredAssessment];
                if (!Store.TryReadOfflineSimulationState(Denied.ScopeEntityId,BoundaryFound,Boundary,OutError) ||
                    (!BoundaryFound && !Director.RecordActiveSessionBoundary(Denied.ScopeEntityId,
                        Entry.Schedule.bHasEligibleSinceWorldTick?Entry.Schedule.EligibleSinceWorldTick:Entry.Schedule.ScheduledStartWorldTick,OutError)) ||
                    !Director.EvaluateOfflineCatchupGovernor(Denied,Result,OutError)) return Rollback();
            }
            else
            {
                // Reserve no irreversible budget for a phase whose gameplay may
                // legitimately be blocked. The root lock keeps these proposals
                // stable until the real resolver has produced its consequence.
                if (!Store.RollbackTransaction(OutError)) return Rollback();
                ApprovedAssessments=Assessments;
            }
            if (!Result.bApproved)
            {
                // Keep the unresolved crisis and its report across restart. It can only proceed once active time advances.
                auto Candidate = DueActions;
                FDueAction* Deferred = Candidate.FindByPredicate([&Entry](const FDueAction& Action)
                    { return Action.ScheduleId == Entry.Action.ScheduleId; });
                if (!Deferred) { OutError = TEXT("Deferred due action is missing from its durable registry."); return Rollback(); }
                Deferred->OfflineCatchupInterval.Reset();
                Deferred->bDeferredUntilActive = true;
                auto Payload = MakeShared<FJsonObject>();
                Payload->SetStringField(TEXT("summary"),TEXT("An unresolved crisis reached the limits of offline simulation."));
                Payload->SetStringField(TEXT("schedule_id"), Entry.Action.ScheduleId.ToString());
                FOGEntityId ReportId;
                const FOGEntityId ReportScope=DeferredAssessment!=INDEX_NONE?Assessments[DeferredAssessment].ScopeEntityId:Entry.Action.ScopeId;
                if (!FOGReportService(Store).CreateReport(ReportScope, Result.DecisionEventId,
                        TEXT("offline_crisis"), FOGReportService::UrgentPriority, State.CurrentWorldTick,
                        Serialize(Payload), ReportId, OutError) ||
                    !PersistClockRecord(State, LastUtcMilliseconds, Candidate, OutError) ||
                    !Store.CommitTransaction(OutError)) return Rollback();
                DueActions = MoveTemp(Candidate);
                ++CommitRevision;
                continue;
            }
        }
        const bool bNewActivation = Entry.Schedule.Status == FName(TEXT("scheduled"));
        if (bNewActivation)
        {
            if (!Director.ActivateDueContentWithAuthority(Entry.Action.ScheduleId, State.CurrentWorldTick, OutError,
                Entry.Action.bDeferredUntilActive, Entry.Action.ResolverKey, false)) return Rollback();
            Entry.Schedule.Status = FName(TEXT("active"));
        }
        FOGWorldEvent Activation;
        if (!Director.ReadCanonicalActivation(Entry.Schedule, State.CurrentWorldTick, Activation, OutError)) return Rollback();
        PendingGameplayDueActions=DueActions;
        TGuardValue<bool> Resolving(bResolvingGameplayAction,true);
        TGuardValue<int64> Observation(GameplayObservationTick,
            FMath::Max(Entry.Action.bDeferredUntilActive?State.CurrentWorldTick:Entry.Schedule.ScheduledStartWorldTick,Activation.WorldTick));
        TGuardValue<TOptional<int64>> Catchup(GameplayCatchupInterval,Entry.Action.OfflineCatchupInterval);
        if (OnStrategicBoundary && !OnStrategicBoundary(GameplayObservationTick,bGovernOffline,OutError)) return Rollback();
        FString Outcome;
        if (!Resolver(Store, Entry.Schedule, State.CurrentWorldTick, bGovernOffline, Outcome, OutError)) return Rollback();
        if (OnStrategicBoundary && !OnStrategicBoundary(GameplayObservationTick,bGovernOffline,OutError)) return Rollback();
        if (!ApprovedAssessments.IsEmpty())
        {
            TSharedPtr<FJsonObject> Resolved;
            if (!ParseObject(Outcome,Resolved,OutError)) return Rollback();
            bool EffectsApplied=true;
            if (Resolved->HasField(TEXT("effects_applied")) && !Resolved->TryGetBoolField(TEXT("effects_applied"),EffectsApplied))
            { OutError=TEXT("Resolved gameplay must report its actual consequence status."); return Rollback(); }
            const TArray<TSharedPtr<FJsonValue>>* ActualScopes=nullptr;
            TMap<FOGEntityId,TPair<int32,bool>> AppliedScopes;
            if (Resolved->TryGetArrayField(TEXT("applied_consequence_scopes"),ActualScopes))
            {
                for (const auto& Value:*ActualScopes)
                {
                    if (!Value || Value->Type!=EJson::Object)
                    { OutError=TEXT("Actual consequence settlement requires exact scope objects."); return Rollback(); }
                    const auto Object=Value->AsObject(); FOGEntityId ScopeId;
                    double Loss=0; FString ExactLoss; int64 IntegerLoss=0; bool Protected=false;
                    if (!ReadId(Object,TEXT("scope_id"),ScopeId,OutError)) return Rollback();
                    if (Object->TryGetStringField(TEXT("requested_loss_bps"),ExactLoss) &&
                        LexTryParseString(IntegerLoss,*ExactLoss) && ExactLoss==LexToString(IntegerLoss)) Loss=static_cast<double>(IntegerLoss);
                    else if (!Object->TryGetNumberField(TEXT("requested_loss_bps"),Loss))
                    { OutError=TEXT("Applied consequence loss must retain its authored exact weight."); return Rollback(); }
                    if (!FMath::IsFinite(Loss) || Loss<0 || Loss>10000 || FMath::FloorToDouble(Loss)!=Loss ||
                        !Object->TryGetBoolField(TEXT("protected_collapse"),Protected) || AppliedScopes.Contains(ScopeId))
                    { OutError=TEXT("Applied consequence scope has invalid or duplicate actual losses."); return Rollback(); }
                    const auto* Approved=ApprovedAssessments.FindByPredicate([&](const auto& A){return A.ScopeEntityId==ScopeId;});
                    if ((Loss>0 || Protected) && (!EffectsApplied || !Approved ||
                        Loss>Approved->RequestedNewIrreversibleLossBps ||
                        (Protected && !Approved->bWouldCauseProtectedCatastrophicCollapse)))
                    { OutError=TEXT("A resolved consequence was outside its actual prior offline assessment."); return Rollback(); }
                    AppliedScopes.Add(ScopeId,TPair<int32,bool>(static_cast<int32>(Loss),Protected));
                }
            }
            for (auto Assessment:ApprovedAssessments)
            {
                bool BoundaryFound=false; FOGOfflineSimulationStateRecord Boundary;
                if (!Store.TryReadOfflineSimulationState(Assessment.ScopeEntityId,BoundaryFound,Boundary,OutError)) return Rollback();
                if (!BoundaryFound && !Director.RecordActiveSessionBoundary(Assessment.ScopeEntityId,
                    Entry.Schedule.bHasEligibleSinceWorldTick?Entry.Schedule.EligibleSinceWorldTick:Entry.Schedule.ScheduledStartWorldTick,OutError)) return Rollback();
                if (!EffectsApplied)
                {
                    Assessment.RequestedNewIrreversibleLossBps=0;
                    Assessment.bWouldCauseProtectedCatastrophicCollapse=false;
                }
                else if (ActualScopes)
                {
                    const auto* Applied=AppliedScopes.Find(Assessment.ScopeEntityId);
                    Assessment.RequestedNewIrreversibleLossBps=Applied?Applied->Key:0;
                    Assessment.bWouldCauseProtectedCatastrophicCollapse=Applied && Applied->Value;
                }
                TSharedPtr<FJsonObject> Decision;
                if (!ParseObject(Assessment.DecisionStateJson,Decision,OutError)) return Rollback();
                Decision->SetBoolField(TEXT("effects_applied"),EffectsApplied);
                if (ActualScopes) Decision->SetArrayField(TEXT("applied_consequence_scopes"),*ActualScopes);
                Assessment.DecisionStateJson=Serialize(Decision);
                FOGOfflineCatchupGovernorResult Applied;
                if (!Director.EvaluateOfflineCatchupGovernor(Assessment,Applied,OutError) || !Applied.bApproved)
                { if (OutError.IsEmpty()) OutError=TEXT("Actual consequences exceeded their atomic offline authorization."); return Rollback(); }
            }
        }
        FOGCanonicalReadStamp Stamp;
        if (!Store.IsWriteTransactionActive() ||
            (Store.TryGetActiveTransactionReadStamp(Stamp) && Stamp.TransactionDepth != 1))
        { OutError = TEXT("Due resolver violated root transaction ownership."); return Rollback(); }
        const int64 NominalCompletionTick = Entry.Action.bDeferredUntilActive ? State.CurrentWorldTick : Entry.Schedule.ScheduledStartWorldTick;
        int64 CompletionTick = FMath::Max(NominalCompletionTick, Activation.WorldTick);
        if (Entry.Action.ResolverKey == FOGDispatchService::AuthoredResolverKey())
        {
            int64 SettlementTick = -1;
            if (!FOGGatheringDispatch::ReadClockSettlementTick(Store, Entry.Schedule, Entry.Action.ScopeId,
                    Activation.WorldTick, State.CurrentWorldTick, Outcome, SettlementTick, OutError)) return Rollback();
            CompletionTick = FMath::Max(CompletionTick, SettlementTick);
        }
        if (!Director.CompleteScheduleWithAuthority(Entry.Action.ScheduleId, CompletionTick,
                Outcome, false, OutError, Entry.Action.ResolverKey)) return Rollback();
        PendingGameplayDueActions.RemoveAll([&Entry](const FDueAction& Action) { return Action.ScheduleId == Entry.Action.ScheduleId; });
        // Successor timers, consequences and this completion share the dispatcher's root.
        if (!PersistClockRecord(State, LastUtcMilliseconds, PendingGameplayDueActions, OutError) || !Store.CommitTransaction(OutError)) return Rollback();
        DueActions=MoveTemp(PendingGameplayDueActions);
        ++CommitRevision;
        // The resolver and its activation now have a committed witness. A
        // subsequent due action may consume definitions from this release.
        if (bNewActivation && OnCommittedDirectorActivation) OnCommittedDirectorActivation();
    }
    }
    return true;
}

bool FOGCanonicalClockRuntime::SetLocalTurnBattle(const FOGEntityId& DomainId, bool bActive, FString& OutError)
{
    if (!bLoaded || !DomainId.IsValid()) { OutError = TEXT("Local turn battle needs ready canonical time/domain."); return false; }
    if (!Store.BeginTransaction(OutError)) return false;
    bool bCommitted = false;
    ON_SCOPE_EXIT
    {
        if (!bCommitted)
        {
            FString RollbackError;
            if (!Store.RollbackTransaction(RollbackError))
                OutError += TEXT(" | Rollback error: ") + RollbackError;
        }
    };
    auto Commit = [&]()
    {
        bCommitted = Store.CommitTransaction(OutError);
        return bCommitted;
    };

    bool bFound = false;
    FOGTimeDomainRecord Domain;
    if (!Store.TryReadTimeDomain(DomainId, bFound, Domain, OutError)) return false;
    if (!bFound) { OutError = TEXT("Turn battle domain does not exist."); return false; }
    TSharedPtr<FJsonObject> Metadata;
    if (!ParseObject(Domain.StateJson, Metadata, OutError)) return false;
    const TSharedPtr<FJsonObject>* Prior = nullptr;
    const bool bFrozen = Metadata->TryGetObjectField(TEXT("canonical_clock_turn_restore"), Prior);
    if (bFrozen == bActive) return Commit();
    FOGWorldTimeService Time(Store);
    FOGLocalTimeProjection Local;
    if (!Time.ProjectCanonicalTick(DomainId, State.CurrentWorldTick, Local, OutError)) return false;
    int64 ParentTick = State.CurrentWorldTick;
    if (Domain.ParentTimeDomainId.IsValid())
    {
        FOGLocalTimeProjection Parent;
        if (!Time.ProjectCanonicalTick(Domain.ParentTimeDomainId, State.CurrentWorldTick, Parent, OutError)) return false;
        ParentTick = Parent.LocalTick;
    }
    if (bActive)
    {
        int64 SlowNumerator = 0, SlowDenominator = 0;
        if (!OGCheckedTimeProjection::TryDivideRate(Domain.RateNumerator, Domain.RateDenominator,
                Policy.TurnLocalRateDivisor, SlowNumerator, SlowDenominator))
        { OutError = TEXT("Authored local turn slowdown exceeds exact rational rate range."); return false; }
        auto Restore = MakeShared<FJsonObject>();
        Integer(Restore, TEXT("numerator"), Domain.RateNumerator);
        Integer(Restore, TEXT("denominator"), Domain.RateDenominator);
        Metadata->SetObjectField(TEXT("canonical_clock_turn_restore"), Restore);
        Domain.RateNumerator = SlowNumerator;
        Domain.RateDenominator = SlowDenominator;
    }
    else
    {
        if (!ReadInteger(*Prior, TEXT("numerator"), Domain.RateNumerator, OutError) ||
            !ReadInteger(*Prior, TEXT("denominator"), Domain.RateDenominator, OutError)) return false;
        Metadata->RemoveField(TEXT("canonical_clock_turn_restore"));
    }
    Domain.ParentEpochTick = ParentTick;
    Domain.LocalEpochTick = Local.LocalTick;
    Domain.StateJson = Serialize(Metadata);
    if (!Time.SaveTimeDomain(Domain, State.CurrentWorldTick, OutError)) return false;
    return Commit();
}
