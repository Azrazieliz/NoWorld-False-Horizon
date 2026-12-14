#include "Combat/OGNativeTurnAgentComponent.h"
#include "Combat/OGTurnContactActionComponent.h"
#include "Content/OGDefinitionLibrary.h"
#include "Characters/OGCharacterGameplayDefinition.h"

#include "Combat/OGCanonicalCombatActorBindingComponent.h"
#include "Combat/OGNativeCombatAbility.h"
#include "Combat/OGNativeBattleCommands.h"
#include "Combat/OGGroundedTurnSelection.h"
#include "Combat/OGWorldAbilityExecutionComponent.h"
#include "AIController.h"
#include "Navigation/PathFollowingComponent.h"
#include "Dom/JsonObject.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "Runtime/OGGate12RulerSessionSubsystem.h"
#include "Runtime/OGPresentationModeSubsystem.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

UOGNativeTurnPolicy* UOGNativeTurnPolicy::ResolveOwnedSource(
    const TSoftObjectPtr<UOGNativeTurnPolicy>& Explicit,const UOGCharacterGameplayDefinition* Kit,
    FOGOptionalPackageHost* Host,TUniquePtr<FOGDefinitionConsumerLease>& OutLease,FString& Error)
{
    OutLease.Reset();
    auto* Library=UOGDefinitionLibrary::Get();
    TUniquePtr<FOGDefinitionConsumerLease> Lease;
    UOGNativeTurnPolicy* Candidate=nullptr;
    if (!Explicit.IsNull())
    {
        const FSoftObjectPath Path=Explicit.ToSoftObjectPath();
        auto* Loaded=Explicit.Get();
        if (Library && Loaded) Lease=Library->AcquireAssetConsumer(Loaded,Host,Error,true);
        else Lease=FOGDefinitionConsumerLease::ForBase(Host,Path,Error);
        if (!Lease || !Lease->ValidateAsset(Path,Error)) return nullptr;
        Candidate=Explicit.LoadSynchronous();
        if (!Candidate || FSoftObjectPath(Candidate)!=Path)
        { Error=TEXT("Authored opponent policy could not be loaded from its exact source."); return nullptr; }
    }
    else if (Library && Kit && Kit->TurnPolicy.Id.IsValid())
    {
        Candidate=Cast<UOGNativeTurnPolicy>(Library->Resolve(Kit->TurnPolicy.System,Kit->TurnPolicy.Id));
        if (Candidate)
            Lease=Library->AcquireConsumer(Kit->TurnPolicy.System,Kit->TurnPolicy.Id,Candidate,Host,Error);
        if (!Lease || !Lease->ValidateAsset(FSoftObjectPath(Candidate),Error)) return nullptr;
    }
    if (!Candidate || !Lease) return nullptr;
    OutLease=MoveTemp(Lease);
    return Candidate;
}

bool UOGNativeTurnPolicy::ReadCanonicalActorState(IOGWorldStore& Store,const FOGCombatUnitState& Unit,
    const FOGEntityId& LocalRuler,bool bAllowOwnedCompanion,FName& Phase,FString& Error) const
{
    Phase = NAME_None;
    bool bFound = false; FName Kind; FString Saved; int64 Revision = 0;
    if (!Store.TryReadEntity(Unit.UnitEntityId, bFound, Kind, Saved, Revision, Error)) return false;
    if (!bFound || Kind == TEXT("ruler"))
    { Error = TEXT("Opponent must already exist as a canonical non-Ruler entity."); return false; }
    TSharedPtr<FJsonObject> State;
    if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Saved), State) || !State || State->HasField(TEXT("diagnosticFixture")))
    { Error = TEXT("Opponent state is missing, malformed or diagnostic-only."); return false; }
    FString Identity, Version, Life;
    if (!State->TryGetStringField(CanonicalIdentityField.ToString(), Identity) || Identity != Unit.IdentityId.ToString() ||
        !State->TryGetStringField(CanonicalVersionField.ToString(), Version) || Version != Unit.SkillSet.CurrentForm.ToString() ||
        !State->TryGetStringField(CanonicalLifeField.ToString(), Life) || Life != RequiredLifeValue)
    { Error = TEXT("Canonical opponent identity, kit or life state does not match the authored policy."); return false; }
    FOGCharacterManifestationRecord Copy;
    if (!Store.TryReadCharacterManifestation(Unit.UnitEntityId, bFound, Copy, Error)) return false;
    if (bFound && (Copy.IdentityId != Unit.IdentityId || Copy.ActiveVersionId != Unit.SkillSet.CurrentForm ||
        !Copy.IsLiveLifecycle() || (!bAllowOwnedCompanion && LocalRuler.IsValid() && Copy.OwningRulerId == LocalRuler)))
    { Error = TEXT("An opponent agent cannot control the local Ruler's owned roster or an invalid manifestation."); return false; }
    FOGWorldPresenceRecord Presence;
    if (!Store.TryReadWorldPresence(Unit.UnitEntityId, bFound, Presence, Error) || !bFound)
    { if (Error.IsEmpty()) Error = TEXT("Canonical opponent has no real World presence."); return false; }
    if (!CanonicalPhaseField.IsNone())
    {
        FString SavedPhase;
        if (!State->TryGetStringField(CanonicalPhaseField.ToString(), SavedPhase) || SavedPhase.IsEmpty())
        { Error = TEXT("Authored canonical opponent phase is unavailable."); return false; }
        Phase = FName(*SavedPhase);
    }
    return true;
}

UOGNativeTurnAgentComponent::UOGNativeTurnAgentComponent()
{
    PrimaryComponentTick.bCanEverTick = true;
    PrimaryComponentTick.TickInterval = 0.1f;
}

void UOGNativeTurnAgentComponent::BeginPlay()
{
    Super::BeginPlay();
    if (Core.IsValid())
    {
        Core->OnCanonicalRuntimeReleasing.RemoveAll(this);
        Core->OnNativeBattleStateCommitted.RemoveAll(this);
    }
    Core = GetWorld() && GetWorld()->GetGameInstance()
        ? GetWorld()->GetGameInstance()->GetSubsystem<UOGGameCoreSubsystem>() : nullptr;
    if (Core.IsValid()) Core->OnCanonicalRuntimeReleasing.AddUObject(this, &ThisClass::HandleRuntimeReleasing);
}

bool UOGNativeTurnAgentComponent::ConfigureBattleUnit(const FOGEntityId& BattleId,
    const FOGEntityId& UnitId, FString& Error)
{
    Error.Reset();
    UOGGameCoreSubsystem* Runtime = GetWorld() && GetWorld()->GetGameInstance()
        ? GetWorld()->GetGameInstance()->GetSubsystem<UOGGameCoreSubsystem>() : nullptr;
    const FOGTurnBattle* Battle = Runtime ? Runtime->GetOwnedLuminousTurnBattle() : nullptr;
    if (!IsInGameThread() || bSubmitting || !Runtime || !Runtime->IsCoreReady())
    { Error=TEXT("Opponent policy requires a ready game-thread authority."); return false; }
    const UOGCharacterGameplayDefinition* Kit=nullptr;
    if (Policy.IsNull() && Battle)
    {
        const auto* Unit=Battle->GetState().Units.FindByPredicate([&](const auto& U){return U.UnitEntityId==UnitId;});
        auto* Library=UOGDefinitionLibrary::Get();
        const auto* CandidateKit=Library && Unit?Cast<UOGCharacterGameplayDefinition>(
            Library->Resolve(TEXT("character"),Unit->SkillSet.CurrentForm)):nullptr;
        if (CandidateKit && CandidateKit->IdentityId==Unit->IdentityId) Kit=CandidateKit;
    }
    TUniquePtr<FOGDefinitionConsumerLease> CandidatePolicyLease;
    auto* CandidatePolicy=UOGNativeTurnPolicy::ResolveOwnedSource(Policy,Kit,
        Runtime->GetOptionalPackageHost(),CandidatePolicyLease,Error);
    // Resolving a package can synchronously reconstruct an encounter.
    Battle=IsValid(Runtime)?Runtime->GetOwnedLuminousTurnBattle():nullptr;
    TArray<UOGCanonicalCombatActorBindingComponent*> SourceBindings;
    if (GetOwner()) GetOwner()->GetComponents<UOGCanonicalCombatActorBindingComponent>(SourceBindings);
    UOGCanonicalCombatActorBindingComponent* CandidateBody = SourceBindings.Num() == 1 ? SourceBindings[0] : nullptr;
    if (!IsInGameThread() || bSubmitting || !GetWorld() || !GetWorld()->IsGameWorld() ||
        !IsValid(Runtime) || !Runtime->IsCoreReady() || !Runtime->GetWorldStore() || !Battle ||
        Battle->GetState().BattleId != BattleId || Battle->GetState().Status != EOGTurnBattleStatus::Running ||
        !IsValid(CandidatePolicy) || !CandidatePolicy->Validate(Error) || !IsValid(CandidateBody) ||
        !CandidateBody->IsBoundTo(BattleId, UnitId))
    { if (Error.IsEmpty()) Error = TEXT("An authored policy and existing actual native battle body are required."); return false; }
    const APawn* Pawn = Cast<APawn>(GetOwner());
    if (Pawn && Cast<APlayerController>(Pawn->GetController()))
    { Error = TEXT("Opponent agents never command a human-controlled pawn."); return false; }
    const FOGCombatUnitState* Unit = Battle->GetState().Units.FindByPredicate(
        [&UnitId](const FOGCombatUnitState& U) { return U.UnitEntityId == UnitId; });
    const UOGGate12RulerSessionSubsystem* Session = GetWorld()->GetGameInstance()->GetSubsystem<UOGGate12RulerSessionSubsystem>();
    if (!Session || !Session->IsBoundToStoredRuler() || Session->BoundRulerId != Runtime->GetOwnedBattleRulerId() ||
        !Unit || !Unit->CanAct() || !CandidatePolicy->MatchesSource(Unit->IdentityId,Unit->SkillSet.CurrentForm) ||
        UnitId == Session->BoundRulerId || (UnitId == Session->SelectedManifestationId &&
         Battle->GetState().ExecutionMode!=EOGCombatExecutionMode::World))
    { Error = TEXT("Opponent policy cannot borrow a different source unit, kit or the local player."); return false; }
    for (const FOGNativeTurnRule& Rule : CandidatePolicy->Rules)
        if (!Unit->SkillSet.ActiveSkills.Contains(Rule.SkillId) && !Unit->SkillSet.IsUltimate(Rule.SkillId))
        { Error = TEXT("An AI rule refers to an ability absent from the source unit's exact kit."); return false; }
    FName Phase;
    if (!CandidatePolicy->ReadCanonicalActorState(*Runtime->GetWorldStore(), *Unit,
        Session ? Session->BoundRulerId : FOGEntityId(),
        Battle->GetState().ExecutionMode==EOGCombatExecutionMode::World,Phase, Error)) return false;
    TArray<UOGNativeCombatAbility*> Abilities; TArray<FOGContentId> Required;
    // Keep independently published rule assets pinned until the canonical
    // battle admission acquires its own consumer closure.
    TArray<TUniquePtr<FOGDefinitionConsumerLease>> RuleAbilityLeases;
    for (const auto& Rule:CandidatePolicy->Rules)
    {
        Required.AddUnique(Rule.SkillId);
        if (!Rule.NativeAbility.IsNull())
        {
            const FSoftObjectPath Path=Rule.NativeAbility.ToSoftObjectPath();
            FString SourceError;
            if (!CandidatePolicyLease->ValidateAsset(Path,SourceError))
            {
                auto* Host=Runtime->GetOptionalPackageHost();
                auto* Library=UOGDefinitionLibrary::Get();
                TUniquePtr<FOGDefinitionConsumerLease> SourceLease;
                if (Library && Rule.NativeAbility.Get())
                    SourceLease=Library->AcquireAssetConsumer(Rule.NativeAbility.Get(),Host,SourceError,true);
                else SourceLease=FOGDefinitionConsumerLease::ForBase(Host,Path,SourceError);
                if (!SourceLease || !SourceLease->ValidateAsset(Path,SourceError))
                { Error=TEXT("Authored opponent ability has no exact installed source. ")+SourceError; return false; }
                RuleAbilityLeases.Add(MoveTemp(SourceLease));
            }
            auto* Ability=Rule.NativeAbility.LoadSynchronous();
            if (!Ability || FSoftObjectPath(Ability)!=Path)
            { Error=TEXT("Authored opponent ability asset is unavailable or redirected."); return false; }
            if (Ability->Definition.SkillId!=Rule.SkillId)
            { Error=TEXT("AI rule and actual ability asset have different skill identities."); return false; }
            Abilities.AddUnique(Ability);
        }
    }
    if (!IsValid(Runtime) || !Runtime->ConfigureOwnedNativeAbilities(UnitId,Abilities,Required,Error)) return false;
    Battle=IsValid(Runtime)?Runtime->GetOwnedLuminousTurnBattle():nullptr;
    const auto* Current=Battle?Battle->GetState().Units.FindByPredicate(
        [&](const auto& Entry){return Entry.UnitEntityId==UnitId;}):nullptr;
    if (!Current || !Current->CanAct() || Battle->GetState().BattleId!=BattleId ||
        Battle->GetState().Status!=EOGTurnBattleStatus::Running || !IsValid(CandidateBody) ||
        !CandidateBody->IsBoundTo(BattleId,UnitId) || !IsValid(CandidatePolicy) ||
        !CandidatePolicy->MatchesSource(Current->IdentityId,Current->SkillSet.CurrentForm) ||
        !CandidatePolicyLease || !CandidatePolicyLease->ValidateAsset(FSoftObjectPath(CandidatePolicy),Error))
    { if (Error.IsEmpty()) Error=TEXT("The actor or its policy changed while admitting the original abilities."); return false; }

    if (Core.IsValid())
    {
        Core->OnCanonicalRuntimeReleasing.RemoveAll(this);
        Core->OnNativeBattleStateCommitted.RemoveAll(this);
    }
    Core = Runtime; Body = CandidateBody; ActivePolicy = CandidatePolicy;
    TurnPolicyGrant=FGuid::NewGuid();
    ActivePolicyLease=MoveTemp(CandidatePolicyLease);
    BoundBattleId = BattleId; BoundUnitId = UnitId;
    Core->OnCanonicalRuntimeReleasing.AddUObject(this, &ThisClass::HandleRuntimeReleasing);
    Core->OnNativeBattleStateCommitted.AddUObject(this,&ThisClass::HandleBattleCommitted);
    RetryDecision();
    Status.Reset();
    return true;
}

void UOGNativeTurnAgentComponent::RetryDecision()
{
    StopAbilityApproach();
    bAutoBindingEnabled = true;
    FailedSequence = ObservedSequence = -1; FailedAbilityRevision=-1;
    FailedTurnStamp.Reset(); LastAutoStamp.Reset();
    PendingTurnTargetBodies.Reset();
    ReadyAtSeconds = -1.0;
    LastAutoBattleId = LastAutoUnitId = FOGEntityId(); LastAutoAbilityRevision=-1; LastAutoDefinitionRevision=-1;
}

void UOGNativeTurnAgentComponent::ReleaseBattleUnit()
{
    if (Core.IsValid()) Core->OnNativeBattleStateCommitted.RemoveAll(this);
    TurnPolicyGrant.Invalidate();
    BoundBattleId = BoundUnitId = FOGEntityId();
    ActivePolicy = nullptr; ActivePolicyLease.Reset(); Body.Reset(); RetryDecision();
    bAutoBindingEnabled = false;
}

bool UOGNativeTurnAgentComponent::ReadCanonicalPhase(const FOGCombatUnitState& Unit,
    FName& OutPhase, FString& Error) const
{
    if (!Core.IsValid() || !Core->IsCoreReady() || !Core->GetWorldStore() || !ActivePolicy) return false;
    const UOGGate12RulerSessionSubsystem* Session = GetWorld()->GetGameInstance()->GetSubsystem<UOGGate12RulerSessionSubsystem>();
    if (!Session || !Session->IsBoundToStoredRuler() || Session->BoundRulerId != Core->GetOwnedBattleRulerId())
    { Error = TEXT("The local Ruler no longer owns this actual encounter."); return false; }
    return ActivePolicy->ReadCanonicalActorState(*Core->GetWorldStore(), Unit,
        Session ? Session->BoundRulerId : FOGEntityId(),
        Core->GetOwnedLuminousTurnBattle() && Core->GetOwnedLuminousTurnBattle()->GetState().ExecutionMode==EOGCombatExecutionMode::World,OutPhase, Error);
}

TOptional<FOGCanonicalReadStamp> UOGNativeTurnAgentComponent::CurrentDecisionStamp() const
{
    FOGCanonicalReadStamp Stamp;
    const auto* Store=Core.IsValid()?Core->GetWorldStore():nullptr;
    if (Store && Store->TryGetCanonicalReadStamp(Stamp)) return TOptional<FOGCanonicalReadStamp>(Stamp);
    return {};
}

void UOGNativeTurnAgentComponent::RememberFailedTurn(const FOGTurnBattle& Battle)
{
    FailedSequence=Battle.GetLog().GetNextSequence();
    FailedAbilityRevision=Battle.GetNativeAbilityRevision();
    FailedTurnStamp=CurrentDecisionStamp();
}

bool UOGNativeTurnAgentComponent::IsTurnDecisionBlocked(const FOGTurnBattle& Battle) const
{
    if (FailedSequence != Battle.GetLog().GetNextSequence() ||
        FailedAbilityRevision != Battle.GetNativeAbilityRevision() || FailedTurnStamp!=CurrentDecisionStamp())
        return false;

    // World streaming may reconnect an actual canonical target without
    // changing battle sequence or installed ability revision.
    for (const FOGEntityId& Id : PendingTurnTargetBodies)
        if (UOGCanonicalCombatActorBindingComponent::FindActualWorldActor(GetWorld(), BoundBattleId, Id))
            return false;
    return true;
}

bool UOGNativeTurnAgentComponent::StepOwnTurn(FString& Error)
{
    Error.Reset();
    const FOGTurnBattle* Battle = Core.IsValid() ? Core->GetOwnedLuminousTurnBattle() : nullptr;
    if (!IsInGameThread() || bSubmitting || !Core.IsValid() || !Core->IsCoreReady() || !Battle || !ActivePolicy ||
        !Body.IsValid() || !Body->IsBoundTo(BoundBattleId, BoundUnitId) ||
        Battle->GetState().BattleId != BoundBattleId || Battle->GetState().Status != EOGTurnBattleStatus::Running)
    { Error = TEXT("No live authored opponent turn is bound."); return false; }
    const UOGPresentationModeSubsystem* Mode = GetWorld()->GetGameInstance()->GetSubsystem<UOGPresentationModeSubsystem>();
    if (Mode && Mode->GetMode()!=EOGPresentationMode::World && Battle->GetState().ExecutionMode!=EOGCombatExecutionMode::World) return false;
    if (Core->IsNativeTurnInspectionPaused() || Core->IsRulerTurnCommandStaged()) return false;
    // Do not submit a second action while the source character is
    // physically performing one that has not reached its contact marker.
    if (const auto* Pending =
        GetOwner()->FindComponentByClass<UOGTurnContactActionComponent>();
        Pending && Pending->IsAwaitingAuthoredContact())
        return false;
    if (ObserveHumanControl())
    { Error = TEXT("Human control replaced this opponent's AI control."); Status = Error; ReadyAtSeconds = -1.0; return false; }
    const auto OriginalBattle=BoundBattleId;
    const auto OriginalUnit=BoundUnitId;
    TGuardValue<bool> Submitting(bSubmitting, true);
    // Build authored policy choices from the admitted current kit, before a
    // Turn contact or World pending-start proof can hold this owner boundary.
    if (!Core->SynchronizeOwnedEarnedKits(Error)) { Status=Error; return false; }
    Battle=Core.IsValid() && Core->IsCoreReady()?Core->GetOwnedLuminousTurnBattle():nullptr;
    if (!Battle || !ActivePolicy || BoundBattleId!=OriginalBattle || BoundUnitId!=OriginalUnit ||
        Battle->GetState().BattleId!=OriginalBattle || Battle->GetState().Status!=EOGTurnBattleStatus::Running ||
        !Body.IsValid() || !Body->IsBoundTo(OriginalBattle,OriginalUnit) || ObserveHumanControl() ||
        Core->IsNativeTurnInspectionPaused() || Core->IsRulerTurnCommandStaged())
    { Error=TEXT("The autonomous decision changed while its earned skills were synchronized."); Status=Error; return false; }
    const bool WorldMode=Battle->GetState().ExecutionMode==EOGCombatExecutionMode::World;
    const int32 Acting=WorldMode?Battle->GetState().Units.IndexOfByPredicate([&](const auto& U){return U.UnitEntityId==BoundUnitId;}):Battle->SelectNextActingUnitIndex();
    if (!Battle->GetState().Units.IsValidIndex(Acting) || Battle->GetState().Units[Acting].UnitEntityId != BoundUnitId) return false;
    if (!ActivePolicy->MatchesSource(Battle->GetState().Units[Acting].IdentityId,
        Battle->GetState().Units[Acting].SkillSet.CurrentForm))
    { Error=TEXT("The current form needs its own installed policy."); return false; }
    const int64 Sequence = Battle->GetLog().GetNextSequence();
    if (!WorldMode && IsTurnDecisionBlocked(*Battle)) { Error = Status; return false; }
    PendingTurnTargetBodies.Reset();
    FName Phase;
    if (!ReadCanonicalPhase(Battle->GetState().Units[Acting], Phase, Error))
    { RememberFailedTurn(*Battle); Status = Error; return false; }
    if (Core->IsNativeEncounterAwaitingWorldRebind())
    { Error=TEXT("Native encounter is reconnecting its actual bodies."); return false; }
    const FOGOpponentTurnSelectionBasis Selection{BoundBattleId,BoundUnitId,Core->GetLastNativeBattleReceipt(),
        Sequence,Battle->GetNativeAbilityRevision(),TurnPolicyGrant,Phase,Battle->GetState().Units[Acting].TeamIndex};
    if (WorldMode)
    {
        if (Battle->GetUnitWorldCast(BoundUnitId).IsValid())
        {
            StopAbilityApproach();
            bool Replaced=false;
            if (!StepHeldWorldCast(Phase,Replaced,Error)) { Status=Error; return false; }
            if (Replaced) { Status.Reset(); ReadyAtSeconds=-1; }
            return Replaced;
        }
        bool Withdrawing=false;
        if (!StepWorldWithdrawal(Phase,Withdrawing,Error)) { Status=Error; return false; }
        if (Withdrawing) return true;
    }
    TSet<FName> RejectedRules;
    FString LastFailure;
    TArray<FOGResolvedCombatAction> Proposals;
    for (int32 Attempt=0;Attempt<ActivePolicy->Rules.Num();++Attempt)
    {
        FOGResolvedCombatAction Proposal; FName Rule;
        if (!ActivePolicy->BuildDecision(Battle->GetState(),BoundUnitId,Phase,Proposal,Rule,Error,&RejectedRules)) break;
        RejectedRules.Add(Rule);
        const auto* Authored=ActivePolicy->Rules.FindByPredicate([&](const auto& R){return R.RuleId==Rule;});
        bool Applicable=Authored!=nullptr;
        for (const auto& Id:Proposal.TargetUnitIds)
        {
            const auto* Target=Battle->GetState().Units.FindByPredicate([&](const auto& U){return U.UnitEntityId==Id;});
            bool Pass=false;
            if (!Authored || !Target || !Battle->EvaluateNativeMechanicalCondition(Authored->Condition,
                Battle->GetState().Units[Acting],*Target,Pass,LastFailure) || !Pass)
            { Applicable=false; break; }
        }
        if (Applicable) Proposals.Add(MoveTemp(Proposal));
    }
    const int32 AuthoredChoices=Proposals.Num();
    FOGGroundedTurnSelection Grounded;
    FOGNativeBattleCommandSet Commands; FString FallbackError;
    if (FOGNativeBattleCommands::BuildFor(Battle->GetState().Units[Acting],Commands,FallbackError))
    {
        TArray<FOGResolvedCombatAction> Fallback;
        FOGNativeBattleCommands::RankLegalAutoActions(*Battle,Battle->GetState().Units[Acting],Commands,Fallback);
        if (WorldMode || Grounded.Prioritize(*Core.Get(),*Battle,GetOwner(),BoundUnitId,Selection.PriorReceipt,Fallback,0,FallbackError))
            Proposals.Append(MoveTemp(Fallback));
        else if (!AuthoredChoices)
        { Error=FallbackError; Status=Error; return false; }
    }
    TWeakObjectPtr<AActor> ApproachTarget; float ApproachRange=0.f;
    for (int32 Choice=0;Choice<Proposals.Num();++Choice)
    {
        auto Proposal=Proposals[Choice];
        FOGResolvedCombatAction Action;
        if (!Proposal.ActionId.IsValid()) Proposal.ActionId=FOGEntityId::NewId();
        if (WorldMode)
        {
            const auto* Unit=&Battle->GetState().Units[Acting];
            const auto* Timing=Battle->FindWorldAbility(*Unit,Proposal.SkillId);
            if (!Timing || !Battle->CanBeginWorldAbility(Proposal,LastFailure)) continue;
            auto* Execution=GetOwner()->FindComponentByClass<UOGWorldAbilityExecutionComponent>();
            if (!Execution) { LastFailure=TEXT("Actual opponent has no World execution receiver."); continue; }
            AActor* Target=Proposal.TargetUnitIds.IsEmpty()?nullptr:UOGCanonicalCombatActorBindingComponent::FindActualWorldActor(
                GetWorld(),BoundBattleId,Proposal.TargetUnitIds[0]);
            if (!Proposal.TargetUnitIds.IsEmpty() && !Target)
            { LastFailure=TEXT("Authored World target has no connected native body."); continue; }
            if (Target && Target!=GetOwner())
            {
                bool bNeedsApproach=false; float AcceptanceRange=0.f;
                if (!Execution->ReadAuthoredTargetApproach(*Timing,*Target,bNeedsApproach,AcceptanceRange,LastFailure)) continue;
                if (bNeedsApproach)
                {
                    // Preserve authored/tactical priority for movement, but first
                    // try the remaining actually executable attacks and support.
                    if (!ApproachTarget.IsValid()) { ApproachTarget=Target; ApproachRange=AcceptanceRange; }
                    continue;
                }
                StopAbilityApproach();
                const auto Direction=Target->GetActorLocation()-GetOwner()->GetActorLocation();
                if (!Direction.IsNearlyZero()) GetOwner()->SetActorRotation(FRotator(0,Direction.Rotation().Yaw,0));
            }
            StopAbilityApproach();
            if (!Execution->BeginNativeAction(Proposal,true,LastFailure)) continue;
            Status.Reset(); ReadyAtSeconds=-1; return true;
        }
        if (!Battle->ValidateResolvedAction(Proposal,Action,LastFailure)) continue;
        const auto& Source=Battle->GetState().Units[Acting];
        const FName OriginalSemantic=FOGNativeBattleCommands::MotionForResolvedAction(
            Source, Action, Battle->ResolveNativeAbilityMotion(Source, Action.SkillId));
        if (OriginalSemantic.IsNone())
        {
            LastFailure=TEXT("Opponent has no source-authored action animation/contact binding.");
            continue;
        }

        bool bTargetsReady=true;
        for (const auto& Id:Action.TargetUnitIds)
        {
            const auto* Target=Battle->GetState().Units.FindByPredicate(
                [&Id](const auto& Unit){ return Unit.UnitEntityId==Id; });
            if (!Target)
            {
                LastFailure=TEXT("An authored action's canonical target vanished.");
                bTargetsReady=false;
                break;
            }
            // Canonical ValidateResolvedAction already enforces the exact
            // source skill's defeated-ally revival and soul/life requirements.
            const bool bRevivalRecipient=Target->Presence==EOGCombatPresence::Defeated &&
                !Target->IsAlive() && Target->TeamIndex==Source.TeamIndex;
            if (!bRevivalRecipient &&
                !UOGCanonicalCombatActorBindingComponent::FindActualWorldActor(GetWorld(), BoundBattleId, Id))
            {
                PendingTurnTargetBodies.Add(Id);
                LastFailure=TEXT("An authored target is waiting for its actual native body.");
                bTargetsReady=false;
                break;
            }
        }
        if (!bTargetsReady) continue;
        UOGTurnContactActionComponent* Staged =
            GetOwner()->FindComponentByClass<UOGTurnContactActionComponent>();
        if (!Staged)
        {
            Staged = NewObject<UOGTurnContactActionComponent>(GetOwner());
            if (!Staged)
            {
                LastFailure = TEXT("Could not attach the actual NPC contact action.");
                continue;
            }
            GetOwner()->AddInstanceComponent(Staged);
            Staged->RegisterComponent();
        }
        if (!Staged->StageTurnAction(Action,OriginalSemantic,EOGTurnCommandProvenance::NonPlayer,
            LastFailure,nullptr,nullptr,&Selection,Choice>=AuthoredChoices?Grounded.For(Action):nullptr))
        {
            if (!Core.IsValid() || Core->GetOwnedLuminousTurnBattle()!=Battle || TurnPolicyGrant!=Selection.PolicyGrant ||
                Core->GetLastNativeBattleReceipt()!=Selection.PriorReceipt || Battle->GetLog().GetNextSequence()!=Selection.Sequence ||
                Battle->GetNativeAbilityRevision()!=Selection.AbilityRevision)
            { Error=TEXT("The opponent will choose again from its current turn."); return false; }
            continue;
        }
        // No damage has occurred yet: authored contact triggers exactly
        // one canonical GameCore commit, after the actual character moves.
        PendingTurnTargetBodies.Reset();
        Status.Reset(); FailedSequence = -1; ReadyAtSeconds = -1.0;
        return true;
    }
    if (WorldMode && ApproachTarget.IsValid())
    {
        if (auto* Pawn=Cast<APawn>(GetOwner()))
        {
            // Use this body's actual controller and movement implementation;
            // no universal locomotion capability or replacement AI is invented.
            if (auto* AI=Cast<AAIController>(Pawn->GetController()))
            {
                if (MoveAbilityApproach(*AI,*ApproachTarget.Get(),ApproachRange,true))
                { Status=TEXT("Approaching the highest-priority reachable authored action."); return false; }
            }
        }
    }
    StopAbilityApproach();
    if (!Core.IsValid() || Core->GetOwnedLuminousTurnBattle()!=Battle) return false;
    RememberFailedTurn(*Battle);
    Error = LastFailure.IsEmpty() ? Error : LastFailure;
    const FString Failure=Error.IsEmpty()?TEXT("No approved opponent rule can execute in the current battle state."):Error;
    if (Failure!=Status) UE_LOG(LogTemp, Warning, TEXT("Native opponent waits for a changed state or repaired source: %s"), *Failure);
    Status=Failure;
    return false;
}

void UOGNativeTurnAgentComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
    Super::TickComponent(DeltaTime, TickType, ThisTickFunction);
    if (!bAutoBindingEnabled || !Core.IsValid() || !Core->IsCoreReady() || bSubmitting) return;
    if (Core->IsNativeCombatHandoffPending()) { StopAbilityApproach(); ReadyAtSeconds=-1.0; return; }
    if (Core->IsNativeTurnInspectionPaused() || Core->IsRulerTurnCommandStaged()) { ReadyAtSeconds = -1.; return; }
    const UOGPresentationModeSubsystem* Mode = GetWorld()->GetGameInstance()->GetSubsystem<UOGPresentationModeSubsystem>();
    const auto* CurrentBattle=Core->GetOwnedLuminousTurnBattle();
    if (Mode && Mode->GetMode()!=EOGPresentationMode::World &&
        (!CurrentBattle || CurrentBattle->GetState().ExecutionMode!=EOGCombatExecutionMode::World))
    { ReadyAtSeconds=-1.0; return; }
    if (ObserveHumanControl() || Core->IsNativeEncounterAwaitingWorldRebind()) { StopAbilityApproach(); ReadyAtSeconds=-1.0; return; }
    const FOGTurnBattle* Battle = Core->GetOwnedLuminousTurnBattle();
    if (!Battle || Battle->GetState().Status != EOGTurnBattleStatus::Running) { StopAbilityApproach(); ReadyAtSeconds = -1.0; return; }
    const auto* Bound=Battle->GetState().Units.FindByPredicate([&](const auto& U){return U.UnitEntityId==BoundUnitId;});
    if (BoundBattleId != Battle->GetState().BattleId || !Body.IsValid() || !Body->IsBoundTo(BoundBattleId, BoundUnitId) ||
        !Bound || !ActivePolicy || !ActivePolicy->MatchesSource(Bound->IdentityId,Bound->SkillSet.CurrentForm))
    {
        UOGCanonicalCombatActorBindingComponent* Existing = GetOwner()->FindComponentByClass<UOGCanonicalCombatActorBindingComponent>();
        if (!Existing || Existing->GetBoundBattleId() != Battle->GetState().BattleId || !Existing->GetBoundUnitId().IsValid()) return;
        if (LastAutoBattleId == Existing->GetBoundBattleId() && LastAutoUnitId == Existing->GetBoundUnitId() &&
            LastAutoAbilityRevision==Battle->GetNativeAbilityRevision() && LastAutoStamp==CurrentDecisionStamp() &&
            LastAutoDefinitionRevision==(UOGDefinitionLibrary::Get()?UOGDefinitionLibrary::Get()->GetRevision():-1)) return;
        LastAutoBattleId = Existing->GetBoundBattleId(); LastAutoUnitId = Existing->GetBoundUnitId();
        LastAutoAbilityRevision=Battle->GetNativeAbilityRevision();
        LastAutoDefinitionRevision=UOGDefinitionLibrary::Get()?UOGDefinitionLibrary::Get()->GetRevision():-1;
        LastAutoStamp=CurrentDecisionStamp();
        FString Error;
        const auto RequestedBattle=LastAutoBattleId,RequestedUnit=LastAutoUnitId;
        if (!ConfigureBattleUnit(RequestedBattle,RequestedUnit,Error)) { Status = Error; return; }
        Battle=Core.IsValid()?Core->GetOwnedLuminousTurnBattle():nullptr;
        if (!Battle || Battle->GetState().BattleId!=RequestedBattle || !ActivePolicy ||
            BoundUnitId!=RequestedUnit || !Body.IsValid() || !Body->IsBoundTo(RequestedBattle,RequestedUnit)) return;
    }
    if (Battle->GetState().ExecutionMode==EOGCombatExecutionMode::World)
    {
        const auto* Unit=Battle->GetState().Units.FindByPredicate([&](const auto& U){return U.UnitEntityId==BoundUnitId;});
        if (!Unit || !Unit->CanAct()) { StopAbilityApproach(); ReadyAtSeconds=-1; return; }
        if (Battle->GetUnitWorldCast(BoundUnitId).IsValid())
        {
            StopAbilityApproach();
            if (ActivePolicy->WorldHeldCastRules.IsEmpty()) { ReadyAtSeconds=-1; return; }
        }
        const double Now=GetWorld()->GetTimeSeconds();
        if (ReadyAtSeconds<0) ReadyAtSeconds=Now+ActivePolicy->DecisionDelaySeconds;
        if (Now<ReadyAtSeconds) return;
        const auto OriginalGrant=TurnPolicyGrant;
        FString Error; StepOwnTurn(Error);
        ReadyAtSeconds=ActivePolicy && OriginalGrant==TurnPolicyGrant?Now+ActivePolicy->DecisionDelaySeconds:-1.0;
        return;
    }
    StopAbilityApproach();
    const int32 Acting = Battle->SelectNextActingUnitIndex();
    if (!Battle->GetState().Units.IsValidIndex(Acting) || Battle->GetState().Units[Acting].UnitEntityId != BoundUnitId)
    { ReadyAtSeconds = -1.0; return; }
    const int64 Sequence = Battle->GetLog().GetNextSequence();
    if (IsTurnDecisionBlocked(*Battle)) return;
    const double Now = GetWorld()->GetTimeSeconds();
    if (ObservedSequence != Sequence || ReadyAtSeconds < 0.0)
    { ObservedSequence = Sequence; ReadyAtSeconds = Now + ActivePolicy->DecisionDelaySeconds /
        static_cast<double>(Core->GetPlayerTurnTactics().PlaybackRate); }
    if (Now < ReadyAtSeconds) return;
    FString Error;
    StepOwnTurn(Error);
}

void UOGNativeTurnAgentComponent::StopAbilityApproach()
{
    auto* Controller=ApproachController.Get();
    const auto* Path=Controller?Controller->GetPathFollowingComponent():nullptr;
    if (Path && ApproachRequestId && static_cast<uint32>(Path->GetCurrentRequestId())==ApproachRequestId &&
        Path->GetStatus()!=EPathFollowingStatus::Idle) Controller->StopMovement();
    ApproachController.Reset(); ApproachDestination.Reset(); ApproachRequestId=0;
}
bool UOGNativeTurnAgentComponent::MoveAbilityApproach(AAIController& Controller,AActor& Destination,
    float AcceptanceRadius,bool AllowPartialPath)
{
    auto* Path=Controller.GetPathFollowingComponent();
    if (!Path || !FMath::IsFinite(AcceptanceRadius) || AcceptanceRadius<0) return false;
    const bool OwnsPath=ApproachController.Get()==&Controller && ApproachRequestId &&
        static_cast<uint32>(Path->GetCurrentRequestId())==ApproachRequestId;
    if (OwnsPath && Path->GetStatus()!=EPathFollowingStatus::Idle && ApproachDestination.Get()==&Destination &&
        ApproachAcceptanceRadius==AcceptanceRadius && bApproachAllowsPartialPath==AllowPartialPath) return true;
    // An interaction or another controller operation may have replaced our
    // exact request; neither stop it nor take it over as a combat approach.
    if (!OwnsPath && Path->GetStatus()!=EPathFollowingStatus::Idle) return false;
    StopAbilityApproach();
    FAIMoveRequest Request; Request.SetGoalActor(&Destination);
    Request.SetAcceptanceRadius(AcceptanceRadius); Request.SetUsePathfinding(true);
    Request.SetReachTestIncludesAgentRadius(false); Request.SetReachTestIncludesGoalRadius(false);
    Request.SetAllowPartialPath(AllowPartialPath); Request.SetProjectGoalLocation(false);
    const auto Result=Controller.MoveTo(Request);
    if (Result.Code==EPathFollowingRequestResult::Failed) return false;
    ApproachController=&Controller; ApproachDestination=&Destination;
    ApproachAcceptanceRadius=AcceptanceRadius; bApproachAllowsPartialPath=AllowPartialPath;
    if (Result.Code==EPathFollowingRequestResult::RequestSuccessful)
        ApproachRequestId=static_cast<uint32>(Result.MoveId);
    return true;
}
bool UOGNativeTurnAgentComponent::ObserveHumanControl()
{
    const auto* Pawn=Cast<APawn>(GetOwner());
    AController* Controller=Pawn?Pawn->GetController():nullptr;
    if (ObservedController.Get()!=Controller)
    {
        StopAbilityApproach();
        ObservedController=Controller;
        FailedSequence=ObservedSequence=-1; FailedAbilityRevision=-1; ReadyAtSeconds=-1.0;
        PendingTurnTargetBodies.Reset();
    }
    return Cast<APlayerController>(Controller)!=nullptr;
}
void UOGNativeTurnAgentComponent::HandleBattleCommitted(const FOGTurnBattleState& State,const FOGEntityId&)
{
    if (State.BattleId!=BoundBattleId) return;
    const auto* Unit=State.Units.FindByPredicate([&](const auto& Row){return Row.UnitEntityId==BoundUnitId;});
    if (State.Status!=EOGTurnBattleStatus::Running || !Unit || !Unit->CanAct())
    { StopAbilityApproach(); ReadyAtSeconds=-1; }
}
void UOGNativeTurnAgentComponent::HandleRuntimeReleasing()
{
    const bool AutoReconnect=bAutoBindingEnabled;
    ReleaseBattleUnit();
    bAutoBindingEnabled=AutoReconnect; // Persistent bodies reconnect after canonical runtime replacement.
}

void UOGNativeTurnAgentComponent::EndPlay(const EEndPlayReason::Type Reason)
{
    if (Core.IsValid()) Core->OnCanonicalRuntimeReleasing.RemoveAll(this);
    ReleaseBattleUnit();
    Super::EndPlay(Reason);
}
