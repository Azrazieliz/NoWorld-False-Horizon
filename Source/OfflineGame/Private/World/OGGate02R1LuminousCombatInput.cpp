// Native commands for the actual owned character in the rendered World encounter.
#include "World/OGStartingRegionPresentation.h"
#include "UI/OGGate12OwnedWorldCharacterBinding.h"
#include "Characters/OGCharacterAppearanceComponent.h"
#include "Combat/OGNativeBattleCommands.h"
#include "Combat/OGWorldAbilityExecutionComponent.h"
#include "Combat/OGCanonicalCombatActorBindingComponent.h"
#include "Combat/OGTurnContactActionComponent.h"
#include "Interaction/OGInteractionParticipantComponent.h"
#include "Animation/OGSharedMotionControllerComponent.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "Runtime/OGGate12RulerSessionSubsystem.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"

namespace
{
bool SynchronizePlayerBattleDecision(AOGWorldPrototypeCharacter& Player,FString& Error)
{
    FOGEntityId Controlled;
    if (!Player.ReadControlledCanonicalBattleUnit(Controlled,Error)) return false;
    auto* Core=Player.GetGameInstance()?Player.GetGameInstance()->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
    const auto* Battle=Core?Core->GetOwnedLuminousTurnBattle():nullptr;
    if (!Battle || Battle->GetState().Status!=EOGTurnBattleStatus::Running)
    { Error=TEXT("The controlled character has no running native decision."); return false; }
    const auto OriginalBattle=Battle->GetState().BattleId;
    if (!Core->SynchronizeOwnedEarnedKits(Error)) return false;
    Battle=Core->GetOwnedLuminousTurnBattle();
    FOGEntityId Current;
    if (!Battle || Battle->GetState().BattleId!=OriginalBattle ||
        Battle->GetState().Status!=EOGTurnBattleStatus::Running ||
        !Player.ReadControlledCanonicalBattleUnit(Current,Error) || Current!=Controlled)
    { if (Error.IsEmpty()) Error=TEXT("The controlled native decision changed while its earned skills were synchronized."); return false; }
    return true;
}
}

bool AOGWorldPrototypeCharacter::HasNativeOwnedLuminousEncounter() const
{
    const auto* Core=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
    const auto* Battle=Core?Core->GetOwnedLuminousTurnBattle():nullptr;
    return Battle && Battle->GetState().Status==EOGTurnBattleStatus::Running;
}
bool AOGWorldPrototypeCharacter::ReadControlledCanonicalBattleUnit(FOGEntityId& Out,FString& Error) const
{
    Out=FOGEntityId(); Error.Reset();
    const auto* Core=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
    const auto* Session=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
    const auto* Battle=Core?Core->GetOwnedLuminousTurnBattle():nullptr;
    if (!GetWorld() || !GetWorld()->IsGameWorld() || !IsLocallyControlled() ||
        !Core || !Core->IsCoreReady() || !Session || !Session->IsBoundToStoredRuler() ||
        Core->GetOwnedBattleRulerId()!=Session->BoundRulerId || !Battle)
    { Error=TEXT("This character has no locally owned encounter."); return false; }
    const auto Id=Session->SelectedManifestationId.IsValid()?Session->SelectedManifestationId:Session->BoundRulerId;
    const auto* Unit=Battle->GetState().Units.FindByPredicate([&](const auto& U){return U.UnitEntityId==Id;});
    if (!Unit) { Error=TEXT("The controlled canonical participant is absent from this encounter."); return false; }
    const auto* OwnedBody=Cast<IOGGate12OwnedWorldCharacterBinding>(this);
    if (Id==Session->BoundRulerId && !Session->SelectedManifestationId.IsValid())
    {
        const auto* Participant=FindComponentByClass<UOGInteractionParticipantComponent>();
        const auto* Binding=FindComponentByClass<UOGCanonicalCombatActorBindingComponent>();
        if (!Participant || Participant->GetBoundCanonicalEntityId()!=Id ||
            !Binding || !Binding->IsBoundTo(Battle->GetState().BattleId,Id))
        { Error=TEXT("Ruler controls require the actual connected canonical World body."); return false; }
        FOGFoundationCharacterProjection Projection;
        if (!Participant->GetCurrentProjection(Projection,Error) || Projection.Context.EntityId!=Id) return false;
    }
    else
    {
        if (!OwnedBody || !OwnedBody->MatchesOwnedCombatBody(Session->BoundRulerId,Id,Unit->SkillSet.CurrentForm))
        { Error=TEXT("Battle controls require the actual possessed owned character."); return false; }
        FOGResolvedSkillSet Owned;
        if (!Core->ReadOwnedCharacterSkills(Id,Session->BoundRulerId,Owned,Error) || Owned.CurrentForm!=Unit->SkillSet.CurrentForm)
        { if (Error.IsEmpty()) Error=TEXT("The stored character Version changed."); return false; }
    }
    Out=Id; return true;
}
bool AOGWorldPrototypeCharacter::ReadPlayerBattleCommandSource(
    FOGEntityId& Out,AActor*& ActualBody,FString& Error) const
{
    ActualBody=nullptr;
    if (!ReadControlledCanonicalBattleUnit(Out,Error)) return false;
    const auto* Core=GetGameInstance()->GetSubsystem<UOGGameCoreSubsystem>();
    const auto* Battle=Core->GetOwnedLuminousTurnBattle();
    if (!Battle) return false;
    const auto& State=Battle->GetState();
    ActualBody=const_cast<AOGWorldPrototypeCharacter*>(this);
    if (State.ExecutionMode!=EOGCombatExecutionMode::Turn ||
        State.Status!=EOGTurnBattleStatus::Running) return true;
    const int32 Next=Battle->SelectNextActingUnitIndex();
    const auto* Controlled=State.Units.FindByPredicate([&](const auto& Unit){return Unit.UnitEntityId==Out;});
    if (!Controlled || !State.Units.IsValidIndex(Next)) return true;
    const auto& Acting=State.Units[Next];
    if (Acting.TeamIndex!=Controlled->TeamIndex || Acting.UnitEntityId==Out) return true;
    bool Owned=false;
    if (!Core->TryIsPlayerBattleParticipant(Acting.UnitEntityId,Owned,Error)) return false;
    if (!Owned) return true;
    if (Acting.UnitEntityId!=Core->GetOwnedBattleRulerId())
    {
        FOGResolvedSkillSet Skills;
        if (!Core->ReadOwnedCharacterSkills(Acting.UnitEntityId,Core->GetOwnedBattleRulerId(),Skills,Error) ||
            Skills.CurrentForm!=Acting.SkillSet.CurrentForm)
        { if (Error.IsEmpty()) Error=TEXT("The next owned participant's registered Version is unavailable."); return false; }
    }
    ActualBody=UOGCanonicalCombatActorBindingComponent::FindActualWorldActor(
        GetWorld(),State.BattleId,Acting.UnitEntityId);
    if (!IsValid(ActualBody))
    { Error=TEXT("Waiting for your next combatant's actual World body."); return false; }
    Out=Acting.UnitEntityId;
    return true;
}

bool AOGWorldPrototypeCharacter::ReadOwnedLuminousBattleCommands(
    FOGNativeBattleCommandSet& Out,FString& Error) const
{
    Out=FOGNativeBattleCommandSet(); FOGEntityId Id; AActor* ActualBody=nullptr;
    if (!ReadPlayerBattleCommandSource(Id,ActualBody,Error)) return false;
    const auto* Battle=GetGameInstance()->GetSubsystem<UOGGameCoreSubsystem>()->GetOwnedLuminousTurnBattle();
    const auto* Unit=Battle->GetState().Units.FindByPredicate([&](const auto& U){return U.UnitEntityId==Id;});
    return Unit && FOGNativeBattleCommands::BuildFor(*Unit,Out,Error);
}
bool AOGWorldPrototypeCharacter::SubmitApprovedLuminousWorldAction(int32 Slot,FName Branch,FString& Error)
{
    if (IsLocallyControlled() && GetGameInstance())
        if (auto* Core=GetGameInstance()->GetSubsystem<UOGGameCoreSubsystem>()) Core->SetPlayerTurnAutoEnabled(false);
    if (!IsFoundationWorldInputAllowed())
    { Error=TEXT("World battle input is currently suspended."); return false; }
    if (!SynchronizePlayerBattleDecision(*this,Error)) return false;
    FOGNativeBattleCommandSet Set;
    if (!ReadOwnedLuminousBattleCommands(Set,Error)) return false;
    const auto* Choice=Set.Commands.FindByPredicate([Slot,Branch](const FOGNativeBattleCommand& C)
        { return !C.bFantasm && C.ActiveSlot==Slot && C.Branch==Branch && C.Mode.IsNone(); });
    if (!Choice) { Error=TEXT("This form has no approved command for that skill or branch."); return false; }
    return SubmitApprovedLuminousWorldCommand(Choice->Id,Error);
}
bool FOGPlayerBattleChoiceReview::Matches(const FOGTurnBattle& Encounter,const AActor* Body,
    const FOGResolvedCombatAction& Request,bool bRequireOriginalCast) const
{
    const auto& State=Encounter.GetState();
    if (!IsValid(Body) || SourceBody.Get()!=Body || State.Status!=EOGTurnBattleStatus::Running ||
        State.BattleId!=Battle || bWorld!=(State.ExecutionMode==EOGCombatExecutionMode::World) ||
        Encounter.GetNativeAbilityRevision()!=Revision || Source!=Request.SourceUnitId ||
        Skill!=Request.SkillId || Request.TargetUnitIds!=Targets || TargetVersions.Num()!=Targets.Num() ||
        !Choice.Equals(Request.ResolutionJson,ESearchCase::CaseSensitive)) return false;
    if (bWorld)
    {
        if (bRequireOriginalCast && Encounter.GetUnitWorldCast(Source)!=Cast) return false;
    }
    else if (Encounter.GetLog().GetNextSequence()!=TurnSequence) return false;
    const auto* Unit=State.Units.FindByPredicate([&](const auto& Row){return Row.UnitEntityId==Source;});
    if (!Unit || Unit->SkillSet.CurrentForm!=Version) return false;
    for (int32 I=0;I<Targets.Num();++I)
    {
        const auto* Recipient=State.Units.FindByPredicate([&](const auto& Row){return Row.UnitEntityId==Targets[I];});
        if (!Recipient || Recipient->SkillSet.CurrentForm!=TargetVersions[I]) return false;
    }
    return true;
}

TArray<FOGEntityId> AOGWorldPrototypeCharacter::ReadBattleCommandFocus(const FOGEntityId& BattleId) const
{
    if (!BattleId.IsValid()) return {};
    if (SelectedCanonicalBattleId==BattleId && !SelectedCanonicalTurnTargets.IsEmpty())
        return SelectedCanonicalTurnTargets;
    if (HasTargetHudProjectionForHud())
    {
        const auto Id=GetTargetHudProjectionForHud().TargetEntityId;
        if (ObservedTargetForHud(BattleId,Id)) return {Id};
    }
    return {};
}

bool AOGWorldPrototypeCharacter::SubmitApprovedLuminousWorldCommand(FName CommandId,FString& Error)
{
    return SubmitPresentedBattleCommand(CommandId,Error,nullptr);
}
bool AOGWorldPrototypeCharacter::SubmitPresentedBattleCommand(FName CommandId,FString& Error,
    const FOGPlayerBattleChoiceReview* Review)
{
    Error.Reset();
    if (IsLocallyControlled() && GetGameInstance())
        if (auto* Core=GetGameInstance()->GetSubsystem<UOGGameCoreSubsystem>()) Core->SetPlayerTurnAutoEnabled(false);
    if (!IsFoundationWorldInputAllowed())
    { Error=TEXT("World battle input is currently suspended."); return false; }
    if (!SynchronizePlayerBattleDecision(*this,Error)) return false;
    FOGNativeBattleCommandSet Set;
    if (!ReadOwnedLuminousBattleCommands(Set,Error)) return false;
    const auto* Command=Set.Commands.FindByPredicate([CommandId](const FOGNativeBattleCommand& C) { return C.Id==CommandId; });
    if (!Command) { Error=TEXT("The selected command is not part of this approved kit."); return false; }
    auto* Core=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
    const auto* Encounter=Core?Core->GetOwnedLuminousTurnBattle():nullptr;
    if (!Encounter) { Error=TEXT("The encounter has changed. Review your action again."); return false; }
    const FOGEntityId BattleId=Encounter->GetState().BattleId;
    FOGEntityId SourceId; AActor* SourceBody=nullptr;
    if (!ReadPlayerBattleCommandSource(SourceId,SourceBody,Error)) return false;
    const auto* Source=Encounter->GetState().Units.FindByPredicate(
        [&SourceId](const FOGCombatUnitState& U) { return U.UnitEntityId==SourceId; });
    if (!Source) { Error=TEXT("The owned battle participant is unavailable."); return false; }
    const TArray<FOGEntityId> Selected=ReadBattleCommandFocus(BattleId);
    FOGResolvedCombatAction Proposed,Action;
    Command->BuildAction(*Source,Selected,Proposed);
    if (Review && (Command->Id!=Review->Command || Command->Branch!=Review->Branch || Command->Mode!=Review->Mode ||
        !Review->Matches(*Encounter,SourceBody,Proposed,true)))
    { Error=TEXT("The action or your targets changed. Review your choice again."); return false; }
    if (Encounter->GetState().ExecutionMode==EOGCombatExecutionMode::World)
    {
        auto* Execution=FindComponentByClass<UOGWorldAbilityExecutionComponent>();
        if (!Execution) { Error=TEXT("The actual character has no connected World executor."); return false; }
        return Execution->BeginNativeAction(Proposed,false,Error,Review);
    }
    if (!Encounter->ValidateResolvedAction(Proposed,Action,Error)) return false;
    for (const auto& Id:Action.TargetUnitIds)
    {
        const auto* Target=Encounter->GetState().Units.FindByPredicate(
            [&Id](const FOGCombatUnitState& U) { return U.UnitEntityId==Id; });
        // ValidateResolvedAction already verified the exact source-specific
        // revival window/soul gates. Do not impose an unrelated living-only
        // UI restriction on its legitimate defeated allied recipients.
        const bool bDefeatedAlly=Target &&
            Target->Presence==EOGCombatPresence::Defeated &&
            !Target->IsAlive() && Target->TeamIndex==Source->TeamIndex;
        // Whether a participant may ACT does not govern whether it may be
        // TARGETED. Stunned, bound or otherwise incapacitated living targets
        // remain eligible for source-authored abilities after battle validation.
        if (!Target || (!bDefeatedAlly &&
            (Target->Presence!=EOGCombatPresence::Active || !Target->IsAlive())))
        { Error=TEXT("Selected participant is not an active living target or defeated ally."); return false; }
        if (!bDefeatedAlly && Id!=SourceId &&
            !UOGCanonicalCombatActorBindingComponent::FindActualWorldActor(GetWorld(),BattleId,Id))
        { Error=TEXT("A required living battle character is unavailable in the World."); return false; }
    }
    // TURN MODE: the selected original clip is not merely cosmetic.
    // Commit the authoritative action only on its actual source-authored
    // animation contact. In World mode UOGWorldAbilityExecutionComponent
    // already owns physical traces and staging, so never duplicate it here.
    UOGTurnContactActionComponent* Contact =
        SourceBody->FindComponentByClass<UOGTurnContactActionComponent>();
    if (!Contact)
    {
        Contact = NewObject<UOGTurnContactActionComponent>(SourceBody);
        if (!Contact)
        {
            Error = TEXT("Could not attach the authentic turn-contact action.");
            return false;
        }
        SourceBody->AddInstanceComponent(Contact);
        Contact->RegisterComponent();
    }
    // Use the same actual source variant as native opponents, committed
    // visuals and the live UI preflight. A generic Ultimate semantic is not
    // permitted to silently replace a Day/Night or other authored branch.
    const FName ExactMotion=FOGNativeBattleCommands::MotionForResolvedAction(
        *Source,Action,Encounter->ResolveNativeAbilityMotion(*Source,Action.SkillId));
    if (ExactMotion.IsNone())
    {
        Error=TEXT("This exact character skill branch has no original source motion.");
        return false;
    }
    if (!Contact->StageLocalPlayerTurnAction(
            Action,ExactMotion, Error))
        return false;
    ClearSelectedCanonicalTurnTargets();
    return true;
}
