#include "Combat/OGWorldPartyExecution.h"
#include "Combat/OGWorldActionRuntime.h"
#include "Combat/OGTurnBattle.h"
#include "Combat/OGNativeBattleCommands.h"
#include "Combat/OGCanonicalCombatActorBindingComponent.h"
#include "Combat/OGWorldAbilityExecutionComponent.h"
#include "Animation/OGSharedMotionControllerComponent.h"
#include "Characters/OGCharacterAppearanceComponent.h"
#include "Interaction/OGInteractionParticipantComponent.h"
#include "Interaction/OGSystemicInteractionRuntime.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "Runtime/OGGate12RulerSessionSubsystem.h"
#include "World/OGStartingRegionPresentation.h"
#include "World/OGWorldSimulationReceiver.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/PlayerController.h"
#include "AIController.h"
#include "Kismet/GameplayStatics.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"

namespace
{
UOGSharedMotionControllerComponent* PartyMotion(AActor* Body)
{
    if (!Body) return nullptr;
    if (const auto* Appearance=Body->FindComponentByClass<UOGCharacterAppearanceComponent>())
        return Appearance->GetMotionController();
    return Body->FindComponentByClass<UOGSharedMotionControllerComponent>();
}
}

void UOGWorldPartyExecutionSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{ Super::Initialize(Collection); BindCore(); }
void UOGWorldPartyExecutionSubsystem::Deinitialize()
{ ReleaseRuntime(); Super::Deinitialize(); }
TStatId UOGWorldPartyExecutionSubsystem::GetStatId() const
{ RETURN_QUICK_DECLARE_CYCLE_STAT(UOGWorldPartyExecutionSubsystem,STATGROUP_Tickables); }
void UOGWorldPartyExecutionSubsystem::BindCore()
{
    auto* Runtime=GetWorld() && GetWorld()->GetGameInstance()?GetWorld()->GetGameInstance()->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
    if (Core.Get()==Runtime) return;
    ReleaseRuntime(); Core=Runtime;
    if (Runtime)
    {
        Runtime->OnNativeBattleStateCommitted.AddUObject(this,&ThisClass::OnCommitted);
        Runtime->OnCanonicalRuntimeReleasing.AddUObject(this,&ThisClass::ReleaseRuntime);
    }
}
void UOGWorldPartyExecutionSubsystem::ReleaseRuntime()
{
    if (Core.IsValid())
    {
        Core->OnNativeBattleStateCommitted.RemoveAll(this);
        Core->OnCanonicalRuntimeReleasing.RemoveAll(this);
    }
    // Release only presentation flags we own; this never restores vitality or
    // resumes an abandoned AI order after canonical runtime release.
    TArray<FOGEntityId> Ids; Parked.GetKeys(Ids);
    for (const auto& Id:Ids) Restore(Id,Parked.FindChecked(Id).Body.Get());
    Parked.Reset(); Core.Reset(); PendingAssistBody.Reset(); PendingAssistUnit={}; LastBattle={}; LastReceipt={};
}

bool UOGWorldPartyExecutionSubsystem::EnsureConfigured(UOGWorldPartyRuntimeComponent& Party,FString& Error)
{
    BindCore();
    const auto* Battle=Core.IsValid()?Core->GetOwnedLuminousTurnBattle():nullptr;
    if (!Battle || Battle->GetState().ExecutionMode!=EOGCombatExecutionMode::World ||
        Battle->GetState().Status!=EOGTurnBattleStatus::Running)
    { Error=TEXT("There is no active World encounter for this immediate party."); return false; }
    if (!Battle->GetState().WorldPartyMembers.IsEmpty()) return Battle->ValidateWorldPartyState(Error);
    const auto& Slots=Party.GetSlots();
    if (!Slots.IsValidIndex(Party.GetControlledSlot()))
    { Error=TEXT("The selected immediate World party has no controlled member."); return false; }
    TArray<FOGEntityId> Members;
    for (const auto& Slot:Slots) Members.Add(Slot.Unit.UnitEntityId);
    return Core->ConfigureOwnedWorldParty(Members,Slots[Party.GetControlledSlot()].Unit.UnitEntityId,Error);
}

void UOGWorldPartyExecutionSubsystem::Park(const FOGEntityId& Id,APawn* Pawn,bool PlayExit)
{
    if (!IsValid(Pawn)) return;
    auto* Existing=Parked.Find(Id);
    if (Existing && Existing->Body.Get()!=Pawn) { Restore(Id,Existing->Body.Get()); Existing=nullptr; }
    if (!Existing)
    {
        FParkedBody State; State.Body=Pawn; State.Hidden=Pawn->IsHidden(); State.Collision=Pawn->GetActorEnableCollision();
        if (const auto* Character=Cast<ACharacter>(Pawn); Character && Character->GetCharacterMovement())
        { State.MovementMode=Character->GetCharacterMovement()->MovementMode; State.CustomMovementMode=Character->GetCharacterMovement()->CustomMovementMode; }
        auto* Motion=PartyMotion(Pawn); const auto* Party=Pawn->FindComponentByClass<UOGWorldPartyRuntimeComponent>();
        if (PlayExit && Motion && Party && !Party->ExitMotionSemantic.IsNone() &&
            Motion->CanPlayAction(Party->ExitMotionSemantic,TEXT("Combat"),false,1,NAME_None) &&
            Motion->PlayAction(Party->ExitMotionSemantic,TEXT("Combat"),false,1,NAME_None))
        { State.ExitMotion=Motion; State.ExitGeneration=Motion->GetPlaybackGeneration(); }
        Parked.Add(Id,State); Existing=Parked.Find(Id);
    }
    if (auto* AI=Cast<AAIController>(Pawn->GetController())) AI->StopMovement();
    if (Existing->ExitMotion.IsValid() && Existing->ExitMotion->IsPlayingAction() &&
        Existing->ExitMotion->GetPlaybackGeneration()==Existing->ExitGeneration) return;
    Existing->ExitMotion.Reset();
    Pawn->SetActorHiddenInGame(true); Pawn->SetActorEnableCollision(false);
    if (auto* Character=Cast<ACharacter>(Pawn); Character && Character->GetCharacterMovement())
    { Character->GetCharacterMovement()->StopMovementImmediately(); Character->GetCharacterMovement()->DisableMovement(); }
}
void UOGWorldPartyExecutionSubsystem::Restore(const FOGEntityId& Id,APawn* Pawn)
{
    const auto* State=Parked.Find(Id);
    if (State && IsValid(Pawn) && State->Body.Get()==Pawn)
    {
        if (State->ExitMotion.IsValid() && State->ExitMotion->GetPlaybackGeneration()==State->ExitGeneration)
            State->ExitMotion->StopAction();
        Pawn->SetActorHiddenInGame(State->Hidden); Pawn->SetActorEnableCollision(State->Collision);
        if (auto* Character=Cast<ACharacter>(Pawn); Character && Character->GetCharacterMovement())
            Character->GetCharacterMovement()->SetMovementMode(static_cast<EMovementMode>(State->MovementMode),State->CustomMovementMode);
    }
    Parked.Remove(Id);
}

bool UOGWorldPartyExecutionSubsystem::OwnsParkedBody(const AActor* Body,const FOGEntityId& Unit) const
{
    const auto* Saved=Parked.Find(Unit);
    return IsValid(Body) && Saved && Saved->Body.Get()==Body;
}

bool UOGWorldPartyExecutionSubsystem::ApplyPhysicalParty(const FOGTurnBattleState& State,FString& Error)
{
    if (bProjecting) return true;
    TGuardValue<bool> Guard(bProjecting,true);
    if (Core.IsValid() && Core->IsNativeCombatHandoffPending())
    { Error=TEXT("Native party takeover waits for the committed interaction handoff."); return false; }
    if (Core.IsValid() && Core->GetWorldStore() && State.Status==EOGTurnBattleStatus::Running &&
        !FOGSystemicInteractionRuntime::HandoffActiveSessionsForCombat(*Core->GetWorldStore(),State,
            Core->GetLastNativeBattleReceipt(),Core->GetCanonicalWorldTick(),Error)) return false;
    if (State.ExecutionMode!=EOGCombatExecutionMode::World)
    {
        // The committed Turn formation now owns field/reserve presentation.
        // Release only flags retained by the World party; do not reposition,
        // recreate, heal or independently promote any real participant.
        TArray<FOGEntityId> Ids; Parked.GetKeys(Ids);
        for (const auto& Id:Ids) Restore(Id,Parked.FindChecked(Id).Body.Get());
        return true;
    }
    if (State.WorldPartyMembers.IsEmpty()) return true;
    auto* Player=UGameplayStatics::GetPlayerController(GetWorld(),0);
    auto* Session=GetWorld()->GetGameInstance()->GetSubsystem<UOGGate12RulerSessionSubsystem>();
    if (!Player || !Player->IsLocalController() || !Session || Session->BoundRulerId!=State.WorldPartyRulerId)
    { Error=TEXT("Canonical party is waiting for its actual local controller."); return false; }
    auto* Current=Player->GetPawn();
    FOGEntityId PhysicalControl=State.WorldPartyControlledId;
    if (!PhysicalControl.IsValid() && !State.bWorldPartyRulerDefeatTerminal && Current)
    {
        const auto* Binding=Current->FindComponentByClass<UOGCanonicalCombatActorBindingComponent>();
        const auto Id=Binding?Binding->GetBoundUnitId():FOGEntityId();
        const auto* Unit=State.Units.FindByPredicate([&](const auto& U){return U.UnitEntityId==Id;});
        if (Binding && Binding->IsCurrentPhysicalBodyFor(State.BattleId,Id) &&
            State.WorldPartyMembers.Contains(Id) && Unit && Unit->IsAlive() && Unit->Presence==EOGCombatPresence::Removed)
            PhysicalControl=Id; // The same actually withdrawn body returns to exploration.
    }
    auto* Incoming=Cast<APawn>(UOGCanonicalCombatActorBindingComponent::FindActualWorldActor(
        GetWorld(),State.BattleId,PhysicalControl));
    if (PhysicalControl.IsValid() && !Incoming)
    { Error=TEXT("Canonical party control is waiting for the selected member's native body."); return false; }
    if (Incoming && Incoming!=Current)
    {
        auto* CurrentParty=Current?Current->FindComponentByClass<UOGWorldPartyRuntimeComponent>():nullptr;
        auto* IncomingParty=Incoming->FindComponentByClass<UOGWorldPartyRuntimeComponent>();
        if (!IncomingParty || !CurrentParty)
        { Error=TEXT("Both native party bodies require the shared party projection."); return false; }
        const auto Receipt=Core.IsValid()?Core->GetLastNativeBattleReceipt():FOGEntityId();
        if (!Receipt.IsValid() || !CurrentParty->ApplyCommittedBattleState(State,Receipt,Error) ||
            !Core.IsValid() || Core->GetLastNativeBattleReceipt()!=Receipt || !IsValid(Player) ||
            Player->GetPawn()!=Current || !IsValid(CurrentParty) || !IsValid(IncomingParty))
        { if (Error.IsEmpty()) Error=TEXT("World party changed while projecting the committed outgoing body."); return false; }
        TArray<FOGWorldPartySlot> Slots=CurrentParty->GetSlots();
        const int32 Slot=Slots.IndexOfByPredicate([&](const auto& Row){return Row.Unit.UnitEntityId==State.WorldPartyControlledId;});
        // Use the canonical unit, including a defeat fallback or an authored
        // revival; a stale party projection cannot manufacture retained HP.
        for (auto& Row:Slots)
            if (const auto* Unit=State.Units.FindByPredicate([&](const auto& U){return U.UnitEntityId==Row.Unit.UnitEntityId;}))
            { Row.Unit=*Unit; Row.bDefeated=!Unit->IsAlive(); Row.bAvailable=Unit->IsAlive() && Unit->Presence!=EOGCombatPresence::Removed; }
        if (!IncomingParty->RestorePresentationParty(Slots,Slot,Error)) return false;
        const auto* Unit=State.Units.FindByPredicate([&](const auto& U){return U.UnitEntityId==State.WorldPartyControlledId;});
        if (!Unit || !Unit->IsAlive()) { Error=TEXT("The canonical controlled member is no longer alive."); return false; }
        // The switch's canonical Presence was committed with its receipt. A
        // defeat fallback uses the actual outgoing body's frame as the same
        // immediate-party materialization point, never a distant saved body.
        FTransform Target=Current?Current->GetActorTransform():Incoming->GetActorTransform();
        auto* Store=Core.IsValid()?Core->GetWorldStore():nullptr;
        const auto* Receiver=Incoming->FindComponentByClass<UOGWorldSimulationReceiver>();
        bool Found=false; FOGWorldPresenceRecord Presence; UOGWorldSimulationLocationComponent* Frame=nullptr;
        if (!Store || !Receiver || !Store->TryReadWorldPresence(Unit->UnitEntityId,Found,Presence,Error) || !Found ||
            !Receiver->ResolveUniqueLocationFrame(Presence.LocationId,Frame,Error))
        { if (Error.IsEmpty()) Error=TEXT("Party control is waiting for its committed native location frame."); return false; }
        Target.SetLocation(Frame->GetComponentTransform().TransformPosition(Presence.LocalPosition));
        Restore(Unit->UnitEntityId,Incoming);
        if (!Incoming->SetActorTransform(Target,false,nullptr,ETeleportType::TeleportPhysics))
        { Error=TEXT("The incoming native party body could not take the actual switch transform."); return false; }
        if (auto* AI=Cast<AAIController>(Incoming->GetController())) AI->StopMovement();
        Session->SelectedManifestationId=Unit->UnitEntityId==Session->BoundRulerId?FOGEntityId():Unit->UnitEntityId;
        Session->SelectedIdentityId=Unit->UnitEntityId==Session->BoundRulerId?FOGContentId():Unit->IdentityId;
        Player->Possess(Incoming);
        if (Player->GetPawn()!=Incoming)
        { Error=TEXT("Canonical control is retained; native possession requires recovery."); return false; }
        if (auto* Motion=PartyMotion(Incoming); Motion && !IncomingParty->EntryMotionSemantic.IsNone())
            Motion->PlayAction(IncomingParty->EntryMotionSemantic,TEXT("Combat"),false,1,NAME_None);
    }
    for (const auto& Id:State.WorldPartyMembers)
    {
        auto* Body=Cast<APawn>(UOGCanonicalCombatActorBindingComponent::FindActualWorldActor(GetWorld(),State.BattleId,Id));
        const auto* Unit=State.Units.FindByPredicate([&](const auto& U){return U.UnitEntityId==Id;});
        if (!Body || !Unit) continue;
        if (!Unit->IsAlive() || Id==PhysicalControl || State.WorldPartyAssistCasts.Contains(Id)) Restore(Id,Body);
        else Park(Id,Body,Unit->IsAlive());
        if (auto* Party=Body->FindComponentByClass<UOGWorldPartyRuntimeComponent>())
            if (!Core.IsValid() || !Party->ApplyCommittedBattleState(State,Core->GetLastNativeBattleReceipt(),Error)) return false;
    }
    return true;
}
void UOGWorldPartyExecutionSubsystem::OnCommitted(const FOGTurnBattleState& State,const FOGEntityId& Receipt)
{
    LastBattle=State.BattleId; LastReceipt=Receipt;
    FString Error; if (!ApplyPhysicalParty(State,Error)) Status=Error; else Status.Reset();
}
void UOGWorldPartyExecutionSubsystem::Tick(float)
{
    BindCore();
    const auto* Battle=Core.IsValid()?Core->GetOwnedLuminousTurnBattle():nullptr;
    if (!Battle || Core->IsNativeEncounterAwaitingWorldRebind()) return;
    if (Battle->GetState().ExecutionMode!=EOGCombatExecutionMode::World)
    {
        FString Error; if (!ApplyPhysicalParty(Battle->GetState(),Error)) Status=Error;
        return;
    }
    if (Battle->GetState().WorldPartyMembers.IsEmpty() && Battle->GetState().Status==EOGTurnBattleStatus::Running)
    {
        auto* Player=UGameplayStatics::GetPlayerController(GetWorld(),0);
        auto* Party=Player && Player->GetPawn()?Player->GetPawn()->FindComponentByClass<UOGWorldPartyRuntimeComponent>():nullptr;
        FString Error;
        if (Party && !Party->GetSlots().IsEmpty() && !EnsureConfigured(*Party,Error)) Status=Error;
        return;
    }
    FString Error; if (!ApplyPhysicalParty(Battle->GetState(),Error)) Status=Error;
}

bool FOGWorldPartyChoiceReview::SameMember(const FOGWorldPartyChoiceReview& Other) const
{
    return Battle.IsValid() && Battle==Other.Battle && Ruler==Other.Ruler && Controlled==Other.Controlled &&
        Slot==Other.Slot && Member==Other.Member && Members==Other.Members && Versions==Other.Versions &&
        PlayerBody.IsValid() && PlayerBody==Other.PlayerBody && MemberBody.IsValid() && MemberBody==Other.MemberBody &&
        Party.IsValid() && Party==Other.Party && KitRevision==Other.KitRevision;
}
bool FOGWorldPartyChoiceReview::SameAssist(const FOGWorldPartyChoiceReview& Other) const
{
    // The live world can advance between touches. Compare the complete
    // branch, mode, performer and intended recipients, not the freshly
    // derived per-log action identity. Re-use neither the quoted ID nor
    // the preview action as an execution request.
    return HasAssist() && Other.HasAssist() && SameMember(Other) &&
        Assist.SkillId==Other.Assist.SkillId && Assist.TargetUnitIds==Other.Assist.TargetUnitIds &&
        Assist.ResolutionJson.Equals(Other.Assist.ResolutionJson,ESearchCase::CaseSensitive) &&
        Assist.ActionDelay==Other.Assist.ActionDelay && Assist.InterruptPriority==Other.Assist.InterruptPriority &&
        AssistTargetVersions==Other.AssistTargetVersions;
}

bool UOGWorldPartyExecutionSubsystem::ReadPlayerMember(const UOGWorldPartyRuntimeComponent& Party,
    int32 Slot,FOGWorldPartyChoiceReview& Out) const
{
    Out={};
    if (!IsInGameThread()) return false;
    const auto* Runtime=Core.Get();
    auto* World=GetWorld();
    auto* Player=World?UGameplayStatics::GetPlayerController(World,0):nullptr;
    auto* Pawn=Player?Player->GetPawn():nullptr;
    const auto* Battle=Runtime?Runtime->GetOwnedLuminousTurnBattle():nullptr;
    if (!World || !World->IsGameWorld() || !Runtime || !Runtime->IsCoreReady() ||
        !Battle || Runtime->IsNativeEncounterAwaitingWorldRebind() || Runtime->IsNativeCombatHandoffPending() ||
        !IsValid(Pawn) || !Player->IsLocalController() || Pawn->IsActorBeingDestroyed() || Pawn->IsHidden() ||
        Pawn->FindComponentByClass<UOGWorldPartyRuntimeComponent>()!=&Party ||
        !Party.IsRegistered() || Party.GetWorld()!=World || Party.GetOwner()!=Pawn || PendingAssistBody.IsValid()) return false;
    const auto& State=Battle->GetState();
    const auto& Slots=Party.GetSlots();
    if (State.Status!=EOGTurnBattleStatus::Running || State.ExecutionMode!=EOGCombatExecutionMode::World ||
        State.bWorldPartyRulerDefeatTerminal || !State.WorldPartyRulerId.IsValid() ||
        Runtime->GetOwnedBattleRulerId()!=State.WorldPartyRulerId || State.WorldPartyMembers.Num()!=Slots.Num() ||
        !Slots.IsValidIndex(Slot) || !Party.CanSwitchTo(Slot) || !Slots.IsValidIndex(Party.GetControlledSlot()) ||
        !State.WorldPartyControlledId.IsValid() ||
        Slots[Party.GetControlledSlot()].Unit.UnitEntityId!=State.WorldPartyControlledId) return false;
    const auto* Current=Pawn->FindComponentByClass<UOGCanonicalCombatActorBindingComponent>();
    if (!Current || !Current->IsCurrentPhysicalBodyFor(State.BattleId,State.WorldPartyControlledId)) return false;
    FOGWorldPartyChoiceReview View;
    for (const auto& Entry:Slots)
    {
        const auto Id=Entry.Unit.UnitEntityId;
        const auto* Unit=State.Units.FindByPredicate([&](const auto& Row){return Row.UnitEntityId==Id;});
        if (!Unit || !State.WorldPartyMembers.Contains(Id) || View.Members.Contains(Id) ||
            Entry.Unit.IdentityId!=Unit->IdentityId || Entry.Unit.SkillSet.CurrentForm!=Unit->SkillSet.CurrentForm) return false;
        if (Id==Slots[Slot].Unit.UnitEntityId &&
            (Unit->Presence==EOGCombatPresence::Removed || Unit->Presence==EOGCombatPresence::Defeated || !Unit->IsAlive())) return false;
        View.Members.Add(Id); View.Versions.Add(Unit->SkillSet.CurrentForm);
    }
    View.Member=Slots[Slot].Unit.UnitEntityId;
    const auto* Saved=Parked.Find(View.Member);
    APawn* Receiver=Saved?Saved->Body.Get():Cast<APawn>(UOGCanonicalCombatActorBindingComponent::FindActualWorldActor(
        World,State.BattleId,View.Member));
    if (!IsValid(Receiver) || Receiver==Pawn || Receiver->IsActorBeingDestroyed() ||
        Receiver->GetWorld()!=World || (Saved?Saved->Hidden:Receiver->IsHidden())) return false;
    const auto* Link=Receiver->FindComponentByClass<UOGCanonicalCombatActorBindingComponent>();
    if (!Link || !Link->IsCurrentPhysicalBodyFor(State.BattleId,View.Member)) return false;
    View.Battle=State.BattleId; View.Ruler=State.WorldPartyRulerId;
    View.Controlled=State.WorldPartyControlledId; View.Slot=Slot;
    View.PlayerBody=Pawn; View.MemberBody=Receiver;
    View.Party=Pawn->FindComponentByClass<UOGWorldPartyRuntimeComponent>();
    View.KitRevision=Battle->GetNativeAbilityRevision();
    View.OutgoingCast=Battle->GetUnitWorldCast(View.Controlled);
    const auto* Movement=Pawn->FindComponentByClass<UOGWorldActionRuntimeComponent>();
    View.bSwitchWindow=!Movement || Movement->CanCancelTo(EOGActionCancelDestination::Switch);
    Out=MoveTemp(View);
    return true;
}

bool UOGWorldPartyExecutionSubsystem::ReadPlayerChoice(const UOGWorldPartyRuntimeComponent& Party,
    int32 Slot,FOGWorldPartyChoiceReview& Out) const
{
    if (!ReadPlayerMember(Party,Slot,Out)) return false;
    auto* Receiver=Out.MemberBody.Get();
    const auto* Reserve=Receiver?Receiver->FindComponentByClass<UOGWorldPartyRuntimeComponent>():nullptr;
    if (!Reserve || !Reserve->AssistSkillId.IsValid() || !Receiver->FindComponentByClass<UOGWorldAbilityExecutionComponent>())
        return true;
    FOGResolvedCombatAction Action; APawn* Body=nullptr; FString Reason;
    if (!BuildAssist(Party,Slot,Action,Body,Reason,Receiver) || Body!=Receiver ||
        Action.SourceUnitId!=Out.Member || Action.SkillId!=Reserve->AssistSkillId) return true;
    const auto* Battle=Core.IsValid()?Core->GetOwnedLuminousTurnBattle():nullptr;
    if (!Battle || Battle->GetState().BattleId!=Out.Battle || Battle->GetNativeAbilityRevision()!=Out.KitRevision) return false;
    TArray<FOGContentId> Targets;
    for (const auto& Id:Action.TargetUnitIds)
    {
        const auto* Unit=Battle->GetState().Units.FindByPredicate([&](const auto& Row){return Row.UnitEntityId==Id;});
        if (!Unit) return true;
        Targets.Add(Unit->SkillSet.CurrentForm);
    }
    Out.Assist=MoveTemp(Action); Out.AssistTargetVersions=MoveTemp(Targets);
    return true;
}

bool UOGWorldPartyExecutionSubsystem::SubmitPlayerChoice(UOGWorldPartyRuntimeComponent& Party,
    const FOGWorldPartyChoiceReview& Reviewed,bool bAssist,FString& Error)
{
    FOGWorldPartyChoiceReview Current;
    if (!ReadPlayerMember(Party,Reviewed.Slot,Current) || !Reviewed.SameMember(Current))
    { Error=TEXT("The party has changed. Choose a member again."); return false; }
    if (bAssist)
    {
        if (!Reviewed.HasAssist()) { Error=TEXT("This assist is not ready."); return false; }
        return StartAssist(Party,Reviewed.Slot,&Reviewed,Error);
    }
    if (!Reviewed.bSwitchWindow || !Current.bSwitchWindow || Current.OutgoingCast!=Reviewed.OutgoingCast)
    { Error=TEXT("The switch window changed. Choose a member again."); return false; }
    return SwitchTo(Party,Reviewed.Slot,Error);
}

bool UOGWorldPartyExecutionSubsystem::SwitchTo(UOGWorldPartyRuntimeComponent& Party,int32 Slot,FString& Error)
{
    if (!EnsureConfigured(Party,Error) || !Party.GetSlots().IsValidIndex(Slot)) return false;
    return Core->SwitchOwnedWorldParty(Party.GetSlots()[Slot].Unit.UnitEntityId,Error);
}

bool UOGWorldPartyExecutionSubsystem::BuildAssist(const UOGWorldPartyRuntimeComponent& Party,int32 Slot,
    FOGResolvedCombatAction& Action,APawn*& Body,FString& Error,APawn* ReviewedMember) const
{
    Body=nullptr; Action={};
    const auto* Battle=Core.IsValid()?Core->GetOwnedLuminousTurnBattle():nullptr;
    if (!Battle || !Party.GetSlots().IsValidIndex(Slot) ||
        Battle->GetState().Status!=EOGTurnBattleStatus::Running || Battle->GetState().ExecutionMode!=EOGCombatExecutionMode::World)
    { Error=TEXT("No active World party QTE context."); return false; }
    const auto Id=Party.GetSlots()[Slot].Unit.UnitEntityId;
    // A player review already resolved the exact current physical body,
    // including native parking. Other callers keep their original lookup.
    Body=ReviewedMember?ReviewedMember:Cast<APawn>(UOGCanonicalCombatActorBindingComponent::FindActualWorldActor(
        GetWorld(),Battle->GetState().BattleId,Id));
    const auto* Unit=Battle->GetState().Units.FindByPredicate([&](const auto& U){return U.UnitEntityId==Id;});
    const auto* Receiver=Body?Body->FindComponentByClass<UOGWorldPartyRuntimeComponent>():nullptr;
    if (!Receiver || !Unit || !Receiver->AssistSkillId.IsValid())
    { Error=TEXT("The actual reserve body has no exact authored assist skill."); return false; }
    FOGNativeBattleCommandSet Commands;
    if (!FOGNativeBattleCommands::BuildFor(*Unit,Commands,Error)) return false;
    Commands.Commands.RemoveAll([&](const auto& Command){return Command.SkillId!=Receiver->AssistSkillId;});
    TArray<FOGResolvedCombatAction> Legal;
    FOGNativeBattleCommands::RankLegalAutoActions(*Battle,*Unit,Commands,Legal);
    for (const auto& Candidate:Legal)
        if (Battle->CanBeginWorldPartyAssist(Candidate,Error)) { Action=Candidate; return true; }
    Error=TEXT("No authored QTE branch is legal under the current resources, prerequisites and targets."); return false;
}
bool UOGWorldPartyExecutionSubsystem::HasReadyAssist(const UOGWorldPartyRuntimeComponent& Party,int32 Slot) const
{
    FOGResolvedCombatAction Action; APawn* Body=nullptr; FString Error;
    return BuildAssist(Party,Slot,Action,Body,Error);
}
bool UOGWorldPartyExecutionSubsystem::OwnsPendingAssist(const AActor* Body,const FOGEntityId& Source) const
{ return Body && PendingAssistBody.Get()==Body && Source.IsValid() && PendingAssistUnit==Source; }
bool UOGWorldPartyExecutionSubsystem::TriggerAssist(UOGWorldPartyRuntimeComponent& Party,int32 Slot,FString& Error)
{
    return StartAssist(Party,Slot,nullptr,Error);
}
bool UOGWorldPartyExecutionSubsystem::StartAssist(UOGWorldPartyRuntimeComponent& Party,int32 Slot,
    const FOGWorldPartyChoiceReview* Reviewed,FString& Error)
{
    if (!EnsureConfigured(Party,Error) || PendingAssistBody.IsValid()) return false;
    const auto* PreviousBattle=Core.IsValid()?Core->GetOwnedLuminousTurnBattle():nullptr;
    if (!PreviousBattle || !Party.GetSlots().IsValidIndex(Slot)) return false;
    const auto OriginalBattle=PreviousBattle->GetState().BattleId;
    const auto OriginalSource=Party.GetSlots()[Slot].Unit.UnitEntityId;
    // Resolve the reserve's actual earned assist before moving its body or
    // installing the short-lived pending-assist ownership proof.
    if (!Core->SynchronizeOwnedEarnedKits(Error)) return false;
    const auto* CurrentBattle=Core.IsValid()?Core->GetOwnedLuminousTurnBattle():nullptr;
    if (!CurrentBattle || CurrentBattle->GetState().BattleId!=OriginalBattle ||
        !Party.GetSlots().IsValidIndex(Slot) || Party.GetSlots()[Slot].Unit.UnitEntityId!=OriginalSource ||
        PendingAssistBody.IsValid())
    { Error=TEXT("The World party decision changed while its earned assist was synchronized."); return false; }
    FOGResolvedCombatAction Action; APawn* Body=nullptr;
    if (Reviewed)
    {
        FOGWorldPartyChoiceReview Fresh;
        if (!ReadPlayerChoice(Party,Slot,Fresh) || !Reviewed->SameAssist(Fresh))
        { Error=TEXT("The assist or its recipients changed. Review the party again."); return false; }
        Action=MoveTemp(Fresh.Assist); Body=Fresh.MemberBody.Get();
    }
    else if (!BuildAssist(Party,Slot,Action,Body,Error)) return false;
    if (!IsValid(Body)) { Error=TEXT("The selected companion is unavailable."); return false; }
    auto* Runner=Body->FindComponentByClass<UOGWorldAbilityExecutionComponent>();
    const auto* Battle=Core->GetOwnedLuminousTurnBattle();
    const auto* Unit=Battle->GetState().Units.FindByPredicate([&](const auto& U){return U.UnitEntityId==Action.SourceUnitId;});
    const auto* Spec=Unit?Battle->FindWorldAbility(*Unit,Action.SkillId):nullptr;
    auto* Controlled=UOGCanonicalCombatActorBindingComponent::FindActualWorldActor(GetWorld(),Battle->GetState().BattleId,
        Battle->GetState().WorldPartyControlledId);
    auto* Player=UGameplayStatics::GetPlayerController(GetWorld(),0);
    if (!Runner || !Spec || !Spec->bHasPartyEntryTransform || !Controlled || !Player || Player->GetPawn()!=Controlled)
    { Error=TEXT("The QTE lacks its actual controller, World runner or authored placement."); return false; }
    const FTransform Previous=Body->GetActorTransform();
    const FTransform Entry=Spec->PartyEntryTransform*Controlled->GetActorTransform();
    FVector Position=Entry.GetLocation(); FRotator Rotation=Entry.Rotator();
    if (!GetWorld()->FindTeleportSpot(Body,Position,Rotation))
    { Error=TEXT("The actual environment cannot accommodate this authored QTE entry."); return false; }
    Restore(Action.SourceUnitId,Body);
    if (!Body->SetActorLocationAndRotation(Position,Rotation,false,nullptr,ETeleportType::TeleportPhysics))
    { Park(Action.SourceUnitId,Body,false); Error=TEXT("The QTE body could not enter its physical staging."); return false; }
    TGuardValue<TWeakObjectPtr<AActor>> BodyProof(PendingAssistBody,TWeakObjectPtr<AActor>(Body));
    TGuardValue<FOGEntityId> UnitProof(PendingAssistUnit,Action.SourceUnitId);
    if (!Runner->BeginNativeAction(Action,false,Error))
    { Body->SetActorTransform(Previous,false,nullptr,ETeleportType::TeleportPhysics); Park(Action.SourceUnitId,Body,false); return false; }
    return true;
}
