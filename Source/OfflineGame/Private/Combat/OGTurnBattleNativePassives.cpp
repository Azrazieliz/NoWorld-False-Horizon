#include "Combat/OGTurnBattle.h"
#include "Combat/OGNativeCombatMechanism.h"
#include "Combat/OGNativeFieldEventEvidence.h"
#include "Misc/SecureHash.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

FString FOGTurnBattle::NativePassiveKey(const FOGEntityId& Owner,const FOGContentId& Id)
{ return Owner.ToString()+TEXT("|")+Id.ToString(); }

namespace
{
bool OrdinaryOwns(const FOGCombatUnitState& Unit,const FOGContentId& Skill)
{ return !Unit.SkillSet.HasDuplicateSkills() && (Unit.SkillSet.ActiveSkills.Contains(Skill) || Unit.SkillSet.IsUltimate(Skill)); }
}
bool FOGTurnBattle::InitializeNativePassives(const TArray<FOGNativePassiveBinding>& Passives,
    TArray<FOGCombatTriggerBinding>& Bindings,FString& Error)
{
    TSet<FString> Keys;
    for (const auto& B:Bindings) Keys.Add(NativePassiveKey(B.OwnerUnitId,B.Trigger.TriggerId));
    for (const auto& B:Passives)
    {
        const auto* Owner=FindUnit(B.OwnerUnitId);
        if (!Owner || !B.Specification.Validate(Error) || !B.Specification.MatchesSource(*Owner) ||
            FOGNativeCombatMechanisms::FindForSkill(*Owner,B.Specification.PassiveSkillId))
        { if (Error.IsEmpty()) Error=TEXT("Native passive requires its actual participant and exact owned passive kit."); return false; }
        for (const auto& Rule:B.Specification.Triggers)
        {
            for (const auto& Action:Rule.Trigger.ActionIds)
            {
                const auto* M=FOGNativeCombatMechanisms::FindForSkill(*Owner,Action);
                if (Rule.SpecializedActionIds.Contains(Action)?(!M || !M->AdmitsReaction(Action)):M!=nullptr)
                { Error=TEXT("Passive action conflicts with the installed specialized/shared reaction admission."); return false; }
            }
            const FString Key=NativePassiveKey(B.OwnerUnitId,Rule.Trigger.TriggerId);
            if (Keys.Contains(Key)) { Error=TEXT("Duplicate owner/trigger registration."); return false; }
            Keys.Add(Key);
            FNativePassiveRule Native; Native.OwnerUnitId=B.OwnerUnitId; Native.PassiveSkillId=B.Specification.PassiveSkillId; Native.Rule=Rule;
            NativePassiveRules.Add(Key,Native);
            FOGCombatTriggerBinding Trigger; Trigger.OwnerUnitId=B.OwnerUnitId; Trigger.Trigger=Rule.Trigger;
            Trigger.bAllowReactionOrigin=Rule.bAllowReactionOrigin; Bindings.Add(Trigger);
            for (const auto& Action:Rule.Trigger.ActionIds) NativePassiveActionOwners.Add(NativePassiveKey(B.OwnerUnitId,Action));
        }
    }
    return true;
}
bool FOGTurnBattle::CanAdmitNativeAbility(const FOGCombatUnitState& Unit,const FOGContentId& Skill) const
{ return OrdinaryOwns(Unit,Skill) || NativePassiveActionOwners.Contains(NativePassiveKey(Unit.UnitEntityId,Skill)); }
bool FOGTurnBattle::HasNativeReactionProof(const FOGCombatUnitState& Unit,const FOGContentId& Skill) const
{
    if (!NativeReactionProof.IsSet()) return false;
    const auto& Q=NativeReactionProof.GetValue();
    const auto* Rule=NativePassiveRules.Find(NativePassiveKey(Unit.UnitEntityId,Q.TriggerId));
    return Q.OwnerUnitId==Unit.UnitEntityId && Q.ActionId==Skill && Rule &&
        IsNativePassiveCurrentlyOwned(Unit.UnitEntityId,Rule->PassiveSkillId) &&
        (!Rule->Rule.bRequiresTeamLeader || IsTurnTeamLeader(Unit)) &&
        Rule->Rule.Trigger.ActionIds.Contains(Skill) && OutstandingTriggeredActionSequences.Contains(Q.QueueSequence);
}
bool FOGTurnBattle::IsNativeAbilityAuthorized(const FOGCombatUnitState& Unit,const FOGContentId& Skill) const
{ return OrdinaryOwns(Unit,Skill) || HasNativeReactionProof(Unit,Skill); }
bool FOGTurnBattle::IsTurnTeamLeader(const FOGCombatUnitState& Unit) const
{
    const auto* Team = FindTeam(Unit.TeamIndex);
    return State.ExecutionMode == EOGCombatExecutionMode::Turn && Team && Team->LeaderUnitId == Unit.UnitEntityId;
}

bool FOGTurnBattle::DoesLeaderReactionReachReserves(const FOGCombatUnitState& Unit,
    const FOGResolvedCombatAction& Action) const
{
    if (!IsTurnTeamLeader(Unit) || !HasNativeReactionProof(Unit, Action.SkillId)) return false;
    const auto* Rule = NativePassiveRules.Find(NativePassiveKey(Unit.UnitEntityId, NativeReactionProof.GetValue().TriggerId));
    return Rule && Rule->Rule.bRequiresTeamLeader && Rule->Rule.bLeaderIncludesReserves;
}

bool FOGTurnBattle::AllowsNativeReactionSource(const FOGCombatUnitState& Unit,const FOGResolvedCombatAction& Action) const
{
    if (Action.InterruptPriority<=0 || !HasNativeReactionProof(Unit,Action.SkillId)) return false;
    const auto& Q=NativeReactionProof.GetValue();
    const auto* Rule=NativePassiveRules.Find(NativePassiveKey(Unit.UnitEntityId,Q.TriggerId));
    const bool bLeader = Rule->Rule.bRequiresTeamLeader && IsTurnTeamLeader(Unit);
    if (Rule->Rule.bRequiresTeamLeader && !bLeader) return false;
    // A defeat passive is an explicit reaction to this body's own
    // pending defeat, not a general permission for dead units to act.
    // The outstanding sequence and authored event must match; ordinary
    // damage-received reactions remain unavailable after death.
    const bool OwnPendingDefeat=Rule->Rule.Trigger.EventType==TEXT("OnDefeat") &&
        Q.EventType==TEXT("OnDefeat") && Q.EventTargetUnitId==Unit.UnitEntityId &&
        Unit.Presence==EOGCombatPresence::Defeated && !Unit.IsAlive() &&
        PendingDefeatedUnitIds.Contains(Unit.UnitEntityId);
    return OwnPendingDefeat || (Unit.IsAlive() && (Unit.CanAct() ||
        (Unit.Presence == EOGCombatPresence::Reserve && (Rule->Rule.bAllowReserveSource || bLeader))));
}
bool FOGTurnBattle::EvaluateNativePassiveCondition(const FOGCombatTriggerBinding& B,
    const FOGConditionDefinition& C,const FOGCombatTriggerContext& E) const
{
    if (!NativePassiveRules.Contains(NativePassiveKey(B.OwnerUnitId,B.Trigger.TriggerId)))
        return NativeFallbackConditions && NativeFallbackConditions(B,C,E);
    const auto* Owner=FindUnit(B.OwnerUnitId);
    const bool AtMost=C.Predicate==TEXT("owner_hp_at_most_bps");
    if (AtMost || C.Predicate==TEXT("owner_hp_at_least_bps"))
    {
        int32 Order=0;
        // The trigger runtime negates the raw result for inverted conditions.
        // Missing comparison authority must therefore fail even after inversion.
        if (!Owner || Owner->Stats.MaxHp.GetSign()<=0 ||
            !FOGLargeNumber::TryCompareIntegerScaled(Owner->CurrentHp,10000,
                Owner->Stats.MaxHp,C.IntegerOperand,Order)) return C.bInvert;
        return AtMost ? Order<=0 : Order>=0;
    }
    if (!Owner) return false;
    if (OGNativeFieldEventEvidence::IsPredicate(C.Predicate))
    {
        const auto* Event=Log.GetEvents().FindByPredicate([&](const auto& Entry){return Entry.Sequence==E.SourceSequence;});
        FOGNativeFieldEventEvidence Evidence; FString Error; bool Matched=false;
        if (!Event || Event->SourceUnitId!=E.SourceUnitId || Event->TargetUnitId!=E.TargetUnitId || Event->SkillId!=E.SkillId ||
            !OGNativeFieldEventEvidence::Read(*Event,E.EventType,Evidence,Error) ||
            !OGNativeFieldEventEvidence::Evaluate(C,Evidence,B.OwnerUnitId,Matched,Error)) return C.bInvert;
        return Matched;
    }
    const bool ReceiptAtLeast=C.Predicate==TEXT("event_magnitude_at_least") || C.Predicate==TEXT("event_magnitude_at_least_owner_max_hp_bps");
    const bool ReceiptAtMost=C.Predicate==TEXT("event_magnitude_at_most") || C.Predicate==TEXT("event_magnitude_at_most_owner_max_hp_bps");
    if (ReceiptAtLeast || ReceiptAtMost)
    {
        const auto* Event=Log.GetEvents().FindByPredicate([&](const auto& Entry){return Entry.Sequence==E.SourceSequence;});
        EOGNativeReactionMagnitude Kind; FOGLargeNumber Actual; FString Error; int32 Order=0;
        const bool Relative=C.Predicate==TEXT("event_magnitude_at_least_owner_max_hp_bps") ||
            C.Predicate==TEXT("event_magnitude_at_most_owner_max_hp_bps");
        if (!Event || Event->SourceUnitId!=E.SourceUnitId || Event->TargetUnitId!=E.TargetUnitId || Event->SkillId!=E.SkillId ||
            C.IntegerOperand<0 || !OGNativeReactionEvidence::FromName(C.NameOperand,Kind) ||
            !OGNativeReactionEvidence::Read(*Event,E.EventType,Kind,Actual,Error) ||
            (Relative && Owner->Stats.MaxHp.GetSign()<=0) ||
            !FOGLargeNumber::TryCompareIntegerScaled(Actual,Relative?10000:1,
                Relative?Owner->Stats.MaxHp:FOGLargeNumber::FromInt64(1),C.IntegerOperand,Order)) return C.bInvert;
        return ReceiptAtMost?Order<=0:Order>=0;
    }
    const auto* Source=FindUnit(E.SourceUnitId); const auto* Target=FindUnit(E.TargetUnitId);
    if (C.Predicate==TEXT("owner_is_source")) return E.SourceUnitId==B.OwnerUnitId;
    if (C.Predicate==TEXT("owner_is_target")) return E.TargetUnitId==B.OwnerUnitId;
    if (C.Predicate==TEXT("source_is_enemy")) return Source && Source->TeamIndex!=Owner->TeamIndex;
    if (C.Predicate==TEXT("target_is_enemy")) return Target && Target->TeamIndex!=Owner->TeamIndex;
    if (C.Predicate==TEXT("source_is_ally")) return Source && Source->TeamIndex==Owner->TeamIndex;
    if (C.Predicate==TEXT("target_is_ally")) return Target && Target->TeamIndex==Owner->TeamIndex;
    if (C.Predicate==TEXT("rule_owner_is_owner") || C.Predicate==TEXT("redirect_recipient_is_owner") ||
        C.Predicate==TEXT("rule_effect_is") || C.Predicate==TEXT("rule_budget_is"))
    {
        const auto* Event=Log.GetEvents().FindByPredicate([&](const auto& Entry)
        { return Entry.Sequence==E.SourceSequence && Entry.Type==EOGCombatLogEventType::RuleResolved; });
        TSharedPtr<FJsonObject> Data; FString Actual;
        const TCHAR* Field=C.Predicate==TEXT("rule_owner_is_owner")?TEXT("rule_owner"):
            C.Predicate==TEXT("redirect_recipient_is_owner")?TEXT("redirect_recipient"):
            C.Predicate==TEXT("rule_effect_is")?TEXT("rule_effect"):TEXT("rule_budget");
        if (!Event || !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Event->PayloadJson),Data) ||
            !Data || !Data->TryGetStringField(Field,Actual)) return C.bInvert;
        const bool OwnerOperand=C.Predicate==TEXT("rule_owner_is_owner") || C.Predicate==TEXT("redirect_recipient_is_owner");
        return Actual==(OwnerOperand?B.OwnerUnitId.ToString():C.ContentOperand.ToString());
    }
    if (C.Predicate==TEXT("owner_resource_at_least") || C.Predicate==TEXT("owner_resource_at_most"))
    {
        const auto* Meter=Owner->BattleResources.FindByPredicate([&](const auto& R){return R.ResourceId==C.ContentOperand;});
        FString Error;
        if (!Meter || !ValidateNativeResource(*Owner,*Meter,Error)) return C.bInvert;
        return C.Predicate==TEXT("owner_resource_at_least")?Meter->Value>=C.IntegerOperand:Meter->Value<=C.IntegerOperand;
    }
    if (C.Predicate==TEXT("owner_in_reserve")) return Owner->Presence==EOGCombatPresence::Reserve;
    if (C.Predicate == TEXT("team_identity_count_at_least"))
    {
        int32 Count = 0;
        for (const auto& Unit : State.Units)
            if (Unit.TeamIndex == Owner->TeamIndex && Unit.IdentityId == C.ContentOperand && Unit.Presence != EOGCombatPresence::Removed)
                ++Count;
        return Count >= C.IntegerOperand;
    }
    if (C.Predicate==TEXT("skill_is")) return E.SkillId==C.ContentOperand;
    if (C.Predicate==TEXT("owner_has_effect")) return HasNativeEffect(B.OwnerUnitId,C.ContentOperand);
    if (C.Predicate==TEXT("owner_has_effect_family")) return HasNativeEffect(B.OwnerUnitId,C.ContentOperand,true);
    if (C.Predicate==TEXT("source_has_effect")) return HasNativeEffect(E.SourceUnitId,C.ContentOperand);
    if (C.Predicate==TEXT("target_has_effect")) return HasNativeEffect(E.TargetUnitId,C.ContentOperand);
    return false;
}
bool FOGTurnBattle::HasAdmittedReactionExecutor(const FOGCombatUnitState& Owner,const FOGNativePassiveTrigger& Rule,
    const FOGContentId& Action) const
{
    const auto* M=FOGNativeCombatMechanisms::FindForSkill(Owner,Action);
    return Rule.SpecializedActionIds.Contains(Action)?(M && M->AdmitsReaction(Action)):
        (!M && FindNativeAbility(Owner,Action)!=nullptr);
}
FOGEntityId FOGTurnBattle::NativeReactionActionId(const FOGEntityId& BattleId,int64 QueueSequence)
{
    const FString Identity=BattleId.ToString()+FString::Printf(TEXT(":reaction:%lld"),static_cast<long long>(QueueSequence));
    FGuid Guid; FGuid::ParseExact(FMD5::HashAnsiString(*Identity),EGuidFormats::Digits,Guid);
    return FOGEntityId(Guid);
}
bool FOGTurnBattle::SelectNativeReactionTarget(const FOGQueuedTriggeredAction& Q,const FNativePassiveRule& Registered,
    FOGResolvedCombatAction& Action,FString& Error,bool& AuthorityFailed) const
{
    AuthorityFailed=false;
    Action=FOGResolvedCombatAction(); Action.SourceUnitId=Q.OwnerUnitId; Action.SkillId=Q.ActionId;
    Action.InterruptPriority=Registered.Rule.Priority; Action.ActionDelay=0;
    const auto* Owner=FindUnit(Q.OwnerUnitId);
    if (!Owner) { Error=TEXT("Reaction owner is absent."); return false; }
    Action.ActionId=NativeReactionActionId(State.BattleId,Q.QueueSequence);
    FOGEntityId FieldTarget;
    const bool SelectField=Registered.Rule.Target==EOGNativeReactionTarget::FieldOwner ||
        Registered.Rule.Target==EOGNativeReactionTarget::FieldParticipant || Registered.Rule.Target==EOGNativeReactionTarget::FieldAnchor;
    if (SelectField || OGNativeFieldEventEvidence::IsEvent(Q.EventType))
    {
        const auto* Event=Log.GetEvents().FindByPredicate([&](const auto& Entry){return Entry.Sequence==Q.SourceSequence;});
        FOGNativeFieldEventEvidence Evidence;
        if (!HasNativeReactionProof(*Owner,Q.ActionId) || !Event || Event->SourceUnitId!=Q.EventSourceUnitId ||
            Event->TargetUnitId!=Q.EventTargetUnitId || Event->SkillId!=Q.EventSkillId ||
            !OGNativeFieldEventEvidence::Read(*Event,Q.EventType,Evidence,Error))
        { AuthorityFailed=true; if (Error.IsEmpty()) Error=TEXT("The field reaction lost its exact native lifecycle receipt."); return false; }
        if (SelectField)
            FieldTarget=Registered.Rule.Target==EOGNativeReactionTarget::FieldOwner?Evidence.OwnerUnitId:
                Registered.Rule.Target==EOGNativeReactionTarget::FieldAnchor?Evidence.AnchorUnitId:Evidence.ParticipantId;
    }
    if (Registered.Rule.SpecializedActionIds.Contains(Q.ActionId))
    {
        const auto* M=FOGNativeCombatMechanisms::FindForSkill(*Owner,Q.ActionId);
        if (!M || !M->AdmitsReaction(Q.ActionId) || !HasNativeReactionProof(*Owner,Q.ActionId))
        { AuthorityFailed=true; Error=TEXT("Specialized reaction lost its installed authority or queue proof."); return false; }
        const auto Expected=Action.ActionId;
        const auto Result=M->PrepareReaction(*this,Q,Registered.Rule,Action,Error);
        if (Action.ActionId!=Expected || Action.SourceUnitId!=Q.OwnerUnitId || Action.SkillId!=Q.ActionId ||
            Action.InterruptPriority!=Registered.Rule.Priority || Action.ActionDelay!=0 ||
            (FieldTarget.IsValid() && (Action.TargetUnitIds.Num()!=1 || Action.TargetUnitIds[0]!=FieldTarget)))
        { AuthorityFailed=true; Error=TEXT("Specialized reaction adapter changed the admitted action identity or timing."); return false; }
        if (Result!=EOGSpecializedReactionAdmission::Ready)
        {
            AuthorityFailed=Result!=EOGSpecializedReactionAdmission::Unavailable;
            if (Error.IsEmpty()) Error=TEXT("Specialized reaction not admitted for the current causal state.");
            return false;
        }
        return true;
    }
    const auto* Ability=FindNativeAbility(*Owner,Q.ActionId);
    if (!Ability) { AuthorityFailed=true; Error=TEXT("Reaction's registered native ability is absent."); return false; }
    const auto Selection=Registered.Rule.Target;
    if (FieldTarget.IsValid()) Action.TargetUnitIds.Add(FieldTarget);
    else if (Ability->Targets==EOGNativeAbilityTargets::Self || Selection==EOGNativeReactionTarget::Owner)
        Action.TargetUnitIds.Add(Q.OwnerUnitId);
    else if (Selection==EOGNativeReactionTarget::EventSource) Action.TargetUnitIds.Add(Q.EventSourceUnitId);
    else if (Selection==EOGNativeReactionTarget::EventTarget) Action.TargetUnitIds.Add(Q.EventTargetUnitId);
    else if (Selection==EOGNativeReactionTarget::RedirectRecipient)
    {
        const auto* Event=Log.GetEvents().FindByPredicate([&](const auto& Entry)
        { return Entry.Sequence==Q.SourceSequence && Entry.Type==EOGCombatLogEventType::RuleResolved; });
        TSharedPtr<FJsonObject> Data; FString Id; FGuid Guid;
        if (Q.EventType!=TEXT("OnDamageRedirected") || !Event ||
            Event->SourceUnitId!=Q.EventSourceUnitId || Event->TargetUnitId!=Q.EventTargetUnitId || Event->SkillId!=Q.EventSkillId ||
            !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Event->PayloadJson),Data) || !Data ||
            !Data->TryGetStringField(TEXT("redirect_recipient"),Id) || !FGuid::ParseExact(Id,EGuidFormats::DigitsWithHyphensLower,Guid) ||
            !Guid.IsValid() || FOGEntityId(Guid).ToString()!=Id)
        { AuthorityFailed=true; Error=TEXT("The reaction lost the actual recipient retained by its damage-sharing event."); return false; }
        Action.TargetUnitIds.Add(FOGEntityId(Guid));
    }
    else
    {
        const bool Allies=Selection==EOGNativeReactionTarget::LowestHealthAlly;
        const FOGCombatUnitState* Selected=nullptr;
        for (const auto& Unit:State.Units)
        {
            if (!Unit.IsLivingFieldTarget() || ((Unit.TeamIndex==Owner->TeamIndex)!=Allies) ||
                (Unit.UnitEntityId==Owner->UnitEntityId && !Ability->bIncludeSelf)) continue;
            const bool ByHealth=Selection!=EOGNativeReactionTarget::FirstEnemy;
            if (ByHealth && (Unit.Stats.MaxHp.GetSign()<=0 || !Unit.CurrentHp.HasValidExactEncoding() ||
                    !Unit.Stats.MaxHp.HasValidExactEncoding()))
            { AuthorityFailed=true; Error=TEXT("Reaction health ratio has invalid canonical vitality."); return false; }
            if (!Selected) { Selected=&Unit; continue; }

            int32 Order=0;
            if (ByHealth && !FOGLargeNumber::TryCompareProductsExact(Unit.CurrentHp,Selected->Stats.MaxHp,
                    Selected->CurrentHp,Unit.Stats.MaxHp,Order))
            { AuthorityFailed=true; Error=TEXT("Reaction health ratio could not be compared exactly."); return false; }
            if (Order<0 || (Order==0 && Unit.UnitEntityId.ToString()<Selected->UnitEntityId.ToString()))
                Selected=&Unit;
        }
        if (Selected) Action.TargetUnitIds.Add(Selected->UnitEntityId);
    }
    if (Action.TargetUnitIds.IsEmpty() &&
        !(Ability->Targets == EOGNativeAbilityTargets::AllAllies && DoesLeaderReactionReachReserves(*Owner, Action)))
    { Error=TEXT("Reaction has no current eligible target."); return false; }
    return true;
}
bool FOGTurnBattle::ResolveNativeOpeningReactions(FString& Error)
{
    if (!CanBeginRootCombatMutation(Error)) return false;
    for (const auto& Pair:NativePassiveRules)
    {
        const auto* Owner=FindUnit(Pair.Value.OwnerUnitId);
        for (const auto& Action:Pair.Value.Rule.Trigger.ActionIds)
            if (!Owner || !HasAdmittedReactionExecutor(*Owner,Pair.Value.Rule,Action))
            { Error=TEXT("Missing source-bound native passive executor: ")+Action.ToString(); return false; }
    }
    FOGTurnBattle Candidate=*this; Candidate.LastNativeReactions.Reset();
    TGuardValue<bool> CandidateScope(Candidate.bCombatMutationCandidate,true);
    if (!Candidate.ResolveNativeReactions(Error)) return false;
    return CommitCombatCandidate(MoveTemp(Candidate),Error);
}
bool FOGTurnBattle::ResolveNativeReactions(FString& Error,TMap<FString,int32>* RootActivations)
{
    TMap<FString,int32> LocalActivations;
    auto& Activations=RootActivations?*RootActivations:NativeRootActivationBudget?*NativeRootActivationBudget:LocalActivations;
    TSet<FString> AcceptedGroups,RejectedGroups;
    while (true)
    {
        if (!ValidateCombatSequenceAdmission(Error)) return false;
        int32 Index=INDEX_NONE; int32 BestPriority=MIN_int32;
        for (int32 I=0;I<PendingTriggeredActions.Num();++I)
        {
            const auto& Q=PendingTriggeredActions[I];
            const auto* Rule=NativePassiveRules.Find(NativePassiveKey(Q.OwnerUnitId,Q.TriggerId));
            if (Rule && (Index==INDEX_NONE || Rule->Rule.Priority>BestPriority ||
                (Rule->Rule.Priority==BestPriority && Q.QueueSequence<PendingTriggeredActions[Index].QueueSequence)))
            { Index=I; BestPriority=Rule->Rule.Priority; }
        }
        if (Index==INDEX_NONE) break; // Existing external trigger consumers retain their own pending queue.
        const auto Q=PendingTriggeredActions[Index]; PendingTriggeredActions.RemoveAt(Index);
        const auto Registered=NativePassiveRules.FindChecked(NativePassiveKey(Q.OwnerUnitId,Q.TriggerId));
        FOGNativeReactionRecord Record; Record.QueueSequence=Q.QueueSequence; Record.SourceSequence=Q.SourceSequence;
        Record.PassiveSkillId=Registered.PassiveSkillId; Record.TriggerId=Q.TriggerId;
        Record.EventType=Q.EventType; Record.EventSourceUnitId=Q.EventSourceUnitId;
        Record.EventTargetUnitId=Q.EventTargetUnitId; Record.EventSkillId=Q.EventSkillId;
        Record.Action.SourceUnitId=Q.OwnerUnitId; Record.Action.SkillId=Q.ActionId;
        const FString Trigger=NativePassiveKey(Q.OwnerUnitId,Q.TriggerId);
        const FString Group=Trigger+FString::Printf(TEXT("|%lld"),static_cast<long long>(Q.SourceSequence));
        FString Unavailable;
        const auto* Owner=FindUnit(Q.OwnerUnitId);
        if (!Owner)
        { Error=TEXT("The retained native reaction owner is absent."); return false; }
        bool Owned=IsNativePassiveCurrentlyOwned(Q.OwnerUnitId,Registered.PassiveSkillId);
        if (Owned && SkillAuthority && !SkillAuthority(*Owner,Registered.PassiveSkillId,Owned,Error)) return false;
        if (!Owned)
        {
            Record.Outcome=TEXT("passive_grant_no_longer_current");
            LastNativeReactions.Add(MoveTemp(Record));
            if (!CompleteTriggeredActionMutating(Q.QueueSequence,Error)) return false;
            continue;
        }
        if (!HasAdmittedReactionExecutor(*Owner,Registered.Rule,Q.ActionId))
        { Error=TEXT("Missing admitted native reaction executor: ")+Q.ActionId.ToString(); return false; }
        if (Registered.Rule.bRequiresTeamLeader && !IsTurnTeamLeader(*Owner))
        {
            Record.Outcome=TEXT("reaction_owner_not_leader");
            LastNativeReactions.Add(MoveTemp(Record));
            if (!CompleteTriggeredActionMutating(Q.QueueSequence,Error)) return false;
            continue;
        }
        // Use the identical queue-bound source admission for scheduling and
        // subsequent preflight. This includes only the authored own-defeat
        // event before succession, never a forged post-defeat action.
        NativeReactionProof=Q;
        FOGResolvedCombatAction Admission;
        Admission.SourceUnitId=Q.OwnerUnitId; Admission.SkillId=Q.ActionId;
        Admission.InterruptPriority=Registered.Rule.Priority;
        if (!Owner->CanAct() && !AllowsNativeReactionSource(*Owner,Admission))
            Unavailable=TEXT("reaction_owner_unavailable");
        NativeReactionProof.Reset();
        if (!AcceptedGroups.Contains(Group) && !RejectedGroups.Contains(Group))
        {
            auto& OwnerBound=NativeOwnerActivationCounts.FindOrAdd(Trigger);
            const int64 Epoch=NativeOwnerActionEpochs.FindRef(Q.OwnerUnitId);
            if (OwnerBound.Epoch!=Epoch) { OwnerBound.Epoch=Epoch; OwnerBound.Count=0; }
            if (Activations.FindRef(Trigger)>=Registered.Rule.MaximumActivationsPerRoot ||
                (Registered.Rule.MaximumActivationsPerOwnerAction>0 &&
                 OwnerBound.Count>=Registered.Rule.MaximumActivationsPerOwnerAction)) RejectedGroups.Add(Group);
            else
            { AcceptedGroups.Add(Group); ++Activations.FindOrAdd(Trigger);
              if (Registered.Rule.MaximumActivationsPerOwnerAction>0) ++OwnerBound.Count; }
        }
        if (RejectedGroups.Contains(Group))
            Record.Outcome=Registered.Rule.MaximumActivationsPerOwnerAction>0 &&
                NativeOwnerActivationCounts.FindChecked(Trigger).Count>=Registered.Rule.MaximumActivationsPerOwnerAction?
                TEXT("authored_owner_action_activation_limit"):TEXT("authored_root_activation_limit");
        else
        {
            NativeReactionProof=Q;
            FOGResolvedCombatAction Proposal,Expanded;
            if (Unavailable.IsEmpty())
            {
                bool AuthorityFailed=false;
                const bool Selected=SelectNativeReactionTarget(Q,Registered,Proposal,Unavailable,AuthorityFailed);
                bool Validated=false;
                if (Selected)
                {
                    Validated=ValidateResolvedAction(Proposal,Expanded,Unavailable,&AuthorityFailed);
                    // The explicit native adapter already classified readiness.
                    // A subsequent specialized authority/preflight rejection is
                    // never silently converted into a successful skipped root.
                    if (!Validated && Registered.Rule.SpecializedActionIds.Contains(Q.ActionId)) AuthorityFailed=true;
                }
                if (!Selected || !Validated)
                {
                    // Authored Skip handles proven mechanical unavailability, never a
                    // failed canonical authority read. The enclosing root must roll back.
                    if (AuthorityFailed)
                    { NativeReactionProof.Reset(); Error=Unavailable; return false; }
                    if (Unavailable.IsEmpty()) Unavailable=TEXT("Reaction preflight rejected the current target/state.");
                }
            }
            if (Unavailable.IsEmpty())
            {
                if (!ApplyResolvedActionMutating(Expanded,Error)) { NativeReactionProof.Reset(); return false; }
                Record.Action=Expanded; Record.bExecuted=true; Record.Outcome=TEXT("executed");
            }
            else
            {
                Record.Outcome=Unavailable;
                if (Registered.Rule.Unavailable==EOGNativeReactionUnavailable::RejectRootAction)
                { NativeReactionProof.Reset(); Error=Unavailable; return false; }
            }
            NativeReactionProof.Reset();
        }
        LastNativeReactions.Add(MoveTemp(Record));
        if (!CompleteTriggeredActionMutating(Q.QueueSequence,Error)) return false;
    }
    if (bRequireNativeExecutors && !OutstandingTriggeredActionSequences.IsEmpty())
    { Error=TEXT("An existing trigger has no installed automatic native executor; its registration requires a concrete source action binding."); return false; }
    return true;
}

bool FOGTurnBattle::BeginNativeOwnerAction(const FOGEntityId& Unit,FString& Error)
{
    auto& Epoch=NativeOwnerActionEpochs.FindOrAdd(Unit);
    if (Epoch<0 || Epoch==MAX_int64 || NativeOwnerActions.FindRef(Unit)==MAX_int64)
    { Error=TEXT("Native owner action clock exhausted or invalid."); return false; }
    ++Epoch; return true;
}
