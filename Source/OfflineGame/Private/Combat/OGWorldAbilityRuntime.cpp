#include "UObject/Class.h"
#include "Combat/OGTurnBattle.h"
#include "Math/OGCheckedCombatClock.h"
#include "Combat/OGNativeCombatMechanism.h"
#include "Random/OGDeterministicRng.h"
#include "Dom/JsonObject.h"
#include "Misc/SecureHash.h"
#include "Serialization/JsonSerializer.h"

namespace
{
FString WorldKey(const FOGEntityId& Unit,const FOGContentId& Skill)
{ return Unit.ToString()+TEXT("|")+Skill.ToString(); }
bool SetWorldTerminalPayload(const FOGEntityId& ActionId,bool bCompleted,FString& Out)
{
    auto Receipt=MakeShared<FJsonObject>();
    Receipt->SetBoolField(bCompleted?TEXT("world_action_complete"):TEXT("world_cast_cancelled"),true);
    Receipt->SetStringField(TEXT("world_terminal_cast_id"),ActionId.ToString());
    return FJsonSerializer::Serialize(Receipt,TJsonWriterFactory<>::Create(&Out));
}
}
uint64 FOGTurnBattle::BuildWorldCastSeed(const FOGEntityId& Battle,const FOGEntityId& Unit,const FOGContentId& Skill,int64 Sequence)
{
    const FString Text=Battle.ToString()+Unit.ToString()+Skill.ToString()+LexToString(Sequence);
    FTCHARToUTF8 Bytes(*Text); uint64 Hash=14695981039346656037ull;
    for (int32 I=0;I<Bytes.Length();++I) { Hash^=static_cast<uint8>(Bytes.Get()[I]); Hash*=1099511628211ull; }
    return Hash;
}
const FOGWorldAbilitySpecification* FOGTurnBattle::FindWorldAbility(const FOGCombatUnitState& Unit,const FOGContentId& Skill) const
{
    if (FOGNativeCombatMechanisms::FindForSkill(Unit,Skill)) return nullptr;
    const FOGWorldAbilitySpecification* Found=nullptr;
    for (const auto& Pair:WorldAbilities)
        if (Pair.Value.SkillId==Skill && Pair.Value.Matches(Unit))
        {
            if (Found) return nullptr; // Never pick an ambiguous source by map order.
            Found=&Pair.Value;
        }
    return Found;
}
bool FOGTurnBattle::RegisterWorldAbility(const FOGWorldAbilitySpecification& Spec,FString& Error,const FOGContentId& DefinitionId)
{
    if (State.Status!=EOGTurnBattleStatus::Running || !Spec.Validate(Error)) return false;
    const auto& Key=DefinitionId.IsEmpty()?Spec.SkillId:DefinitionId;
    if (!Spec.AcceptsDefinitionId(Key))
    { Error=TEXT("A distinct World staging key requires an explicit source Identity or Version."); return false; }
    bool Used=false;
    for (const auto& Unit:State.Units) if (Spec.Matches(Unit) && CanAdmitNativeAbility(Unit,Spec.SkillId) &&
        !FOGNativeCombatMechanisms::FindForSkill(Unit,Spec.SkillId))
    {
        const auto* Ability=FindNativeAbility(Unit,Spec.SkillId);
        if (!Ability)
        { Error=TEXT("World staging requires an admitted shared ability for this exact source and skill."); return false; }
        if (!Spec.ValidatePackets(*Ability,Error)) return false;
        Used=true;
    }
    if (!Used) { Error=TEXT("World timing has no matching actual ability owner."); return false; }
    if (const auto* Previous=WorldAbilities.Find(Key))
    {
        if (FOGWorldAbilitySpecification::StaticStruct()->CompareScriptStruct(Previous,&Spec,0)) return true;
        Error=TEXT("An admitted World ability cannot change during an encounter."); return false;
    }
    for (const auto& Pair:WorldAbilities)
        if (Pair.Value.OverlapsSourceScope(Spec))
        { Error=TEXT("World ability sources overlap for the same actual skill."); return false; }
    if (!TryAdvanceNativeAbilityRevision()) { Error=TEXT("Native ability revision exhausted."); return false; }
    WorldAbilities.Add(Key,Spec); return true;
}
int64 FOGTurnBattle::GetWorldAbilityReadyAt(const FOGEntityId& Unit,const FOGContentId& Skill) const
{ return WorldAbilityReadyAt.FindRef(WorldKey(Unit,Skill)); }
FOGEntityId FOGTurnBattle::GetUnitWorldCast(const FOGEntityId& Unit) const
{ for (const auto& Pair:WorldCasts) if (Pair.Value.Root.SourceUnitId==Unit) return Pair.Key; return FOGEntityId(); }
bool FOGTurnBattle::ReadWorldCast(const FOGEntityId& Id,FOGWorldAbilityCastView& Out) const
{
    Out=FOGWorldAbilityCastView(); const auto* Cast=WorldCasts.Find(Id); if (!Cast) return false;
    Out.CastId=Id; Out.SourceUnitId=Cast->Root.SourceUnitId; Out.SkillId=Cast->Root.SkillId;
    Out.StartedAtMilliseconds=Cast->StartedAt; Out.EndsAtMilliseconds=Cast->StartedAt+Cast->Specification.DurationMilliseconds;
    Out.CompletedSteps=Cast->CompletedSteps.Num(); Out.bCostsPaid=Cast->bCostsPaid; return true;
}
bool FOGTurnBattle::FilterWorldContacts(const FOGResolvedCombatAction& Root,const TArray<FOGEntityId>& Raw,
    TArray<FOGEntityId>& Out,FString& Error) const
{
    Out.Reset(); Error.Reset(); const auto* Source=FindUnit(Root.SourceUnitId);
    const auto* D=Source?FindNativeAbility(*Source,Root.SkillId):nullptr;
    if (!D || !Source->CanAct() || !IsNativeAbilityAuthorized(*Source,Root.SkillId))
    { Error=TEXT("World contact source has no active admitted owned ability."); return false; }
    const bool Single=D->Targets==EOGNativeAbilityTargets::Self ||
        D->Targets==EOGNativeAbilityTargets::SingleEnemy || D->Targets==EOGNativeAbilityTargets::SingleAlly;
    if (Single && Root.TargetUnitIds.Num()>1)
    { Error=TEXT("World single-target cast has an invalid declared target set."); return false; }
    for (const auto& Id:Raw)
    {
        const auto* Target=FindUnit(Id);
        if (!Target || !IsNativeAbilityTarget(Root,*Source,*Target,*D) ||
            (Single && !Root.TargetUnitIds.IsEmpty() && Id!=Root.TargetUnitIds[0])) continue;
        Out.AddUnique(Id);
    }
    // Canonicalize before choosing a free-aim single contact. Overlap/hit
    // enumeration order cannot select a different target or packet RNG order.
    Out.Sort([](const auto& A,const auto& B){return A.ToString()<B.ToString();});
    if (Single && Out.Num()>1) Out.SetNum(1);
    return true;
}

bool FOGTurnBattle::SetExecutionMode(EOGCombatExecutionMode Mode,FString& Error)
{
    if (!CanBeginRootCombatMutation(Error)) return false;
    FOGTurnBattle Candidate=*this;
    TGuardValue<bool> CandidateScope(Candidate.bCombatMutationCandidate,true);
    if (!Candidate.SetExecutionModeMutating(Mode,Error)) return false;
    return CommitCombatCandidate(MoveTemp(Candidate),Error);
}
bool FOGTurnBattle::BindWorldTransitionTurnSlots(FString& Error)
{
    // A prior Turn phase may have relocated a participant. Preserve valid
    // occupied slots rather than silently reshuffling a recovered formation.
    TMap<int32,TSet<int32>> Occupied;
    for (const auto& Unit:State.Units)
        if (Unit.CanAct() && Unit.OccupiedLaneIndex!=INDEX_NONE)
        {
            auto& Slots=Occupied.FindOrAdd(Unit.TeamIndex);
            if (Unit.OccupiedLaneIndex<0 || Unit.OccupiedLaneIndex>=FOGTurnTeamState::MaxLaneCount ||
                !HasAuthoredTurnLane(Unit.TeamIndex,Unit.OccupiedLaneIndex) || Slots.Contains(Unit.OccupiedLaneIndex))
            { Error=TEXT("Existing Turn slots conflict at the World phase boundary."); return false; }
            Slots.Add(Unit.OccupiedLaneIndex);
        }
    TArray<TPair<int32,int32>> Assignments;
    for (int32 Index=0;Index<State.Units.Num();++Index)
    {
        const auto& Unit=State.Units[Index];
        if (!Unit.CanAct() || Unit.OccupiedLaneIndex!=INDEX_NONE) continue;
        const auto* Team=FindTeam(Unit.TeamIndex);
        const auto* Origin=Team?Team->Lanes.FindByPredicate([&](const auto& Lane)
        { return Lane.OrderedUnitIds.Contains(Unit.UnitEntityId); }):nullptr;
        auto& Slots=Occupied.FindOrAdd(Unit.TeamIndex);
        if (!Origin || Slots.Contains(Origin->LaneIndex))
        { Error=TEXT("World participant has no unambiguous authored Turn slot."); return false; }
        Slots.Add(Origin->LaneIndex);
        Assignments.Emplace(Index,Origin->LaneIndex);
    }
    for (const auto& Assignment:Assignments)
        State.Units[Assignment.Key].OccupiedLaneIndex=Assignment.Value;
    // World party reserves become eligible for their authored Turn lanes.
    // Keep occupied slots, and use the same timed entry and native passives as
    // ordinary succession instead of resetting vitality or action value.
    for (const auto& Team:State.Teams)
    {
        TArray<int32> Lanes;
        for (const auto& Lane:Team.Lanes) Lanes.Add(Lane.LaneIndex);
        Lanes.Sort();
        for (const int32 Index:Lanes)
        {
            if (IsBattlefieldLaneOccupied(Team.TeamIndex,Index)) continue;
            const auto* Lane=Team.Lanes.FindByPredicate([&](const auto& L){return L.LaneIndex==Index;});
            for (const auto& Id:Lane->OrderedUnitIds)
            {
                auto* Reserve=FindMutableUnit(Id);
                if (!Reserve || !Reserve->IsAlive() || Reserve->Presence!=EOGCombatPresence::Reserve) continue;
                if (!PromoteIntoLane(*Reserve,Index,TEXT("world_phase_entry"),Error)) return false;
                break;
            }
        }
    }
    return true;
}
bool FOGTurnBattle::SetExecutionModeMutating(EOGCombatExecutionMode Mode,FString& Error)
{
    Error.Reset();
    if (State.Status!=EOGTurnBattleStatus::Running || !WorldCasts.IsEmpty() ||
        !OutstandingTriggeredActionSequences.IsEmpty() || static_cast<uint8>(Mode)>static_cast<uint8>(EOGCombatExecutionMode::World))
    { Error=TEXT("Combat mode changes require a running encounter at a completed action boundary."); return false; }
    if (State.ExecutionMode==EOGCombatExecutionMode::World && Mode!=State.ExecutionMode)
    {
        const int64 NextWorldEffect=GetNextNativeWorldEffectTime();
        if (NextWorldEffect>=0 && NextWorldEffect<=State.WorldElapsedMilliseconds)
        { Error=TEXT("Resolve already-due World effect events before changing combat mode."); return false; }
    }
    if (Mode==EOGCombatExecutionMode::World)
    {
        for (const auto& Pair:NativeEffectDefinitions) if (!ValidateNativeWorldEffectTiming(Pair.Value,Error)) return false;
        for (const auto& Unit:State.Units)
        {
            if (!Unit.CanAct()) continue;
            TArray<FOGContentId> Skills=Unit.SkillSet.ActiveSkills; Skills.Append(Unit.SkillSet.GetUltimateSkills());
            for (const auto& Skill:Skills)
            {
                if (!FindWorldAbility(Unit,Skill)) { Error=TEXT("Missing exact World staging for owned skill: ")+Skill.ToString(); return false; }
            }
        }
    }
    if (State.ExecutionMode==Mode) return true;
    // Only the original accepted source can authorize conversion. Exact
    // fractional progress survives every return to either native clock.
    if (!ConvertNativeCooldownClocks(Mode,Error) || !ConvertNativeEffectClocks(Mode,Error)) return false;
    LastNativeReactions.Reset();
    if (Mode==EOGCombatExecutionMode::Turn)
    {
        TArray<FOGEntityId> Requests; State.WorldWithdrawalRequests.GetKeys(Requests);
        Requests.Sort([](const auto& A,const auto& B){return A.ToString()<B.ToString();});
        for (const auto& Id:Requests) if (!CancelWorldWithdrawalMutating(Id,Error)) return false;
    }
    const auto Previous=State.ExecutionMode; State.ExecutionMode=Mode;
    if (Mode==EOGCombatExecutionMode::World && !State.WorldPartyMembers.IsEmpty())
    {
        for (const auto& Id:State.WorldPartyMembers)
            if (auto* Member=FindMutableUnit(Id); Member && Member->IsAlive() && Member->Presence!=EOGCombatPresence::Removed)
                Member->Presence=Id==State.WorldPartyControlledId?EOGCombatPresence::Active:EOGCombatPresence::Reserve;
        if (!ResolveWorldPartyDefeatFallback(Error)) { State.ExecutionMode=Previous; return false; }
    }
    if (Mode==EOGCombatExecutionMode::Turn && (!BindWorldTransitionTurnSlots(Error) || !ValidateInitialState(Error,true)))
    { State.ExecutionMode=Previous; return false; }
    if (!TryAdvanceNativeAbilityRevision()) { Error=TEXT("Native ability revision exhausted."); return false; }
    if (Mode==EOGCombatExecutionMode::Turn)
    {
        FlushTriggerRuntimeQueueToBattleQueue();
        if (!ResolveNativeReactions(Error) || !ResolvePendingReplacementsMutating(Error) || !ResolveNativeReactions(Error)) return false;
    }
    if (!ReconcileWorldProjectilesMutating(Error)) return false;
    NativePhaseStartSequence=Log.GetNextSequence();
    return true;
}
bool FOGTurnBattle::CanBeginWorldAbility(const FOGResolvedCombatAction& Root,FString& Error) const
{
    Error.Reset(); const auto* Source=FindUnit(Root.SourceUnitId);
    if (WorldDeliveryRoots.Contains(Root.ActionId))
    { Error=TEXT("This source action still owns its original independently flying delivery history."); return false; }
    const auto* Spec=Source?FindWorldAbility(*Source,Root.SkillId):nullptr;
    TArray<FOGEntityId> GuidanceTargets;
    if (Spec && !Spec->ReadGuidanceTargets(Root.TargetUnitIds,GuidanceTargets,Error)) return false;
    if (Source && Source->Presence==EOGCombatPresence::Reserve && Spec && Spec->bPartyAssist)
        return CanBeginWorldPartyAssist(Root,Error);
    if (State.Status!=EOGTurnBattleStatus::Running || State.ExecutionMode!=EOGCombatExecutionMode::World ||
        !Root.ActionId.IsValid() || WorldCasts.Contains(Root.ActionId) || !Source || !Source->CanAct() || !Spec ||
        !IsNativeAbilityAuthorized(*Source,Root.SkillId) || Root.InterruptPriority!=0 ||
        GetUnitWorldCast(Source->UnitEntityId).IsValid() || !OutstandingTriggeredActionSequences.IsEmpty() ||
        Spec->DurationMilliseconds>MAX_int64-State.WorldElapsedMilliseconds ||
        Spec->CooldownMilliseconds>MAX_int64-State.WorldElapsedMilliseconds)
    { Error=TEXT("No ready real World ability owner/staging or another cast is active."); return false; }
    FOGTurnBattle Preview=*this; Preview.WorldExecutionProof=Root;
    return Preview.ValidateNativeAbility(Root,*Preview.FindMutableUnit(Root.SourceUnitId),Error);
}
bool FOGTurnBattle::BeginWorldAbility(const FOGResolvedCombatAction& Root,FString& Error)
{
    if (!CanBeginRootCombatMutation(Error)) return false;
    if (!CanBeginWorldAbility(Root,Error)) return false;
    if (!Log.CanAppend())
    { Error=TEXT("Combat journal sequence exhausted before the World cast."); return false; }
    const auto* Spec=FindWorldAbility(*FindUnit(Root.SourceUnitId),Root.SkillId);
    TArray<FOGEntityId> GuidanceTargets;
    if (!Spec->ReadGuidanceTargets(Root.TargetUnitIds,GuidanceTargets,Error)) return false;
    FOGTurnBattle Candidate=*this; Candidate.LastNativeReactions.Reset();
    TGuardValue<bool> CandidateScope(Candidate.bCombatMutationCandidate,true);
    if (const auto* Owner=Candidate.FindUnit(Root.SourceUnitId); Owner && Owner->Presence==EOGCombatPresence::Reserve)
        if (!Candidate.PrepareWorldPartyAssist(Root,Error)) return false;
    if (!Candidate.BeginNativeOwnerAction(Root.SourceUnitId,Error)) return false;
    FWorldCast Cast; Cast.Root=Root; Cast.Specification=*Spec; Cast.StartedAt=State.WorldElapsedMilliseconds;
    const int64 SeedSequence=Log.GetNextSequence();
    Cast.Seed=BuildWorldCastSeed(State.BattleId,Root.SourceUnitId,Root.SkillId,SeedSequence);
    auto* Owner=Candidate.FindMutableUnit(Root.SourceUnitId);
    Cast.AcceptedVersion=Owner->SkillSet.CurrentForm;
    const auto* Ability=Candidate.FindNativeAbility(*Owner,Root.SkillId);
    if (!Ability) { Error=TEXT("Accepted World cast has no exact native definition."); return false; }
    Cast.AcceptedAbilityKey=NativeAbilityStorageKey(*Ability);
    if (Spec->CostTiming==EOGWorldAbilityCostTiming::AcceptedStart)
    {
        FOGDeterministicRng Rng(Cast.Seed);
        if (!Candidate.SpendNativeAbilityCosts(Root,*Owner,Error) ||
            !Candidate.ExecuteNativeEffects(Root,true,Rng,Error,1) ||
            !Candidate.HasCurrentWorldCastAbility(Cast,*Owner,Error) ||
            !Candidate.ValidateNativePacketCapabilities(*Owner,Root.SkillId,Error)) return false;
        Cast.bCostsPaid=true;
    }
    Candidate.WorldCasts.Add(Root.ActionId,Cast);
    Candidate.WorldAbilityReadyAt.Add(WorldKey(Root.SourceUnitId,Root.SkillId),State.WorldElapsedMilliseconds+Spec->CooldownMilliseconds);
    if (!Candidate.ArmNativeCooldownClock(Root,*Owner,*Ability,Cast.AcceptedVersion,
        Candidate.NativeOwnerActions.FindRef(Root.SourceUnitId),Error)) return false;
    FOGCombatLogEvent Event; Event.Type=EOGCombatLogEventType::ActionDeclared; Event.SourceUnitId=Root.SourceUnitId;
    Event.SkillId=Root.SkillId; Event.AcceptedSkillVersionId=Cast.AcceptedVersion;
    auto Receipt=MakeShared<FJsonObject>();
    Receipt->SetBoolField(TEXT("world_cast"),true);
    Receipt->SetStringField(TEXT("action_id"),Root.ActionId.ToString());
    Receipt->SetStringField(TEXT("seed_sequence_exact"),LexToString(SeedSequence));
    Receipt->SetStringField(TEXT("started_at_ms_exact"),LexToString(Cast.StartedAt));
    Receipt->SetStringField(TEXT("accepted_native_ability_key"),Cast.AcceptedAbilityKey);
    if (!GuidanceTargets.IsEmpty())
    {
        TArray<TSharedPtr<FJsonValue>> TargetValues;
        for (const auto& Target:GuidanceTargets) TargetValues.Add(MakeShared<FJsonValueString>(Target.ToString()));
        Receipt->SetArrayField(TEXT("guided_target_ids"),TargetValues);
    }
    if (!FJsonSerializer::Serialize(Receipt,TJsonWriterFactory<>::Create(&Event.PayloadJson)))
    { Error=TEXT("Cannot write the accepted World cast seed witness."); return false; }
    Candidate.Log.Append(MoveTemp(Event));
    // Authored accepted-start effects queue native events before the first
    // contact. Resolve those under this cast's existing root before publish.
    Candidate.FlushTriggerRuntimeQueueToBattleQueue();
    if (!Candidate.ResolveNativeReactions(Error,&Candidate.WorldCasts.FindChecked(Root.ActionId).Activations)) return false;
    return CommitCombatCandidate(MoveTemp(Candidate),Error);
}
bool FOGTurnBattle::ApplyWorldAbilityStep(const FOGEntityId& Id,int32 StepIndex,const TArray<FOGEntityId>& Contacts,FString& Error)
{
    if (!CanBeginRootCombatMutation(Error)) return false;
    const auto* Current=WorldCasts.Find(Id);
    if (State.Status!=EOGTurnBattleStatus::Running || State.ExecutionMode!=EOGCombatExecutionMode::World || !Current || !Current->Specification.Steps.IsValidIndex(StepIndex) || Current->CompletedSteps.Contains(StepIndex) || Current->DispatchedProjectileSteps.Contains(StepIndex))
    { Error=TEXT("World impact step is absent or was already committed."); return false; }
    const auto& Step=Current->Specification.Steps[StepIndex];
    if (State.WorldElapsedMilliseconds<Current->StartedAt+Step.OpensAtMilliseconds ||
        (!Contacts.IsEmpty() && (State.WorldElapsedMilliseconds>Current->StartedAt+Current->Specification.DurationMilliseconds ||
         (Step.ClosesAtMilliseconds>Step.OpensAtMilliseconds && State.WorldElapsedMilliseconds>Current->StartedAt+Step.ClosesAtMilliseconds))))
    { Error=TEXT("World impact is outside its accepted cast lifetime."); return false; }
    FOGTurnBattle Candidate=*this; Candidate.LastNativeReactions.Reset();
    TGuardValue<bool> CandidateScope(Candidate.bCombatMutationCandidate,true);
    auto& Cast=Candidate.WorldCasts.FindChecked(Id); auto* Source=Candidate.FindMutableUnit(Cast.Root.SourceUnitId);
    if (!Source || !Source->CanAct()) { Error=TEXT("World impact source is no longer active."); return false; }
    FOGResolvedCombatAction Action=Cast.Root; Action.TargetUnitIds=Contacts;
    TSet<FOGEntityId> Unique;
    for (const auto& Target:Contacts)
    {
        if (Unique.Contains(Target)) { Error=TEXT("Duplicate physical impact target."); return false; }
        Unique.Add(Target);
    }
    if (!Contacts.IsEmpty())
    {
        // Enforce the accepted cast's target lock here as well as in physical
        // contact collection; direct callers cannot retarget a single cast.
        TArray<FOGEntityId> ValidatedContacts;
        if (!Candidate.FilterWorldContacts(Cast.Root,Contacts,ValidatedContacts,Error)) return false;
        if (ValidatedContacts.Num()!=Contacts.Num())
        { Error=TEXT("World impact contains an ineligible or undeclared physical target."); return false; }
        Action.TargetUnitIds=MoveTemp(ValidatedContacts);
        Candidate.WorldExecutionProof=Action;
        if (!Candidate.HasCurrentWorldCastAbility(Cast,*Source,Error) ||
            !Candidate.ValidateNativeAbility(Action,*Source,Error)) return false;
        FOGDeterministicRng Rng(Cast.Seed^(static_cast<uint64>(StepIndex+1)*0x9e3779b97f4a7c15ull));
        if (!Cast.bCostsPaid)
        {
            if (!Candidate.SpendNativeAbilityCosts(Action,*Source,Error) ||
                !Candidate.ExecuteNativeEffects(Action,true,Rng,Error,1)) return false;
            Cast.bCostsPaid=true;
        }
        const auto* Accepted=Candidate.FindAcceptedWorldCastAbility(Cast,*Source);
        if (!Accepted) { Error=TEXT("World contact lost its accepted recipient effect terms."); return false; }
        auto BeforeTargets=Action; BeforeTargets.TargetUnitIds.Reset();
        for (const auto& Target:Action.TargetUnitIds)
        {
            if (Accepted->bAllowReturnedRecipientEffects && Cast.TransferredContactTargets.Contains(Target)) continue;
            Cast.ContactTargets.AddUnique(Target);
            if (!Cast.BeforeEffectTargets.Contains(Target)) { Cast.BeforeEffectTargets.Add(Target); BeforeTargets.TargetUnitIds.Add(Target); }
        }
        if (!Candidate.HasCurrentWorldCastAbility(Cast,*Source,Error) ||
            (!BeforeTargets.TargetUnitIds.IsEmpty() && !Candidate.ExecuteNativeEffects(BeforeTargets,true,Rng,Error,2))) return false;
        if (!Candidate.HasCurrentWorldCastAbility(Cast,*Source,Error) ||
            !Candidate.ValidateNativePacketCapabilities(*Source,Action.SkillId,Error) ||
            !Candidate.ExecuteNativePacketSlices(Action,*Source,Step.Packets,Rng,Error)) return false;
        Cast.bHadContact=true;
        Candidate.WorldExecutionProof.Reset();
    }
    Cast.CompletedSteps.Add(StepIndex);
    // A contact at the exact end of a cast must settle its reactions just
    // like an earlier contact, before terminal effects, grants or completion.
    Candidate.FlushTriggerRuntimeQueueToBattleQueue();
    if (!Candidate.ResolveNativeReactions(Error,&Cast.Activations)) return false;
    const auto* SettledCast=Candidate.WorldCasts.Find(Id);
    if (SettledCast && Candidate.WorldCastDispatchComplete(*SettledCast) &&
        Candidate.State.WorldElapsedMilliseconds>=SettledCast->StartedAt+SettledCast->Specification.DurationMilliseconds)
    {
        const auto* ActingSource=Candidate.FindUnit(SettledCast->Root.SourceUnitId);
        if (!ActingSource || !ActingSource->CanAct())
        {
            if (!Candidate.CancelWorldAbilityMutating(Id,Error)) return false;
        }
        else if (!Candidate.FinishWorldAbility(Id,Error)) return false;
    }
    return CommitCombatCandidate(MoveTemp(Candidate),Error);
}
bool FOGTurnBattle::CompleteWorldOwnerAction(const FOGResolvedCombatAction& Root,FString& Error,bool bCompletedCast,
    TMap<FString,int32>* RootActivations,const FOGContentId& AcceptedVersion)
{
    auto& Count=NativeOwnerActions.FindOrAdd(Root.SourceUnitId);
    if (Count==MAX_int64) { Error=TEXT("Owner action clock exhausted."); return false; }
    ++Count;
    if (!ProcessNativeEffectOwnerAction(Root,AcceptedVersion,bCompletedCast,Error)) return false;
    FOGCombatLogEvent Event; Event.Type=EOGCombatLogEventType::ActionResolved; Event.SourceUnitId=Root.SourceUnitId;
    Event.SkillId=Root.SkillId;
    if (bCompletedCast)
    {
        Event.AcceptedSkillVersionId=AcceptedVersion;
        if (!SetWorldTerminalPayload(Root.ActionId,true,Event.PayloadJson))
        { Error=TEXT("Cannot write the completed World cast evidence."); return false; }
    }
    else Event.PayloadJson=TEXT("{\"world_action_cancelled_owner_action\":true}");
    const int64 Sequence=Log.GetNextSequence(); Log.Append(MoveTemp(Event));
    if (bCompletedCast) RecordNativeCompletedSkill(Root,Sequence,AcceptedVersion);
    QueueTriggerEvent(TEXT("OnActionResolved"),Root.SourceUnitId,Root.TargetUnitIds.IsEmpty()?FOGEntityId():Root.TargetUnitIds[0],Root.SkillId,Sequence);
    QueueTriggerEvent(TEXT("OnOwnerActionEnd"),Root.SourceUnitId,Root.SourceUnitId,Root.SkillId,Sequence);
    FlushTriggerRuntimeQueueToBattleQueue(); return ResolveNativeReactions(Error,RootActivations) && ResolvePendingReplacementsMutating(Error);
}
bool FOGTurnBattle::FinishWorldAbility(const FOGEntityId& Id,FString& Error)
{
    const auto* Found=WorldCasts.Find(Id); if (!Found) return true;
    if (State.WorldElapsedMilliseconds<Found->StartedAt+Found->Specification.DurationMilliseconds ||
        !WorldCastDispatchComplete(*Found))
    { Error=TEXT("World cast still has uncompleted impact/recovery intervals."); return false; }
    const auto* CurrentSource=FindUnit(Found->Root.SourceUnitId);
    if (!CurrentSource || !CurrentSource->CanAct()) return CancelWorldAbilityMutating(Id,Error);
    if (CurrentSource && CurrentSource->CanAct())
    {
        const auto* Accepted=FindAcceptedWorldCastAbility(*Found,*CurrentSource);
        if (!Accepted) { Error=TEXT("Held World cast has no proven native definition."); return false; }
        bool Allowed=false;
        if (!QueryNativeCapabilities(*CurrentSource,Accepted->RequiredSourceCapabilities,Allowed,Error)) return false;
        // A proven physical capability loss uses the existing authored cancellation contract.
        // Unavailable canonical authority, by contrast, must not commit a cancellation or grant.
        if (!Allowed) return CancelWorldAbilityMutating(Id,Error);
        if (!HasCurrentWorldCastAbility(*Found,*CurrentSource,Error)) return false;
    }
    const auto Cast=*Found; WorldCasts.Remove(Id);
    {
    TGuardValue<bool> DeliverySettlement(bSettlingIndependentDelivery,
        bSettlingIndependentDelivery || !Cast.DispatchedProjectileSteps.IsEmpty());
    if (!RetainWorldDeliveryRoot(Cast,true,Error)) return false;
    auto* Source=FindMutableUnit(Cast.Root.SourceUnitId);
    if (!Source) { Error=TEXT("Completed World action lost its canonical original owner."); return false; }
    auto Root=Cast.Root; Root.TargetUnitIds=Cast.ContactTargets;
    if (Cast.bCostsPaid && (Cast.DispatchedProjectileSteps.IsEmpty() ||
        Cast.Specification.IndependentDeliverySettlement==EOGWorldDeliverySettlement::SourceActionEnd))
    {
        FOGDeterministicRng Rng(Cast.Seed^0xd1b54a32d192ed03ull);
        if (!ExecuteNativeEffects(Root,false,Rng,Error) || !HasCurrentWorldCastAbility(Cast,*Source,Error) ||
            !GrantNativeAbilityResources(Root,*Source,Error)) return false;
    }
    auto Activations=Cast.Activations;
    if (!CompleteWorldOwnerAction(Root,Error,true,&Activations,Cast.AcceptedVersion)) return false;
    if (auto* Retained=WorldDeliveryRoots.Find(Id)) Retained->Cast.Activations=MoveTemp(Activations);
    if (!SettleWorldDeliveryRoot(Id,Error) || !RetireWorldPartyAssist(Id,Error) || !ResolvePendingReplacementsMutating(Error)) return false;
    }
    return ResolvePendingReplacementsMutating(Error);
}
bool FOGTurnBattle::CancelWorldAbilityMutating(const FOGEntityId& Id,FString& Error)
{
    const auto* Found=WorldCasts.Find(Id); if (!Found) return true;
    const auto Cast=*Found; WorldCasts.Remove(Id); auto* Owner=FindMutableUnit(Cast.Root.SourceUnitId);
    if (!RetainWorldDeliveryRoot(Cast,false,Error)) return false;
    FOGCombatLogEvent Cancelled; Cancelled.Type=EOGCombatLogEventType::ActionResolved;
    Cancelled.SourceUnitId=Cast.Root.SourceUnitId; Cancelled.SkillId=Cast.Root.SkillId;
    if (!SetWorldTerminalPayload(Cast.Root.ActionId,false,Cancelled.PayloadJson))
    { Error=TEXT("Cannot write the cancelled World cast evidence."); return false; }
    Log.Append(MoveTemp(Cancelled));
    if (Cast.bCostsPaid && Cast.Specification.bRefundCostsOnCancel)
    {
        if (!Owner) { Error=TEXT("Cancelled cast lost its admitted resource owner."); return false; }
        const auto* Ability=FindAcceptedWorldCastAbility(Cast,*Owner);
        if (!Ability) { Error=TEXT("Cancelled cast lost its admitted resource contract."); return false; }
        for (const auto& Cost:Ability->ResourceCosts)
        {
            auto* Resource=Owner->BattleResources.FindByPredicate([&](const auto& R){return R.ResourceId==Cost.ResourceId;});
            if (!Resource || !ValidateNativeResource(*Owner,*Resource,Error))
            { Error=TEXT("Cancelled cast lost its admitted resource owner."); return false; }
            Resource->Value=Cost.Amount>Resource->Maximum-Resource->Value?Resource->Maximum:Resource->Value+Cost.Amount;
        }
    }
    if (!RetireWorldPartyAssist(Id,Error)) return false;
    if (Cast.Specification.bCancelledCastCountsAsOwnerAction && Owner && Owner->CanAct())
    {
        auto Activations=Cast.Activations;
        if (!CompleteWorldOwnerAction(Cast.Root,Error,false,&Activations,Cast.AcceptedVersion)) return false;
        if (auto* Retained=WorldDeliveryRoots.Find(Id)) Retained->Cast.Activations=MoveTemp(Activations);
    }
    else
    {
        // A start/impact application on this unique in-flight owner may
        // have excluded the applying ordinary action. If that action did
        // not count, the next real completion must not be excluded too.
        const auto Frontier=NativeOwnerActions.FindRef(Cast.Root.SourceUnitId);
        for (auto& Holder:State.Units)
            for (auto& Instance:Holder.NativeEffects)
                if (Instance.ClockUnitId==Cast.Root.SourceUnitId && Instance.AppliedAtOwnerAction>Frontier)
                {
                    if (Instance.AppliedAtOwnerAction-Frontier!=1)
                    { Error=TEXT("The cancelled owner action left an inconsistent effect frontier."); return false; }
                    Instance.AppliedAtOwnerAction=Frontier;
                }
    }
    return SettleWorldDeliveryRoot(Id,Error) && ResolvePendingReplacementsMutating(Error);
}
bool FOGTurnBattle::CancelWorldAbility(const FOGEntityId& Id,FString& Error)
{
    if (!CanBeginRootCombatMutation(Error)) return false;
    FOGTurnBattle Candidate=*this; Candidate.LastNativeReactions.Reset();
    TGuardValue<bool> CandidateScope(Candidate.bCombatMutationCandidate,true);
    if (!Candidate.CancelWorldAbilityMutating(Id,Error)) return false;
    return CommitCombatCandidate(MoveTemp(Candidate),Error);
}
bool FOGTurnBattle::AdvanceWorldCombatClock(int64 Target,FString& Error)
{
    if (!CanBeginRootCombatMutation(Error)) return false;
    if (State.ExecutionMode!=EOGCombatExecutionMode::World || State.Status!=EOGTurnBattleStatus::Running ||
        Target<State.WorldElapsedMilliseconds) { Error=TEXT("World combat clock must advance monotonically in a live World encounter."); return false; }
    FOGTurnBattle Candidate=*this; Candidate.LastNativeReactions.Reset();
    TGuardValue<bool> CandidateScope(Candidate.bCombatMutationCandidate,true);
    // Bounded catch-up preserves the unconsumed elapsed time in GameCore; no periodic packets are dropped.
    constexpr int32 MaximumEventsPerAdvance=2048;
    for (int32 EventIndex=0;EventIndex<MaximumEventsPerAdvance && Candidate.State.Status==EOGTurnBattleStatus::Running;++EventIndex)
    {
        if (!Candidate.ReconcileWorldProjectilesMutating(Error)) return false;
        TArray<FOGEntityId> CastIds; Candidate.WorldCasts.GetKeys(CastIds);
        CastIds.Sort([](const auto& A,const auto& B){return A.ToString()<B.ToString();});
        FOGEntityId ReadyCast; int64 NextCast=0;
        TSet<FOGEntityId> RevokedCasts;
        for (const auto& Id:CastIds)
        {
            const auto& Cast=Candidate.WorldCasts.FindChecked(Id);
            const auto* Owner=Candidate.FindUnit(Cast.Root.SourceUnitId);
            bool Allowed=true;
            if (Owner && Owner->CanAct())
                if (const auto* Accepted=Candidate.FindAcceptedWorldCastAbility(Cast,*Owner))
                    if (!Candidate.QueryNativeCapabilities(*Owner,Accepted->RequiredSourceCapabilities,Allowed,Error)) return false;
            if (!Allowed) RevokedCasts.Add(Id);
            // A proven loss interrupts an in-flight cast even when not all contacts arrived.
            // Unknown authority aborts this candidate instead of inventing completion or cancellation.
            const bool bInterrupted=!Owner || !Owner->CanAct() || !Allowed;
            if (!bInterrupted && !Candidate.WorldCastDispatchComplete(Cast)) continue;
            const int64 Due=bInterrupted?Candidate.State.WorldElapsedMilliseconds:
                Cast.StartedAt+Cast.Specification.DurationMilliseconds;
            if (!ReadyCast.IsValid() || Due<NextCast) { ReadyCast=Id; NextCast=Due; }
        }
        const int64 NextEffect=Candidate.GetNextNativeWorldEffectTime();
        const int64 NextProjectile=Candidate.GetNextWorldProjectileTime();
        const bool bHasEffect=NextEffect>=0;
        const bool bHasCast=ReadyCast.IsValid();
        // MAX_int64 is a valid authored deadline, not a missing-event marker.
        if (!bHasEffect && !bHasCast && NextProjectile<0)
        { if (!Candidate.AdvanceNativeWorldEffectFrontier(Target,Error)) return false; break; }
        const bool bEffectFirst=bHasEffect && (!bHasCast || NextEffect<=NextCast) &&
            (NextProjectile<0 || NextEffect<=NextProjectile);
        const bool bProjectileFirst=NextProjectile>=0 && !bEffectFirst && (!bHasCast || NextProjectile<=NextCast);
        const int64 Next=bEffectFirst?NextEffect:bProjectileFirst?NextProjectile:NextCast;
        if (Next>Target)
        { if (!Candidate.AdvanceNativeWorldEffectFrontier(Target,Error)) return false; break; }
        if (!Candidate.AdvanceNativeWorldEffectFrontier(FMath::Max(Candidate.State.WorldElapsedMilliseconds,Next),Error)) return false;
        if (bEffectFirst)
        { if (!Candidate.ProcessNativeWorldEffectClock(Next,Error)) return false; }
        else if (bProjectileFirst)
        { if (!Candidate.ReconcileWorldProjectilesMutating(Error)) return false; }
        else
        {
            const auto* Cast=Candidate.WorldCasts.Find(ReadyCast);
            const auto* Owner=Cast?Candidate.FindUnit(Cast->Root.SourceUnitId):nullptr;
            if (!Owner || !Owner->CanAct() || RevokedCasts.Contains(ReadyCast))
            { if (!Candidate.CancelWorldAbilityMutating(ReadyCast,Error)) return false; }
            else if (!Candidate.FinishWorldAbility(ReadyCast,Error)) return false;
        }
    }
    if (!Candidate.ReconcileWorldProjectilesMutating(Error)) return false;
    if (Candidate.Log.GetNextSequence()==Log.GetNextSequence()) Candidate.LastNativeReactions=LastNativeReactions;
    return CommitCombatCandidate(MoveTemp(Candidate),Error);
}

bool FOGTurnBattle::IsWorldDamagingStep(const FOGCombatUnitState& Unit,const FOGContentId& Skill,int32 Step) const
{
    const auto* World=FindWorldAbility(Unit,Skill); const auto* Ability=FindNativeAbility(Unit,Skill);
    if (!World || !Ability || !World->Steps.IsValidIndex(Step) || World->Steps[Step].bIgnoreDodgeInvulnerability) return false;
    for (const auto& Slice:World->Steps[Step].Packets)
        if (Ability->Packets.IsValidIndex(Slice.PacketIndex) && Ability->Packets[Slice.PacketIndex].Effect==EOGNativeAbilityEffect::Damage) return true;
    return false;
}
