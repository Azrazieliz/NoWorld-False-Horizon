#include "Combat/OGTurnBattle.h"
#include "Combat/OGCombatIdentityRules.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonSerializer.h"

namespace
{
bool PartyReceipt(FOGCombatLog& Log,FName Operation,const FOGEntityId& Source,
    const FOGEntityId& Target,const FOGEntityId& Cast,FString& Error)
{
    if (!Log.CanAppend()) { Error=TEXT("World party history has exhausted its exact sequence."); return false; }
    FOGCombatLogEvent Event; Event.Type=EOGCombatLogEventType::PresenceChanged;
    Event.SourceUnitId=Source; Event.TargetUnitId=Target;
    auto Data=MakeShared<FJsonObject>(); Data->SetStringField(TEXT("world_party_operation"),Operation.ToString());
    if (Cast.IsValid()) Data->SetStringField(TEXT("cast_id"),Cast.ToString());
    if (!FJsonSerializer::Serialize(Data,TJsonWriterFactory<>::Create(&Event.PayloadJson)))
    { Error=TEXT("Cannot retain World party causality."); return false; }
    Log.Append(MoveTemp(Event)); return true;
}
}

bool FOGTurnBattle::ValidateWorldPartyState(FString& Error) const
{
    if (State.WorldPartyMembers.IsEmpty())
    {
        if (State.WorldPartyRulerId.IsValid() || State.WorldPartyControlledId.IsValid() ||
            !State.WorldPartyAssistCasts.IsEmpty() || State.bWorldPartyRulerDefeatTerminal)
        { Error=TEXT("World party state has no corresponding immediate roster."); return false; }
        return true;
    }
    const auto* Ruler=FindUnit(State.WorldPartyRulerId);
    if (!Ruler || State.WorldPartyMembers.Num()>3 || State.WorldPartyMembers[0]!=State.WorldPartyRulerId)
    { Error=TEXT("Immediate World party must retain its actual protagonist and at most two companions."); return false; }
    TSet<FOGEntityId> Seen;
    for (const auto& Id:State.WorldPartyMembers)
    {
        const auto* Member=FindUnit(Id);
        if (!Id.IsValid() || Seen.Contains(Id) || !Member || Member->TeamIndex!=Ruler->TeamIndex)
        { Error=TEXT("World party contains an absent, repeated or opposing participant."); return false; }
        Seen.Add(Id);
    }
    if (State.WorldPartyControlledId.IsValid() && !Seen.Contains(State.WorldPartyControlledId))
    { Error=TEXT("World control does not belong to an immediate party member."); return false; }
    for (const auto& Pair:State.WorldPartyAssistCasts)
    {
        const auto* Cast=WorldCasts.Find(Pair.Value);
        if (!Seen.Contains(Pair.Key) || Pair.Key==State.WorldPartyControlledId || !Cast ||
            Cast->Root.SourceUnitId!=Pair.Key || !Cast->Specification.bPartyAssist)
        { Error=TEXT("World QTE presence does not belong to its exact accepted cast."); return false; }
    }
    return true;
}

bool FOGTurnBattle::ConfigureWorldParty(const FOGEntityId& Ruler,const TArray<FOGEntityId>& Members,
    const FOGEntityId& Controlled,const FOGContentId& RulerContinuationEffect,FString& Error)
{
    if (!CanBeginRootCombatMutation(Error)) return false;
    if (State.Status!=EOGTurnBattleStatus::Running || State.ExecutionMode!=EOGCombatExecutionMode::World ||
        Members.IsEmpty() || Members.Num()>3 || Members[0]!=Ruler || !Members.Contains(Controlled) ||
        !State.WorldPartyAssistCasts.IsEmpty())
    { Error=TEXT("World party admission requires the living encounter, protagonist and selected controlled member."); return false; }
    if (!State.WorldPartyMembers.IsEmpty())
    {
        if (State.WorldPartyRulerId==Ruler && State.WorldPartyMembers==Members &&
            State.WorldPartyControlledId==Controlled && State.WorldPartyRulerContinuationEffect==RulerContinuationEffect)
            return ValidateWorldPartyState(Error);
        Error=TEXT("Change a running immediate party through its existing switch/lifecycle authority."); return false;
    }
    FOGTurnBattle Candidate=*this; Candidate.LastNativeReactions.Reset();
    TGuardValue<bool> Scope(Candidate.bCombatMutationCandidate,true);
    Candidate.State.WorldPartyRulerId=Ruler; Candidate.State.WorldPartyMembers=Members;
    Candidate.State.WorldPartyControlledId=Controlled;
    Candidate.State.WorldPartyRulerContinuationEffect=RulerContinuationEffect;
    if (!Candidate.ValidateWorldPartyState(Error)) return false;
    for (const auto& Id:Members)
    {
        auto* Member=Candidate.FindMutableUnit(Id);
        if (Candidate.GetUnitWorldCast(Id).IsValid() || Member->Presence==EOGCombatPresence::Removed ||
            (Id==Controlled && !Member->IsAlive()))
        { Error=TEXT("A party member is removed, unavailable or already committed to an action."); return false; }
        if (Member->IsAlive()) Member->Presence=Id==Controlled?EOGCombatPresence::Active:EOGCombatPresence::Reserve;
        Member->OccupiedLaneIndex=INDEX_NONE;
    }
    if (!PartyReceipt(Candidate.Log,TEXT("admitted"),Ruler,Controlled,{},Error) ||
        !ValidateLocalIdentityExclusivity(Candidate.State.Units,Candidate.IdentityContext,Error)) return false;
    return CommitCombatCandidate(MoveTemp(Candidate),Error);
}

bool FOGTurnBattle::SwitchWorldParty(const FOGEntityId& Target,FString& Error)
{
    if (!CanBeginRootCombatMutation(Error) || !ValidateWorldPartyState(Error)) return false;
    const auto* Incoming=FindUnit(Target);
    if (State.Status!=EOGTurnBattleStatus::Running || State.ExecutionMode!=EOGCombatExecutionMode::World ||
        !State.WorldPartyMembers.Contains(Target) || !Incoming || !Incoming->IsAlive() ||
        Incoming->Presence==EOGCombatPresence::Removed || State.bWorldPartyRulerDefeatTerminal ||
        !OutstandingTriggeredActionSequences.IsEmpty())
    { Error=TEXT("This immediate party member cannot take World control."); return false; }
    if (Target==State.WorldPartyControlledId) return true;
    const auto Previous=State.WorldPartyControlledId;
    FOGTurnBattle Candidate=*this; Candidate.LastNativeReactions.Reset();
    TGuardValue<bool> Scope(Candidate.bCombatMutationCandidate,true);
    // The native caller proves the authored switch cancel window before entering
    // this transaction. Cancellation retains each actual skill's refund contract.
    const auto Cast=Candidate.GetUnitWorldCast(Previous);
    if (Cast.IsValid() && !Candidate.CancelWorldAbilityMutating(Cast,Error)) return false;
    if (auto* Outgoing=Candidate.FindMutableUnit(Previous); Outgoing && Outgoing->IsAlive())
        Outgoing->Presence=EOGCombatPresence::Reserve;
    Candidate.State.WorldPartyAssistCasts.Remove(Target);
    Candidate.FindMutableUnit(Target)->Presence=EOGCombatPresence::Active;
    Candidate.State.WorldPartyControlledId=Target;
    if (!PartyReceipt(Candidate.Log,TEXT("switched"),Previous,Target,{},Error)) return false;
    return CommitCombatCandidate(MoveTemp(Candidate),Error);
}

bool FOGTurnBattle::PrepareWorldPartyAssist(const FOGResolvedCombatAction& Action,FString& Error)
{
    auto* Unit=FindMutableUnit(Action.SourceUnitId);
    const auto* Spec=Unit?FindWorldAbility(*Unit,Action.SkillId):nullptr;
    if (!Unit || !Spec || !Spec->bPartyAssist || State.ExecutionMode!=EOGCombatExecutionMode::World ||
        !State.WorldPartyMembers.Contains(Unit->UnitEntityId) || !State.WorldPartyControlledId.IsValid() ||
        Unit->UnitEntityId==State.WorldPartyControlledId || Unit->Presence!=EOGCombatPresence::Reserve ||
        !Unit->IsAlive() || State.bWorldPartyRulerDefeatTerminal || GetUnitWorldCast(Unit->UnitEntityId).IsValid())
    { Error=TEXT("QTE requires an available reserve member and that member's authored assist skill."); return false; }
    for (const auto& Version:Spec->RequiredPresentPartyVersions)
    {
        const bool Present=State.Units.ContainsByPredicate([&](const auto& Other)
        { return State.WorldPartyMembers.Contains(Other.UnitEntityId) && Other.IsLivingFieldTarget() &&
            Other.SkillSet.CurrentForm==Version; });
        if (!Present) { Error=TEXT("The authored coordinated QTE participant is not physically active."); return false; }
    }
    Unit->Presence=EOGCombatPresence::Active;
    State.WorldPartyAssistCasts.Add(Unit->UnitEntityId,Action.ActionId);
    return true;
}

bool FOGTurnBattle::CanBeginWorldPartyAssist(const FOGResolvedCombatAction& Action,FString& Error) const
{
    FOGTurnBattle Preview=*this;
    return Preview.PrepareWorldPartyAssist(Action,Error) && Preview.CanBeginWorldAbility(Action,Error);
}

bool FOGTurnBattle::RetireWorldPartyAssist(const FOGEntityId& Cast,FString& Error)
{
    FOGEntityId Member;
    for (const auto& Pair:State.WorldPartyAssistCasts) if (Pair.Value==Cast) { Member=Pair.Key; break; }
    if (!Member.IsValid()) return true;
    State.WorldPartyAssistCasts.Remove(Member);
    if (auto* Unit=FindMutableUnit(Member); Unit && Unit->IsAlive() && Member!=State.WorldPartyControlledId)
        Unit->Presence=EOGCombatPresence::Reserve;
    return PartyReceipt(Log,TEXT("assist_returned"),Member,State.WorldPartyControlledId,Cast,Error);
}

bool FOGTurnBattle::ResolveWorldPartyDefeatFallback(FString& Error)
{
    if (State.WorldPartyMembers.IsEmpty()) return true;
    auto* Ruler=FindMutableUnit(State.WorldPartyRulerId);
    if (!Ruler) { Error=TEXT("Immediate party lost its canonical protagonist."); return false; }
    const bool CanContinue=Ruler->IsAlive() || (State.WorldPartyRulerContinuationEffect.IsValid() &&
        HasNativeEffect(Ruler->UnitEntityId,State.WorldPartyRulerContinuationEffect));
    if (!CanContinue)
    {
        if (!State.bWorldPartyRulerDefeatTerminal &&
            !PartyReceipt(Log,TEXT("protagonist_defeated"),Ruler->UnitEntityId,{}, {},Error)) return false;
        State.bWorldPartyRulerDefeatTerminal=true; State.WorldPartyControlledId={};
        for (const auto& Id:State.WorldPartyMembers)
            if (auto* Unit=FindMutableUnit(Id); Unit && Unit->IsAlive()) Unit->Presence=EOGCombatPresence::Reserve;
        return true;
    }
    State.bWorldPartyRulerDefeatTerminal=false;
    const auto* Controlled=FindUnit(State.WorldPartyControlledId);
    if (Controlled && Controlled->IsAlive() && Controlled->Presence!=EOGCombatPresence::Removed) return true;
    const auto Previous=State.WorldPartyControlledId; State.WorldPartyControlledId={};
    for (const auto& Id:State.WorldPartyMembers)
        if (auto* Unit=FindMutableUnit(Id); Unit && Unit->IsAlive() && Unit->Presence!=EOGCombatPresence::Removed)
        {
            Unit->Presence=EOGCombatPresence::Active; State.WorldPartyControlledId=Id;
            State.WorldPartyAssistCasts.Remove(Id);
            return PartyReceipt(Log,TEXT("defeat_control_transfer"),Previous,Id,{},Error);
        }
    return true;
}
