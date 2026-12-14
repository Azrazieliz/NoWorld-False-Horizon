#include "Combat/OGTurnBattle.h"
#include "Math/OGCheckedCombatClock.h"
#include "Combat/OGNativeCombatMechanism.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonSerializer.h"

namespace
{
int32 CountActiveForTeam(
    const TArray<FOGCombatUnitState>& Units,
    int32 TeamIndex)
{
    int32 Count = 0;
    for (const FOGCombatUnitState& Unit : Units)
    {
        if (Unit.TeamIndex == TeamIndex &&
            Unit.Presence == EOGCombatPresence::Active &&
            Unit.IsAlive())
        {
            ++Count;
        }
    }
    return Count;
}
}

bool FOGTurnBattle::Initialize(
    const FOGTurnBattleState& InitialState,
    FString& OutError)
{
    return Initialize(
        InitialState,
        TArray<FOGCombatTriggerBinding>(),
        FOGCombatConditionEvaluator(),
        FOGIdentityExclusivityContext(),
        FOGRankSuppressionResolver(),
        OutError);
}

bool FOGTurnBattle::Initialize(
    const FOGTurnBattleState& InitialState,
    TArray<FOGCombatTriggerBinding> TriggerBindings,
    FOGCombatConditionEvaluator ConditionEvaluator,
    FString& OutError)
{
    return Initialize(
        InitialState,
        MoveTemp(TriggerBindings),
        MoveTemp(ConditionEvaluator),
        FOGIdentityExclusivityContext(),
        FOGRankSuppressionResolver(),
        OutError);
}

bool FOGTurnBattle::Initialize(
    const FOGTurnBattleState& InitialState,
    TArray<FOGCombatTriggerBinding> TriggerBindings,
    FOGCombatConditionEvaluator ConditionEvaluator,
    FOGIdentityExclusivityContext InIdentityContext,
    FOGRankSuppressionResolver InRankResolver,
    FString& OutError)
{
    return Initialize(InitialState,MoveTemp(TriggerBindings),MoveTemp(ConditionEvaluator),
        MoveTemp(InIdentityContext),MoveTemp(InRankResolver),{},OutError);
}
bool FOGTurnBattle::Initialize(
    const FOGTurnBattleState& InitialState,TArray<FOGCombatTriggerBinding> TriggerBindings,
    FOGCombatConditionEvaluator ConditionEvaluator,FOGIdentityExclusivityContext InIdentityContext,
    FOGRankSuppressionResolver InRankResolver,TArray<FOGNativePassiveBinding> Passives,FString& OutError)
{
    if (!CanBeginRootCombatMutation(OutError)) return false;
    State = InitialState;
    NativeOwnerActionEpochs.Reset(); NativeOwnerActivationCounts.Reset();
    NativePassiveRules.Reset(); NativePassiveActionOwners.Reset(); NativeReactionProof.Reset(); LastNativeReactions.Reset();
    NativeFallbackConditions=ConditionEvaluator;
    SourceCapabilities=FOGCombatSourceCapabilityResolver(); SkillAuthority=FOGCombatSkillAuthorityResolver();
    CanonicalConditions=FOGCombatCanonicalConditionResolver(); CanonicalOperations=FOGCombatCanonicalOperationExecutor();
    SpatialConditions=FOGCombatSpatialConditionResolver();
    // Opening resource truth comes only from admitted shared specifications, never caller snapshots.
    for (auto& Unit:State.Units) { Unit.BattleResources.Reset(); Unit.NativeEffects.Reset(); }
    NativeCompletedSkills.Reset(); NativeCompletionVersions.Reset(); NativePhaseStartSequence=0;
    NativeEffectDefinitions.Reset(); WorldAbilities.Reset(); WorldCasts.Reset(); WorldAbilityReadyAt.Reset(); WorldExecutionProof.Reset();
    NativeCooldownClocks.Reset();
    WorldDeliveryRoots.Reset(); WorldProjectiles.Reset(); NativeProjectileProof.Reset(); bSettlingIndependentDelivery=false;
    NativeFieldDefinitions.Reset(); NativeFields.Reset(); NativeFieldWitnesses={};
    FieldStatProjections.Reset(); FieldRuleProjections.Reset(); bRefreshingNativeFields=false;
    NativeRootActivationBudget=nullptr;
    NativeKitAdmissionHistory.Reset();
    DomainStatProjections.Reset();
    DomainRuleProjections.Reset();
    DomainConditionEffectIds.Reset();
    DomainConstructedPowerConsumers.Reset();
    NativeRuleBudgets.Reset(); NativeDamageRuleContext.Reset(); NativeDamageRecipientPath.Reset();
    DomainProjectionEvidenceJson.Reset();
    State.WorldElapsedMilliseconds=0;
    NativeResourceSpecifications.Reset();
    NativeAbilities.Reset(); NativeAbilityAssetPaths.Reset(); NativeAbilityRevision=0; bNativeAbilityRevisionFailure=false; NativeOwnerActions.Reset(); NativeAbilityReadyActions.Reset();
    Log.Reset();
    TriggerRuntime.Reset();
    PendingTriggeredActions.Reset();
    OutstandingTriggeredActionSequences.Reset();
    PendingDefeatedUnitIds.Reset();
    MechanismStates.Reset();
    LastEffectiveHpDamage.Reset();
    bAuthorizedRevivalHealInProgress=false;
    IdentityContext =
        MoveTemp(InIdentityContext);
    RankSuppressionResolver =
        MoveTemp(InRankResolver);
    OutError.Reset();

    if (!ValidateInitialState(OutError))
    {
        State.Status = EOGTurnBattleStatus::NotStarted;
        return false;
    }

    if (!InitializeMechanismStates(OutError))
    { State.Status=EOGTurnBattleStatus::NotStarted; return false; }
    if (!InitializeNativePassives(Passives,TriggerBindings,OutError))
    { State.Status=EOGTurnBattleStatus::NotStarted; return false; }
    if (!NormalizeOpeningLanes(OutError))
    {
        State.Status = EOGTurnBattleStatus::NotStarted;
        return false;
    }

    TriggerRuntime.SetBindings(MoveTemp(TriggerBindings));
    TriggerRuntime.SetConditionEvaluator(MoveTemp(ConditionEvaluator));

    State.Status = EOGTurnBattleStatus::Running;

    const int64 StartSequence = Log.GetNextSequence();

    FOGCombatLogEvent Event;
    Event.Type = EOGCombatLogEventType::BattleStarted;
    Event.PayloadJson = FString::Printf(
        TEXT("{\"battle_id\":\"%s\"}"),
        *State.BattleId.ToString());
    Log.Append(MoveTemp(Event));

    QueueTriggerEvent(
        OGCombatEventNames::BattleStart(),
        FOGEntityId(),
        FOGEntityId(),
        FOGContentId(),
        StartSequence);

    FlushTriggerRuntimeQueueToBattleQueue();
    EvaluateBattleCompletion();
    return ValidateCombatSequenceAdmission(OutError);
}

bool FOGTurnBattle::ValidateInitialState(FString& OutError,bool ValidateOccupiedLanes) const
{
    if (!State.BattleId.IsValid())
    {
        OutError = TEXT("Battle requires a valid BattleId.");
        return false;
    }

    if (State.Teams.Num() < 2)
    {
        OutError = TEXT("Turn battle requires at least two teams.");
        return false;
    }

    if (State.CurrentActionValue<0 || State.ResolvedOrdinaryTurns<0)
    {
        OutError=TEXT("Battle clocks cannot start with negative values.");
        return false;
    }
    TSet<int32> TeamIndices;
    for (const FOGTurnTeamState& Team : State.Teams)
    {
        if (TeamIndices.Contains(Team.TeamIndex))
        {
            OutError = TEXT("Turn battle contains duplicate team indices.");
            return false;
        }
        TeamIndices.Add(Team.TeamIndex);
    }

    TSet<FOGEntityId> UnitIds;
    for (const FOGCombatUnitState& Unit : State.Units)
    {
        if (!Unit.UnitEntityId.IsValid())
        {
            OutError = TEXT("Turn battle contains a unit with an invalid entity ID.");
            return false;
        }

        if (!TeamIndices.Contains(Unit.TeamIndex))
        {
            OutError = TEXT("Turn battle contains a unit assigned to an unknown team.");
            return false;
        }

        if (UnitIds.Contains(Unit.UnitEntityId))
        {
            OutError = TEXT("Turn battle contains duplicate unit entity IDs.");
            return false;
        }

        if (Unit.NextActionValue<0 || Unit.DefaultActionDelay<=0 || Unit.EquipmentDelayReference<0 ||
            (Unit.EquipmentDelayReference==0 && Unit.EquipmentSpeedReference!=0))
        {
            OutError=TEXT("A combat unit has invalid initial timeline values.");
            return false;
        }
        UnitIds.Add(Unit.UnitEntityId);
    }

    if (State.ExecutionMode==EOGCombatExecutionMode::World)
        return ValidateLocalIdentityExclusivity(State.Units,IdentityContext,OutError);
    TSet<FOGEntityId> FormationIds;

    for (const FOGTurnTeamState& Team : State.Teams)
    {
        if (Team.Lanes.Num() > FOGTurnTeamState::MaxLaneCount)
        {
            OutError = TEXT("Turn team exceeds six succession lanes.");
            return false;
        }

        if (Team.GetRosterSize() > FOGTurnTeamState::MaxRosterSize)
        {
            OutError = TEXT("Turn team exceeds the 18-character roster limit.");
            return false;
        }

        if (CountActiveForTeam(State.Units, Team.TeamIndex) >
            FOGTurnTeamState::MaxActiveSize)
        {
            OutError = TEXT("Turn team exceeds the 6-character active limit.");
            return false;
        }

        if (Team.LeaderUnitId.IsValid() && !Team.Lanes.ContainsByPredicate(
            [&](const auto& Lane) { return Lane.OrderedUnitIds.Contains(Team.LeaderUnitId); }))
        {
            OutError = TEXT("The Turn Leader must belong to its own formation.");
            return false;
        }

        TSet<int32> LaneIndices,OccupiedLanes;

        for (const FOGTurnSuccessionLane& Lane : Team.Lanes)
        {
            if (Lane.LaneIndex < 0 ||
                Lane.LaneIndex >= FOGTurnTeamState::MaxLaneCount)
            {
                OutError = TEXT("Succession lane index must be between 0 and 5.");
                return false;
            }

            if (LaneIndices.Contains(Lane.LaneIndex))
            {
                OutError = TEXT("Turn team contains duplicate succession lane indices.");
                return false;
            }

            LaneIndices.Add(Lane.LaneIndex);

            if (Lane.OrderedUnitIds.IsEmpty() ||
                Lane.OrderedUnitIds.Num() >
                    FOGTurnTeamState::MaxLaneSize)
            {
                OutError = TEXT("Each succession lane must contain one to three characters.");
                return false;
            }

            int32 ActiveInOriginLane = 0;

            for (const FOGEntityId& UnitId : Lane.OrderedUnitIds)
            {
                if (!UnitIds.Contains(UnitId))
                {
                    OutError = TEXT("Formation references a combat unit that does not exist.");
                    return false;
                }

                if (FormationIds.Contains(UnitId))
                {
                    OutError = TEXT("A combat unit appears in more than one succession lane.");
                    return false;
                }

                const FOGCombatUnitState* Unit = FindUnit(UnitId);
                if (!Unit || Unit->TeamIndex != Team.TeamIndex)
                {
                    OutError = TEXT("Succession lane contains a unit assigned to another team.");
                    return false;
                }

                if (Unit->Presence == EOGCombatPresence::Active &&
                    Unit->IsAlive())
                {
                    ++ActiveInOriginLane;
                    if (ValidateOccupiedLanes)
                    {
                        if (!HasAuthoredTurnLane(Team.TeamIndex,Unit->OccupiedLaneIndex) ||
                            OccupiedLanes.Contains(Unit->OccupiedLaneIndex))
                        { OutError=TEXT("The returning Turn phase has a missing or multiply occupied authored lane."); return false; }
                        OccupiedLanes.Add(Unit->OccupiedLaneIndex);
                    }
                }

                FormationIds.Add(UnitId);
            }

            if (!ValidateOccupiedLanes && ActiveInOriginLane > 1)
            {
                OutError = TEXT("Initial formation may not start with multiple active units from the same origin succession lane.");
                return false;
            }
        }
    }

    if (FormationIds.Num() != State.Units.Num())
    {
        OutError = TEXT("Every combat unit must belong to exactly one succession lane.");
        return false;
    }

    return ValidateLocalIdentityExclusivity(
        State.Units,
        IdentityContext,
        OutError);
}

bool FOGTurnBattle::NormalizeOpeningLanes(FString& OutError)
{
    OutError.Reset();
    if (State.ExecutionMode==EOGCombatExecutionMode::World)
    { for (auto& Unit:State.Units) Unit.OccupiedLaneIndex=INDEX_NONE; return true; }

    for (FOGCombatUnitState& Unit : State.Units)
    {
        if (Unit.Presence != EOGCombatPresence::Active ||
            !Unit.IsAlive())
        {
            Unit.OccupiedLaneIndex = INDEX_NONE;
        }
    }

    for (const FOGTurnTeamState& Team : State.Teams)
    {
        for (const FOGTurnSuccessionLane& Lane : Team.Lanes)
        {
            FOGCombatUnitState* ExistingActive = nullptr;

            for (const FOGEntityId& UnitId : Lane.OrderedUnitIds)
            {
                FOGCombatUnitState* Unit = FindMutableUnit(UnitId);
                if (Unit &&
                    Unit->Presence == EOGCombatPresence::Active &&
                    Unit->IsAlive())
                {
                    ExistingActive = Unit;
                    break;
                }
            }

            if (ExistingActive)
            {
                ExistingActive->OccupiedLaneIndex = Lane.LaneIndex;
                continue;
            }

            for (const FOGEntityId& UnitId : Lane.OrderedUnitIds)
            {
                FOGCombatUnitState* Unit = FindMutableUnit(UnitId);
                if (!Unit ||
                    !Unit->IsAlive() ||
                    Unit->Presence == EOGCombatPresence::Defeated ||
                    Unit->Presence == EOGCombatPresence::Removed)
                {
                    continue;
                }

                int64 Entry=0;
                if (!OGCheckedCombatClock::TryAdd(State.CurrentActionValue,
                    FMath::Max<int64>(1,Unit->DefaultActionDelay),Entry))
                { OutError=TEXT("Opening successor cannot enter the representable Turn timeline."); return false; }
                Unit->Presence = EOGCombatPresence::Active;
                Unit->OccupiedLaneIndex = Lane.LaneIndex;
                Unit->NextActionValue=FMath::Max(Unit->NextActionValue,Entry);
                break;
            }
        }

        // If an entire preferred lane is exhausted, do not preserve a useless
        // hole while another origin lane still has surviving reserves.
        for (const FOGTurnSuccessionLane& Lane : Team.Lanes)
        {
            if (IsBattlefieldLaneOccupied(
                    Team.TeamIndex,
                    Lane.LaneIndex))
            {
                continue;
            }

            FOGCombatUnitState* Fallback =
                FindFallbackReserve(
                    Team.TeamIndex);

            if (!Fallback)
            {
                continue;
            }

            int64 Entry=0;
            if (!OGCheckedCombatClock::TryAdd(State.CurrentActionValue,
                FMath::Max<int64>(1,Fallback->DefaultActionDelay),Entry))
            { OutError=TEXT("Opening fallback cannot enter the representable Turn timeline."); return false; }
            Fallback->Presence = EOGCombatPresence::Active;
            Fallback->OccupiedLaneIndex = Lane.LaneIndex;
            Fallback->NextActionValue=FMath::Max(Fallback->NextActionValue,Entry);
        }
    }

    return true;
}

int32 FOGTurnBattle::SelectNextActingUnitIndex() const
{
    if (State.ExecutionMode==EOGCombatExecutionMode::World) return INDEX_NONE;
    if (!OutstandingTriggeredActionSequences.IsEmpty())
    {
        return INDEX_NONE;
    }

    int32 BestIndex = INDEX_NONE;

    for (int32 Index = 0; Index < State.Units.Num(); ++Index)
    {
        const FOGCombatUnitState& Candidate = State.Units[Index];
        if (!Candidate.CanAct())
        {
            continue;
        }

        if (BestIndex == INDEX_NONE)
        {
            BestIndex = Index;
            continue;
        }

        const FOGCombatUnitState& Best = State.Units[BestIndex];

        if (Candidate.NextActionValue < Best.NextActionValue)
        {
            BestIndex = Index;
            continue;
        }

        if (Candidate.NextActionValue == Best.NextActionValue &&
            Candidate.UnitEntityId.ToString().Compare(
                Best.UnitEntityId.ToString(),
                ESearchCase::CaseSensitive) < 0)
        {
            BestIndex = Index;
        }
    }

    return BestIndex;
}

bool FOGTurnBattle::ShiftNativeActionValue(FOGCombatUnitState& Target,
    int64 SignedDelta, TArray<FOGCombatTimelineChange>& Changes,FString& Error)
{
    if (!Target.IsLivingFieldTarget() || State.ExecutionMode != EOGCombatExecutionMode::Turn || SignedDelta == 0) return true;
    const int64 From=FMath::Max(Target.NextActionValue,State.CurrentActionValue);
    int64 Shifted=0;
    if (!OGCheckedCombatClock::TryShift(State.CurrentActionValue,Target.NextActionValue,SignedDelta,Shifted))
    { Error=TEXT("Authored timeline shift exceeds the current Turn representation."); return false; }
    Target.NextActionValue=Shifted;
    if (From != Shifted)
    {
        FOGCombatTimelineChange& Change = Changes.AddDefaulted_GetRef();
        Change.ActorId = Target.UnitEntityId;
        Change.Before = From;
        Change.After = Shifted;
    }
    return true;
}

bool FOGTurnBattle::ValidateResolvedAction(const FOGResolvedCombatAction& Original,
    FOGResolvedCombatAction& Expanded,FString& OutError,bool* AuthorityFailed) const
{
    if (AuthorityFailed) *AuthorityFailed=false;
    bool Area=false;
    if (!ExpandApprovedFieldTargets(Original,Expanded,Area,OutError)) return false;
    const FOGResolvedCombatAction& Action=Expanded;
    OutError.Reset();

    if (State.Status != EOGTurnBattleStatus::Running)
    {
        OutError = TEXT("Battle is not running.");
        return false;
    }

    const FOGCombatUnitState* Source = FindUnit(Action.SourceUnitId);
    if (!Source || (!Source->CanAct() && !AllowsNativeReactionSource(*Source,Action)))
    {
        OutError = TEXT("Resolved action source is missing, defeated, or not active.");
        return false;
    }

    const bool bInterrupt = Action.InterruptPriority > 0;

    if (const auto* M=FOGNativeCombatMechanisms::FindForSkill(*Source,Action.SkillId))
        if (M->AdmitsReaction(Action.SkillId) && !Source->SkillSet.ActiveSkills.Contains(Action.SkillId) &&
            !Source->SkillSet.IsUltimate(Action.SkillId) &&
            (!bInterrupt || !HasNativeReactionProof(*Source,Action.SkillId)))
        { OutError=TEXT("A reaction-only specialized action requires its actual outstanding queue proof."); return false; }

    if (State.ExecutionMode==EOGCombatExecutionMode::World && !bInterrupt &&
        (!WorldExecutionProof.IsSet() || WorldExecutionProof.GetValue().ActionId!=Action.ActionId || WorldExecutionProof.GetValue().SourceUnitId!=Action.SourceUnitId))
    { OutError=TEXT("World casts require their native staged execution context."); return false; }
    if (!bInterrupt && State.ExecutionMode==EOGCombatExecutionMode::Turn)
    {
        if (State.ResolvedOrdinaryTurns==MAX_int64)
        { OutError=TEXT("Turn action count exhausted the current representation."); return false; }
        if (!OutstandingTriggeredActionSequences.IsEmpty())
        {
            OutError = TEXT("Triggered actions must resolve before the next ordinary turn action.");
            return false;
        }

        const int32 NextIndex = SelectNextActingUnitIndex();
        if (NextIndex == INDEX_NONE)
        {
            OutError = TEXT("No combat unit can act.");
            return false;
        }

        if (State.Units[NextIndex].UnitEntityId !=
            Action.SourceUnitId)
        {
            OutError = TEXT("Ordinary action was submitted by a unit that is not next on the action timeline.");
            return false;
        }
    }

    if (bRequireNativeExecutors && !HasNativeActionExecutor(*Source,Action.SkillId,OutError)) return false;
    if (!ValidateNativeAbility(Action,*Source,OutError,AuthorityFailed)) return false;

    // Installed native mechanisms perform read-only preflight before any
    // action log, resource, HP or timeline mutation.
    if (const auto* Mechanism=FOGNativeCombatMechanisms::Find(*Source))
        if (!Mechanism->ValidateKit(Source->SkillSet,OutError) ||
            (Mechanism->Claims(Action.SkillId) && !Mechanism->Preflight(*this,Action,*Source,OutError))) return false;


    return true;
}

bool FOGTurnBattle::ReadMechanismCommandResources(const FOGEntityId& UnitId,int32& Resource,int32& Charge,int32& OwnerActions) const
{
    int64 Exact=0; int32 R=0,C=0;
    Resource=Charge=OwnerActions=0;
    if (!ReadMechanismCommandResources(UnitId,R,C,Exact) || Exact<0 || Exact>MAX_int32)
        return false;
    Resource=R; Charge=C; OwnerActions=static_cast<int32>(Exact); return true;
}

bool FOGTurnBattle::ReadMechanismCommandResources(const FOGEntityId& UnitId,int32& Resource,int32& Charge,int64& OwnerActions) const
{
    Resource=Charge=0; OwnerActions=0;
    const auto* Unit=FindUnit(UnitId);
    const auto* M=Unit?FOGNativeCombatMechanisms::Find(*Unit):nullptr;
    if (!M) return false;
    if (M->ReadExactCommandResources)
        return M->ReadExactCommandResources(*this,UnitId,Resource,Charge,OwnerActions);
    int32 Legacy=0;
    if (!M->ReadCommandResources || !M->ReadCommandResources(*this,UnitId,Resource,Charge,Legacy))
        return false;
    OwnerActions=Legacy; return true;
}

bool FOGTurnBattle::TryAdvanceNativeAbilityRevision()
{
    int64 Next=0;
    if (bNativeAbilityRevisionFailure || !OGCheckedCombatClock::TryAdd<int64>(NativeAbilityRevision,1,Next))
        return false;
    NativeAbilityRevision=Next;
    return true;
}

bool FOGTurnBattle::ValidateCombatSequenceAdmission(FString& Error) const
{
    if (bNativeAbilityRevisionFailure || NativeAbilityRevision<0)
    {
        Error=TEXT("Native ability revision exhausted or invalid; no battle mutation was committed.");
        return false;
    }
    if (!Log.HasSequenceFailure() && !TriggerRuntime.HasSequenceFailure()) return true;
    Error=Log.HasSequenceFailure()?TEXT("Combat journal sequence exhausted; no battle mutation was committed."):
        TEXT("Combat trigger sequence exhausted; no battle mutation was committed.");
    return false;
}
bool FOGTurnBattle::CanBeginRootCombatMutation(FString& Error) const
{
    if (!bCombatMutationCandidate && !bExternalCombatStateBorrowed) return true;
    Error=TEXT("A nested combat root cannot replace borrowed encounter state.");
    return false;
}
bool FOGTurnBattle::CommitCombatCandidate(FOGTurnBattle&& Candidate,FString& Error)
{
    if (!CanBeginRootCombatMutation(Error)) return false;
    const int64 BeforeSettlement=Candidate.Log.GetNextSequence();
    const bool NewRoot=BeforeSettlement!=Log.GetNextSequence();
    if (!NewRoot) Candidate.LastNativeReactions.Reset();
    {
        // Existing finite authored reaction budgets span every consequence of
        // this one boundary. Retirement never creates a fresh root allowance.
        TMap<FString,int32> LocalActivations;
        TGuardValue<TMap<FString,int32>*> Budget(Candidate.NativeRootActivationBudget,
            Candidate.NativeRootActivationBudget?Candidate.NativeRootActivationBudget:&LocalActivations);
        while (true)
        {
            const int64 Before=Candidate.Log.GetNextSequence();
            const bool HadDeliveries=!Candidate.WorldProjectiles.IsEmpty() || !Candidate.WorldDeliveryRoots.IsEmpty();
            if (!Candidate.ReconcileWorldProjectilesMutating(Error) || !Candidate.RefreshNativeFields(Error)) return false;
            if (Candidate.Log.GetNextSequence()==Before) break;
            if (Candidate.Log.GetNextSequence()<Before)
            { Error=TEXT("Native delivery settlement cannot rewind its canonical event frontier."); return false; }
            if (!Candidate.ResolveNativeReactions(Error)) return false;
            // External trigger consumers retain their existing pending queue.
            // Only a fully settled native delivery may advance succession here.
            if (HadDeliveries && Candidate.OutstandingTriggeredActionSequences.IsEmpty() &&
                !Candidate.ResolvePendingReplacementsMutating(Error)) return false;
        }
    }
    if (!NewRoot && Candidate.Log.GetNextSequence()==BeforeSettlement) Candidate.LastNativeReactions=LastNativeReactions;
    if (!Candidate.ValidateCombatSequenceAdmission(Error)) return false;
    // The local scope may still be unwinding; never publish its transient flag.
    Candidate.bCombatMutationCandidate=false;
    *this=MoveTemp(Candidate);
    return true;
}
bool FOGTurnBattle::ApplyDamage(const FOGEntityId& SourceUnitId,const FOGEntityId& TargetUnitId,
    const FOGLargeNumber& Amount,const FOGContentId& SkillId,FString& OutError,bool bPeriodicContribution)
{
    if (bCombatMutationCandidate)
        return ApplyDamageMutating(SourceUnitId,TargetUnitId,Amount,SkillId,OutError,bPeriodicContribution) && ValidateCombatSequenceAdmission(OutError);
    if (!CanBeginRootCombatMutation(OutError)) return false;
    FOGTurnBattle Candidate=*this;
    TGuardValue<bool> CandidateScope(Candidate.bCombatMutationCandidate,true);
    if (!Candidate.ApplyDamageMutating(SourceUnitId,TargetUnitId,Amount,SkillId,OutError,bPeriodicContribution)) return false;
    return CommitCombatCandidate(MoveTemp(Candidate),OutError);
}
bool FOGTurnBattle::ApplyHealing(const FOGEntityId& SourceUnitId,const FOGEntityId& TargetUnitId,
    const FOGLargeNumber& Amount,const FOGContentId& SkillId,FString& OutError)
{
    if (bCombatMutationCandidate)
        return ApplyHealingMutating(SourceUnitId,TargetUnitId,Amount,SkillId,OutError) && ValidateCombatSequenceAdmission(OutError);
    if (!CanBeginRootCombatMutation(OutError)) return false;
    FOGTurnBattle Candidate=*this;
    TGuardValue<bool> CandidateScope(Candidate.bCombatMutationCandidate,true);
    if (!Candidate.ApplyHealingMutating(SourceUnitId,TargetUnitId,Amount,SkillId,OutError)) return false;
    return CommitCombatCandidate(MoveTemp(Candidate),OutError);
}
bool FOGTurnBattle::ChangePresence(const FOGEntityId& UnitId,EOGCombatPresence NewPresence,FString& OutError)
{
    if (bCombatMutationCandidate)
        return ChangePresenceMutating(UnitId,NewPresence,OutError) && ValidateCombatSequenceAdmission(OutError);
    if (!CanBeginRootCombatMutation(OutError)) return false;
    FOGTurnBattle Candidate=*this;
    TGuardValue<bool> CandidateScope(Candidate.bCombatMutationCandidate,true);
    if (!Candidate.ChangePresenceMutating(UnitId,NewPresence,OutError)) return false;
    return CommitCombatCandidate(MoveTemp(Candidate),OutError);
}

bool FOGTurnBattle::ApplyResolvedAction(
    const FOGResolvedCombatAction& Action,
    FString& OutError,bool bRequireExactTargets)
{
    // Existing FOGTurnBattle copy semantics are used by the deterministic
    // diagnostic encounter and replay path. Execute on a detached snapshot,
    // then move only successful results into the real combat state.
    // Critical for multi-strike costs, Dawn barriers, OnDefeat reactions,
    // field contests, event queues and action-value timeline consistency.
    if (!CanBeginRootCombatMutation(OutError)) return false;
    FOGResolvedCombatAction CompleteAction;
    if(!ValidateResolvedAction(Action,CompleteAction,OutError))
        return false;
    if (bRequireExactTargets && CompleteAction.TargetUnitIds!=Action.TargetUnitIds)
    { OutError=TEXT("Resolved combat recipients no longer match their proof."); return false; }
    FOGTurnBattle Candidate=*this;
    TGuardValue<bool> CandidateScope(Candidate.bCombatMutationCandidate,true);
    Candidate.LastNativeReactions.Reset();
    FString CandidateError;
    if(!Candidate.ApplyResolvedActionMutating(CompleteAction,CandidateError) || !Candidate.ResolveNativeReactions(CandidateError))
    {
        OutError=CandidateError.IsEmpty()
            ?TEXT("Resolved action rejected; no battle state was committed.")
            :MoveTemp(CandidateError);
        return false;
    }
    if (!CommitCombatCandidate(MoveTemp(Candidate),OutError)) return false;
    OutError.Reset();
    return true;
}

bool FOGTurnBattle::ApplyResolvedActionMutating(
    const FOGResolvedCombatAction& Action,
    FString& OutError)
{
    OutError.Reset();
    FOGCombatUnitState* Source=FindMutableUnit(Action.SourceUnitId);
    if (!Source) { OutError=TEXT("Validated combat source is unavailable."); return false; }
    if (!RefreshNativeFields(OutError)) return false;
    const FOGContentId AcceptedVersion=Source->SkillSet.CurrentForm;
    const bool bInterrupt=Action.InterruptPriority>0;
    if (!bInterrupt && State.ExecutionMode==EOGCombatExecutionMode::Turn && State.ResolvedOrdinaryTurns==MAX_int64)
    { OutError=TEXT("Turn action count exhausted the current representation."); return false; }
    if (!bInterrupt && !BeginNativeOwnerAction(Action.SourceUnitId,OutError)) return false;

    FOGCombatLogEvent Declared;
    Declared.Type = EOGCombatLogEventType::ActionDeclared;
    Declared.SourceUnitId = Action.SourceUnitId;
    Declared.SkillId = Action.SkillId;
    Declared.bInterrupt = bInterrupt;
    Declared.PayloadJson = FString::Printf(
        TEXT("{\"interrupt_priority\":%d}"),
        Action.InterruptPriority);
    Log.Append(MoveTemp(Declared));
    if (!ValidateCombatSequenceAdmission(OutError)) return false;

    TOptional<int64> StandardNext;
    TArray<FOGCombatTimelineChange> TimelineChanges;

    if (!bInterrupt && State.ExecutionMode==EOGCombatExecutionMode::Turn)
    {
        State.CurrentActionValue =
            FMath::Max(
                State.CurrentActionValue,
                Source->NextActionValue);

        int64 AuthoredDelay=0;
        if (!NativeEffectActionDelay(*Source,FMath::Max<int64>(1,Action.ActionDelay),AuthoredDelay,OutError)) return false;
        if (const auto* M=FOGNativeCombatMechanisms::Find(*Source))
            if (M->BeforeSchedule) M->BeforeSchedule(*this,Action,*Source,AuthoredDelay);
        int64 AuthoredNext=0, BaselineNext=0;
        const int64 StandardDelay = FMath::Max<int64>(1, Action.ActionDelay);
        if (AuthoredDelay<=0 || !OGCheckedCombatClock::TryAdd(State.CurrentActionValue,AuthoredDelay,AuthoredNext))
        { OutError=TEXT("Next Turn action exceeds the current timeline representation."); return false; }
        // The unmodified delay is a recap comparison, not a scheduled event.
        // If that counterfactual cannot be represented, report the actual
        // previous deadline instead of rejecting an exact authored result.
        StandardNext=OGCheckedCombatClock::TryAdd(State.CurrentActionValue,StandardDelay,BaselineNext)
            ?BaselineNext:Source->NextActionValue;
        Source->NextActionValue=AuthoredNext;
    }

    // Action ownership and owner-wide mechanism state are separate. Shared
    // authored skills execute in this same detached transaction; native hooks
    // still apply to the owning unit irrespective of the selected executor.
    if (const auto* Mechanism=FOGNativeCombatMechanisms::FindForSkill(*Source,Action.SkillId))
    {
        if (!Mechanism->Execute(*this,Action,*Source,OutError)) return false;
    }
    else if (!ExecuteNativeAbility(Action,*Source,TimelineChanges,OutError)) return false;

    if (!bInterrupt)
    {
        auto& Count=NativeOwnerActions.FindOrAdd(Source->UnitEntityId);
        if (Count==MAX_int64) { OutError=TEXT("Native own-action clock exhausted."); return false; }
        ++Count;
        if (!ProcessNativeEffectOwnerAction(Action,AcceptedVersion,true,OutError)) return false;
    }

    if (!bInterrupt)
        if (const auto* M=FOGNativeCombatMechanisms::Find(*Source))
            if (M->AfterOwnerAction) M->AfterOwnerAction(*this,Action,*Source);

    // Only the actual targeted, living opposing observer's installed
    // mechanism may record the resolved action.
    for (const auto& Id:Action.TargetUnitIds)
    {
        const auto* Observer=FindUnit(Id);
        if (!Observer || !Observer->IsAlive() || Observer->TeamIndex==Source->TeamIndex || !Action.SkillId.IsValid()) continue;
        if (const auto* M=FOGNativeCombatMechanisms::Find(*Observer))
            if (M->ObserveAction) M->ObserveAction(*this,Action,*Source,*Observer);
    }

    if (!bInterrupt && State.ExecutionMode == EOGCombatExecutionMode::Turn)
        ++State.ResolvedOrdinaryTurns;
    FOGCombatLogEvent Resolved;
    Resolved.Type = EOGCombatLogEventType::ActionResolved;
    Resolved.SourceUnitId = Action.SourceUnitId;
    Resolved.SkillId = Action.SkillId;
    Resolved.PayloadJson = Action.ResolutionJson;
    Resolved.bInterrupt = bInterrupt;
    if (!bInterrupt && State.ExecutionMode==EOGCombatExecutionMode::Turn) Resolved.AcceptedSkillVersionId=AcceptedVersion;
    if (StandardNext.IsSet())
    {
        TimelineChanges.RemoveAll([&](const FOGCombatTimelineChange& Change) { return Change.ActorId == Action.SourceUnitId; });
        if (Source->NextActionValue != StandardNext.GetValue())
        {
            FOGCombatTimelineChange& Change = TimelineChanges.AddDefaulted_GetRef();
            Change.ActorId = Action.SourceUnitId;
            Change.Before = StandardNext.GetValue();
            Change.After = Source->NextActionValue;
        }
    }
    Resolved.TimelineChanges = MoveTemp(TimelineChanges);
    const int64 ResolvedSequence=Log.GetNextSequence();
    Log.Append(MoveTemp(Resolved));
    if (!bInterrupt && State.ExecutionMode==EOGCombatExecutionMode::Turn)
        RecordNativeCompletedSkill(Action,ResolvedSequence,AcceptedVersion);
    QueueTriggerEvent(TEXT("OnActionResolved"),Action.SourceUnitId,
        Action.TargetUnitIds.IsEmpty()?FOGEntityId():Action.TargetUnitIds[0],Action.SkillId,ResolvedSequence);
    if (!bInterrupt) QueueTriggerEvent(TEXT("OnOwnerActionEnd"),Action.SourceUnitId,Action.SourceUnitId,Action.SkillId,ResolvedSequence);

    FlushTriggerRuntimeQueueToBattleQueue();
    if (!ValidateCombatSequenceAdmission(OutError)) return false;

    if (OutstandingTriggeredActionSequences.IsEmpty())
    {
        return ResolvePendingReplacementsMutating(OutError);
    }

    return true;
}

bool FOGTurnBattle::ApplyDamageMutating(
    const FOGEntityId& SourceUnitId,
    const FOGEntityId& TargetUnitId,
    const FOGLargeNumber& Amount,
    const FOGContentId& SkillId,
    FString& OutError,
    bool bPeriodicContribution,FOGLargeNumber* OutExactHpLoss)
{
    OutError.Reset();

    if (!Amount.HasValidExactEncoding() || Amount.GetSign()<0)
    {
        OutError = TEXT("Damage amount must be a valid nonnegative value.");
        return false;
    }

    FOGCombatUnitState* Target =
        FindMutableUnit(TargetUnitId);

    if (!Target || !Target->IsAlive())
    {
        OutError = TEXT("Damage target is missing or already defeated.");
        return false;
    }

    FOGLargeNumber EffectiveAmount=Amount,Absorbed;
    TArray<TPair<FName,FOGLargeNumber>> MechanismReceipts;
    const auto Families=FOGNativeCombatMechanisms::ActiveAuthorities(State.Units);
    for (const auto* Family:Families)
        if (Family->ModifyIncomingDamage)
        {
            FOGLargeNumber LayerAbsorbed;
            if (!Family->ModifyIncomingDamage(*this,TargetUnitId,EffectiveAmount,LayerAbsorbed,OutError)) return false;
            if (!FOGLargeNumber::TryAccumulate(Absorbed,LayerAbsorbed,Absorbed) ||
                EffectiveAmount.GetSign()<0 || LayerAbsorbed.GetSign()<0)
            { OutError=TEXT("Invalid exact damage modifier state."); return false; }
            MechanismReceipts.Emplace(Family->BarrierReceiptKey,LayerAbsorbed);
        }
    FOGLargeNumber NativeAbsorbed;
    if (!AbsorbNativeBarriers(TargetUnitId,EffectiveAmount,NativeAbsorbed,OutError)) return false;
    if (!FOGLargeNumber::TryAccumulate(Absorbed,NativeAbsorbed,Absorbed))
    { OutError=TEXT("Exact absorbed damage cannot be represented."); return false; }
    // Snapshot actual HP loss BEFORE the OnDefeat trigger fires. Overkill
    // beyond remaining HP is not a vampirism/status/resource source.
    if (!EffectiveAmount.HasValidExactEncoding() || !Target->CurrentHp.HasValidExactEncoding() ||
        EffectiveAmount.GetSign()<0)
    { OutError=TEXT("Invalid exact HP or damage amount."); return false; }
    // Ordinary protection absorbs first; extra authored HP is then lost
    // before nominal HP. Unlike barriers, overflow is actual HP damage.
    const FOGLargeNumber AfterBarriers=EffectiveAmount;
    const bool bHasTypedDamage=NativeDamageRuleContext.IsSet() && NativeDamageRuleContext->TargetId==TargetUnitId &&
        NativeDamageRuleContext->Action.SourceUnitId==SourceUnitId && NativeDamageRuleContext->Action.SkillId==SkillId;
    if (bHasTypedDamage)
    {
        // A nested redirect restores this context before returning.
        const auto Context=NativeDamageRuleContext.GetValue();
        if (!ApplyNativeDamageRedirection(Context.Action,Context.Source,TargetUnitId,Context.Type,Context.Priority,EffectiveAmount,
            EOGNativeDamageSplitStage::AfterBarriers,bPeriodicContribution,Context.bAuthoredHpLoss,OutError)) return false;
    }
    FOGLargeNumber OverflowLoss;
    if (!ConsumeNativeVitalityLayers(TargetUnitId,true,EffectiveAmount,OverflowLoss,OutError)) return false;
    if (bHasTypedDamage)
    {
        const auto Context=NativeDamageRuleContext.GetValue();
        if (!ApplyNativeDamageRedirection(Context.Action,Context.Source,TargetUnitId,Context.Type,Context.Priority,EffectiveAmount,
            EOGNativeDamageSplitStage::NominalHp,bPeriodicContribution,Context.bAuthoredHpLoss,OutError)) return false;
    }
    // Survival claims operate on the remaining nominal HP consequence. A
    // barrier or temporary HP layer that already prevented it spends no
    // survival allowance, and the protection never restores missing HP.
    if (bHasTypedDamage && EffectiveAmount.GetSign()>0)
    {
        const auto& Context=NativeDamageRuleContext.GetValue();
        FOGLargeNumber Protected; bool Healing=false; FOGEntityId Instance; int32 RuleIndex=INDEX_NONE;
        if (!ResolveNativeDamageRules(Context.Source,*Target,SkillId,Context.Type,Context.Priority,EffectiveAmount,
            Protected,Healing,Instance,OutError,Context.bAuthoredHpLoss,&RuleIndex,true)) return false;
        if (Instance.IsValid())
        {
            if (!RecordNativeRuleResolution(Context.Action,TargetUnitId,Instance,{},EffectiveAmount,Protected,false,OutError,RuleIndex)) return false;
            EffectiveAmount=MoveTemp(Protected);
        }
    }
    const FOGLargeNumber NormalLoss=FOGLargeNumber::Compare(EffectiveAmount,Target->CurrentHp)<0
        ?EffectiveAmount:Target->CurrentHp;
    FOGLargeNumber ActualLoss;
    if (!FOGLargeNumber::TryAccumulate(NormalLoss,OverflowLoss,ActualLoss))
    { OutError=TEXT("Exact combined HP loss cannot be represented."); return false; }
    FOGLargeNumber Remaining;
    if (!FOGLargeNumber::TrySubtract(Target->CurrentHp,NormalLoss,Remaining))
    { OutError=TEXT("Exact HP reduction cannot be represented."); return false; }
    if (!Log.RecordDamage(SourceUnitId,ActualLoss,bPeriodicContribution))
    { OutError=TEXT("Exact damage contribution cannot be represented."); return false; }
    LastEffectiveHpDamage.Add(TargetUnitId,ActualLoss);
    Target->CurrentHp=MoveTemp(Remaining);

    FOGCombatLogEvent Damage;
    Damage.Type =
        EOGCombatLogEventType::DamageApplied;
    Damage.SourceUnitId = SourceUnitId;
    Damage.TargetUnitId = TargetUnitId;
    Damage.SkillId = SkillId;
    auto DamageReceipt=MakeShared<FJsonObject>();
    DamageReceipt->SetStringField(TEXT("amount"),AfterBarriers.ToDebugString());
    DamageReceipt->SetStringField(TEXT("effective_amount_exact"),AfterBarriers.ToExactString());
    DamageReceipt->SetStringField(TEXT("actual_hp_loss_exact"),ActualLoss.ToExactString());
    DamageReceipt->SetStringField(TEXT("nominal_hp_loss_exact"),NormalLoss.ToExactString());
    DamageReceipt->SetStringField(TEXT("overflow_hp_loss_exact"),OverflowLoss.ToExactString());
    DamageReceipt->SetStringField(TEXT("barrier_absorbed_exact"),Absorbed.ToExactString());
    DamageReceipt->SetBoolField(TEXT("periodic_contribution"),bPeriodicContribution);
    if (!Absorbed.IsZero())
    {
        for (const auto& Receipt:MechanismReceipts)
        {
            DamageReceipt->SetStringField(Receipt.Key.ToString(),Receipt.Value.ToDebugString());
            DamageReceipt->SetStringField(Receipt.Key.ToString()+TEXT("_exact"),Receipt.Value.ToExactString());
        }
        DamageReceipt->SetStringField(TEXT("native_barrier_absorbed"),NativeAbsorbed.ToDebugString());
        DamageReceipt->SetStringField(TEXT("native_barrier_absorbed_exact"),NativeAbsorbed.ToExactString());
        DamageReceipt->SetStringField(TEXT("nominal"),Amount.ToDebugString());
        DamageReceipt->SetStringField(TEXT("nominal_exact"),Amount.ToExactString());
    }
    FJsonSerializer::Serialize(DamageReceipt,TJsonWriterFactory<>::Create(&Damage.PayloadJson));
     const int64 DamageSequence=Log.GetNextSequence();
    Log.Append(MoveTemp(Damage));

    if (FOGLargeNumber::Compare(
            Target->CurrentHp,
            FOGLargeNumber()) <= 0)
    {
        Target->CurrentHp = FOGLargeNumber();
        Target->Presence =
            EOGCombatPresence::Defeated;

        if (!PendingDefeatedUnitIds.Contains(
                TargetUnitId))
        {
            PendingDefeatedUnitIds.Add(
                TargetUnitId);
        }
        RemoveNativeEffectsOnDefeat(TargetUnitId);

        const int64 DefeatSequence =
            Log.GetNextSequence();

        FOGCombatLogEvent Defeat;
        Defeat.Type =
            EOGCombatLogEventType::UnitDefeated;
        Defeat.SourceUnitId = SourceUnitId;
        Defeat.TargetUnitId = TargetUnitId;
        Defeat.SkillId = SkillId;
        Log.Append(MoveTemp(Defeat));

        QueueTriggerEvent(
            OGCombatEventNames::Defeat(),
            SourceUnitId,
            TargetUnitId,
            SkillId,
            DefeatSequence);
        // All admitted defeat reactions run before ordinary succession.
        for (const auto* Family:Families)
            if (Family->OnDefeat) Family->OnDefeat(*this,TargetUnitId);
    }

    if (ActualLoss.GetSign()>0)
    {
        QueueTriggerEvent(TEXT("OnDamageDealt"),SourceUnitId,TargetUnitId,SkillId,DamageSequence);
        QueueTriggerEvent(TEXT("OnDamageReceived"),SourceUnitId,TargetUnitId,SkillId,DamageSequence);
    }
    if (Absorbed.GetSign()>0)
        QueueTriggerEvent(TEXT("OnBarrierAbsorbed"),SourceUnitId,TargetUnitId,SkillId,DamageSequence);
    if (OutExactHpLoss) *OutExactHpLoss=ActualLoss;
    return true;
}

bool FOGTurnBattle::ApplyHealingMutating(
    const FOGEntityId& SourceUnitId,
    const FOGEntityId& TargetUnitId,
    const FOGLargeNumber& Amount,
    const FOGContentId& SkillId,
    FString& OutError,
    const FOGLargeNumber* AuthoredRestorationLimit,FOGLargeNumber* OutExactHpRestored)
{
    OutError.Reset();

    if (!Amount.HasValidExactEncoding() || Amount.GetSign()<0)
    {
        OutError = TEXT("Healing amount must be a valid nonnegative value.");
        return false;
    }

    FOGCombatUnitState* Target =
        FindMutableUnit(TargetUnitId);

    if (!Target ||
        Target->Presence == EOGCombatPresence::Removed)
    {
        OutError = TEXT("Healing target is missing or removed.");
        return false;
    }
    // Ordinary healing cannot bypass an admitted resurrection proof.
    // Only the narrow internal authorized restoration scope can heal defeat.
    if(Target->Presence == EOGCombatPresence::Defeated &&
       !bAuthorizedRevivalHealInProgress)
    {
        OutError=TEXT("Defeated target requires authorized resurrection, not ordinary healing.");
        return false;
    }

    // Ordinary healing restores actual HP. Authored overflow mechanisms
    // retain their separate state and effects rather than inventing HP here.
    if (FOGLargeNumber::Compare(Target->Stats.MaxHp,FOGLargeNumber())<=0)
    {
        OutError=TEXT("Resolved healing target has no valid positive MaxHP.");
        return false;
    }
    const FOGLargeNumber HpBefore=Target->CurrentHp;
    FOGLargeNumber Received=Amount;
    for (const auto* Family:FOGNativeCombatMechanisms::ActiveAuthorities(State.Units))
        if (Family->ModifyIncomingHealing) Family->ModifyIncomingHealing(*this,TargetUnitId,Received);
    const auto& MaxHp=Target->Stats.MaxHp;
    if (Received.GetSign()<0 || !Received.HasValidExactEncoding() || !HpBefore.HasValidExactEncoding() ||
        !MaxHp.HasValidExactEncoding())
    { OutError=TEXT("Invalid exact healing or HP state."); return false; }
    if (AuthoredRestorationLimit)
    {
        if (!AuthoredRestorationLimit->HasValidExactEncoding() || AuthoredRestorationLimit->GetSign()<0)
        { OutError=TEXT("Invalid authored actual restoration limit."); return false; }
        if (FOGLargeNumber::Compare(Received,*AuthoredRestorationLimit)>0)
            Received=*AuthoredRestorationLimit;
    }
    FOGLargeNumber NewHp=HpBefore,NormalRestored,OverflowRestored,BarrierGranted,ActuallyRestored;
    if (FOGLargeNumber::Compare(HpBefore,MaxHp)<0)
    {
        FOGLargeNumber Headroom;
        if (FOGLargeNumber::TrySubtract(MaxHp,HpBefore,Headroom) &&
            FOGLargeNumber::Compare(Received,Headroom)>=0)
        {
            // The unclamped sum need not be representable. MaxHP and the
            // actual restored portion are the only nominal state we commit.
            NormalRestored=Headroom; NewHp=MaxHp;
        }
        else
        {
            // Keep a representable small heal even if an unused headroom
            // difference cannot itself be encoded.
            if (!FOGLargeNumber::TryAccumulate(HpBefore,Received,NewHp) ||
                FOGLargeNumber::Compare(NewHp,MaxHp)>0)
            { OutError=TEXT("Exact nominal healing cannot be represented."); return false; }
            NormalRestored=Received;
        }
    }
    // Ordinary heals never exceed nominal MaxHP unless a live authored
    // exceptional effect explicitly receives the excess; resurrection does
    // not implicitly open or fill a new additional bar.
    if (!bAuthorizedRevivalHealInProgress &&
        !AllocateNativeOverhealing(TargetUnitId,Received,NormalRestored,OverflowRestored,BarrierGranted,OutError))
        return false;
    if (!FOGLargeNumber::TryAccumulate(NormalRestored,OverflowRestored,ActuallyRestored) ||
        !Log.RecordHealing(SourceUnitId,ActuallyRestored))
    { OutError=TEXT("Exact healing contribution cannot be represented."); return false; }
    Target->CurrentHp=NewHp;

    FOGCombatLogEvent Healing;
    Healing.Type =
        EOGCombatLogEventType::HealingApplied;
    Healing.SourceUnitId = SourceUnitId;
    Healing.TargetUnitId = TargetUnitId;
    Healing.SkillId = SkillId;
    auto HealingReceipt=MakeShared<FJsonObject>();
    HealingReceipt->SetStringField(TEXT("amount"),ActuallyRestored.ToDebugString());
    HealingReceipt->SetStringField(TEXT("nominal_healing"),Amount.ToDebugString());
    HealingReceipt->SetStringField(TEXT("amount_exact"),ActuallyRestored.ToExactString());
    HealingReceipt->SetStringField(TEXT("nominal_healing_exact"),Amount.ToExactString());
    HealingReceipt->SetStringField(TEXT("nominal_hp_restored_exact"),NormalRestored.ToExactString());
    HealingReceipt->SetStringField(TEXT("overflow_hp_restored_exact"),OverflowRestored.ToExactString());
    HealingReceipt->SetStringField(TEXT("overheal_barrier_granted_exact"),BarrierGranted.ToExactString());
    FJsonSerializer::Serialize(HealingReceipt,TJsonWriterFactory<>::Create(&Healing.PayloadJson));
    const int64 HealingSequence=Log.GetNextSequence();
    Log.Append(MoveTemp(Healing));
    if (ActuallyRestored.GetSign()>0)
        QueueTriggerEvent(TEXT("OnHealingApplied"),SourceUnitId,TargetUnitId,SkillId,HealingSequence);
    if (BarrierGranted.GetSign()>0)
        QueueTriggerEvent(TEXT("OnOverhealBarrierGranted"),SourceUnitId,TargetUnitId,SkillId,HealingSequence);

    if (OutExactHpRestored) *OutExactHpRestored=ActuallyRestored;
    return true;
}

void FOGTurnBattle::RecordNativeCompletedSkill(const FOGResolvedCombatAction& Action,int64 Sequence,const FOGContentId& AcceptedVersion)
{
    if (!Action.SkillId.IsValid()) return;
    auto& History=NativeCompletedSkills.FindOrAdd(Action.SourceUnitId);
    if (const auto* Previous=History.Find(Action.SkillId)) NativeCompletionVersions.Remove(*Previous);
    History.Add(Action.SkillId,Sequence);
    if (AcceptedVersion.IsValid()) NativeCompletionVersions.Add(Sequence,AcceptedVersion);
}

bool FOGTurnBattle::ChangePresenceMutating(
    const FOGEntityId& UnitId,
    EOGCombatPresence NewPresence,
    FString& OutError)
{
    OutError.Reset();

    FOGCombatUnitState* Unit =
        FindMutableUnit(UnitId);

    if (!Unit)
    {
        OutError = TEXT("Combat unit not found.");
        return false;
    }

    if (NewPresence ==
        EOGCombatPresence::Active)
    {
        if (!Unit->IsAlive())
        {
            OutError = TEXT("Defeated unit cannot become active without first being restored above zero HP.");
            return false;
        }

        if (Unit->OccupiedLaneIndex == INDEX_NONE ||
            (State.ExecutionMode==EOGCombatExecutionMode::Turn &&
             (!HasAuthoredTurnLane(Unit->TeamIndex,Unit->OccupiedLaneIndex) ||
              (Unit->Presence!=EOGCombatPresence::Active &&
               IsBattlefieldLaneOccupied(Unit->TeamIndex,Unit->OccupiedLaneIndex)))))
        {
            OutError = TEXT("Activation requires this team's actual unconflicted authored battlefield lane.");
            return false;
        }

        if (CountActiveForTeam(
                State.Units,
                Unit->TeamIndex) >=
            FOGTurnTeamState::MaxActiveSize &&
            Unit->Presence !=
                EOGCombatPresence::Active)
        {
            OutError = TEXT("Cannot exceed six active characters on a turn-combat team.");
            return false;
        }
    }

    Unit->Presence = NewPresence;

    if (NewPresence !=
            EOGCombatPresence::Active &&
        NewPresence !=
            EOGCombatPresence::Defeated)
    {
        Unit->OccupiedLaneIndex = INDEX_NONE;
    }

    FOGCombatLogEvent Event;
    Event.Type =
        EOGCombatLogEventType::PresenceChanged;
    Event.SourceUnitId = UnitId;
    Event.PayloadJson = FString::Printf(
        TEXT("{\"presence\":%d}"),
        static_cast<int32>(NewPresence));
    Log.Append(MoveTemp(Event));

    return true;
}

bool FOGTurnBattle::ResolvePendingReplacements(FString& OutError)
{
    if (!CanBeginRootCombatMutation(OutError)) return false;
    FOGTurnBattle Candidate=*this;
    TGuardValue<bool> CandidateScope(Candidate.bCombatMutationCandidate,true);
    if (!Candidate.ResolvePendingReplacementsMutating(OutError)) return false;
    return CommitCombatCandidate(MoveTemp(Candidate),OutError);
}

bool FOGTurnBattle::ResolvePendingReplacementsMutating(FString& OutError)
{
    OutError.Reset();
    if (!ValidateCombatSequenceAdmission(OutError)) return false;

    if (!OutstandingTriggeredActionSequences.IsEmpty())
    {
        OutError = TEXT("Cannot perform succession before all defeat-triggered actions have resolved.");
        return false;
    }

    if (State.ExecutionMode==EOGCombatExecutionMode::World)
    {
        for (const auto& Id:PendingDefeatedUnitIds) if (auto* Unit=FindMutableUnit(Id)) Unit->OccupiedLaneIndex=INDEX_NONE;
        PendingDefeatedUnitIds.Reset();
        if (!ResolveWorldPartyDefeatFallback(OutError)) return false;
        EvaluateBattleCompletion(); return true;
    }
    TArray<FOGEntityId> Pending =
        MoveTemp(PendingDefeatedUnitIds);
    PendingDefeatedUnitIds.Reset();

    // Pass 1: direct successors. Revival has priority because a unit restored to
    // Active keeps its occupied lane and therefore creates no vacancy.
    for (const FOGEntityId& DefeatedId : Pending)
    {
        FOGCombatUnitState* Defeated =
            FindMutableUnit(DefeatedId);

        if (!Defeated)
        {
            OutError = TEXT("Pending defeated unit no longer exists.");
            return false;
        }

        if (Defeated->Presence ==
                EOGCombatPresence::Active &&
            Defeated->IsAlive())
        {
            continue;
        }

        const int32 VacatedLane =
            Defeated->OccupiedLaneIndex;

        Defeated->OccupiedLaneIndex =
            INDEX_NONE;

        if (VacatedLane == INDEX_NONE ||
            IsBattlefieldLaneOccupied(
                Defeated->TeamIndex,
                VacatedLane))
        {
            continue;
        }

        if (FOGCombatUnitState* Direct =
                FindPreferredDirectSuccessor(
                    *Defeated))
        {
            if (!PromoteIntoLane(*Direct,VacatedLane,TEXT("direct_successor"),OutError)) return false;
        }
    }

    // Pass 2: global team rebalance. Preferred succession lanes are not sacred
    // empty slots. If a lane is exhausted, surviving reserves from another
    // origin lane may fill it.
    for (const FOGTurnTeamState& Team :
         State.Teams)
    {
        TArray<int32> BattlefieldLanes;
        for (const FOGTurnSuccessionLane& Lane :
             Team.Lanes)
        {
            BattlefieldLanes.Add(
                Lane.LaneIndex);
        }

        BattlefieldLanes.Sort();

        for (const int32 LaneIndex :
             BattlefieldLanes)
        {
            if (IsBattlefieldLaneOccupied(
                    Team.TeamIndex,
                    LaneIndex))
            {
                continue;
            }

            FOGCombatUnitState* Fallback =
                FindFallbackReserve(
                    Team.TeamIndex);

            if (!Fallback)
            {
                continue;
            }

            if (!PromoteIntoLane(*Fallback,LaneIndex,TEXT("cross_lane_rebalance"),OutError)) return false;
        }
    }

    FlushTriggerRuntimeQueueToBattleQueue();
    if (!ValidateCombatSequenceAdmission(OutError)) return false;

    if (OutstandingTriggeredActionSequences.IsEmpty())
    {
        EvaluateBattleCompletion();
    }

    return true;
}

TArray<FOGQueuedTriggeredAction>
FOGTurnBattle::DrainTriggeredActions()
{
    TArray<FOGQueuedTriggeredAction> Result =
        MoveTemp(PendingTriggeredActions);
    PendingTriggeredActions.Reset();
    return Result;
}

bool FOGTurnBattle::ResolveRankSuppressionMultiplier(
    const FOGEntityId& SourceUnitId,
    const FOGEntityId& TargetUnitId,
    FName ChannelId,
    int32& OutMultiplierBps,
    FString& OutError) const
{
    const FOGCombatUnitState* Source =
        FindUnit(SourceUnitId);
    const FOGCombatUnitState* Target =
        FindUnit(TargetUnitId);

    if (!Source ||
        !Target)
    {
        OutMultiplierBps = 10000;
        OutError =
            TEXT("Rank-suppression query references a missing turn-combat unit.");
        return false;
    }

    return FOGCombatRankHooks::ResolveChannelMultiplier(
        *Source,
        *Target,
        ChannelId,
        RankSuppressionResolver,
        OutMultiplierBps,
        OutError);
}

bool FOGTurnBattle::CompleteTriggeredAction(int64 QueueSequence,FString& OutError)
{
    if (!CanBeginRootCombatMutation(OutError)) return false;
    FOGTurnBattle Candidate=*this;
    TGuardValue<bool> CandidateScope(Candidate.bCombatMutationCandidate,true);
    if (!Candidate.CompleteTriggeredActionMutating(QueueSequence,OutError)) return false;
    return CommitCombatCandidate(MoveTemp(Candidate),OutError);
}

bool FOGTurnBattle::CompleteTriggeredActionMutating(int64 QueueSequence,FString& OutError)
{
    OutError.Reset();

    if (!OutstandingTriggeredActionSequences.Contains(
            QueueSequence))
    {
        OutError = TEXT("Triggered action sequence is unknown or already completed.");
        return false;
    }

    OutstandingTriggeredActionSequences.Remove(
        QueueSequence);

    // Triggered effects may themselves have generated new events.
    FlushTriggerRuntimeQueueToBattleQueue();
    if (!ValidateCombatSequenceAdmission(OutError)) return false;

    if (OutstandingTriggeredActionSequences.IsEmpty())
    {
        return ResolvePendingReplacementsMutating(OutError);
    }

    return true;
}

FOGCombatUnitState* FOGTurnBattle::FindMutableUnit(
    const FOGEntityId& UnitId)
{
    return State.Units.FindByPredicate(
        [&UnitId](const FOGCombatUnitState& Unit)
        {
            return Unit.UnitEntityId == UnitId;
        });
}

const FOGCombatUnitState* FOGTurnBattle::FindUnit(
    const FOGEntityId& UnitId) const
{
    return State.Units.FindByPredicate(
        [&UnitId](const FOGCombatUnitState& Unit)
        {
            return Unit.UnitEntityId == UnitId;
        });
}

const FOGTurnTeamState* FOGTurnBattle::FindTeam(
    int32 TeamIndex) const
{
    return State.Teams.FindByPredicate(
        [TeamIndex](const FOGTurnTeamState& Team)
        {
            return Team.TeamIndex ==
                   TeamIndex;
        });
}

const FOGTurnSuccessionLane*
FOGTurnBattle::FindOriginLane(
    int32 TeamIndex,
    const FOGEntityId& UnitId,
    int32& OutUnitDepth) const
{
    OutUnitDepth = INDEX_NONE;

    const FOGTurnTeamState* Team =
        FindTeam(TeamIndex);

    if (!Team)
    {
        return nullptr;
    }

    for (const FOGTurnSuccessionLane& Lane :
         Team->Lanes)
    {
        const int32 Index =
            Lane.OrderedUnitIds.IndexOfByPredicate(
                [&UnitId](
                    const FOGEntityId& Candidate)
                {
                    return Candidate ==
                           UnitId;
                });

        if (Index != INDEX_NONE)
        {
            OutUnitDepth = Index;
            return &Lane;
        }
    }

    return nullptr;
}

FOGCombatUnitState*
FOGTurnBattle::FindPreferredDirectSuccessor(
    const FOGCombatUnitState& Defeated)
{
    int32 Depth = INDEX_NONE;
    const FOGTurnSuccessionLane* Lane =
        FindOriginLane(
            Defeated.TeamIndex,
            Defeated.UnitEntityId,
            Depth);

    if (!Lane)
    {
        return nullptr;
    }

    for (int32 Index = Depth + 1;
         Index < Lane->OrderedUnitIds.Num();
         ++Index)
    {
        FOGCombatUnitState* Candidate =
            FindMutableUnit(
                Lane->OrderedUnitIds[Index]);

        if (Candidate &&
            Candidate->Presence ==
                EOGCombatPresence::Reserve &&
            Candidate->IsAlive())
        {
            return Candidate;
        }
    }

    return nullptr;
}

FOGCombatUnitState*
FOGTurnBattle::FindFallbackReserve(
    int32 TeamIndex)
{
    FOGCombatUnitState* Best = nullptr;
    int32 BestDepth = INDEX_NONE;
    int32 BestOriginLane = MAX_int32;
    bool bBestOriginOccupied = false;

    for (FOGCombatUnitState& Candidate :
         State.Units)
    {
        if (Candidate.TeamIndex != TeamIndex ||
            Candidate.Presence !=
                EOGCombatPresence::Reserve ||
            !Candidate.IsAlive())
        {
            continue;
        }

        int32 Depth = INDEX_NONE;
        const FOGTurnSuccessionLane* Origin =
            FindOriginLane(
                TeamIndex,
                Candidate.UnitEntityId,
                Depth);

        if (!Origin)
        {
            continue;
        }

        const bool bOriginOccupied =
            IsBattlefieldLaneOccupied(
                TeamIndex,
                Origin->LaneIndex);

        const bool bBetter =
            Best == nullptr ||
            (bOriginOccupied &&
             !bBestOriginOccupied) ||
            (bOriginOccupied ==
                 bBestOriginOccupied &&
             Depth > BestDepth) ||
            (bOriginOccupied ==
                 bBestOriginOccupied &&
             Depth == BestDepth &&
             Origin->LaneIndex <
                 BestOriginLane) ||
            (bOriginOccupied ==
                 bBestOriginOccupied &&
             Depth == BestDepth &&
             Origin->LaneIndex ==
                 BestOriginLane &&
             Candidate.UnitEntityId.ToString().Compare(
                 Best->UnitEntityId.ToString(),
                 ESearchCase::CaseSensitive) < 0);

        if (bBetter)
        {
            Best = &Candidate;
            BestDepth = Depth;
            BestOriginLane =
                Origin->LaneIndex;
            bBestOriginOccupied =
                bOriginOccupied;
        }
    }

    return Best;
}

bool FOGTurnBattle::HasAuthoredTurnLane(int32 TeamIndex,int32 BattlefieldLane) const
{
    const auto* Team=FindTeam(TeamIndex);
    return Team && Team->Lanes.ContainsByPredicate([BattlefieldLane](const auto& Lane)
    { return Lane.LaneIndex==BattlefieldLane; });
}

bool FOGTurnBattle::IsBattlefieldLaneOccupied(
    int32 TeamIndex,
    int32 BattlefieldLane) const
{
    return State.Units.ContainsByPredicate(
        [TeamIndex, BattlefieldLane](
            const FOGCombatUnitState& Unit)
        {
            return Unit.TeamIndex ==
                       TeamIndex &&
                   Unit.Presence ==
                       EOGCombatPresence::Active &&
                   Unit.IsAlive() &&
                   Unit.OccupiedLaneIndex ==
                       BattlefieldLane;
        });
}

bool FOGTurnBattle::PromoteIntoLane(
    FOGCombatUnitState& Unit,
    int32 BattlefieldLane,
    const TCHAR* Reason,FString& Error)
{
    if (!HasAuthoredTurnLane(Unit.TeamIndex,BattlefieldLane) ||
        IsBattlefieldLaneOccupied(Unit.TeamIndex,BattlefieldLane))
    { Error=TEXT("Reserve promotion requires a vacant authored lane of its own team."); return false; }
    // Normal succession joins the same speed/action-value timeline as
    // ordinary actions. Preserved SPD effects matter at the first action too.
    int64 EntryDelay=0,EntryValue=0;
    if (!NativeEffectActionDelay(Unit,FMath::Max<int64>(1,Unit.DefaultActionDelay),EntryDelay,Error)) return false;
    if (!OGCheckedCombatClock::TryAdd(State.CurrentActionValue,EntryDelay,EntryValue))
    { Error=TEXT("Reserve entry exceeds the current Turn representation."); return false; }
    Unit.Presence=EOGCombatPresence::Active;
    Unit.OccupiedLaneIndex=BattlefieldLane;
    Unit.NextActionValue=FMath::Max(Unit.NextActionValue,EntryValue);

    const int64 EntrySequence =
        Log.GetNextSequence();

    FOGCombatLogEvent Event;
    Event.Type =
        EOGCombatLogEventType::PresenceChanged;
    Event.SourceUnitId =
        Unit.UnitEntityId;
    Event.PayloadJson =
        FString::Printf(
            TEXT("{\"presence\":%d,\"lane\":%d,\"reason\":\"%s\"}"),
            static_cast<int32>(
                EOGCombatPresence::Active),
            BattlefieldLane,
            Reason);
    Log.Append(MoveTemp(Event));

    QueueTriggerEvent(
        OGCombatEventNames::Entry(),
        Unit.UnitEntityId,
        Unit.UnitEntityId,
        FOGContentId(),
        EntrySequence);
    return true;
}

void FOGTurnBattle::QueueTriggerEvent(
    FName EventType,
    const FOGEntityId& SourceUnitId,
    const FOGEntityId& TargetUnitId,
    const FOGContentId& SkillId,
    int64 SourceSequence)
{
    if (Log.HasSequenceFailure() || TriggerRuntime.HasSequenceFailure() || bNativeAbilityRevisionFailure) return;
    FOGCombatTriggerContext Context;
    Context.EventType = EventType;
    Context.SourceUnitId =
        SourceUnitId;
    Context.TargetUnitId =
        TargetUnitId;
    Context.SkillId = SkillId;
    Context.SourceSequence =
        SourceSequence;
    Context.bReactionOrigin=NativeReactionProof.IsSet();

    const FOGCombatConditionEvaluator Evaluate=[this](const FOGCombatTriggerBinding& B,
        const FOGConditionDefinition& C,const FOGCombatTriggerContext& E)
        { return EvaluateNativePassiveCondition(B,C,E); };
    const FOGCombatTriggerBindingAdmission Admitted=[this](const FOGCombatTriggerBinding& B,const FOGCombatTriggerContext&)
    {
        const auto* Native=NativePassiveRules.Find(NativePassiveKey(B.OwnerUnitId,B.Trigger.TriggerId));
        if (!Native) return true;
        const auto* Owner=FindUnit(B.OwnerUnitId);
        return Owner && IsNativePassiveCurrentlyOwned(B.OwnerUnitId,Native->PassiveSkillId) &&
            (!Native->Rule.bRequiresTeamLeader || IsTurnTeamLeader(*Owner));
    };
    TriggerRuntime.QueueForEvent(Context,&Evaluate,&Admitted);
}

void FOGTurnBattle::FlushTriggerRuntimeQueueToBattleQueue()
{
    if (Log.HasSequenceFailure() || TriggerRuntime.HasSequenceFailure() || bNativeAbilityRevisionFailure) return;
    TArray<FOGQueuedTriggeredAction> NewlyQueued =
        TriggerRuntime.DrainQueuedActions();

    for (FOGQueuedTriggeredAction& Queued :
         NewlyQueued)
    {
        FOGCombatLogEvent LogEvent;
        LogEvent.Type =
            EOGCombatLogEventType::TriggeredActionQueued;
        LogEvent.SourceUnitId =
            Queued.OwnerUnitId;
        LogEvent.SkillId =
            Queued.ActionId;
        LogEvent.PayloadJson =
            FString::Printf(
                TEXT("{\"queue_sequence\":%lld,\"trigger\":\"%s\",\"source_sequence\":%lld,\"queue_sequence_exact\":\"%lld\",\"source_sequence_exact\":\"%lld\"}"),
                Queued.QueueSequence,
                *Queued.TriggerId.ToString(),
                Queued.SourceSequence,Queued.QueueSequence,Queued.SourceSequence);
        Log.Append(MoveTemp(LogEvent));
        if (Log.HasSequenceFailure()) return;
        OutstandingTriggeredActionSequences.Add(Queued.QueueSequence);
        PendingTriggeredActions.Add(
            MoveTemp(Queued));
    }
}

void FOGTurnBattle::EvaluateBattleCompletion()
{
    if (State.Status !=
        EOGTurnBattleStatus::Running)
    {
        return;
    }

    if (bSettlingIndependentDelivery || !OutstandingTriggeredActionSequences.IsEmpty() || !WorldCasts.IsEmpty())
    {
        return;
    }

    int32 TeamsWithLivingUnits = 0;

    for (const FOGTurnTeamState& Team :
         State.Teams)
    {
        const bool bHasLivingUnit =
            State.Units.ContainsByPredicate(
                [this,&Team](
                    const FOGCombatUnitState& Unit)
                {
                    return Unit.TeamIndex==Team.TeamIndex && State.KeepsTeamInContention(Unit);
                });

        if (bHasLivingUnit)
        {
            ++TeamsWithLivingUnits;
        }
    }

    if (TeamsWithLivingUnits <= 1)
    {
        State.Status =
            EOGTurnBattleStatus::Completed;

        State.WorldWithdrawalRequests.Reset();
        ClearNativeEncounterEffects();
        FOGCombatLogEvent Event;
        Event.Type =
            EOGCombatLogEventType::BattleEnded;
        Log.Append(MoveTemp(Event));
    }
}
