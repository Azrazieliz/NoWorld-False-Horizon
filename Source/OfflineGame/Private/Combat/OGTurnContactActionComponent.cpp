#include "Combat/OGTurnContactActionComponent.h"

#include "Animation/OGSharedMotionControllerComponent.h"
#include "Characters/OGCharacterAppearanceComponent.h"
#include "Combat/OGCanonicalCombatActorBindingComponent.h"
#include "Combat/OGNativeBattleCommands.h"
#include "Combat/OGGroundedTurnSelection.h"
#include "Combat/OGNativeTurnAgentComponent.h"
#include "Combat/OGTurnBattle.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "Runtime/OGPresentationModeSubsystem.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "World/OGStartingRegionPresentation.h"
#include "Components/SkeletalMeshComponent.h"
#include "CollisionQueryParams.h"

namespace
{
FName ExactTurnMotion(const FOGTurnBattle& Battle,const FOGCombatUnitState& Source,
    const FOGResolvedCombatAction& Action)
{
    return FOGNativeBattleCommands::MotionForResolvedAction(
        Source,Action,Battle.ResolveNativeAbilityMotion(Source,Action.SkillId));
}

bool IsActualMeleeSemantic(FName Action)
{
    const FString Semantic=Action.ToString();
    return Semantic.StartsWith(TEXT("Combat.Melee.")) ||
           Semantic.StartsWith(TEXT("Combat.Sword."));
}
}

UOGTurnContactActionComponent::UOGTurnContactActionComponent()
{
    PrimaryComponentTick.bCanEverTick = true;
    PrimaryComponentTick.bStartWithTickEnabled = false;
    PrimaryComponentTick.TickGroup = TG_PostPhysics;
}

void UOGTurnContactActionComponent::TickComponent(
    float DeltaSeconds,ELevelTick TickType,
    FActorComponentTickFunction* ThisTickFunction)
{
    Super::TickComponent(DeltaSeconds,TickType,ThisTickFunction);
    if (bStaged && (bStagedRulerCommand || ((StagedAutoBasis.IsSet() || StagedOpponentBasis.IsSet()) &&
        !bPhysicalMeleeContact)) && !bResolving)
    {
        FString Error;
        if (!IsSameLiveTurn(Error)) DropStagedAction(true);
        return;
    }
    if(!bStaged || !bPhysicalMeleeContact || bResolving || !GetWorld() ||
       !GetOwner() || DeltaSeconds<=0.f) return;

    // An original attack without source notify is NOT contact-approved just
    // because it played. Check the same battle/owner/receipt every frame.
    FString Error;
    if(!IsSameLiveTurn(Error,false))
    {
        DropStagedAction(true);
        return;
    }
    TArray<USkeletalMeshComponent*> Parts;
    GetOwner()->GetComponents<USkeletalMeshComponent>(Parts);
    // Only original mapped hand bones, never the root/pawn center or a
    // synthetic timed hit radius. Both transforms are actual animated source
    // poses from two consecutive post-physics frames.
    static const FName HandBones[]={
        TEXT("cf_J_Hand_R"),TEXT("cf_J_Hand_L"),
        TEXT("hand_r"),TEXT("hand_l"),
        TEXT("RightHand"),TEXT("LeftHand"),
        TEXT("Hand_R"),TEXT("Hand_L")};
    // Every source mesh owns a separate pose history; matching bone names
    // on different native skinned parts are NOT evidence of the same transform.
    for(USkeletalMeshComponent* Mesh:Parts)
    {
        if(!Mesh || !Mesh->GetSkeletalMeshAsset() || !Mesh->IsVisible())
            continue;
        for(const FName Bone:HandBones)
        {
            if(Mesh->GetBoneIndex(Bone)==INDEX_NONE)
                continue;
            const FVector Current=Mesh->GetBoneLocation(Bone);
            if(Current.ContainsNaN())continue;
            TMap<FName,FVector>& MeshHistory=PreviousPhysicalMeleeBones.FindOrAdd(
                TWeakObjectPtr<USkeletalMeshComponent>(Mesh));
            const FVector* Last=MeshHistory.Find(Bone);
            const bool bHadPrevious=Last!=nullptr;
            const FVector Old=bHadPrevious ? *Last : Current;
            MeshHistory.Add(Bone,Current);
            if(!bHadPrevious)continue;
            // Guard against resting hand proximity and zero-length sweeps.
            if(FVector::DistSquared(Old,Current)<
               FMath::Square(FMath::Max(2.f,DeltaSeconds*55.f)))
                continue;
            FCollisionObjectQueryParams Objects;
            Objects.AddObjectTypesToQuery(ECC_Pawn);
            Objects.AddObjectTypesToQuery(ECC_WorldDynamic);
            FCollisionQueryParams Query(
                FName(TEXT("NoWorldOriginalMeleeSourceContact")),false,GetOwner());
            TArray<FHitResult> Hits;
            if(!GetWorld()->SweepMultiByObjectType(
                Hits,Old,Current,FQuat::Identity,Objects,
                FCollisionShape::MakeSphere(14.f),Query))continue;
            for(const FOGEntityId& Id:StagedAction.TargetUnitIds)
            {
                AActor* PhysicalTarget=
                    UOGCanonicalCombatActorBindingComponent::FindActualWorldActor(
                        GetWorld(),BattleId,Id);
                if(!PhysicalTarget || PhysicalTarget==GetOwner())continue;
                // A hit on the actual actor's collision, not its pivot,
                // establishes physical contact. The pivot can be far below
                // the struck limb or inside another collision surface.
                const FHitResult* Contact=Hits.FindByPredicate(
                    [PhysicalTarget](const FHitResult& Hit)
                    { return Hit.GetActor()==PhysicalTarget && !Hit.bStartPenetrating; });
                if(!Contact)
                    continue;
                // The authored moving hand must have an unobstructed path
                // to the measured impact point. Never accept a hit through
                // a World wall or substitute a target-center proximity check.
                FHitResult Obstruction;
                if(GetWorld()->LineTraceSingleByChannel(
                    Obstruction,Old,Contact->ImpactPoint,
                    ECC_Visibility,Query) &&
                   Obstruction.GetActor()!=PhysicalTarget)
                    continue;
                ResolveSourceMotionEvent(SourceSemantic,StagedMotionId,false);
                return; // authoritative executor settles once, or rejects.
            }
        }
    }
}

bool UOGTurnContactActionComponent::IsSameLiveTurn(
    FString& Error, bool bSourceFinished) const
{
    Error.Reset();
    UWorld* World = GetWorld();
    const UOGGameCoreSubsystem* Core = BoundCore.Get();
    const FOGTurnBattle* Battle =
        Core && Core->IsCoreReady() ? Core->GetOwnedLuminousTurnBattle() : nullptr;
    if (!World || !World->IsGameWorld() || !GetOwner() ||
        !bStaged || !Battle || !BattleId.IsValid() ||
        Battle->GetState().BattleId != BattleId ||
        Battle->GetState().Status != EOGTurnBattleStatus::Running ||
        Battle->GetState().ExecutionMode != EOGCombatExecutionMode::Turn)
    {
        Error = TEXT("The source-authored turn was interrupted or its encounter ended.");
        return false;
    }
    if (StagedProvenance==EOGTurnCommandProvenance::LocalPlayerAutoContact &&
        !IsStagedAutoCurrent(*Core,*Battle,StagedAction,false,Error)) return false;
    if (StagedProvenance==EOGTurnCommandProvenance::NonPlayer &&
        !IsStagedNonPlayerCurrent(*Core,*Battle,StagedAction,false,Error)) return false;
    if (StagedAdaptive.IsSet() && (!Core->IsPlayerTurnAutoEnabled() ||
        !StagedAdaptive->Matches(*Battle,Core->GetLastNativeBattleReceipt(),StagedAction)))
    { Error=TEXT("The uncommitted adaptive decision was disabled or invalidated before contact."); return false; }
    if (const APawn* ActualPawn = Cast<APawn>(GetOwner());
        ActualPawn && ActualPawn->GetController() != OriginalPawnController.Get())
    {
        Error = TEXT("The character was unpossessed or reassigned before contact.");
        return false;
    }
    if (bStagedRulerCommand)
    {
        const auto* Mode = World->GetGameInstance()->GetSubsystem<UOGPresentationModeSubsystem>();
        if (Core->StagedRulerCommand.Get() != this || (Mode && Mode->GetMode() != EOGPresentationMode::World))
        {
            Error = TEXT("The staged Ruler Command lost its active encounter presentation.");
            return false;
        }
    }
    else
    {
        const int32 Acting = Battle->SelectNextActingUnitIndex();
        if (!Battle->GetState().Units.IsValidIndex(Acting) ||
            Battle->GetState().Units[Acting].UnitEntityId != StagedAction.SourceUnitId)
        {
            Error = TEXT("The original turn actor changed before animation contact.");
            return false;
        }
        const auto* Body =
            GetOwner()->FindComponentByClass<UOGCanonicalCombatActorBindingComponent>();
        if (!Body || !Body->IsBoundTo(BattleId, StagedAction.SourceUnitId))
        {
            Error = TEXT("The staged action no longer belongs to its actual World character.");
            return false;
        }
    }
    UOGSharedMotionControllerComponent* Motion = BoundMotion.Get();
    if (!Motion || Motion->GetOwner() != GetOwner() ||
        (bSourceFinished
            ? !Motion->IsDispatchingNaturalCombatCompletion(StagedAction.ActionId,StagedMotionId)
            : (Motion->CurrentAction != SourceSemantic ||
               Motion->GetActiveCombatReceipt() != StagedAction.ActionId)))
    {
        Error = TEXT("The approved character motion was replaced before its authored contact.");
        return false;
    }
    return true;
}

bool UOGTurnContactActionComponent::StageRulerTurnCommand(UOGGameCoreSubsystem& Core, const FOGEntityId& Battle,
    const FOGResolvedCombatAction& Requested, FName Semantic, const FOGEntityId& Participant,
    const FOGEntityId& Focus, FString& Error)
{
    auto* Actor = GetOwner();
    if (bStaged || bResolving || !Actor || Semantic.IsNone() || !Requested.ActionId.IsValid() ||
        !Requested.SourceUnitId.IsValid() || Core.StagedRulerCommand.Get() != this)
    {
        Error = TEXT("The Ruler's source motion is unavailable for this command.");
        return false;
    }
    const auto* Appearance = Actor->FindComponentByClass<UOGCharacterAppearanceComponent>();
    auto* Motion = Appearance ? Appearance->GetMotionController() : nullptr;
    if (!Motion) Motion = Actor->FindComponentByClass<UOGSharedMotionControllerComponent>();
    if (!Motion || !Motion->CanResolveTurnContactAction(Semantic))
    {
        Error = TEXT("The original Ruler motion for this command is unavailable.");
        return false;
    }

    BattleId = Battle;
    StagedAction = Requested;
    SourceSemantic = Semantic;
    BoundCore = &Core;
    BoundMotion = Motion;
    OriginalPawnController = Cast<APawn>(Actor) ? Cast<APawn>(Actor)->GetController() : nullptr;
    RulerCommandParticipant = Participant;
    RulerCommandFocus = Focus;
    bStaged = bStagedRulerCommand = true;
    Motion->OnAuthoredContact.AddUniqueDynamic(this, &ThisClass::HandleSourceContact);
    Motion->OnNativeMotionFinished.AddUObject(this, &ThisClass::HandleSourceMotionFinished);
    if (!Motion->StartImmediateCombatAction(Semantic, BattleId, StagedAction.ActionId))
    {
        Error = TEXT("The original Ruler command motion could not start.");
        DropStagedAction(false);
        return false;
    }
    StagedMotionId = Motion->CurrentMotionId;
    bNaturalCompletionAuthorized = Motion->IsCurrentNaturalCompletionContact();
    if (StagedMotionId.IsNone() || (!bNaturalCompletionAuthorized && !Motion->IsCurrentSourceAuthoredContact()))
    {
        Error = TEXT("The original Ruler motion needs authored field contact.");
        DropStagedAction(true);
        return false;
    }
    Motion->SetExternalPacing(static_cast<float>(Core.GetPlayerTurnTactics().PlaybackRate));
    SetComponentTickEnabled(true);
    return true;
}

bool UOGTurnContactActionComponent::StageActualTurnAction(
    const FOGResolvedCombatAction& Requested,
    FName ApprovedMotionSemantic, FString& OutError)
{
    auto* Instance=GetWorld()?GetWorld()->GetGameInstance():nullptr;
    const auto* Core=Instance?Instance->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
    const auto* Battle=Core?Core->GetOwnedLuminousTurnBattle():nullptr;
    const int32 Next=Battle?Battle->SelectNextActingUnitIndex():INDEX_NONE;
    if (!Battle || !Battle->GetState().Units.IsValidIndex(Next))
    { OutError=TEXT("There is no current non-player turn."); return false; }
    const FOGOpponentTurnSelectionBasis Selection{Battle->GetState().BattleId,Requested.SourceUnitId,
        Core->GetLastNativeBattleReceipt(),Battle->GetLog().GetNextSequence(),Battle->GetNativeAbilityRevision(),
        FGuid(),NAME_None,Battle->GetState().Units[Next].TeamIndex};
    return StageTurnAction(Requested,ApprovedMotionSemantic,EOGTurnCommandProvenance::NonPlayer,
        OutError,nullptr,nullptr,&Selection);
}

bool UOGTurnContactActionComponent::MatchesOpponentBasis(const UOGGameCoreSubsystem& Core,
    const FOGTurnBattle& Battle,const FOGOpponentTurnSelectionBasis& Selection,
    const FOGResolvedCombatAction& Requested,bool bReadCanonical,FString& Error) const
{
    const auto& State=Battle.GetState();
    const int32 Next=Battle.SelectNextActingUnitIndex();
    const auto* Pawn=Cast<APawn>(GetOwner());
    if (!GetOwner() || (Pawn && Pawn->IsPlayerControlled()) || !Selection.Battle.IsValid() ||
        State.BattleId!=Selection.Battle || State.Status!=EOGTurnBattleStatus::Running ||
        State.ExecutionMode!=EOGCombatExecutionMode::Turn || !State.Units.IsValidIndex(Next) ||
        !Selection.PriorReceipt.IsValid() || Core.GetLastNativeBattleReceipt()!=Selection.PriorReceipt ||
        Battle.GetLog().GetNextSequence()!=Selection.Sequence || Battle.GetNativeAbilityRevision()!=Selection.AbilityRevision ||
        Selection.Participant!=Requested.SourceUnitId || State.Units[Next].UnitEntityId!=Selection.Participant ||
        State.Units[Next].TeamIndex!=Selection.TeamIndex || Core.GetOwnedBattleRulerId()==Selection.Participant)
    { Error=TEXT("The original opponent no longer owns this decision."); return false; }
    const auto* Agent=GetOwner()->FindComponentByClass<UOGNativeTurnAgentComponent>();
    if (Selection.PolicyGrant.IsValid())
    {
        const auto& Source=State.Units[Next];
        if (!IsValid(Agent) || !Agent->IsRegistered() || Agent->TurnPolicyGrant!=Selection.PolicyGrant ||
            Agent->Core.Get()!=&Core || Agent->BoundBattleId!=State.BattleId || Agent->BoundUnitId!=Selection.Participant ||
            !Agent->ActivePolicy || !Agent->ActivePolicyLease || !Agent->Body.IsValid() ||
            !Agent->Body->IsBoundTo(State.BattleId,Selection.Participant) ||
            !Agent->ActivePolicy->MatchesSource(Source.IdentityId,Source.SkillSet.CurrentForm))
        { Error=TEXT("The original opponent policy has changed."); return false; }
        FName Phase;
        if (bReadCanonical && (!Agent->ActivePolicyLease->ValidateAsset(FSoftObjectPath(Agent->ActivePolicy.Get()),Error) ||
            !Agent->ReadCanonicalPhase(Source,Phase,Error) || Phase!=Selection.Phase))
        { if (Error.IsEmpty()) Error=TEXT("The opponent's phase has changed."); return false; }
    }
    else if (Agent)
    { Error=TEXT("An attached policy must make its own decision."); return false; }
    if (bReadCanonical)
    {
        bool Owned=false;
        if (!Core.TryIsPlayerBattleParticipant(Selection.Participant,Owned,Error)) return false;
        if (Owned) { Error=TEXT("An opponent cannot act for your team."); return false; }
    }
    return true;
}

bool UOGTurnContactActionComponent::IsStagedNonPlayerCurrent(const UOGGameCoreSubsystem& Core,
    const FOGTurnBattle& Battle,const FOGResolvedCombatAction& Requested,bool bReadCanonical,FString& Error) const
{
    if (!bStaged || StagedProvenance!=EOGTurnCommandProvenance::NonPlayer || !StagedOpponentBasis.IsSet() ||
        Requested.ActionId!=StagedAction.ActionId || Requested.SourceUnitId!=StagedAction.SourceUnitId ||
        Requested.TargetUnitIds!=StagedAction.TargetUnitIds || Requested.SkillId!=StagedAction.SkillId ||
        Requested.ResolutionJson!=StagedAction.ResolutionJson || Requested.ActionDelay!=StagedAction.ActionDelay ||
        Requested.InterruptPriority!=StagedAction.InterruptPriority)
    { Error=TEXT("The opponent's original command has changed."); return false; }
    return MatchesOpponentBasis(Core,Battle,StagedOpponentBasis.GetValue(),Requested,bReadCanonical,Error);
}

bool UOGTurnContactActionComponent::StageLocalPlayerTurnAction(
    const FOGResolvedCombatAction& Requested,
    FName ApprovedMotionSemantic, FString& OutError)
{
    return StageTurnAction(Requested,ApprovedMotionSemantic,EOGTurnCommandProvenance::LocalPlayerContact,OutError);
}

bool UOGTurnContactActionComponent::CaptureLocalAutoBasis(const UOGGameCoreSubsystem& Core,
    const FOGTurnBattle& Battle,const FOGCombatUnitState& Participant,FOGTurnAutoSelectionBasis& Out,FString& Error)
{
    Out={};
    if (!Core.IsPlayerTurnAutoEnabled() || Core.GetOwnedLuminousTurnBattle()!=&Battle ||
        !Core.GetLastNativeBattleReceipt().IsValid())
    { Error=TEXT("There is no active player Auto decision."); return false; }
    Out.Grant=Core.PlayerTurnAutoGrant;
    Out.PolicyGeneration=Core.PlayerTurnSetupGeneration;
    Out.Battle=Battle.GetState().BattleId; Out.PriorReceipt=Core.GetLastNativeBattleReceipt();
    Out.Participant=Participant.UnitEntityId; Out.TeamIndex=Participant.TeamIndex;
    Out.Sequence=Battle.GetLog().GetNextSequence(); Out.AbilityRevision=Battle.GetNativeAbilityRevision();
    if (!Core.ReadOwnedBattleTeam(Out.TeamIndex,Out.Team,Error)) return false;
    if (!Out.Team.Contains(Out.Participant))
    { Error=TEXT("The deciding participant is not in this owned lineup."); return false; }
    return true;
}

bool UOGTurnContactActionComponent::MatchesAutoBasis(const UOGGameCoreSubsystem& Core,const FOGTurnBattle& Battle,
    const FOGTurnAutoSelectionBasis& Basis,const FOGResolvedCombatAction& Requested,bool bReadTeam,FString& Error)
{
    const auto& State=Battle.GetState();
    const int32 Acting=Battle.SelectNextActingUnitIndex();
    // Neither toggling Auto back on nor editing a policy and restoring its
    // text can revive a selection made under an earlier authorization.
    if (!Core.IsPlayerTurnAutoEnabled() || !Basis.Grant.IsValid() || Basis.Grant!=Core.PlayerTurnAutoGrant ||
        Basis.PolicyGeneration!=Core.PlayerTurnSetupGeneration || Basis.Battle!=State.BattleId ||
        !Basis.PriorReceipt.IsValid() || Basis.PriorReceipt!=Core.GetLastNativeBattleReceipt() ||
        Basis.Sequence!=Battle.GetLog().GetNextSequence() || Basis.AbilityRevision!=Battle.GetNativeAbilityRevision() ||
        Basis.Participant!=Requested.SourceUnitId || !Requested.ActionId.IsValid() || Requested.InterruptPriority!=0 ||
        !State.Units.IsValidIndex(Acting) || State.Units[Acting].UnitEntityId!=Basis.Participant ||
        State.Units[Acting].TeamIndex!=Basis.TeamIndex || !Basis.Team.Contains(Basis.Participant))
    { Error=TEXT("Auto stopped or the active decision changed before contact."); return false; }
    if (bReadTeam)
    {
        TArray<FOGEntityId> Current;
        if (!Core.ReadOwnedBattleTeam(Basis.TeamIndex,Current,Error)) return false;
        if (Current!=Basis.Team)
        { Error=TEXT("The owned lineup changed before Auto contact."); return false; }
    }
    return true;
}

bool UOGTurnContactActionComponent::IsStagedAutoCurrent(const UOGGameCoreSubsystem& Core,
    const FOGTurnBattle& Battle,const FOGResolvedCombatAction& Action,bool bReadTeam,FString& Error) const
{
    if (!bStaged || !StagedAutoBasis.IsSet() || BoundCore.Get()!=&Core ||
        StagedAction.ActionId!=Action.ActionId || StagedAction.SourceUnitId!=Action.SourceUnitId ||
        StagedAction.SkillId!=Action.SkillId || StagedAction.TargetUnitIds!=Action.TargetUnitIds ||
        StagedAction.ResolutionJson!=Action.ResolutionJson || StagedAction.ActionDelay!=Action.ActionDelay ||
        StagedAction.InterruptPriority!=Action.InterruptPriority)
    { Error=TEXT("The Auto contact is not the selected native command and recipients."); return false; }
    return MatchesAutoBasis(Core,Battle,StagedAutoBasis.GetValue(),Action,bReadTeam,Error);
}

bool UOGTurnContactActionComponent::StageLocalPlayerAutoTurnAction(
    const FOGResolvedCombatAction& Requested,FName ApprovedMotionSemantic,
    const FOGTurnAutoSelectionBasis& Basis,FString& OutError,const FOGAdaptiveTurnDecisionWitness* Adaptive,
    const FOGGroundedTurnSelection* Grounded)
{
    return StageTurnAction(Requested,ApprovedMotionSemantic,EOGTurnCommandProvenance::LocalPlayerAutoContact,OutError,
        Adaptive,&Basis,nullptr,Grounded);
}

bool UOGTurnContactActionComponent::StageTurnAction(
    const FOGResolvedCombatAction& Requested,
    FName ApprovedMotionSemantic, EOGTurnCommandProvenance Provenance, FString& OutError,
    const FOGAdaptiveTurnDecisionWitness* Adaptive,const FOGTurnAutoSelectionBasis* AutoBasis,
    const FOGOpponentTurnSelectionBasis* OpponentBasis,const FOGGroundedTurnSelection* Grounded)
{
    OutError.Reset();
    if (bStaged || bResolving)
    {
        OutError = TEXT("The original character already has an unresolved turn action.");
        return false;
    }
    UWorld* World = GetWorld();
    UGameInstance* GI = World ? World->GetGameInstance() : nullptr;
    UOGGameCoreSubsystem* Core = GI
        ? GI->GetSubsystem<UOGGameCoreSubsystem>() : nullptr;
    const FOGTurnBattle* Battle =
        Core && Core->IsCoreReady() ? Core->GetOwnedLuminousTurnBattle() : nullptr;
    if (!IsInGameThread() || !World || !World->IsGameWorld() || !GetOwner() ||
        !Battle || Battle->GetState().Status != EOGTurnBattleStatus::Running ||
        Battle->GetState().ExecutionMode != EOGCombatExecutionMode::Turn ||
        Core->bSubmittingNativeAction ||
        !Requested.SourceUnitId.IsValid() || !Requested.SkillId.IsValid() ||
        ApprovedMotionSemantic.IsNone())
    {
        OutError = TEXT("A genuine active turn, source skill and authored motion are required.");
        return false;
    }
    if (Core->IsNativeTurnInspectionPaused() || Core->IsRulerTurnCommandStaged())
    {
        OutError = TEXT("Wait for the current Turn interaction to finish.");
        return false;
    }
    if ((Provenance==EOGTurnCommandProvenance::LocalPlayerAutoContact)!=(AutoBasis!=nullptr) || (Adaptive && !AutoBasis))
    { OutError=TEXT("This contact lacks its original local selection authority."); return false; }
    if ((Provenance==EOGTurnCommandProvenance::NonPlayer)!=(OpponentBasis!=nullptr))
    { OutError=TEXT("The non-player command has no decision evidence."); return false; }
    if (Grounded && (Adaptive || (!AutoBasis && !OpponentBasis)))
    { OutError=TEXT("Only an independently authorized, unbound fallback may use an advisory preference."); return false; }
    if (OpponentBasis && !MatchesOpponentBasis(*Core,*Battle,*OpponentBasis,Requested,false,OutError)) return false;
    if (AutoBasis && !MatchesAutoBasis(*Core,*Battle,*AutoBasis,Requested,false,OutError)) return false;
    if (Adaptive && (!Core->IsPlayerTurnAutoEnabled() || !Adaptive->Matches(*Battle,Core->GetLastNativeBattleReceipt(),Requested)))
    { OutError=TEXT("The adaptive Turn decision lost its live source or receipt."); return false; }
    // Never stage a canonical battle action on an unbound or unrelated World
    // actor: the real embodied participant must own this exact battle/unit.
    const auto* Binding =
        GetOwner()->FindComponentByClass<UOGCanonicalCombatActorBindingComponent>();
    if (!Binding || !Binding->IsBoundTo(
            Battle->GetState().BattleId, Requested.SourceUnitId))
    {
        OutError = TEXT("The original World character is not bound to this battle unit.");
        return false;
    }
    const auto OriginalBattle = Battle->GetState().BattleId;
    const TWeakObjectPtr<AActor> OriginalBody(GetOwner());
    // Admit actual earned sources before this component becomes a held contact.
    // The durable refresh may publish callbacks, so reacquire its live projection.
    if (!Core->SynchronizeOwnedEarnedKits(OutError)) return false;
    Battle = Core->IsCoreReady() ? Core->GetOwnedLuminousTurnBattle() : nullptr;
    const auto* CurrentBinding = GetOwner()
        ? GetOwner()->FindComponentByClass<UOGCanonicalCombatActorBindingComponent>() : nullptr;
    if (!OriginalBody.IsValid() || GetOwner()!=OriginalBody.Get() || GetWorld()!=World ||
        bStaged || bResolving || !Battle || Battle->GetState().BattleId!=OriginalBattle ||
        Battle->GetState().Status!=EOGTurnBattleStatus::Running ||
        Battle->GetState().ExecutionMode!=EOGCombatExecutionMode::Turn ||
        Core->bSubmittingNativeAction || Core->IsNativeTurnInspectionPaused() || Core->IsRulerTurnCommandStaged() ||
        !CurrentBinding || !CurrentBinding->IsBoundTo(OriginalBattle,Requested.SourceUnitId))
    {
        OutError = TEXT("The actual Turn decision changed while its earned skills were synchronized.");
        return false;
    }
    if (AutoBasis && !MatchesAutoBasis(*Core,*Battle,*AutoBasis,Requested,true,OutError)) return false;
    if (OpponentBasis && !MatchesOpponentBasis(*Core,*Battle,*OpponentBasis,Requested,true,OutError)) return false;
    const int32 Acting = Battle->SelectNextActingUnitIndex();
    if (!Battle->GetState().Units.IsValidIndex(Acting) ||
        Battle->GetState().Units[Acting].UnitEntityId != Requested.SourceUnitId)
    {
        OutError = TEXT("This real character is not the current action-value actor.");
        return false;
    }
    const auto* Appearance =
        GetOwner()->FindComponentByClass<UOGCharacterAppearanceComponent>();
    UOGSharedMotionControllerComponent* Motion = Appearance
        ? Appearance->GetMotionController() : nullptr;
    if (!Motion)
        Motion = GetOwner()->FindComponentByClass<UOGSharedMotionControllerComponent>();
    if (!Motion || !Motion->CanResolveTurnContactAction(ApprovedMotionSemantic))
    {
        OutError = TEXT("Original combat rig playback or authentic contact/completion evidence is missing.");
        return false;
    }

    FOGResolvedCombatAction Expanded;
    if (!Battle->ValidateResolvedAction(Requested, Expanded, OutError))
        return false;
    if ((AutoBasis || OpponentBasis) && (Expanded.ActionId!=Requested.ActionId || Expanded.SourceUnitId!=Requested.SourceUnitId ||
        Expanded.SkillId!=Requested.SkillId || Expanded.TargetUnitIds!=Requested.TargetUnitIds ||
        Expanded.ResolutionJson!=Requested.ResolutionJson || Expanded.ActionDelay!=Requested.ActionDelay ||
        Expanded.InterruptPriority!=Requested.InterruptPriority ||
        (Adaptive && !Adaptive->Matches(*Battle,Core->GetLastNativeBattleReceipt(),Expanded))))
    { OutError=TEXT("The selected command or its real recipients changed."); return false; }
    const FName ExpectedMotion=ExactTurnMotion(*Battle,Battle->GetState().Units[Acting],Expanded);
    if (ExpectedMotion.IsNone() || ExpectedMotion!=ApprovedMotionSemantic)
    {
        OutError=TEXT("The staged motion does not match the actual owned skill and authored variant.");
        return false;
    }
    if (!Battle->HasNativeActionExecutor(
            Battle->GetState().Units[Acting], Expanded.SkillId, OutError))
        return false;
    // All native callers, including autonomous opponents, must stage against
    // actual embodied living recipients. A valid canonical target ID alone
    // cannot authorize an invisible attack after World streaming removed it.
    // Defeated revival recipients remain canonical and need no live actor.
    for (const FOGEntityId& Id : Expanded.TargetUnitIds)
    {
        const FOGCombatUnitState* Target =
            Battle->GetState().Units.FindByPredicate(
                [&Id](const FOGCombatUnitState& Unit)
                { return Unit.UnitEntityId == Id; });
        if (!Target)
        {
            OutError = TEXT("The authored combat target is absent from the live encounter.");
            return false;
        }
        if (Id != Expanded.SourceUnitId &&
            Target->Presence == EOGCombatPresence::Active &&
            Target->IsAlive() &&
            !UOGCanonicalCombatActorBindingComponent::FindActualWorldActor(
                World, Battle->GetState().BattleId, Id))
        {
            OutError = TEXT("The living target has no actual World body for this staged action.");
            return false;
        }
    }
    if (!Expanded.ActionId.IsValid())
        Expanded.ActionId = FOGEntityId::NewId();
    if (!Expanded.ActionId.IsValid())
    {
        OutError = TEXT("Unable to allocate the actual action receipt.");
        return false;
    }

    // Playback is not a settlement. Charge, damage, heal, turn progression,
    // resource costs and persistence change ONLY upon an actual authored
    // contact, or the original sequence's natural completed event when
    // that approved sequence has no source contact marker.
    const FOGEntityId OriginalAction=Expanded.ActionId;
    const FOGEntityId OriginalSource=Expanded.SourceUnitId;
    FString Choice;
    if (Grounded && !Grounded->Capture(*Core,*Battle,Expanded,Choice,OutError)) return false;
    StagedGrounded=MoveTemp(Choice);
    StagedAction = MoveTemp(Expanded);
    BattleId = Battle->GetState().BattleId;
    SourceSemantic = ApprovedMotionSemantic;
    BoundCore = Core;
    BoundMotion = Motion;
    OriginalPawnController = Cast<APawn>(GetOwner())
        ? Cast<APawn>(GetOwner())->GetController() : nullptr;
    StagedProvenance = Provenance;
    if (AutoBasis) StagedAutoBasis=*AutoBasis; else StagedAutoBasis.Reset();
    if (OpponentBasis) StagedOpponentBasis=*OpponentBasis; else StagedOpponentBasis.Reset();
    if (Adaptive) StagedAdaptive=*Adaptive; else StagedAdaptive.Reset();
    bStaged = true;
    Motion->OnAuthoredContact.AddUniqueDynamic(
        this, &ThisClass::HandleSourceContact);
    Motion->OnNativeMotionFinished.AddUObject(
        this, &ThisClass::HandleSourceMotionFinished);

    if (!Motion->StartImmediateCombatAction(
            SourceSemantic, BattleId, StagedAction.ActionId))
    {
        OutError = TEXT("The actual approved source animation could not start.");
        DropStagedAction(false);
        return false;
    }
    // Starting the clip can synchronously publish a replacement body, a
    // new encounter, a policy edit or a return to manual control.
    Battle=Core->GetOwnedLuminousTurnBattle();
    if (!bStaged || StagedAction.ActionId!=OriginalAction || !IsValid(Motion) || BoundMotion.Get()!=Motion || !Battle ||
        Battle->GetState().BattleId!=OriginalBattle || !Battle->GetState().Units.IsValidIndex(Acting) ||
        Battle->GetState().Units[Acting].UnitEntityId!=OriginalSource ||
        (AutoBasis && !IsStagedAutoCurrent(*Core,*Battle,StagedAction,false,OutError)) ||
        (OpponentBasis && !IsStagedNonPlayerCurrent(*Core,*Battle,StagedAction,false,OutError)))
    {
        if (OutError.IsEmpty()) OutError=TEXT("The selected Turn changed while starting its motion.");
        if (bStaged && BattleId==OriginalBattle && StagedAction.ActionId==OriginalAction)
            DropStagedAction(true);
        return false;
    }
    StagedMotionId=Motion->CurrentMotionId;
    bNaturalCompletionAuthorized=Motion->IsCurrentNaturalCompletionContact();
    if (StagedMotionId.IsNone())
    {
        OutError=TEXT("The source controller started no identifiable original motion.");
        DropStagedAction(true);
        return false;
    }
    // No source AnimationEvent was invented. Original Melee/Sword can commit
    // ONLY when its actual hand bone physically sweeps a live World target.
    bPhysicalMeleeContact=IsActualMeleeSemantic(SourceSemantic) &&
        !bNaturalCompletionAuthorized && !Motion->IsCurrentSourceAuthoredContact();
    // A hand contacting one actor cannot authorize damage to every recipient
    // of an authored multi-target action. Those actions require their own
    // authentic source contact event, not this single-limb fallback.
    if (bPhysicalMeleeContact)
    {
        const bool bSingleEmbodiedTarget=StagedAction.TargetUnitIds.Num()==1 &&
            StagedAction.TargetUnitIds[0]!=StagedAction.SourceUnitId &&
            UOGCanonicalCombatActorBindingComponent::FindActualWorldActor(
                World,BattleId,StagedAction.TargetUnitIds[0])!=nullptr;
        if (!bSingleEmbodiedTarget)
        {
            OutError=TEXT("A single-target original melee contact cannot authorize an area, self, or unembodied action.");
            DropStagedAction(true);
            return false;
        }
    }
    // Source-marker and natural-completion clips support native rate control.
    // Unmarked physical sweeps keep the original sampling rate for real contact.
    if (!bPhysicalMeleeContact)
        Motion->SetExternalPacing(static_cast<float>(Core->GetPlayerTurnTactics().PlaybackRate));
    PreviousPhysicalMeleeBones.Reset();
    // Auto must also notice a switch to manual during marked or natural
    // clips, rather than holding the player until the original clip ends.
    SetComponentTickEnabled(bPhysicalMeleeContact || StagedAutoBasis.IsSet() || StagedOpponentBasis.IsSet());

    const auto& Source = Battle->GetState().Units[Acting];
    if (Source.SkillSet.GetUltimateSkills().Contains(StagedAction.SkillId))
    {
        const auto* Player = World->GetFirstPlayerController();
        auto* Viewer = Player ? Cast<AOGWorldPrototypeCharacter>(Player->GetPawn()) : nullptr;
        if (Viewer && Player->IsLocalController())
        {
            CinematicViewer = Viewer;
            const FString Key = Source.IdentityId.ToString() + TEXT("|") + StagedAction.SkillId.ToString() +
                TEXT("|") + SourceSemantic.ToString();
            Viewer->BeginTurnUltimateCinematic(*this, Key, Core->IsPlayerTurnAutoEnabled());
        }
    }
    return true;
}

void UOGTurnContactActionComponent::HandleSourceContact(
    FName GameplayAction, FName MotionId)
{
    const auto* Motion=BoundMotion.Get();
    if (!Motion || !Motion->IsDispatchingCombatAuthoredContact(StagedAction.ActionId,MotionId))
        return;
    ResolveSourceMotionEvent(GameplayAction, MotionId, false);
}

void UOGTurnContactActionComponent::ResolveSourceMotionEvent(
    FName GameplayAction, FName MotionId, bool bSourceFinished)
{
    if (!bStaged || bResolving || GameplayAction != SourceSemantic ||
        MotionId.IsNone() || MotionId!=StagedMotionId)
        return;
    FString Error;
    if (!IsSameLiveTurn(Error, bSourceFinished))
    {
        UE_LOG(LogTemp, Warning,
            TEXT("Cancelled interrupted source action before contact: %s"),
            *Error);
        DropStagedAction(true);
        return;
    }
    UOGGameCoreSubsystem* Core = BoundCore.Get();
    if (!Core)
    {
        DropStagedAction(true);
        return;
    }
    if (bStagedRulerCommand)
    {
        TGuardValue<bool> Guard(bResolving, true);
        const FOGEntityId Scope = BattleId;
        const FOGEntityId Receipt = StagedAction.ActionId;
        auto* Motion = BoundMotion.Get();
        const bool bCommitted = Core->CommitRulerTurnCommand(RulerCommandParticipant, RulerCommandFocus,
            StagedAction.SkillId, this, &StagedAction, Error);
        if (!bCommitted)
            UE_LOG(LogTemp, Warning, TEXT("Ruler Command contact was rejected. %s"), *Error);
        DropStagedAction(!bCommitted);
        if (bCommitted && Motion && !bSourceFinished) Motion->CompleteCombatAction(Scope, Receipt);
        return;
    }
    const FOGTurnBattle* Battle = Core->GetOwnedLuminousTurnBattle();
    FOGResolvedCombatAction Expanded;
    if (!Battle || !Battle->ValidateResolvedAction(
            StagedAction, Expanded, Error))
    {
        UE_LOG(LogTemp, Warning,
            TEXT("Original turn source action rejected at contact: %s"), *Error);
        DropStagedAction(true);
        return;
    }

    const auto* Source=Battle->GetState().Units.FindByPredicate([&](const auto& Unit)
    { return Unit.UnitEntityId==Expanded.SourceUnitId; });
    if (!Source || ExactTurnMotion(*Battle,*Source,Expanded)!=SourceSemantic)
    {
        UE_LOG(LogTemp,Warning,TEXT("Source contact lost its exact owned skill motion."));
        DropStagedAction(true);
        return;
    }

    // World streaming or defeat may remove a target after the player
    // pressed the button. Do not inflict invisible damage on a vanished
    // participant just because the earlier preview was legal.
    for (const FOGEntityId& Id : Expanded.TargetUnitIds)
    {
        const FOGCombatUnitState* Target =
            Battle->GetState().Units.FindByPredicate(
                [&Id](const FOGCombatUnitState& Unit)
                { return Unit.UnitEntityId == Id; });
        const bool bNeedsWorldBody = Target &&
            Target->Presence == EOGCombatPresence::Active && Target->IsAlive() &&
            Id != Expanded.SourceUnitId;
        if (!Target || (bNeedsWorldBody &&
            !UOGCanonicalCombatActorBindingComponent::FindActualWorldActor(
                GetWorld(), BattleId, Id)))
        {
            UE_LOG(LogTemp, Warning,
                TEXT("Source contact aborted: the actual target is no longer embodied."));
            DropStagedAction(true);
            return;
        }
    }
    TGuardValue<bool> Guard(bResolving, true);
    const FOGEntityId Receipt = StagedAction.ActionId;
    const FOGEntityId Scope = BattleId;
    UOGSharedMotionControllerComponent* Motion = BoundMotion.Get();
    const auto ViewedOn = CinematicViewer;
    TGuardValue<const FOGResolvedCombatAction*> SettlementWitness(ResolvedPhysicalSettlement,&Expanded);
    const bool bCommitted = Core->ApplyOwnedTurnActionTransaction(Expanded,this,Error);
    if (!bCommitted)
    {
        // A canonical reconciliation may have discovered changes not yet
        // reflected in this contact's published battle. Do not retry the
        // same optional suggestion forever. The next selection still has
        // to earn a fresh, independently legal contact through normal policy.
        if (!StagedGrounded.IsEmpty() && (StagedAutoBasis.IsSet() || StagedOpponentBasis.IsSet()))
        {
            RejectedAdvisoryBoundary=StagedAutoBasis.IsSet()?StagedAutoBasis->PriorReceipt:StagedOpponentBasis->PriorReceipt;
            RejectedAdvisor=Expanded.SourceUnitId;
        }
        UE_LOG(LogTemp, Warning,
            TEXT("Authoritative contact had no game effect: %s"), *Error);
        DropStagedAction(true);
        return;
    }
    // The authoritative combat commit broadcasts exactly once to bound
    // physical actors, consequences, rewards and persisted WorldStore.
    // Do not generate visual-only HP damage here.
    if (auto* Viewer = ViewedOn.Get())
        Viewer->FinishTurnUltimateCinematic(Receipt);
    DropStagedAction(false);
    if (Motion)
        if (!bSourceFinished)
            Motion->CompleteCombatAction(Scope, Receipt);
}

void UOGTurnContactActionComponent::HandleSourceMotionFinished(
    UOGSharedMotionControllerComponent* Source,
    FName GameplayAction, FName MotionId)
{
    if (!bResolving && bStaged && Source == BoundMotion.Get() &&
        GameplayAction == SourceSemantic && MotionId==StagedMotionId)
    {
        if (bNaturalCompletionAuthorized)
        {
            // The source explicitly declared its natural nonlooping finish
            // to be the authoritative contact, not a fabricated hit time.
            ResolveSourceMotionEvent(GameplayAction,MotionId,true);
        }
        else
        {
            // A contact-marked source finishing WITHOUT its authored contact
            // must NOT inflict damage or indefinitely lock the next turn.
            UE_LOG(LogTemp,Warning,
                TEXT("Original combat motion ended without the declared contact; uncommitted action cancelled."));
            DropStagedAction(false);
        }
    }
}

void UOGTurnContactActionComponent::DropStagedAction(bool bStopSourcePlayback)
{
    UOGSharedMotionControllerComponent* Motion = BoundMotion.Get();
    const FOGEntityId OldScope = BattleId;
    const FOGEntityId OldReceipt = StagedAction.ActionId;
    bStaged = false;
    StagedProvenance = EOGTurnCommandProvenance::Unknown;
    StagedAutoBasis.Reset();
    StagedOpponentBasis.Reset();
    StagedAdaptive.Reset();
    StagedGrounded.Reset();
    bStagedRulerCommand = false;
    RulerCommandParticipant = RulerCommandFocus = FOGEntityId();
    bNaturalCompletionAuthorized = false;
    bPhysicalMeleeContact = false;
    PreviousPhysicalMeleeBones.Reset();
    SetComponentTickEnabled(false);
    BoundCore.Reset();
    BoundMotion.Reset();
    CinematicViewer.Reset();
    OriginalPawnController.Reset();
    BattleId = FOGEntityId();
    StagedAction = FOGResolvedCombatAction();
    SourceSemantic = NAME_None;
    StagedMotionId = NAME_None;
    if (Motion)
    {
        Motion->OnAuthoredContact.RemoveAll(this);
        Motion->OnNativeMotionFinished.RemoveAll(this);
        if (bStopSourcePlayback)
            Motion->CancelCombatAction(OldScope, OldReceipt);
    }
}

void UOGTurnContactActionComponent::CancelUncommittedTurnAction()
{
    if (bStaged)
        DropStagedAction(true);
}

void UOGTurnContactActionComponent::EndPlay(
    const EEndPlayReason::Type EndPlayReason)
{
    CancelUncommittedTurnAction();
    Super::EndPlay(EndPlayReason);
}
