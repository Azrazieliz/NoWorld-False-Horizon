#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "Combat/OGCombatTypes.h"
#include "Combat/OGPlayerTurnTactics.h"
#include "OGTurnContactActionComponent.generated.h"

class UOGSharedMotionControllerComponent;
class UOGGameCoreSubsystem;
class AController;
class AOGWorldPrototypeCharacter;
class USkeletalMeshComponent;
class UOGNativeTurnAgentComponent;
struct FOGGroundedTurnSelection;

/** Non-persistent selection evidence, never authority over a local character. */
struct FOGOpponentTurnSelectionBasis
{
    FOGEntityId Battle,Participant,PriorReceipt;
    int64 Sequence=-1,AbilityRevision=-1;
    FGuid PolicyGrant;
    FName Phase=NAME_None;
    int32 TeamIndex=INDEX_NONE;
};

/**
 * Real turn-mode action staging on the actual source character.
 *
 * An action has NO HP, charge, cost or turn effect until its original clip
 * reaches authored contact or completes naturally ONLY where the original
 * source explicitly declares natural-completion contact, never a guessed timer,
 * fabricated hit trace, visual-only HP meter or generic damage packet.
 *
 * World (real-time) combat continues to use UOGWorldAbilityExecutionComponent.
 * The staged action is transient; interrupted/unloaded actions never settle.
 */
UCLASS(ClassGroup=(OfflineGame), meta=(BlueprintSpawnableComponent))
class OFFLINEGAME_API UOGTurnContactActionComponent final : public UActorComponent
{
    GENERATED_BODY()
public:
    UOGTurnContactActionComponent();

    /** Sweeps the actual animated hand path against an existing canonical
     * World combat target. No generic impact timestamps or damage packets. */
    virtual void TickComponent(float DeltaSeconds,ELevelTick TickType,
        FActorComponentTickFunction* ThisTickFunction) override;

    bool StageActualTurnAction(const FOGResolvedCombatAction& Requested,
        FName ApprovedMotionSemantic, FString& OutError);

    bool StageRulerTurnCommand(UOGGameCoreSubsystem& Core, const FOGEntityId& Battle,
        const FOGResolvedCombatAction& Requested, FName Semantic, const FOGEntityId& Participant,
        const FOGEntityId& Focus, FString& Error);
    bool IsRulerCommandStagedFor(const FOGEntityId& Battle) const
    { return bStaged && bStagedRulerCommand && Battle == BattleId; }

    /** Cancel without committing gameplay effects or spending resources. */
    void CancelUncommittedTurnAction();

    UFUNCTION(BlueprintPure, Category="Combat|Turn")
    bool IsAwaitingAuthoredContact() const { return bStaged; }
    /** Real canonical focus during authored character combat motion.
     * Used only for camera composition, never targeting or damage authority. */
    FOGEntityId GetPendingBattleId() const
    { return bStaged ? BattleId : FOGEntityId(); }
    const FOGResolvedCombatAction* ReadStagedAction(const FOGEntityId& Encounter, const FOGEntityId& Source) const
    {
        return bStaged && BattleId == Encounter && StagedAction.SourceUnitId == Source ? &StagedAction : nullptr;
    }
    FOGEntityId GetPendingActionReceipt() const
    { return bStaged ? StagedAction.ActionId : FOGEntityId(); }
    FOGEntityId GetPendingPrimaryTarget() const
    { return bStaged && !StagedAction.TargetUnitIds.IsEmpty()
        ? StagedAction.TargetUnitIds[0] : FOGEntityId(); }

protected:
    virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;

private:
    friend class UOGGameCoreSubsystem;
    friend class AOGWorldPrototypeCharacter;
    friend class UOGNativeTurnAgentComponent;
    friend struct FOGGroundedTurnSelection;
    bool MatchesOpponentBasis(const UOGGameCoreSubsystem& Core,const FOGTurnBattle& Battle,
        const FOGOpponentTurnSelectionBasis& Selection,const FOGResolvedCombatAction& Requested,
        bool bReadCanonical,FString& Error) const;
    bool IsStagedNonPlayerCurrent(const UOGGameCoreSubsystem& Core,const FOGTurnBattle& Battle,
        const FOGResolvedCombatAction& Requested,bool bReadCanonical,FString& Error) const;
    bool StageLocalPlayerTurnAction(const FOGResolvedCombatAction& Requested,
        FName ApprovedMotionSemantic, FString& OutError);
    static bool CaptureLocalAutoBasis(const UOGGameCoreSubsystem& Core,const FOGTurnBattle& Battle,
        const FOGCombatUnitState& Participant,FOGTurnAutoSelectionBasis& Out,FString& Error);
    static bool MatchesAutoBasis(const UOGGameCoreSubsystem& Core,const FOGTurnBattle& Battle,
        const FOGTurnAutoSelectionBasis& Basis,const FOGResolvedCombatAction& Requested,bool bReadTeam,FString& Error);
    bool IsStagedAutoCurrent(const UOGGameCoreSubsystem& Core,const FOGTurnBattle& Battle,
        const FOGResolvedCombatAction& Action,bool bReadTeam,FString& Error) const;
    bool StageLocalPlayerAutoTurnAction(const FOGResolvedCombatAction& Requested,
        FName ApprovedMotionSemantic,const FOGTurnAutoSelectionBasis& Basis,FString& OutError,
        const FOGAdaptiveTurnDecisionWitness* Adaptive=nullptr,const FOGGroundedTurnSelection* Grounded=nullptr);
    bool StageTurnAction(const FOGResolvedCombatAction& Requested,
        FName ApprovedMotionSemantic, EOGTurnCommandProvenance Provenance, FString& OutError,
        const FOGAdaptiveTurnDecisionWitness* Adaptive=nullptr,const FOGTurnAutoSelectionBasis* AutoBasis=nullptr,
        const FOGOpponentTurnSelectionBasis* OpponentBasis=nullptr,const FOGGroundedTurnSelection* Grounded=nullptr);
    bool OwnsResolvedPhysicalSettlement(const FOGEntityId& Encounter,const FOGResolvedCombatAction& Action) const
    {
        return bStaged && bResolving && !bStagedRulerCommand && BattleId==Encounter &&
            StagedAction.ActionId==Action.ActionId && StagedAction.SourceUnitId==Action.SourceUnitId &&
            StagedAction.SkillId==Action.SkillId && ResolvedPhysicalSettlement==&Action;
    }
    const FOGResolvedCombatAction* ResolvedPhysicalSettlement=nullptr;

    UFUNCTION()
    void HandleSourceContact(FName GameplayAction, FName MotionId);
    void HandleSourceMotionFinished(
        UOGSharedMotionControllerComponent* Source, FName GameplayAction,
        FName MotionId);
    bool IsSameLiveTurn(FString& Error, bool bSourceFinished = false) const;
    void ResolveSourceMotionEvent(FName GameplayAction,
        FName MotionId, bool bSourceFinished);
    void DropStagedAction(bool bStopSourcePlayback);

    TWeakObjectPtr<UOGGameCoreSubsystem> BoundCore;
    TWeakObjectPtr<AOGWorldPrototypeCharacter> CinematicViewer;
    TWeakObjectPtr<AController> OriginalPawnController;
    TWeakObjectPtr<UOGSharedMotionControllerComponent> BoundMotion;
    FOGResolvedCombatAction StagedAction;
    FOGEntityId BattleId;
    FName SourceSemantic = NAME_None;
    FName StagedMotionId = NAME_None;
    // Original characters can have several separately animated source meshes
    // with identically named hand bones. Keep previous positions per actual
    // skeletal component, never discard a real limb because another part
    // uses the same bone name.
    TMap<TWeakObjectPtr<USkeletalMeshComponent>,TMap<FName,FVector>> PreviousPhysicalMeleeBones;
    FOGEntityId RulerCommandParticipant, RulerCommandFocus;
    bool bStaged = false;
    bool bStagedRulerCommand = false;
    EOGTurnCommandProvenance StagedProvenance = EOGTurnCommandProvenance::Unknown;
    TOptional<FOGTurnAutoSelectionBasis> StagedAutoBasis;
    TOptional<FOGOpponentTurnSelectionBasis> StagedOpponentBasis;
    TOptional<FOGAdaptiveTurnDecisionWitness> StagedAdaptive;
    FString StagedGrounded;
    FOGEntityId RejectedAdvisoryBoundary,RejectedAdvisor;
    bool bPhysicalMeleeContact = false;
    bool bNaturalCompletionAuthorized = false;
    bool bResolving = false;
};
