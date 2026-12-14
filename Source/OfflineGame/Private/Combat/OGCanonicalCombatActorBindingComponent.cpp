#include "Combat/OGCanonicalCombatActorBindingComponent.h"
#include "Progression/OGCharacterProgressionService.h"
#include "UI/OGGate12OwnedWorldCharacterBinding.h"
#include "Animation/OGSharedMotionControllerComponent.h"
#include "Animation/OGSharedAnimationRoutes.h"
#include "Characters/OGCharacterAppearanceComponent.h"
#include "Characters/OGCharacterConstitution.h"
#include "World/OGSovereigntyService.h"
#include "Combat/OGNativeBattleCommands.h"
#include "Combat/OGNativeTurnAgentComponent.h"
#include "Characters/OGCharacterGameplayDefinition.h"
#include "Content/OGDefinitionLibrary.h"
#include "Combat/OGWorldAbilityExecutionComponent.h"
#include "Kismet/GameplayStatics.h"
#include "GameFramework/PlayerController.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

#include "Combat/OGTurnBattle.h"
#include "Interaction/OGInteractionParticipantComponent.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "Runtime/OGGate12RulerSessionSubsystem.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Actor.h"
#include "Koikatsu/OGLuminousV3PlayableCharacter.h"
#include "Characters/OGContentCharacterActors.h"

UOGCanonicalCombatActorBindingComponent::UOGCanonicalCombatActorBindingComponent()
{
    PrimaryComponentTick.bCanEverTick=true; PrimaryComponentTick.TickInterval=.25f;
}
void UOGCanonicalCombatActorBindingComponent::TickComponent(float Delta,ELevelTick Type,FActorComponentTickFunction* Function)
{
    Super::TickComponent(Delta,Type,Function);
    if (bAutoConnectCanonicalEncounters) { FString Error; RefreshCanonicalEncounter(Error); }
    else if (const auto* Core=BoundCore.Get(); Core && BoundBattleId.IsValid() && BoundUnitId.IsValid())
    {
        // An explicitly bound body may need to finish a committed Version
        // handoff after its appearance recovered. Do not opt it in to new
        // encounters or automatic discovery.
        const auto* Battle=Core->GetOwnedNativeEncounter();
        if (Battle && Battle->GetState().BattleId==BoundBattleId &&
            Battle->GetState().Units.ContainsByPredicate([&](const auto& Unit)
            {return Unit.UnitEntityId==BoundUnitId && Unit.IdentityId==BoundIdentity && Unit.SkillSet.CurrentForm!=BoundVersion;}))
        { FString Error; RefreshCanonicalEncounter(Error); }
    }
}
bool UOGCanonicalCombatActorBindingComponent::RefreshCanonicalEncounter(FString& Error)
{
    Error.Reset();
    if (!GetOwner() || !GetWorld() || !GetWorld()->GetGameInstance()) return false;
    auto* Core=GetWorld()->GetGameInstance()->GetSubsystem<UOGGameCoreSubsystem>();
    if (!Core || !Core->IsCoreReady() || !Core->GetOwnedLuminousTurnBattle() ||
        Core->GetOwnedLuminousTurnBattle()->GetState().Status!=EOGTurnBattleStatus::Running) return false;
    const auto& State=Core->GetOwnedLuminousTurnBattle()->GetState();
    if (BoundCore.Get()==Core && BoundBattleId==State.BattleId && BoundUnitId.IsValid() &&
        BoundOwningRuler==Core->GetOwnedBattleRulerId())
    {
        const auto* Current=State.Units.FindByPredicate([&](const auto& Unit){return Unit.UnitEntityId==BoundUnitId;});
        if (Current && Current->IdentityId==BoundIdentity && Current->SkillSet.CurrentForm!=BoundVersion)
        {
            const auto* Store=Core->GetWorldStore();
            const auto* Appearance=GetOwner()->FindComponentByClass<UOGCharacterAppearanceComponent>();
            if (!Store || Store->IsWriteTransactionActive() || !Appearance || !Appearance->bOwnedBound ||
                Appearance->BoundCore.Get()!=Core || Appearance->OwnedBinding.Version!=Current->SkillSet.CurrentForm ||
                !Appearance->MatchesOwnedManifestation(BoundOwningRuler,BoundUnitId))
            { Error=TEXT("The acquired form has not yet published its actual native body."); return false; }
            const bool Automatic=bAutomaticBinding;
            const auto Id=BoundUnitId; const auto Identity=BoundIdentity;
            if (!BindActualNativeUnit(Id,Identity,Error)) return false;
            bAutomaticBinding=Automatic;
            return IsCurrentPhysicalBodyFor(BoundBattleId,Id);
        }
    }
    // Existing owned-character adapters can bind without an interaction component.
    // Preserve their explicit, independently validated native binding.
    if (!bAutomaticBinding && BoundBattleId==State.BattleId && BoundUnitId.IsValid()) return true;
    const auto* Participant=GetOwner()->FindComponentByClass<UOGInteractionParticipantComponent>();
    const auto Entity=Participant?Participant->GetBoundCanonicalEntityId():FOGEntityId();
    if (BoundBattleId.IsValid() && (BoundBattleId!=State.BattleId || BoundUnitId!=Entity)) UnbindVisual();
    if (!Entity.IsValid()) return false;
    if (IsBoundTo(State.BattleId,Entity)) return true;
    const auto* Unit=State.Units.FindByPredicate([&](const auto& U){return U.UnitEntityId==Entity;});
    if (!Unit || (!Unit->CanAct() && !(Unit->IsAlive() && Unit->Presence==EOGCombatPresence::Reserve))) return false;
    FOGFoundationCharacterProjection Projection;
    if (!Participant->GetCurrentProjection(Projection,Error) || Projection.Context.EntityId!=Entity) return false;
    const bool Bound=BindActualNativeUnit(Unit->UnitEntityId,Unit->IdentityId,Error);
    if (Bound) bAutomaticBinding=true;
    return Bound;
}

bool UOGCanonicalCombatActorBindingComponent::HasNativeSkeletalBody(const AActor& Actor)
{
    if (Actor.IsA<AOGContentCharacterPreviewActor>()) return false;
    TArray<UOGCharacterAppearanceComponent*> Appearances;
    Actor.GetComponents(Appearances);
    if (!Appearances.IsEmpty())
    {
        const auto* Body=Appearances.Num()==1?Appearances[0]:nullptr;
        // Never accept a hidden template mesh, retired part or half-registered
        // replacement as the owned participant during a canonical write.
        return IsValid(Body) && Body->IsRegistered() && !Body->bInstalling && Body->bOwnedBound &&
            Body->HasCompleteNativeAppearance();
    }
    TArray<USkeletalMeshComponent*> Parts;
    Actor.GetComponents<USkeletalMeshComponent>(Parts);
    for (const USkeletalMeshComponent* Part:Parts)
        if (IsValid(Part) && Part->IsRegistered() && Part->GetOwner()==&Actor &&
            Part->GetSkeletalMeshAsset() && Part->GetSkeletalMeshAsset()->GetSkeleton())
            return true;
    return false;
}

bool UOGCanonicalCombatActorBindingComponent::BindActualNativeUnit(
    const FOGEntityId& UnitId, const FOGContentId& ApprovedIdentity,
    FString& OutError)
{
    OutError.Reset();
    UWorld* World=GetWorld();
    AActor* Owner=GetOwner();
    if (!World || !World->IsGameWorld() || !Owner ||
        !UnitId.IsValid() || !ApprovedIdentity.IsValid())
    {
        OutError=TEXT("Valid existing source character, World and unit ID required.");
        return false;
    }
    UGameInstance* GI=World->GetGameInstance();
    UOGGameCoreSubsystem* Core=GI
        ? GI->GetSubsystem<UOGGameCoreSubsystem>() : nullptr;
    const FOGTurnBattle* Battle=Core
        ? Core->GetOwnedLuminousTurnBattle() : nullptr;
    if (!Battle || Battle->GetState().Status!=EOGTurnBattleStatus::Running)
    {
        OutError=TEXT("No active authoritative GameCore encounter for this visual.");
        return false;
    }
    const FOGTurnBattleState& State=Battle->GetState();
    const FOGCombatUnitState* Unit=State.Units.FindByPredicate(
        [&UnitId](const FOGCombatUnitState& Candidate)
        { return Candidate.UnitEntityId==UnitId; });
    // Binding an existing reserve body supplies geometry only; every action
    // and field recipient still passes its own canonical presence rule.
    const bool CanEmbody=Unit && (Unit->CanAct() || (Unit->IsAlive() && Unit->Presence==EOGCombatPresence::Reserve));
    if (!CanEmbody || Unit->IdentityId!=ApprovedIdentity)
    {
        OutError=TEXT("Actor Identity cannot be bound to an unavailable or nonmatching canonical unit.");
        return false;
    }
    // Reject mock actors: the physical participant must have actual native
    // source skeletal geometry. This creates no mesh, version or placeholder.
    if (!HasNativeSkeletalBody(*Owner))
    {
        OutError=TEXT("Source character has no valid native skeletal body.");
        return false;
    }
    // One actual world body per canonical unit; never duplicate actors while
    // streaming, and never confuse the player with an unrelated NPC.
    for (TActorIterator<AActor> It(World); It; ++It)
    {
        const auto* Other=*It;
        if (!IsValid(Other) || Other==Owner || Other->IsActorBeingDestroyed()) continue;
        const auto* Reservation=Other->FindComponentByClass<UOGCanonicalCombatActorBindingComponent>();
        if (Reservation && Reservation->IsBoundTo(State.BattleId,UnitId))
        {
            OutError=TEXT("This canonical battle unit is already embodied elsewhere.");
            return false;
        }
    }
    // Existing native owned Luminous has stricter Registry/manifestation
    // checks. Do not bypass that through this actor visual binding.
    if (AOGLuminousV3PlayableCharacter* Luminous=
        Cast<AOGLuminousV3PlayableCharacter>(Owner))
    {
        // Owned Luminous cannot be rebound to a different unit merely by
        // passing a matching display Identity to this visual function.
        const UOGGate12RulerSessionSubsystem* Session=GI
            ? GI->GetSubsystem<UOGGate12RulerSessionSubsystem>() : nullptr;
        if (!Session || !Session->IsBoundToStoredRuler() ||
            !Luminous->IsBoundToOwnedLuminousCombatUnit(
                Session->BoundRulerId,UnitId,Unit->SkillSet.CurrentForm))
        {
            OutError=TEXT("Owned Luminous Registry/Manifestation binding differs from requested unit.");
            return false;
        }
    }
    if (const AOGContentPlayableCharacter* ContentCharacter = Cast<AOGContentPlayableCharacter>(Owner))
    {
        const UOGGate12RulerSessionSubsystem* Session = GI
            ? GI->GetSubsystem<UOGGate12RulerSessionSubsystem>() : nullptr;
        if (!Session || !Session->IsBoundToStoredRuler() ||
            !ContentCharacter->IsBoundToOwnedCombatUnit(Session->BoundRulerId, UnitId, Unit->SkillSet.CurrentForm))
        {
            OutError = TEXT("Content character Registry/Manifestation binding differs from requested unit.");
            return false;
        }
    }
    if (BoundBattleId!=State.BattleId || BoundUnitId!=UnitId) UnbindVisual();
    if (BoundCore.IsValid())
    { BoundCore->OnNativeCombatActionResolved.RemoveAll(this); BoundCore->OnNativeBattleStateCommitted.RemoveAll(this); BoundCore->OnCanonicalRuntimeReleasing.RemoveAll(this); }
    BoundCore=Core;
    Core->OnNativeCombatActionResolved.AddUObject(this,&ThisClass::HandleNativeAction);
    Core->OnNativeBattleStateCommitted.AddUObject(this,&ThisClass::HandleCommittedState);
    Core->OnCanonicalRuntimeReleasing.AddUObject(this,&ThisClass::UnbindVisual);
    BoundBattleId=State.BattleId; bAutomaticBinding=false;
    BoundUnitId=UnitId; BoundOwningRuler=Core->GetOwnedBattleRulerId();
    BoundIdentity=Unit->IdentityId; BoundVersion=Unit->SkillSet.CurrentForm;
    LastVisualHp=Unit->CurrentHp; bHasVisualHp=true;
    if (!Owner->FindComponentByClass<UOGWorldActionRuntimeComponent>())
    { auto* Actions=NewObject<UOGWorldActionRuntimeComponent>(Owner); Owner->AddInstanceComponent(Actions); Actions->RegisterComponent(); }
    if (!Owner->FindComponentByClass<UOGWorldAbilityExecutionComponent>())
    { auto* Execution=NewObject<UOGWorldAbilityExecutionComponent>(Owner); Owner->AddInstanceComponent(Execution); Execution->RegisterComponent(); }
    // Shared NPC bodies use their installed policy without a character-specific adapter.
    // No default attacks or decisions are synthesized when source policy is absent.
    if (UnitId!=Core->GetOwnedBattleRulerId() && !Owner->FindComponentByClass<UOGNativeTurnAgentComponent>())
    {
        FString KitError;
        const auto* Kit=UOGCharacterGameplayDefinition::Find(Unit->IdentityId,Unit->SkillSet.CurrentForm,KitError);
        auto* Library=UOGDefinitionLibrary::Get();
        const auto* Policy=Kit && Kit->TurnPolicy.Id.IsValid() && Library
            ? Cast<UOGNativeTurnPolicy>(Library->Resolve(Kit->TurnPolicy.System,Kit->TurnPolicy.Id)) : nullptr;
        if (Policy && Policy->MatchesSource(Unit->IdentityId,Unit->SkillSet.CurrentForm) && Policy->Validate(KitError))
        {
            auto* Agent=NewObject<UOGNativeTurnAgentComponent>(Owner);
            Owner->AddInstanceComponent(Agent); Agent->RegisterComponent();
        }
    }
    // Encounter opening is committed before a body can bind to its live battle ID.
    // Catch up those factual source actions only while the opening is still current.
    if (Core->IsNativeOpeningPresentationCurrent())
        for (const auto& Reaction:Battle->GetLastNativeReactions())
            if (Reaction.bExecuted && Reaction.Action.SourceUnitId==UnitId) HandleNativeAction(Reaction.Action);
    return true;
}

void UOGCanonicalCombatActorBindingComponent::UnbindVisual()
{
    if (BoundCore.IsValid())
    { BoundCore->OnNativeCombatActionResolved.RemoveAll(this); BoundCore->OnNativeBattleStateCommitted.RemoveAll(this); BoundCore->OnCanonicalRuntimeReleasing.RemoveAll(this); }
    const auto EndingBattle=BoundBattleId, EndingUnit=BoundUnitId;
    TWeakObjectPtr<UOGWorldAbilityExecutionComponent> Execution(
        GetOwner()?GetOwner()->FindComponentByClass<UOGWorldAbilityExecutionComponent>():nullptr);
    const auto EndingCast=Execution.IsValid()?Execution->GetActiveCastId():FOGEntityId();
    auto* Appearance=GetOwner()?GetOwner()->FindComponentByClass<UOGCharacterAppearanceComponent>():nullptr;
    auto* Motion=Appearance?Appearance->GetMotionController():nullptr;
    if (!Appearance && GetOwner()) Motion=GetOwner()->FindComponentByClass<UOGSharedMotionControllerComponent>();
    BoundCore.Reset();
    LastPresentedAction=FOGEntityId(); bHasVisualHp=false; bAutomaticBinding=false;
    BoundBattleId=FOGEntityId();
    BoundUnitId=FOGEntityId(); BoundOwningRuler={}; BoundIdentity={}; BoundVersion={};
    // Drop this reservation before callbacks; exact captured IDs cannot
    // release a different cast installed by the next embodiment.
    if (Motion && EndingBattle.IsValid()) Motion->CancelCombatActions(EndingBattle);
    if (Execution.IsValid()) Execution->CancelCastForBody(EndingBattle,EndingUnit,EndingCast);
}

bool UOGCanonicalCombatActorBindingComponent::IsBoundTo(
    const FOGEntityId& BattleId, const FOGEntityId& UnitId) const
{
    return BattleId.IsValid() && UnitId.IsValid() &&
        BoundBattleId==BattleId && BoundUnitId==UnitId;
}

bool UOGCanonicalCombatActorBindingComponent::IsCurrentPhysicalBodyFor(
    const FOGEntityId& BattleId,const FOGEntityId& UnitId) const
{
    const auto* Owner=GetOwner();
    if (!IsBoundTo(BattleId,UnitId) || !IsValid(Owner) || Owner->IsActorBeingDestroyed()) return false;
    // Entity-event delivery can be one frame behind a committed body change.
    // Reconcile dedicated part primitives before any new physical witness.
    // An owning transaction retains the materialized pre-action geometry.
    if (auto* Parts=Owner->FindComponentByClass<UOGCharacterConstitutionReceiver>(); Parts && Parts->HasNativeParts())
    {
        const auto* Source=BoundCore.IsValid()?BoundCore->GetWorldStore():nullptr;
        if (!Source || Parts->BoundContext.EntityId!=UnitId || !Parts->IsConstitutionActive()) return false;
        FOGCharacterConstitutionProjection Projection; FString Reason;
        if (!Source->IsWriteTransactionActive() && !Parts->ReadProjection(Projection,Reason)) return false;
    }
    const auto* OwnedBody=Cast<IOGGate12OwnedWorldCharacterBinding>(Owner);
    const auto* Appearance=Owner->FindComponentByClass<UOGCharacterAppearanceComponent>();
    if (!OwnedBody && !Appearance) return HasNativeSkeletalBody(*Owner); // Established generic native/NPC embodiment.
    const auto* Core=BoundCore.Get();
    auto* Store=Core?Core->GetWorldStore():nullptr;
    const auto* Battle=Core?Core->GetOwnedLuminousTurnBattle():nullptr;
    if (!IsInGameThread() || !Core || !Core->IsCoreReady() || !Store || !Store->IsOpen() ||
        !Battle || Battle->GetState().BattleId!=BattleId || Core->GetOwnedBattleRulerId()!=BoundOwningRuler)
        return false;
    const auto* Unit=Battle->GetState().Units.FindByPredicate([&](const auto& Row){return Row.UnitEntityId==UnitId;});
    if (!Unit || Unit->IdentityId!=BoundIdentity || Unit->SkillSet.CurrentForm!=BoundVersion) return false;
    const int64 Tick=Core->GetCanonicalWorldTick();
    bool Found=false;
    FName Kind;
    FString Json,Error;
    int64 Revision=0;
    FOGCharacterManifestationRecord Copy;
    if (Tick<0 || !Store->TryReadEntity(UnitId,Found,Kind,Json,Revision,Error) ||
        !Found || Kind!=TEXT("character_manifestation") ||
        !Store->TryReadCharacterManifestation(UnitId,Found,Copy,Error) || !Found ||
        Copy.ManifestationId!=UnitId || !Copy.OwningRulerId.IsValid() ||
        Copy.IdentityId!=BoundIdentity || Copy.ActiveVersionId!=BoundVersion || !Copy.IsLiveLifecycle() ||
        Copy.AcquisitionWorldTick<0 || Copy.AcquisitionWorldTick>Tick)
        return false;
    if (!FOGCharacterProgressionService::ValidateCurrentVersionAt(*Store,Copy,Tick,Error)) return false;
    if (Appearance)
    {
        const auto& Binding=Appearance->OwnedBinding;
        bool CanCommand=false;
        if (Appearance->BoundCore.Get()!=Core || !Appearance->bOwnedBound || Appearance->bInstalling ||
            Binding.Manifestation!=UnitId || Binding.Identity!=BoundIdentity || Binding.Version!=BoundVersion ||
            Binding.Ruler!=BoundOwningRuler || Binding.ContractOwner!=Copy.OwningRulerId ||
            !FOGSovereigntyService(*Store).CanCommandManifestation(BoundOwningRuler,UnitId,Tick,NAME_None,CanCommand,Error) ||
            !CanCommand) return false;
    }
    else if (Copy.OwningRulerId!=BoundOwningRuler) return false;
    // The transaction's canonical geometry paths cannot ask presentation to
    // read uncommitted wardrobes. The retained exact binding and canonical
    // typed proof above still fence source/target geometry inside that scope.
    if (Store->IsWriteTransactionActive()) return HasNativeSkeletalBody(*Owner);
    return OwnedBody?OwnedBody->MatchesOwnedCombatBody(BoundOwningRuler,UnitId,BoundVersion):
        Appearance->MatchesOwnedManifestation(BoundOwningRuler,UnitId);
}

AActor* UOGCanonicalCombatActorBindingComponent::FindActualWorldActor(
    UWorld* World, const FOGEntityId& BattleId, const FOGEntityId& UnitId)
{
    if (!World || !BattleId.IsValid() || !UnitId.IsValid())
        return nullptr;
    for (TActorIterator<AActor> It(World); It; ++It)
    {
        AActor* Actor=*It;
        if (!IsValid(Actor) || Actor->IsActorBeingDestroyed()) continue;
        const UOGCanonicalCombatActorBindingComponent* Binding=
            Actor->FindComponentByClass<UOGCanonicalCombatActorBindingComponent>();
        if (Binding && Binding->IsCurrentPhysicalBodyFor(BattleId,UnitId))
            return Actor;
    }
    return nullptr;
}

void UOGCanonicalCombatActorBindingComponent::EndPlay(
    const EEndPlayReason::Type Reason)
{
    UnbindVisual();
    Super::EndPlay(Reason);
}

namespace
{
bool CanPresentOnCurrentCombatBody(const AActor* Owner, const UOGGameCoreSubsystem& Core,
    const FOGCombatUnitState& Unit)
{
    if (!IsValid(Owner) || Owner->IsActorBeingDestroyed()) return false;
    const auto* OwnedBody=Cast<IOGGate12OwnedWorldCharacterBinding>(Owner);
    return !OwnedBody || OwnedBody->MatchesOwnedCombatBody(
        Core.GetOwnedBattleRulerId(), Unit.UnitEntityId, Unit.SkillSet.CurrentForm);
}

UOGSharedMotionControllerComponent* ResolveCombatPresentationMotion(AActor& Owner)
{
    if (auto* Appearance=Owner.FindComponentByClass<UOGCharacterAppearanceComponent>())
        return Appearance->GetMotionController();
    return Owner.FindComponentByClass<UOGSharedMotionControllerComponent>();
}
}

void UOGCanonicalCombatActorBindingComponent::HandleNativeAction(const FOGResolvedCombatAction& Action)
{
    if (!BoundCore.IsValid() || Action.SourceUnitId!=BoundUnitId || !Action.ActionId.IsValid() || LastPresentedAction==Action.ActionId) return;
    const auto* Battle=BoundCore->GetOwnedLuminousTurnBattle();
    if (!Battle || Battle->GetState().BattleId!=BoundBattleId) return;
    const auto* Unit=Battle->GetState().Units.FindByPredicate([&](const auto& U){return U.UnitEntityId==BoundUnitId;});
    if (!Unit || !Unit->IsAlive() || !CanPresentOnCurrentCombatBody(GetOwner(),*BoundCore.Get(),*Unit)) return;
    for (const auto& TargetId:Action.TargetUnitIds)
        if (auto* Target=FindActualWorldActor(GetWorld(),BoundBattleId,TargetId); Target && Target!=GetOwner())
        {
            const FVector Direction=Target->GetActorLocation()-GetOwner()->GetActorLocation();
            if (!Direction.IsNearlyZero()) GetOwner()->SetActorRotation(FRotator(0,Direction.Rotation().Yaw,0));
            break;
        }
    const bool bImmediateWorldAction=Battle->GetState().ExecutionMode==EOGCombatExecutionMode::World &&
        Action.InterruptPriority==0;
    const auto* WorldSpec=bImmediateWorldAction && Battle->GetUnitWorldCast(BoundUnitId)==Action.ActionId
        ? Battle->FindWorldAbility(*Unit,Action.SkillId) : nullptr;
    const FName AuthoredWorldMotion=WorldSpec ? WorldSpec->MotionSemantic : NAME_None;

    if (auto* Routes=GetOwner()->FindComponentByClass<UOGSharedAnimationReceiver>())
    {
        const auto* Definition=Cast<UOGSharedAnimationRoutes>(Routes->BoundDefinition.Get());
        const auto* Route=Definition ? Definition->FindRoute(TEXT("combat"),FName(*Action.SkillId.ToString())) : nullptr;
        // A live World cast samples physical contact from its staged motion.
        // Keep overlays and matching routes, but do not let a skill route replace that body motion.
        if (AuthoredWorldMotion.IsNone() ||
            (Route && (Route->Kind==EOGSharedAnimationKind::Expression || Route->Action==AuthoredWorldMotion)))
        {
            bool Handled=false; FString Error;
            if (!Routes->PresentAcceptedCombat(Action,*Battle,Handled,Error))
            {
                UE_LOG(LogTemp,Warning,TEXT("%s"),*Error);
                if (AuthoredWorldMotion.IsNone()) return;
            }
            if (Handled) { LastPresentedAction=Action.ActionId; return; }
        }
    }
    const FName Semantic=AuthoredWorldMotion.IsNone()
        ? FOGNativeBattleCommands::MotionForResolvedAction(
            *Unit,Action,Battle->ResolveNativeAbilityMotion(*Unit,Action.SkillId))
        : AuthoredWorldMotion;
    auto* Motion=ResolveCombatPresentationMotion(*GetOwner());
    if (Motion && !Semantic.IsNone())
    {
        const bool Presented=bImmediateWorldAction?
            Motion->StartImmediateCombatAction(Semantic,BoundBattleId,Action.ActionId):
            Motion->EnqueueCombatAction(Semantic,BoundBattleId,Action.ActionId);
        if (Presented) LastPresentedAction=Action.ActionId;
    }
}

void UOGCanonicalCombatActorBindingComponent::HandleCommittedState(const FOGTurnBattleState& State,const FOGEntityId& Receipt)
{
    if (State.BattleId!=BoundBattleId || !BoundCore.IsValid()) return;
    const auto* Unit=State.Units.FindByPredicate([&](const auto& U){return U.UnitEntityId==BoundUnitId;});
    if (!Unit || !CanPresentOnCurrentCombatBody(GetOwner(),*BoundCore.Get(),*Unit)) return;
    const auto Before=LastVisualHp; const bool Changed=bHasVisualHp && Before!=Unit->CurrentHp;
    LastVisualHp=Unit->CurrentHp; bHasVisualHp=true;
    if (!Changed) return; // All canonical commits, including turn reactions and owner-action effects.
    if (auto* Player=UGameplayStatics::GetPlayerController(this,0))
        if (auto* Hud=Cast<AOGWorldPresentationHud>(Player->GetHUD())) Hud->RegisterCanonicalCombatImpact(GetOwner(),Before,Unit->CurrentHp);
    auto* Motion=ResolveCombatPresentationMotion(*GetOwner());
    if (!Motion) return;
    if (!Unit->IsAlive()) Motion->PlayAction(TEXT("Combat.Reaction.Death"),TEXT("Combat"),false,1);
    else Motion->EnqueueCombatCue(FOGLargeNumber::Compare(Unit->CurrentHp,Before)<0?
        FName(TEXT("Combat.Reaction.Hit")):FName(TEXT("Combat.Reaction.Heal")),State.BattleId,Receipt,BoundUnitId);
}
