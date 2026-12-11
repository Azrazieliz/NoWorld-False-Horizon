#include "Combat/OGTurnBattle.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonSerializer.h"

bool FOGWorldDisengagementRule::Validate(FString& Error) const
{
    if (!RuleId.IsValid() || OriginalSourceReference.TrimStartAndEnd().IsEmpty() ||
        static_cast<uint8>(Scope)>static_cast<uint8>(EOGWorldWithdrawalScope::Team) ||
        !FMath::IsFinite(MinimumSeparationCentimeters) || MinimumSeparationCentimeters<0 ||
        ContinuousEligibilityMilliseconds<0 || !Condition.Validate(Error))
    { if (Error.IsEmpty()) Error=TEXT("World disengagement requires an exact authored physical/conditional rule."); return false; }
    if (MinimumSeparationCentimeters==0 && !bRequireBrokenLineOfSight && Condition.Nodes.IsEmpty())
    { Error=TEXT("A withdrawal rule must supply an actual situational condition."); return false; }
    return true;
}
namespace
{
bool WithdrawalReceipt(FOGCombatLog& Log,const FOGWorldWithdrawalRequest& Request,FName Phase,
    int64 Tick,FString& Error)
{
    if (!Log.CanAppend()) { Error=TEXT("Withdrawal journal sequence is exhausted."); return false; }
    auto Data=MakeShared<FJsonObject>(); Data->SetStringField(TEXT("world_withdrawal"),Phase.ToString());
    Data->SetStringField(TEXT("rule_id"),Request.Rule.RuleId.ToString());
    Data->SetStringField(TEXT("eligible_since_ms_exact"),LexToString(Request.EligibleSinceMilliseconds));
    Data->SetStringField(TEXT("observed_at_ms_exact"),LexToString(Tick));
    TArray<TSharedPtr<FJsonValue>> Members;
    for (const auto& Id:Request.WithdrawingUnits) Members.Add(MakeShared<FJsonValueString>(Id.ToString()));
    Data->SetArrayField(TEXT("participants"),MoveTemp(Members));
    FOGCombatLogEvent Event; Event.Type=EOGCombatLogEventType::PresenceChanged; Event.SourceUnitId=Request.InitiatorId;
    if (!FJsonSerializer::Serialize(Data,TJsonWriterFactory<>::Create(&Event.PayloadJson)))
    { Error=TEXT("Cannot retain authored withdrawal evidence."); return false; }
    Log.Append(MoveTemp(Event)); return true;
}
}
bool FOGTurnBattle::ValidateWorldWithdrawalState(FString& Error) const
{
    for (const auto& Pair:State.WorldWithdrawalRequests)
    {
        const auto& Request=Pair.Value; const auto* Source=FindUnit(Request.InitiatorId);
        if (Pair.Key!=Request.InitiatorId || !Source || Request.WithdrawingUnits.IsEmpty() ||
            !Request.WithdrawingUnits.Contains(Request.InitiatorId) || !Request.Rule.Validate(Error) ||
            Request.EligibleSinceMilliseconds<-1 || Request.EligibleSinceMilliseconds>State.WorldElapsedMilliseconds)
        { if (Error.IsEmpty()) Error=TEXT("Withdrawal checkpoint is inconsistent with its canonical participants/clock."); return false; }
        TSet<FOGEntityId> Seen;
        for (const auto& Id:Request.WithdrawingUnits)
        {
            const auto* Unit=FindUnit(Id);
            if (!Unit || Seen.Contains(Id) || Unit->TeamIndex!=Source->TeamIndex)
            { Error=TEXT("Withdrawal checkpoint contains a missing or opposing participant."); return false; }
            Seen.Add(Id);
        }
    }
    return true;
}
bool FOGTurnBattle::RequestWorldWithdrawal(const FOGEntityId& Initiator,const FOGWorldDisengagementRule& Rule,FString& Error)
{
    if (!CanBeginRootCombatMutation(Error) || !Rule.Validate(Error)) return false;
    const auto* Source=FindUnit(Initiator);
    if (State.ExecutionMode!=EOGCombatExecutionMode::World || State.Status!=EOGTurnBattleStatus::Running ||
        !Source || !Source->IsLivingFieldTarget())
    { Error=TEXT("Withdrawal requires an actual living World participant."); return false; }
    if (const auto* Previous=State.WorldWithdrawalRequests.Find(Initiator))
    {
        if (Previous->Rule.RuleId==Rule.RuleId) return true;
        Error=TEXT("Cancel the participant's existing withdrawal before choosing a different authored rule."); return false;
    }
    FOGWorldWithdrawalRequest Request; Request.InitiatorId=Initiator; Request.Rule=Rule;
    for (const auto& Unit:State.Units)
    {
        if (Unit.TeamIndex!=Source->TeamIndex || Unit.Presence==EOGCombatPresence::Removed) continue;
        const bool Included=Rule.Scope==EOGWorldWithdrawalScope::Team || Unit.UnitEntityId==Initiator ||
            (Rule.Scope==EOGWorldWithdrawalScope::ImmediateParty && State.WorldPartyMembers.Contains(Initiator) &&
             State.WorldPartyMembers.Contains(Unit.UnitEntityId));
        if (Included) Request.WithdrawingUnits.Add(Unit.UnitEntityId);
    }
    for (const auto& Existing:State.WorldWithdrawalRequests)
        for (const auto& Id:Request.WithdrawingUnits) if (Existing.Value.WithdrawingUnits.Contains(Id))
        { Error=TEXT("An independent withdrawal already owns one of these participants."); return false; }
    FOGTurnBattle Candidate=*this; Candidate.LastNativeReactions.Reset();
    Candidate.State.WorldWithdrawalRequests.Add(Initiator,Request);
    if (!WithdrawalReceipt(Candidate.Log,Request,TEXT("requested"),State.WorldElapsedMilliseconds,Error)) return false;
    return CommitCombatCandidate(MoveTemp(Candidate),Error);
}
bool FOGTurnBattle::CancelWorldWithdrawal(const FOGEntityId& Initiator,FString& Error)
{
    if (!CanBeginRootCombatMutation(Error)) return false;
    FOGTurnBattle Candidate=*this; Candidate.LastNativeReactions.Reset();
    if (!Candidate.CancelWorldWithdrawalMutating(Initiator,Error)) return false;
    return CommitCombatCandidate(MoveTemp(Candidate),Error);
}
bool FOGTurnBattle::CancelWorldWithdrawalMutating(const FOGEntityId& Initiator,FString& Error)
{
    const auto* Existing=State.WorldWithdrawalRequests.Find(Initiator); if (!Existing) return true;
    if (!WithdrawalReceipt(Log,*Existing,TEXT("cancelled"),State.WorldElapsedMilliseconds,Error)) return false;
    State.WorldWithdrawalRequests.Remove(Initiator); return true;
}
bool FOGTurnBattle::ObserveWorldWithdrawal(const FOGEntityId& Initiator,bool bPhysicalConditionsHold,FString& Error)
{
    if (!CanBeginRootCombatMutation(Error) || !ValidateWorldWithdrawalState(Error)) return false;
    const auto* Existing=State.WorldWithdrawalRequests.Find(Initiator);
    if (!Existing || State.Status!=EOGTurnBattleStatus::Running || State.ExecutionMode!=EOGCombatExecutionMode::World)
    { Error=TEXT("No active authored World withdrawal is pending for this participant."); return false; }
    FOGTurnBattle Candidate=*this; Candidate.LastNativeReactions.Reset();
    TGuardValue<bool> Scope(Candidate.bCombatMutationCandidate,true);
    auto& Request=Candidate.State.WorldWithdrawalRequests.FindChecked(Initiator);
    if (!bPhysicalConditionsHold)
    {
        if (Request.EligibleSinceMilliseconds<0) return true;
        Request.EligibleSinceMilliseconds=-1;
        if (!WithdrawalReceipt(Candidate.Log,Request,TEXT("conditions_lost"),State.WorldElapsedMilliseconds,Error)) return false;
        return CommitCombatCandidate(MoveTemp(Candidate),Error);
    }
    if (Request.EligibleSinceMilliseconds<0)
    {
        Request.EligibleSinceMilliseconds=State.WorldElapsedMilliseconds;
        if (!WithdrawalReceipt(Candidate.Log,Request,TEXT("conditions_observed"),State.WorldElapsedMilliseconds,Error)) return false;
    }
    if (State.WorldElapsedMilliseconds-Request.EligibleSinceMilliseconds<Request.Rule.ContinuousEligibilityMilliseconds)
        return CommitCombatCandidate(MoveTemp(Candidate),Error);
    const auto Completed=Request;
    Candidate.State.WorldWithdrawalRequests.Remove(Initiator);
    for (const auto& Id:Completed.WithdrawingUnits)
    {
        const auto Cast=Candidate.GetUnitWorldCast(Id);
        if (Cast.IsValid() && !Candidate.CancelWorldAbilityMutating(Cast,Error)) return false;
        if (auto* Unit=Candidate.FindMutableUnit(Id))
        { Unit->Presence=EOGCombatPresence::Removed; Unit->OccupiedLaneIndex=INDEX_NONE; }
        Candidate.State.WorldPartyAssistCasts.Remove(Id);
    }
    if (!WithdrawalReceipt(Candidate.Log,Completed,TEXT("disengaged"),State.WorldElapsedMilliseconds,Error) ||
        !Candidate.ResolveWorldPartyDefeatFallback(Error)) return false;
    Candidate.EvaluateBattleCompletion();
    return CommitCombatCandidate(MoveTemp(Candidate),Error);
}
