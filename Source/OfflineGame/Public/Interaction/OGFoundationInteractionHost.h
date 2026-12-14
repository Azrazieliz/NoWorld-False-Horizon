#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "Animation/OGDiagnosticAnimationPresentation.h"
#include "UObject/StrongObjectPtr.h"
#include "Interaction/OGSystemicInteractionRuntime.h"
#include "Interaction/OGInteractionDefinition.h"
#include "Runtime/OGPresentationModeSubsystem.h"
#include "Runtime/OGPlayerActivityStatus.h"
#include "OGFoundationInteractionHost.generated.h"

class UOGGameCoreSubsystem;
class FOGDefinitionConsumerLease;
struct FOGTurnBattleState;
class UOGDiagnosticCombatComponent;
class UOGDiagnosticAnimationPresentation;
class UOGSharedMotionSceneComponent;
class USkeletalMeshComponent;
class UOGSharedMotionControllerComponent;
class UOGSharedPoseAdaptationReceiver;
class UOGCharacterAppearanceComponent;

struct OFFLINEGAME_API FOGFoundationInteractionRow
{
    FName Id;
    FString Label;
    bool bEnabled = true;
};

struct OFFLINEGAME_API FOGInteractionPlayerView
{
    FString ActiveLabel;
    TArray<FString> Queue, Participants;
    bool bActive=false,bHasProgress=false;
    double Progress=0;
};

DECLARE_MULTICAST_DELEGATE_OneParam(FOGInteractionCharacterPresentation, const FOGInteractionParticipantState&);
DECLARE_MULTICAST_DELEGATE_TwoParams(FOGInteractionConstraintPresentation, const FOGInteractionConstraint&, const TArray<FOGInteractionParticipantState>&);
DECLARE_MULTICAST_DELEGATE_ThreeParams(FOGInteractionReactionPresentation, const FOGEntityId&, UObject*, UObject*);

/** Disposable neutral controls hosting the canonical, content-neutral graph.
 * Entry bindings and selected participants have no fixed arity limit. */
UCLASS(ClassGroup=(OfflineGame), meta=(BlueprintSpawnableComponent))
class OFFLINEGAME_API UOGFoundationInteractionHost : public UActorComponent,
    public IOGSystemicInteractionPresentation
{
    GENERATED_BODY()
public:
    UOGFoundationInteractionHost();
    virtual ~UOGFoundationInteractionHost() override;
    bool Initialize();
    /** Native catalog of admitted original interaction definitions. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Interaction|Content")
    TSoftObjectPtr<UOGInteractionCatalog> Catalog;
    bool IsActive() const;
    FString GetStatus() const;
    FOGPlayerActivityStatus GetPlayerStatus() const;
    TArray<FOGFoundationInteractionRow> GetRows() const;
    bool ActivateRow(FName Id,const FString& ReviewedWitness=FString());
    FString ReadControlWitness() const;
    FOGInteractionPlayerView ReadPlayerView() const;
    bool BeginContext(FName Context, const TArray<FOGInteractionParticipant>& Participants = {},
        const FOGEntityId& ContextEventId = FOGEntityId());
    /** Admit the individual's actual pending action through the existing native graph. */
    UFUNCTION(BlueprintCallable,Category="Interaction")
    bool BeginIndividualAction(const FOGEntityId& Individual,FString& Error);
    bool EnterAuthored(const FOGInteractionEntry&, const FOGInteractionActionGraph&);
    void SetSelectedParticipants(const TArray<FOGInteractionParticipant>& Participants);
    void Cancel(FName Reason = FName(TEXT("player_exit")));
    UFUNCTION(BlueprintCallable,Category="Interaction|Recovery")
    bool ListRecoverableSessions(TArray<FOGEntityId>& Sessions,FString& Error);
    UFUNCTION(BlueprintCallable,Category="Interaction|Recovery")
    bool ResumeSession(const FOGEntityId& Session,FString& Error);
    UFUNCTION(BlueprintCallable,Category="Interaction|Recovery")
    bool AbandonSession(const FOGEntityId& Session,FString& Error);
    UFUNCTION(BlueprintCallable,Category="Interaction|Recovery")
    bool SuspendForRecovery(FName Reason,FString& Error);

    // Ordinary character consumers receive the complete projection, never a
    // synthetic body/state replacement. Rig-specific IK/expression code extends
    // these native callbacks without gaining authority over factual state.
    FOGInteractionCharacterPresentation OnCharacterPresentation;
    FOGInteractionConstraintPresentation OnConstraintPresentation;
    FOGInteractionReactionPresentation OnReactionPresentation;

    virtual void ApplyCharacter(const FOGInteractionParticipantState&) override;
    virtual bool PrepareActionPresentation(const FOGInteractionActionNode&,
        const TArray<FOGInteractionParticipantState>&,bool,FString&) override;
    virtual bool AdvanceActionPresentation(const FOGInteractionActionNode&,
        const TArray<FOGInteractionParticipantState>&,double,bool,FString&) override;
    virtual void SetSignificance(const FOGEntityId&, bool, bool) override;
    virtual void ApplyConstraint(const FOGInteractionConstraint&, const TArray<FOGInteractionParticipantState>&) override;
    virtual bool SupportsNativePerformance() const override { return true; }
    virtual bool SelectNativeSources(const FOGInteractionActionNode&,
        const TArray<FOGInteractionParticipantState>&,TArray<FOGSharedMotionSelection>&,FString&) const override;
    virtual void ApplyAnimation(const FOGEntityId&, UObject*) override;
    virtual bool PlaySharedAction(const FOGEntityId&, FName, FName) override;
    virtual bool PlaySharedScene(const FOGInteractionActionNode&,
        const TArray<FOGInteractionParticipantState>&) override;
    virtual void StopSharedScene() override;
    virtual void EndAction() override;
    virtual void ApplyReaction(const FOGEntityId&, UObject*, UObject*) override;
    virtual void SetPrivacy(bool) override;
    virtual void RestoreGameplay() override;
protected:
    virtual void TickComponent(float, ELevelTick, FActorComponentTickFunction*) override;
    virtual void EndPlay(const EEndPlayReason::Type) override;
private:
    void SetStatus(EOGPlayerActivityStatus State, const FString& Diagnostic);
    void HandleCanonicalRuntimeReleasing();
    void HandleApplicationDeactivated();
    void HandleBattleCommitted(const FOGTurnBattleState& State,const FOGEntityId& Receipt);
    bool EnsureRuntime();
    void BuildDiagnosticSelection(bool bAll);
    void RefreshProductionSelection();
    FOGEntityId GetAcceptedContextEvent(bool bCompletedBattle) const;
    UOGSharedMotionControllerComponent* FindMotionController(AActor*) const;
    void OwnMotion(UOGSharedMotionControllerComponent*);
    void MarkOwnedPlayback(UOGSharedMotionControllerComponent*);
    void HandleOwnedMotionFinished(UOGSharedMotionControllerComponent*,FName,FName);
    void ClearActionExpressions();
    bool UpdateNativePerformance(const FOGInteractionActionNode& Node,
        const TArray<FOGInteractionParticipantState>& Participants,double Time,bool Preflight,FString& Error);
    void ReleaseNativePerformance(UOGSharedMotionControllerComponent* Only=nullptr);
    void UpdateAnimationPacing();
    AActor* FindBoundActor(const FOGEntityId&) const;
    struct FMeshRestore
    {
        TWeakObjectPtr<USkeletalMeshComponent> Mesh;
        TWeakObjectPtr<UOGDiagnosticAnimationPresentation> Animation;
        uint8 TickPolicy = 0;
        bool bUpdateRateOptimization = false;
        bool bHadClip = false;
        bool bOwnsClip = false;
        TWeakObjectPtr<UAnimSequence> OwnedSequence;
        FOGDiagnosticAnimationClip PreviousClip;
        TStrongObjectPtr<UAnimSequence> PreviousSequence;
    };
    TWeakObjectPtr<UOGGameCoreSubsystem> Core;
    TWeakObjectPtr<UOGDiagnosticCombatComponent> Combat;
    TWeakObjectPtr<UOGPresentationModeSubsystem> PresentationMode;
    EOGPresentationMode SavedPresentationMode = EOGPresentationMode::World;
    bool bOwnsPresentationMode = false;
    TWeakObjectPtr<class AOGWorldPresentationHud> InteractionHud;
    FName SavedHudSurface;
    IOGWorldStore* BoundStore = nullptr;
    FOGEntityId BoundRulerId;
    TUniquePtr<FOGSystemicInteractionRuntime> Runtime;
    FDelegateHandle ReleaseHandle;
    FDelegateHandle DeactivateHandle;
    FDelegateHandle BackgroundHandle;
    TArray<FOGInteractionParticipant> SelectedParticipants;
    TArray<FOGInteractionParticipant> AvailableParticipants;
    TArray<TWeakObjectPtr<UOGInteractionDefinition>> AvailableDefinitions;
    TWeakObjectPtr<UOGInteractionDefinition> SelectedDefinition;
    FOGContentId SelectedGraphId;
    FOGEntityId PendingResumeSession;
    FName PendingSuspensionReason;
    bool bRecoveryOpen=false;
    int32 RecoveryPage=0;
    TArray<FOGInteractionRecoveryView> RecoveryViews;
    FOGInteractionRecoveryView PendingAbandonReview;
    void ClearRecoverySelection();
    bool RefreshRecoveryPage(int32 Page,FString& Error);
    FString RecoveryLabel(const FOGInteractionRecoveryView& View,int32 Index) const;
    TUniquePtr<FOGDefinitionConsumerLease> ActiveDefinitionConsumer;
    TMap<FOGEntityId, TWeakObjectPtr<AActor>> BoundActors;
    TMap<FOGEntityId, FMeshRestore> MeshRestores;
    UPROPERTY(Transient)
    TObjectPtr<UOGSharedMotionSceneComponent> ActiveSharedScene = nullptr;
    struct FMotionRestore
    {
        TWeakObjectPtr<UOGSharedMotionControllerComponent> Motion;
        bool bRootMotion = false;
        float Pacing = 1.f;
        uint64 Generation=0;
        FName Action,Source;
        bool bOwnsPlayback=false;
        bool bFinished=false;
    };
    TArray<FMotionRestore> OwnedMotions;
    struct FExpressionRestore { TWeakObjectPtr<UOGSharedMotionControllerComponent> Motion; FName Layer; };
    TArray<FExpressionRestore> ActionExpressionLayers;
    struct FReachRestore
    {
        TWeakObjectPtr<UOGSharedMotionControllerComponent> Motion;
        TWeakObjectPtr<UOGSharedPoseAdaptationReceiver> Receiver;
        FName Key;
        uint64 Generation=0;
    };
    struct FFaceRestore
    {
        TWeakObjectPtr<UOGSharedMotionControllerComponent> Motion;
        TWeakObjectPtr<UOGCharacterAppearanceComponent> Body;
        FName Key;
    };
    TArray<FReachRestore> PerformedReaches;
    TArray<FFaceRestore> PerformedFaces;
    bool bAcceptStagedTargets=false;
    FOGInteractionActionGraph ActiveGraph;
    FString Status = TEXT("Choose participants and an entry context.");
    EOGPlayerActivityStatus PlayerStatus = EOGPlayerActivityStatus::Selecting;
    int64 LastTick = -1;
    double CameraAngle = 0;
    int32 SelectionIndex = 0;
    bool bPrivacy = false;
    bool bLastProfilePrivacy = false;
};
