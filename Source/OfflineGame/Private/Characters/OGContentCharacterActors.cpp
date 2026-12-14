#include "Characters/OGContentCharacterActors.h"
#include "Combat/OGNativeTurnAgentComponent.h"
#include "Content/OGSystemBindingComponent.h"
#include "World/OGTraversalFramework.h"
#include "World/OGPersistentBodyHandoff.h"

#include "Animation/OGSharedMotionControllerComponent.h"
#include "Animation/OGSharedAnimationRoutes.h"
#include "Characters/OGCharacterAppearanceComponent.h"
#include "Interaction/OGInteractionParticipantComponent.h"
#include "Combat/OGCanonicalCombatActorBindingComponent.h"
#include "Combat/OGTurnBattle.h"
#include "Combat/OGNativeBattleCommands.h"
#include "Components/SceneComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/GameInstance.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "Runtime/OGGameCoreSubsystem.h"

AOGContentPlayableCharacter::AOGContentPlayableCharacter()
{
    PrimaryActorTick.bCanEverTick = true;
    auto* PersistentBody=CreateDefaultSubobject<UOGPersistentBodyHandoffComponent>(TEXT("PersistentBodyHandoff"));
    PersistentBody->bSupportsPersistentLifetime=true;
    Appearance = CreateDefaultSubobject<UOGCharacterAppearanceComponent>(TEXT("ContentAppearance"));
    CreateDefaultSubobject<UOGNativeTurnAgentComponent>(TEXT("SharedTurnAgent"));
    SystemBindings = CreateDefaultSubobject<UOGSystemBindingComponent>(TEXT("SharedSystemBindings"));
    CombatBody = CreateDefaultSubobject<UOGCanonicalCombatActorBindingComponent>(TEXT("CanonicalCombatBody"));
    if (GetMesh()) Appearance->BodyComponentNamesToReplace.Add(GetMesh()->GetFName());
}

bool AOGContentPlayableCharacter::BindOwnedWorldCharacter_Implementation(
    const FOGEntityId& Ruler, const FOGContentId& Identity, const FOGContentId& Version,
    const FOGEntityId& Manifestation, bool bSfw)
{
    FString Error;
    if (!Appearance || !Appearance->BindOwnedManifestation(Ruler, Identity, Version, Manifestation, bSfw, Error))
    {
        UE_LOG(LogTemp, Warning, TEXT("Character appearance binding failed: %s"), *Error);
        return false;
    }
    if (auto* Participant = FindComponentByClass<UOGInteractionParticipantComponent>())
    {
        auto* Motion = Appearance->GetMotionController();
        const FString Rig = Motion ? Motion->RigProfile.ToString().ToLower() : FString();
        const FOGContentId Family = FOGContentId(Rig).IsValid() ? FOGContentId(Rig) : FOGContentId(TEXT("rig:") + Rig);
        if (!Participant->BindActualNativeParticipant(Manifestation, Family, Error))
        {
            UE_LOG(LogTemp, Warning, TEXT("Native participant binding unavailable: %s"), *Error);
            ClearOwnedWorldBinding();
            return false;
        }
    }
    if (SystemBindings && !SystemBindings->BindCanonicalEntity(Manifestation,Error))
    {
        UE_LOG(LogTemp,Warning,TEXT("Shared character bindings unavailable: %s"),*Error);
        // No composition is a successful binding result for legacy bodies. A
        // failed explicit or Version-authored composition must not admit gameplay.
        ClearOwnedWorldBinding();
        return false;
    }

    // Only the complete native body publishes a playable binding and subscribes
    // to canonical combat. Any prior listener must be detached first.
    if (BoundCore.IsValid()) BoundCore->OnNativeCombatActionResolved.RemoveAll(this);
    UOGGameCoreSubsystem* Core = GetGameInstance() ? GetGameInstance()->GetSubsystem<UOGGameCoreSubsystem>() : nullptr;
    BoundCore = Core;
    BoundManifestation = Manifestation;
    BoundRuler = Ruler;
    BoundIdentity = Identity;
    FailedTraversalAction = NAME_None;
    LastPresentedActionId = FOGEntityId();
    LastMotionController.Reset();
    if (Core) Core->OnNativeCombatActionResolved.AddUObject(this, &ThisClass::HandleResolvedCombatAction);
    return true;
}

void AOGContentPlayableCharacter::ClearOwnedWorldBinding()
{
    if (BoundCore.IsValid()) BoundCore->OnNativeCombatActionResolved.RemoveAll(this);
    BoundCore.Reset(); BoundManifestation = {}; BoundRuler = {}; BoundIdentity = {};
    if (CombatBody) CombatBody->UnbindVisual();
    if (auto* Participant = FindComponentByClass<UOGInteractionParticipantComponent>()) Participant->Unbind();
    if (SystemBindings) SystemBindings->ReleaseBinding();
    if (auto* Capabilities = GetTraversalCapabilities()) Capabilities->RequireCanonicalConstitution();
    if (Appearance) Appearance->ReleaseOwnedManifestation();
    LastMotionController.Reset(); LastPresentedActionId = {}; FailedTraversalAction = NAME_None;
}

bool AOGContentPlayableCharacter::IsBoundToOwnedCombatUnit(const FOGEntityId& Ruler,
    const FOGEntityId& Manifestation, const FOGContentId& Version) const
{
    // The bound appearance follows committed Version transitions. A copy of
    // the initial Version here would permanently reject the new physical body.
    const auto* Actual=Appearance?Appearance->GetActiveDefinition():nullptr;
    return IsValid(Actual) && Actual->IdentityId==BoundIdentity && Actual->VersionId==Version &&
        Ruler==BoundRuler && Manifestation==BoundManifestation && Appearance->MatchesOwnedManifestation(Ruler,Manifestation);
}

void AOGContentPlayableCharacter::HandleResolvedCombatAction(const FOGResolvedCombatAction& Action)
{
    if (Action.SourceUnitId != BoundManifestation || !Appearance ||
        !Appearance->MatchesOwnedManifestation(BoundRuler, BoundManifestation)) return;
    if (!Action.ActionId.IsValid() || Action.ActionId == LastPresentedActionId) return;
    const FOGTurnBattle* Battle = BoundCore.IsValid() ? BoundCore->GetOwnedLuminousTurnBattle() : nullptr;
    const FOGCombatUnitState* Unit = Battle ? Battle->GetState().Units.FindByPredicate(
        [this](const FOGCombatUnitState& U) { return U.UnitEntityId == BoundManifestation; }) : nullptr;
    const auto* Actual=Appearance->GetActiveDefinition();
    if (!Unit || !Unit->IsAlive() || !IsValid(Actual) || Unit->IdentityId!=BoundIdentity ||
        Actual->IdentityId!=BoundIdentity || Unit->SkillSet.CurrentForm!=Actual->VersionId) return;
    if (auto* Routes=FindComponentByClass<UOGSharedAnimationReceiver>())
    {
        bool Handled=false; FString Error;
        if (!Routes->PresentAcceptedCombat(Action,*Battle,Handled,Error)) { UE_LOG(LogTemp,Warning,TEXT("%s"),*Error); return; }
        if (Handled) { LastPresentedActionId=Action.ActionId; return; }
    }
    TSharedPtr<FJsonObject> Resolution;
    if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Action.ResolutionJson), Resolution) || !Resolution) return;
    FString Branch,Mode;
    if (Resolution->HasField(TEXT("branch")) && !Resolution->TryGetStringField(TEXT("branch"), Branch)) return;
    if (Resolution->HasField(TEXT("mode")) && !Resolution->TryGetStringField(TEXT("mode"), Mode)) return;
    const bool bUltimate = Unit->SkillSet.IsUltimate(Action.SkillId);
    FOGNativeBattleCommandSet Commands; FString CommandError;
    bool Fantasm=false;
    if (FOGNativeBattleCommands::BuildFor(*Unit,Commands,CommandError))
        for (const auto& Command:Commands.Commands) if (Command.bFantasm && Command.SkillId==Action.SkillId) Fantasm=true;
    const FName* Authored = Branch.IsEmpty() && Mode.IsEmpty() ? CombatActionSemantics.Find(Action.SkillId) : nullptr;
    FString Key = FString(Fantasm ? TEXT("Combat.Fantasm.") : bUltimate ? TEXT("Combat.Ultimate.") : TEXT("Combat.Skill.")) + Action.SkillId.ToString();
    if (bUltimate && !Branch.IsEmpty()) Key += TEXT(".") + Branch.ToLower();
    if (!Mode.IsEmpty()) Key += TEXT(".") + Mode.ToLower();
    const FName Registered=Battle->ResolveNativeAbilityMotion(*Unit,Action.SkillId);
    const FName Unbranched=Authored?*Authored:!Registered.IsNone()?Registered:FName(*Key);
    const FName Semantic=FOGNativeBattleCommands::MotionForResolvedAction(*Unit,Action,Unbranched);
    if (Semantic.IsNone())
    {
        UE_LOG(LogTemp,Warning,TEXT("Accepted combat action has no exact authored motion variant."));
        return;
    }
    FString Error;
    UOGSharedMotionControllerComponent* ActionMotion = Appearance->GetMotionController();
    if (!ActionMotion || !ActionMotion->EnqueueCombatAction(Semantic,Battle->GetState().BattleId,Action.ActionId))
    {
        UE_LOG(LogTemp, Warning,
            TEXT("Source combat motion %s is unavailable: %s"),
            *Semantic.ToString(), *Error);
    }
    else
    {
        LastPresentedActionId = Action.ActionId;
    }
}

void AOGContentPlayableCharacter::Tick(float DeltaSeconds)
{
    Super::Tick(DeltaSeconds);
    if (const auto* Participant = FindComponentByClass<UOGInteractionParticipantComponent>(); Participant && Participant->IsInInteractionPresentation()) return;
    if (!Appearance || !Appearance->MatchesOwnedManifestation(BoundRuler, BoundManifestation)) return;
    const FOGTurnBattle* Battle = BoundCore.IsValid() ? BoundCore->GetOwnedLuminousTurnBattle() : nullptr;
    if (Battle && Battle->GetState().Status == EOGTurnBattleStatus::Running && CombatBody)
    {
        const FOGCombatUnitState* Unit = Battle->GetState().Units.FindByPredicate(
            [this](const FOGCombatUnitState& U) { return U.UnitEntityId == BoundManifestation; });
        const auto* Actual=Appearance->GetActiveDefinition();
        if (Unit && Unit->CanAct() && IsValid(Actual) && Unit->IdentityId==BoundIdentity &&
            Unit->SkillSet.CurrentForm==Actual->VersionId && !CombatBody->IsBoundTo(Battle->GetState().BattleId, BoundManifestation))
        {
            FString Error;
            CombatBody->BindActualNativeUnit(BoundManifestation, BoundIdentity, Error);
        }
        // Turn animation is driven by accepted combat events rather than
        // ground locomotion overwriting a visible attack or defeat.
        UOGSharedMotionControllerComponent* Motion = Appearance->GetMotionController();
        if (Battle->GetState().ExecutionMode==EOGCombatExecutionMode::Turn)
        {
            if (Motion && Motion->IsPlayingAction() && Motion->CurrentAction.ToString().StartsWith(TEXT("Traversal.")))
                Motion->StopAction();
            return;
        }
    }
    if (UOGSharedAnimationReceiver::DrivesAutomaticMotion(this)) return;
    UOGSharedMotionControllerComponent* TraversalMotion = Appearance->GetMotionController();
    if (!TraversalMotion || TraversalMotion->bApplyingRootMotion) return;
    if (LastMotionController.Get() != TraversalMotion)
    {
        LastMotionController = TraversalMotion;
        FailedTraversalAction = NAME_None;
        FallbackFlightPlaybackGeneration.Reset();
    }
    if (TraversalMotion->IsPlayingAction() &&
        !TraversalMotion->CurrentAction.ToString().StartsWith(TEXT("Traversal."))) return;
    const UCharacterMovementComponent* Movement = GetCharacterMovement();
    const float Speed = GetVelocity().Size2D();
    FName Action(TEXT("Traversal.Idle"));
    if (Movement && Movement->IsSwimming()) Action = Speed > 1.f ? TEXT("Traversal.Swim") : TEXT("Traversal.SwimIdle");
    else if (HasAuthoredFlightPresentation()) Action = GetVelocity().Size() > 1.f ? TEXT("Traversal.Fly") : TEXT("Traversal.FlightHover");
    else if (Movement && Movement->IsFlying())
    {
        // This is a climb or recovery hold, not an authored flight action.
        // Never stop motion dispatched by another owner.
        if (FallbackFlightPlaybackGeneration.IsSet())
            TraversalMotion->StopOwnedPresentationAction(FallbackFlightPlaybackGeneration.GetValue());
        FallbackFlightPlaybackGeneration.Reset();
        return;
    }
    else if (Movement && Movement->IsFalling()) Action = GetVelocity().Z > 0.f ? TEXT("Traversal.Jump") : TEXT("Traversal.Fall");
    else if (Speed > 1.f) Action = RunAnimationSpeedCmPerSecond > 0.f && Speed >= RunAnimationSpeedCmPerSecond
        ? TEXT("Traversal.Run") : TEXT("Traversal.Walk");
    if ((!TraversalMotion->IsPlayingAction() || TraversalMotion->CurrentAction != Action) && FailedTraversalAction != Action)
    {
        FString Error;
        if (Appearance->PlaySemanticAction(Action, TEXT("Traversal"), false, 1, NAME_None, Error))
        {
            FailedTraversalAction = NAME_None;
            FallbackFlightPlaybackGeneration.Reset();
            if (Action == TEXT("Traversal.Fly") || Action == TEXT("Traversal.FlightHover"))
                FallbackFlightPlaybackGeneration = TraversalMotion->GetPlaybackGeneration();
        }
        else
        {
            FailedTraversalAction = Action;
            UE_LOG(LogTemp, Warning, TEXT("Source traversal motion %s is unavailable: %s"), *Action.ToString(), *Error);
        }
    }
}

void AOGContentPlayableCharacter::EndPlay(const EEndPlayReason::Type Reason)
{
    ClearOwnedWorldBinding();
    Super::EndPlay(Reason);
}

AOGContentCharacterPreviewActor::AOGContentCharacterPreviewActor()
{
    RootComponent = CreateDefaultSubobject<USceneComponent>(TEXT("AppearanceRoot"));
    Appearance = CreateDefaultSubobject<UOGCharacterAppearanceComponent>(TEXT("ContentAppearance"));
    SetActorEnableCollision(false);
}

bool AOGContentCharacterPreviewActor::ConfigureOwnedPreview_Implementation(
    const FOGEntityId& Ruler, const FOGContentId& Identity, const FOGContentId& Version,
    const FOGEntityId& Manifestation, bool bSfw)
{
    FString Error;
    const bool Result = Appearance && Appearance->BindOwnedManifestation(
        Ruler, Identity, Version, Manifestation, bSfw, Error);
    if (!Result) UE_LOG(LogTemp, Warning, TEXT("Character preview binding failed: %s"), *Error);
    return Result;
}

void AOGContentPlayableCharacter::ListWorldEmotes(TArray<FText>& Out) const
{
    Out.Reset();
    if (!Appearance || !Appearance->MatchesOwnedManifestation(BoundRuler,BoundManifestation) ||
        WorldEmoteActions.Num()!=WorldEmoteLabels.Num()) return;
    if (!Appearance->GetMotionController()) return;
    // Keep source indices stable: publication is all-or-none for a declared list.
    for (int32 I=0;I<WorldEmoteActions.Num();++I)
        if (WorldEmoteActions[I].IsNone() || WorldEmoteLabels[I].IsEmpty()) return;
    Out=WorldEmoteLabels;
}
bool AOGContentPlayableCharacter::PlayWorldEmote(int32 Index,FString& Error)
{
    TArray<FText> Available; ListWorldEmotes(Available);
    if (!Available.IsValidIndex(Index) || !Appearance)
    { Error=TEXT("No compatible authored motion for this pose."); return false; }
    return Appearance->PlaySemanticAction(WorldEmoteActions[Index],TEXT("world"),false,1,NAME_None,Error);
}
