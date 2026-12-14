#pragma once

#include "CoreMinimal.h"
#include "Characters/OGCharacterAppearanceDefinition.h"
#include "Content/OGDefinitionLibrary.h"
#include "Components/ActorComponent.h"
#include "Core/OGEntityId.h"
#include "Persistence/OGWorldStore.h"
#include "OGCharacterAppearanceComponent.generated.h"

class USceneComponent;
class USkeletalMeshComponent;
class UOGGameCoreSubsystem;
class UOGSharedMotionControllerComponent;
class UOGSystemBindingComponent;
class UPrimitiveComponent;
struct FOGNativeArticulation;
struct FOGNativeCharacterDetail;
struct FOGNativeCharacterSurface;
struct FStreamableHandle;

/** Read-only native presentation adapter; can be mounted on any authored Character/Actor. */
UCLASS(ClassGroup=(OfflineGame), meta=(BlueprintSpawnableComponent))
class OFFLINEGAME_API UOGCharacterAppearanceComponent : public UActorComponent
{
    GENERATED_BODY()

public:
    UOGCharacterAppearanceComponent();

    /** Cook-reachable definitions; duplicate exact Identity/Version entries fail closed. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Appearance")
    TArray<TSoftObjectPtr<UOGCharacterAppearanceDefinition>> Definitions;

    /** None uses the owner's root. Otherwise exactly one owned scene component with this name. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Appearance")
    FName AttachmentComponentName = NAME_None;

    /** Explicit existing skeletal body components hidden only after a successful candidate is ready. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Appearance")
    TArray<FName> BodyComponentNamesToReplace;

    UPROPERTY(VisibleInstanceOnly, BlueprintReadOnly, Category="Appearance")
    FName RequestedWardrobe = NAME_None;

    UPROPERTY(VisibleInstanceOnly, BlueprintReadOnly, Category="Appearance")
    FName RenderedWardrobe = NAME_None;

    UPROPERTY(VisibleInstanceOnly, BlueprintReadOnly, Category="Appearance")
    bool bSfwPresentation = true;

    /** Exact presentation handoff outcome, not a canonical transition receipt. */
    UPROPERTY(VisibleInstanceOnly,BlueprintReadOnly,Category="Appearance|Motion")
    FString MotionContinuityStatus;

    /** Missing or incompatible optional artwork does not change item ownership. */
    UPROPERTY(VisibleInstanceOnly,BlueprintReadOnly,Category="Appearance|Equipment")
    FString NativeEquipmentStatus;

    /** Exact live Core Store owner/Identity/Version/lifecycle and saved wardrobe; never writes. */
    UFUNCTION(BlueprintCallable, Category="Appearance")
    bool BindOwnedManifestation(const FOGEntityId& Ruler, const FOGContentId& Identity,
        const FOGContentId& Version, const FOGEntityId& Manifestation, bool bSfw, FString& Error);

    /** Withdraw a staged or expired owned body without changing the saved copy. */
    void ReleaseOwnedManifestation();

    /** Same read-only ownership, active Version, lifecycle and command
     * boundary as a native body. An optional owner is pinned on first use. */
    static bool IsCurrentVisualCopy(UOGGameCoreSubsystem* Core,const FOGEntityId& Ruler,
        const FOGContentId& Identity,const FOGContentId& Version,const FOGEntityId& Manifestation,
        FOGEntityId* ContractOwner=nullptr);

    /** Local real-asset preview only. Cannot replace an owned binding or manufacture ownership. */
    UFUNCTION(BlueprintCallable, Category="Appearance|Preview")
    bool InitializePreviewDefinition(UOGCharacterAppearanceDefinition* Definition,
        FName Wardrobe, bool bSfw, FString& Error);

    /** Render only. An owned requested wardrobe must already match persisted UI selection. */
    UFUNCTION(BlueprintCallable, Category="Appearance")
    bool ApplyWardrobe(FName Wardrobe, bool bSfw, FString& Error);

    /** Re-read UI-persisted selection and update rendering; no-op when already current. */
    UFUNCTION(BlueprintCallable, Category="Appearance")
    bool RefreshCanonicalAppearance(FString& Error);

    /** Requires a complete native appearance matching live ownership/Version/lifecycle and saved wardrobe. */
    UFUNCTION(BlueprintPure, Category="Appearance")
    bool MatchesOwnedManifestation(const FOGEntityId& Ruler, const FOGEntityId& Manifestation) const;

    /** Weight in [0,1]. Only mapped exact part/morph/joint targets are written. */
    UFUNCTION(BlueprintCallable, Category="Appearance|Expression")
    bool SetSemanticExpression(FName Semantic, float Weight, FString& Error);
    bool CanPrepareExpressionPerformance(const UOGSharedMotionControllerComponent& Motion,
        const TArray<FName>& Semantics,bool bUsesGaze,FString& Error) const;
    /** Nonpersistent, owned performance layers. All supplied semantics must
     * exist on the current rendered body. A look target must be an observed
     * component/socket, never a synthetic aim point or guessed eye height. */
    bool ReplaceExpressionPerformance(UObject* Owner,FName Key,TMap<FName,float>&& Weights,
        USceneComponent* Target,FName Socket,float GazeWeight,FString& Error);
    void ReleaseExpressionPerformance(const UObject* Owner,FName Key);
    static bool CaptureNativeExpressionPose(UOGSharedMotionControllerComponent& Motion,
        USkeletalMeshComponent& Part,FOGSharedPoseFrame& Out,FString& Error);

    /** Presentation playback only; caller retains gameplay/adult-context authority. */
    UFUNCTION(BlueprintCallable, Category="Appearance|Motion")
    bool PlaySemanticAction(FName Action, FName Context, bool bAdultContextAuthorized,
        int32 ParticipantCount, FName ParticipantRole, FString& Error);

    UFUNCTION(BlueprintPure, Category="Appearance")
    bool IsOwnedManifestationBound() const { return bOwnedBound; }

    UFUNCTION(BlueprintPure, Category="Appearance")
    UOGCharacterAppearanceDefinition* GetActiveDefinition() const { return ActiveDefinition.Get(); }

    /** Read the currently published, visible body only. Never frame hidden
     * candidates, retired parts, replacement templates or streaming shells.
     * This game-thread projection does not read canonical World records. */
    bool ReadPublishedCameraBounds(FBox& Out) const;

    UFUNCTION(BlueprintPure, Category="Appearance|Motion")
    UOGSharedMotionControllerComponent* GetMotionController() const
    { return bPrivacyWithheld || bCanonicalWithheld || bReleasing ? nullptr : ActiveMotionController.Get(); }

    /** Exact published native part/socket. No equipment ownership or slot admission. */
    USkeletalMeshComponent* ResolveNativeAttachment(FName PartId,FName Socket,FString& Error) const;

protected:
    virtual void TickComponent(float DeltaTime, ELevelTick TickType,
        FActorComponentTickFunction* ThisTickFunction) override;
    virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
    virtual void OnComponentDestroyed(bool bDestroyingHierarchy) override;

private:
    friend class UOGSystemBindingComponent;
    friend class UOGCanonicalCombatActorBindingComponent;
    friend class UOGCharacterConstitutionReceiver;
    friend class FOGCharacterVersionPresentation;
    friend struct FOGNativeClimbExit;
    friend class AOGGate12CharacterPreviewStage;
    struct FVersionCandidate;
    struct FOwnedBinding
    {
        FOGEntityId Ruler;
        // A lawful commander may differ from the actual contract owner.
        // Never follow an ownership transfer just because both can command.
        FOGEntityId ContractOwner;
        FOGContentId Identity;
        FOGContentId Version;
        FOGEntityId Manifestation;
    };

    struct FBodyVisibility
    {
        TWeakObjectPtr<USceneComponent> Component;
        bool bVisible = false;
        bool bHiddenInGame = true;
        ECollisionEnabled::Type Collision=ECollisionEnabled::NoCollision;
    };

    UPROPERTY(Transient)
    TObjectPtr<UOGCharacterAppearanceDefinition> ActiveDefinition;

    TUniquePtr<FOGDefinitionConsumerLease> ActiveDefinitionLease;

    UPROPERTY(Transient)
    TArray<TObjectPtr<USkeletalMeshComponent>> ActiveParts;

    UPROPERTY(Transient)
    TObjectPtr<UOGSharedMotionControllerComponent> ActiveMotionController;

    UPROPERTY(Transient)
    FOGCharacterAppearanceWardrobe ActiveWardrobeContract;

    TWeakObjectPtr<UOGGameCoreSubsystem> BoundCore;
    TWeakObjectPtr<USceneComponent> ActiveAttachmentParent;
    FOwnedBinding OwnedBinding;
    bool bOwnedBound = false;
    bool bPreviewInitialized = false;
    bool bInstalling = false;
    bool bReleasing = false;
    uint64 PublicationSerial = 0;
    bool bPrivacyWithheld=false;
    bool bCanonicalWithheld=false;
    bool bRecomposeSystems=false;
    TWeakObjectPtr<UOGSystemBindingComponent> SuspendedSystems;
    bool bRefreshing=false;
    bool bRefreshRequested=false;
    TSharedPtr<FOGWorldStoreCommittedEvents> CanonicalEntityFeed;
    FDelegateHandle EntityFeedHandle;
    float CanonicalRefreshElapsedSeconds = 0.f;
    TArray<FBodyVisibility> ReplacedBodyVisibility;
    TMap<FName, float> SemanticWeights;
    struct FPerformance
    {
        TWeakObjectPtr<UObject> Owner;
        FName Key;
        TMap<FName,float> Weights;
        TWeakObjectPtr<USceneComponent> Target;
        FName Socket;
        float GazeWeight=0.f;
    };
    TArray<FPerformance> Performances;
    TSharedPtr<FThreadSafeBool,ESPMode::ThreadSafe> FacialLifetime;
    void InvalidateExpressionFrames(bool bClearPerformances);
    float ExpressionWeight(FName Semantic) const;
    bool CaptureExpressionPart(UOGSharedMotionControllerComponent& Motion,USkeletalMeshComponent& Part,
        FOGSharedPoseFrame& Out,FString& Error);
    bool bExpressionRefreshPending=false;
    TArray<bool> ActiveClothEnabled;
    TArray<int32> ActiveClothLevel;
    TSharedPtr<FOGNativeCharacterDetail> ActiveDetail;
    TSharedPtr<FOGNativeArticulation> ActiveArticulation;
    TSharedPtr<FOGNativeCharacterSurface> ActiveSurface;
    bool OwnsArticulatedPart(const UPrimitiveComponent* Candidate) const;
    bool UpdateNativeArticulation(float DeltaSeconds,FString& Error);
    TSharedPtr<FStreamableHandle> PendingAppearanceLoad;
    UPROPERTY(Transient)
    TObjectPtr<UOGCharacterAppearanceDefinition> PendingDefinition;
    TUniquePtr<FOGDefinitionConsumerLease> PendingDefinitionLease;
    TArray<FSoftObjectPath> PendingAssets;
    FName PendingWardrobe=NAME_None;
    bool bPendingPrivacy=true;
    void CancelAppearancePreload();
    bool PrepareCanonicalRefresh(FString& Error,bool bStream=true);
    void HandleManifestationCommitted(const TArray<FOGWorldEvent>& Events);
    void StopCanonicalObservation();
    void WithholdNativeAppearance(bool bPrivacy);
    bool CanComposeAppearance(const FOGEntityId& Entity,FString& Error) const;
    bool SuspendCanonicalAppearance(FString& Error);
    void UpdateNativeCloth();
    struct FNativeEquipment;
    TSharedPtr<FNativeEquipment> NativeEquipment;
    bool bUpdatingEquipment=false;
    bool OwnsNativeAccessory(const USceneComponent* Component) const;
    bool AppendPublishedPreviewEquipment(TArray<TWeakObjectPtr<UPrimitiveComponent>>& Out) const;
    bool AdoptPreparedAccessories(FVersionCandidate& Stage,FString& Error);
    void RefreshNativeEquipment();
    void UpdateNativeEquipmentDynamics();
    void ClearNativeEquipment();

    UOGCharacterAppearanceDefinition* FindDefinition(
        const FOGContentId& Identity, const FOGContentId& Version, FString& Error) const;
    bool ReadLiveCanonicalBody(const FOwnedBinding& Binding, UOGGameCoreSubsystem*& Core, FString& Error,
        FOwnedBinding* Current=nullptr) const;
    static bool ReadCanonicalBodyAt(UOGGameCoreSubsystem* Core,const FOwnedBinding& Binding,FString& Error,
        FOwnedBinding* Current);
    bool ReadCanonicalWardrobe(const FOwnedBinding& Binding,
        const UOGCharacterAppearanceDefinition* Definition, FName& Wardrobe,
        UOGGameCoreSubsystem*& Core, FString& Error) const;
    bool HasCompleteNativeAppearance() const;
    bool MatchesNativeAssembly(const UOGCharacterAppearanceDefinition* Definition,
        const FOGCharacterAppearanceWardrobe& Wardrobe, const UOGSharedMotionControllerComponent* Motion,
        const USceneComponent* Parent, bool bOwned, bool bHidden,const FOGNativeCharacterSurface* Surface) const;
    bool ValidateCurrentBinding(FString& Error) const;
    bool InstallAppearance(UOGCharacterAppearanceDefinition* Definition, FName Wardrobe,
        bool bSfw, const FOwnedBinding* Binding, FString& Error,FVersionCandidate* Stage=nullptr);
    void ApplyExpressionWeights();
    void HandleCanonicalRuntimeReleasing();
    void ReleaseAppearance(bool bRestoreAuthoredBody);
};
