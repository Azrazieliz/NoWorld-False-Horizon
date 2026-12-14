// Source-backed opponents and allies act on the actual owned battle
// timeline. This does not spawn encounters, create units, assign skills,
// invent world-level scaling, or use the diagnostic combat simulator.
#include "World/OGStartingRegionPresentation.h"
#include "Koikatsu/OGLuminousV3PlayableCharacter.h"
#include "Characters/OGContentCharacterActors.h"
#include "Combat/OGNativeTurnAgentComponent.h"
#include "Combat/OGCanonicalCombatActorBindingComponent.h"
#include "Combat/OGTurnBattle.h"
#include "Combat/OGNativeBattleCommands.h"
#include "Combat/OGGroundedTurnSelection.h"
#include "Combat/OGTurnContactActionComponent.h"
#include "Animation/OGSharedMotionControllerComponent.h"
#include "Characters/OGCharacterAppearanceComponent.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "Runtime/OGGate12RulerSessionSubsystem.h"
#include "Runtime/OGPresentationModeSubsystem.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

namespace
{
UOGSharedMotionControllerComponent* OpponentMotion(AActor* Actor)
{
    if (!Actor) return nullptr;
    if (const auto* Appearance=Actor->FindComponentByClass<UOGCharacterAppearanceComponent>())
        if (auto* Motion=Appearance->GetMotionController()) return Motion;
    return Actor->FindComponentByClass<UOGSharedMotionControllerComponent>();
}
}


void AOGWorldPrototypeCharacter::AdvanceCanonicalNonPlayerBattleTurn()
{
    // Autonomous canonical turns are not player movement/camera input.
    // A native combat UMG overlay may suppress player controls while time
    // continues. Only an actual game pause or leaving rendered World suspends
    // this physical, source-contact-bound opponent presentation.
    if (!GetWorld() || !GetWorld()->IsGameWorld() ||
        !IsLocallyControlled() || GetWorld()->IsPaused())
        return;
    if (const auto* Mode=GetGameInstance()
            ? GetGameInstance()->GetSubsystem<UOGPresentationModeSubsystem>() : nullptr;
        Mode && Mode->GetMode()!=EOGPresentationMode::World) return;
    UGameInstance* GI = GetGameInstance();
    UOGGameCoreSubsystem* Core = GI ?
        GI->GetSubsystem<UOGGameCoreSubsystem>() : nullptr;
    UOGGate12RulerSessionSubsystem* Session = GI ?
        GI->GetSubsystem<UOGGate12RulerSessionSubsystem>() : nullptr;
    if (!Core || !Session || !Session->IsBoundToStoredRuler() || Core->IsNativeTurnInspectionPaused() ||
        Core->IsRulerTurnCommandStaged()) return;
    const FOGTurnBattle* Battle = Core->GetOwnedLuminousTurnBattle();
    if (!Battle || Battle->GetState().Status != EOGTurnBattleStatus::Running)
        return;
    // Real-time World actions belong to UOGNativeTurnAgentComponent and
    // UOGWorldAbilityExecutionComponent, never this turn-contact fallback.
    if (Battle->GetState().ExecutionMode!=EOGCombatExecutionMode::Turn) return;
    // This is the same canonical source/possessed-body authority used by
    // native player turn input. A genuine bound Ruler pawn can therefore keep
    // opponents acting; this requires neither a selected Luminous copy nor
    // a manufactured owned character.
    FOGEntityId Controlled; FString ControlError;
    if (!ReadControlledCanonicalBattleUnit(Controlled,ControlError)) return;
    const auto OriginalBattle=Battle->GetState().BattleId;
    if (!Core->SynchronizeOwnedEarnedKits(ControlError)) return;
    Battle=Core->GetOwnedLuminousTurnBattle();
    FOGEntityId CurrentControlled;
    if (!Battle || Battle->GetState().BattleId!=OriginalBattle ||
        Battle->GetState().Status!=EOGTurnBattleStatus::Running ||
        Battle->GetState().ExecutionMode!=EOGCombatExecutionMode::Turn ||
        !ReadControlledCanonicalBattleUnit(CurrentControlled,ControlError) || CurrentControlled!=Controlled ||
        Core->IsNativeTurnInspectionPaused() || Core->IsRulerTurnCommandStaged()) return;
    const FOGTurnBattleState& State = Battle->GetState();
    const FOGCombatUnitState* Owned = State.Units.FindByPredicate(
        [&Controlled](const FOGCombatUnitState& U)
        { return U.UnitEntityId==Controlled; });
    if (!Owned) return;

    const double Now = GetWorld()->GetTimeSeconds();
    const double PlaybackRate = Core->GetPlayerTurnTactics().PlaybackRate;
    if (AutonomousCombatBattleId != State.BattleId)
    {
        AutonomousCombatBattleId = State.BattleId;
        NextCanonicalOpponentActionAt = Now + 0.75 / PlaybackRate;
    }
    const int32 NextIndex = Battle->SelectNextActingUnitIndex();
    if (!State.Units.IsValidIndex(NextIndex)) return;
    const FOGCombatUnitState& Acting = State.Units[NextIndex];
    const FOGEntityId ActingId = Acting.UnitEntityId;
    const FOGEntityId ActualBattleId = State.BattleId;
    if (Now < NextCanonicalOpponentActionAt) return;
    NextCanonicalOpponentActionAt = Now + 1.20 / PlaybackRate;
    bool bPlayerOwned=false; FString OwnershipError;
    if (!Core->TryIsPlayerBattleParticipant(ActingId,bPlayerOwned,OwnershipError)) return;
    if (bPlayerOwned)
    {
        // Only explicitly enabled native Auto may execute the player's own
        // turns, including other locally owned active combatants.
        if (Acting.TeamIndex!=Owned->TeamIndex || !Core->IsPlayerTurnAutoEnabled() ||
            !IsFoundationWorldInputAllowed() || Core->IsNativeEncounterAwaitingWorldRebind())
        { NextCanonicalOpponentActionAt=Now+0.75/PlaybackRate; return; }
        if (ActingId!=Core->GetOwnedBattleRulerId())
        {
            FOGResolvedSkillSet Skills;
            if (!Core->ReadOwnedCharacterSkills(ActingId,Core->GetOwnedBattleRulerId(),Skills,OwnershipError) ||
                Skills.CurrentForm!=Acting.SkillSet.CurrentForm) return;
        }
    }
    AActor* ExistingSourceBody = UOGCanonicalCombatActorBindingComponent::FindActualWorldActor(
        GetWorld(), ActualBattleId, ActingId);
    if (!IsValid(ExistingSourceBody)) return; // Do not execute an invisible, unembodied opponent.
    if (!bPlayerOwned && ExistingSourceBody->FindComponentByClass<UOGNativeTurnAgentComponent>())
        return; // Its exact authored policy owns decisions; never race or bypass it with this fallback.

    if (const auto* Pending=ExistingSourceBody->FindComponentByClass<UOGTurnContactActionComponent>();
        Pending && Pending->IsAwaitingAuthoredContact()) return;
    const int64 Sequence=Battle->GetLog().GetNextSequence(),Revision=Battle->GetNativeAbilityRevision();
    if (MissingExecutorUnit==ActingId && MissingExecutorSequence==Sequence && MissingExecutorRevision==Revision) return;
    // The non-player uses the SAME executable, source-specific command list
    // as a player-controlled character. Abilities are not identified solely
    // by their SkillId: an Ultimate may have distinct authorized branches,
    // target rules, costs, semantic motion and settlement behavior.
    FOGNativeBattleCommandSet NativeCommands;
    FString NativeCommandError;
    if (!FOGNativeBattleCommands::BuildFor(
            Acting, NativeCommands, NativeCommandError))
    {
        MissingExecutorUnit=ActingId;
        MissingExecutorSequence=Sequence;
        MissingExecutorRevision=Revision;
        UE_LOG(LogTemp, Warning,
            TEXT("Non-player %s lacks an installed source-authored command set: %s"),
            *ActingId.ToString(), *NativeCommandError);
        return;
    }
    if (bPlayerOwned)
    {
        TArray<FOGResolvedCombatAction> Ranked;
        const FOGPlayerTurnTactics& Tactics = Core->GetPlayerTurnTactics();
        FOGTurnAutoSelectionBasis AutoBasis;
        FString TeamError;
        if (!UOGTurnContactActionComponent::CaptureLocalAutoBasis(*Core,*Battle,Acting,AutoBasis,TeamError)) return;
        const auto& Team=AutoBasis.Team;
        TArray<FOGPlayerTurnRule> Rules;
        Tactics.CollectRules(Team, NativeCommands.Commands, Rules,Battle,ActingId);
        int32 FirstUnprioritized=0;
        FOGNativeBattleCommands::RankLegalAutoActions(*Battle,Acting,NativeCommands,Ranked,Rules,Tactics.Preset,&FirstUnprioritized);
        FOGAdaptiveTurnDecisionWitness AdaptiveWitness;
        FOGResolvedCombatAction AdaptiveAction;
        FString AdaptiveError;
        auto* Store=Core->GetWorldStore();
        if (!Store || !Tactics.SelectKnownAdaptiveAction(*Store,*Battle,Acting,Team,NativeCommands,
            Core->GetCanonicalWorldTick(),AutoBasis.PriorReceipt,AdaptiveAction,AdaptiveWitness,AdaptiveError))
            return; // A failed authority read is not permission to spend via fallback.
        // A missing subjective model is not a failure. The ordered native
        // policies and ordinary legal fallback remain available in that case.
        FOGGroundedTurnSelection Grounded;
        if (AdaptiveAction.ActionId.IsValid()) Ranked.Insert(MoveTemp(AdaptiveAction),0);
        else if (Tactics.Preset==EOGPlayerTurnPreset::Balanced &&
            !Grounded.Prioritize(*Core,*Battle,ExistingSourceBody,ActingId,AutoBasis.PriorReceipt,Ranked,FirstUnprioritized,AdaptiveError))
        {
            if (!FirstUnprioritized) return;
            Ranked.SetNum(FirstUnprioritized,EAllowShrinking::No); // Preserve independently authorized explicit orders.
        }
        if (!IsValid(ExistingSourceBody) || Core->GetOwnedLuminousTurnBattle()!=Battle) return;
        auto* Motion=OpponentMotion(ExistingSourceBody);
        auto* Staging=ExistingSourceBody->FindComponentByClass<UOGTurnContactActionComponent>();
        if (Motion && !Ranked.IsEmpty())
        {
            if (!Staging)
            {
                Staging=NewObject<UOGTurnContactActionComponent>(ExistingSourceBody);
                if (Staging)
                {
                    ExistingSourceBody->AddInstanceComponent(Staging);
                    Staging->RegisterComponent();
                }
            }
            if (Staging)
                for (const auto& Action:Ranked)
                {
                    FString Error;
                    // A previous attempt can synchronize kits or trigger a
                    // callback. Reacquire both the actor and the decision.
                    if (!IsValid(Motion) || !IsValid(Staging) || Core->GetOwnedLuminousTurnBattle()!=Battle ||
                        !UOGTurnContactActionComponent::MatchesAutoBasis(*Core,*Battle,AutoBasis,Action,false,Error)) return;
                    const auto& Current=Battle->GetState().Units[Battle->SelectNextActingUnitIndex()];
                    const FName Semantic=FOGNativeBattleCommands::MotionForResolvedAction(
                        Current,Action,Battle->ResolveNativeAbilityMotion(Current,Action.SkillId));
                    if (Semantic.IsNone() || !Motion->CanResolveTurnContactAction(Semantic)) continue;
                    if (AdaptiveWitness.Action.IsValid() && AdaptiveWitness.Action==Action.ActionId)
                    {
                        Staging->StageLocalPlayerAutoTurnAction(Action,Semantic,AutoBasis,Error,&AdaptiveWitness);
                        return; // Reacquire the actual decision on the next tick, never reuse stale alternatives.
                    }
                    if (Staging->StageLocalPlayerAutoTurnAction(Action,Semantic,AutoBasis,Error,nullptr,Grounded.For(Action))) return;
                }
        }
        // No empty actions or arbitrary turn skipping to conceal missing
        // executors or original motion/contact dependencies.
        NextCanonicalOpponentActionAt=Now+2.5;
        return;
    }
    // A real actor without a policy still has its own legal commands. Use
    // the same read-only mechanical comparison as companions and player Auto;
    // never borrow the player's rules, preferences, private plan or knowledge.
    const FOGOpponentTurnSelectionBasis Selection{ActualBattleId,ActingId,Core->GetLastNativeBattleReceipt(),
        Sequence,Revision,FGuid(),NAME_None,Acting.TeamIndex};
    TArray<FOGResolvedCombatAction> Choices;
    FOGNativeBattleCommands::RankLegalAutoActions(*Battle,Acting,NativeCommands,Choices);
    FOGGroundedTurnSelection Grounded;
    if (!Grounded.Prioritize(*Core,*Battle,ExistingSourceBody,ActingId,Selection.PriorReceipt,Choices,0,NativeCommandError)) return;
    for (const auto& Proposal:Choices)
    {
        if (!IsValid(ExistingSourceBody) || Core->GetOwnedLuminousTurnBattle()!=Battle ||
            Core->GetLastNativeBattleReceipt()!=Selection.PriorReceipt || Battle->GetLog().GetNextSequence()!=Sequence ||
            Battle->GetNativeAbilityRevision()!=Revision || Battle->GetState().BattleId!=ActualBattleId ||
            ExistingSourceBody->FindComponentByClass<UOGNativeTurnAgentComponent>()) return;
        const int32 CurrentIndex=Battle->SelectNextActingUnitIndex();
        if (!Battle->GetState().Units.IsValidIndex(CurrentIndex) ||
            Battle->GetState().Units[CurrentIndex].UnitEntityId!=ActingId) return;
        const auto& Current=Battle->GetState().Units[CurrentIndex];
        auto* Motion=OpponentMotion(ExistingSourceBody);
        const FName Semantic=FOGNativeBattleCommands::MotionForResolvedAction(
            Current,Proposal,Battle->ResolveNativeAbilityMotion(Current,Proposal.SkillId));
        if (Semantic.IsNone() || !IsValid(Motion) || !Motion->CanResolveTurnContactAction(Semantic)) continue;
        auto* Staging=ExistingSourceBody->FindComponentByClass<UOGTurnContactActionComponent>();
        if (!Staging)
        {
            Staging=NewObject<UOGTurnContactActionComponent>(ExistingSourceBody);
            if (!Staging) return;
            ExistingSourceBody->AddInstanceComponent(Staging);
            Staging->RegisterComponent();
        }
        if (!IsValid(Staging) || !Staging->IsRegistered() || Staging->IsAwaitingAuthoredContact()) return;
        FString Error;
        if (Staging->StageTurnAction(Proposal,Semantic,EOGTurnCommandProvenance::NonPlayer,Error,
            nullptr,nullptr,&Selection,Grounded.For(Proposal))) return; // Only original source contact can settle it.
    }
    // The real unit cannot use any of its current authored skills. Do not
    // invent an auto-basic, omit a cooldown or skip an authoritative turn.
    UE_LOG(LogTemp, Warning,
        TEXT("Non-player turn waits for an executable embodied choice for %s; preserving canonical timeline"),
        *ActingId.ToString());
    NextCanonicalOpponentActionAt = Now + 2.5;
}
