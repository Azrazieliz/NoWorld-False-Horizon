#pragma once
#include "CoreMinimal.h"
#include "Content/OGDefinitionLibrary.h"
#include "Core/OGEntityId.h"
#include "Persistence/OGWorldStore.h"
#include "Components/ActorComponent.h"
#include "Components/StaticMeshComponent.h"
#include "OGSystemBindingComponent.generated.h"

class UOGGameCoreSubsystem;
class UOGAdaptiveScoreComponent;
class UOGAdaptiveScoreDefinition;
class UStaticMesh;
class UMaterialInterface;
struct FOGNativeMovementHullChange;
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGDefinitionBindingContext
{
    GENERATED_BODY()
    UPROPERTY(BlueprintReadOnly) FOGEntityId EntityId;
    UPROPERTY(BlueprintReadOnly) FName EntityKind;
    UPROPERTY(BlueprintReadOnly) int64 EntityRevision=0;
    UPROPERTY(BlueprintReadOnly) FOGContentId ProfileId;
    UPROPERTY(BlueprintReadOnly) int64 DefinitionLibraryRevision=-1;
};
/** One receiver implementation per subsystem; definitions can be shared by any number of real entities. */
UCLASS(Abstract,Blueprintable,ClassGroup=(OfflineGame))
class OFFLINEGAME_API UOGDefinitionReceiverComponent : public UActorComponent
{
    GENERATED_BODY()
public:
    UOGDefinitionReceiverComponent();
    UPROPERTY(EditDefaultsOnly,BlueprintReadOnly) FName AcceptedSystem;
    UPROPERTY(EditDefaultsOnly,BlueprintReadOnly) TArray<FName> ExclusiveChannels;
    UPROPERTY(Transient,BlueprintReadOnly) TObjectPtr<UDataAsset> BoundDefinition;
    UPROPERTY(Transient,BlueprintReadOnly) FOGDefinitionBindingContext BoundContext;
    UFUNCTION(BlueprintNativeEvent,Category="Definitions")
    bool PrepareDefinition(UDataAsset* Definition,const FOGDefinitionBindingContext& Context,FString& Error);
    virtual bool PrepareDefinition_Implementation(UDataAsset*,const FOGDefinitionBindingContext&,FString& Error);
    /** Physical streaming/possession may become ready without a canonical or definition event. */
    virtual bool IsWaitingForNativePrerequisites() const { return false; }
    /** Called only after every receiver has prepared. No failure or canonical writes in this phase. */
    UFUNCTION(BlueprintNativeEvent,Category="Definitions") void ActivateDefinition();
    virtual void ActivateDefinition_Implementation() {}
    UFUNCTION(BlueprintNativeEvent,Category="Definitions") void ReleaseDefinition();
    virtual void ReleaseDefinition_Implementation() {}
    /** Borrowed only while the binding owns the verified closure. Not serialized. */
    const FOGDefinitionConsumerLease* NativeAssetAuthority=nullptr;
};
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGSystemBindingEntry
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName Slot;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGDefinitionReference Definition;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TSubclassOf<UOGDefinitionReceiverComponent> ReceiverClass;
};
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGSystemBindingVariants
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName Slot;
    /** Authored alternatives share the slot's native receiver and channels. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGDefinitionReference> Alternatives;
};
/** Reusable composition: new objects choose a profile; they do not get a new subsystem implementation. */
UCLASS(BlueprintType)
class OFFLINEGAME_API UOGSystemBindingDefinition : public UOGReusableDefinition
{
    GENERATED_BODY()
public:
    UOGSystemBindingDefinition();
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGSystemBindingEntry> Bindings;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGSystemBindingVariants> Variants;
    virtual bool ValidateDefinition_Implementation(FString& Error) const override;
    virtual void CollectRequiredDefinitions(TArray<FOGDefinitionReference>& Out) const override;
    virtual bool ValidateResolvedReferences(const FOGDefinitionResolver& Resolve,FString& Error) const override;
};

UCLASS(ClassGroup=(OfflineGame),meta=(BlueprintSpawnableComponent))
class OFFLINEGAME_API UOGSystemBindingComponent : public UActorComponent
{
    GENERATED_BODY()
public:
    UOGSystemBindingComponent();
    /** Optional placed-actor identity. Bind only after the real canonical entity exists. */
    UPROPERTY(EditInstanceOnly,BlueprintReadOnly) FOGEntityId CanonicalEntityId;
    UPROPERTY(VisibleInstanceOnly,BlueprintReadOnly) FString Status;
    UFUNCTION(BlueprintCallable,Category="Definitions")
    bool BindCanonicalEntity(const FOGEntityId& EntityId,FString& Error);
    UFUNCTION(BlueprintCallable,Category="Definitions") bool RefreshBinding(FString& Error);
    UFUNCTION(BlueprintCallable,Category="Definitions") void ReleaseBinding();
    /** Resolve canonical explicit composition first, then an exact registered Version's authored default. */
    static bool ResolveCanonicalProfile(IOGWorldStore& Store,const FOGEntityId& Entity,
        const FString& State,FOGContentId& Out,FString& Error,bool* bOutSourceAvailable=nullptr);
    /** Materialize only the canonical choices permitted by the same installed
     * profile. Native bodies and strategic capabilities consume this result. */
    static bool ResolveCanonicalBindings(IOGWorldStore& Store,const FOGEntityId& Entity,
        const FString& State,TArray<FOGSystemBindingEntry>& Out,FString& Error);
    void RequestCanonicalRefresh() { QueueRefresh(); }
protected:
    virtual void BeginPlay() override;
    virtual void TickComponent(float, ELevelTick, FActorComponentTickFunction*) override;
    virtual void EndPlay(const EEndPlayReason::Type Reason) override;
    virtual void OnComponentDestroyed(bool bDestroyingHierarchy) override;
private:
    friend class UOGCharacterAppearanceComponent;
    friend class FOGCharacterVersionPresentation;
    friend class UOGCharacterConstitutionReceiver;
    /** Read-only. A provisional action cannot install a candidate receiver or
     * silently change the system selection underneath the active body. */
    bool OwnsDevelopmentReceiver(const UOGDefinitionReceiverComponent& Receiver,
        IOGWorldStore& Store,const FString& State,FString& Error) const;
    // Read-only preflight of a not-yet-active Version. Never binds or grants
    // gameplay authority; the actual canonical profile is resolved again under lock.
    static bool ResolveProfileBindings(const FOGContentId& ProfileId,const FString& State,
        TArray<FOGSystemBindingEntry>& Out,FString& Error);
    // Called only when the old canonical body is no longer authorized. Keep
    // the same entity and its World body claim policy for exact reacquisition.
    bool SuspendForOwnedAppearance(const FOGEntityId& Entity,FString& Error);
    UPROPERTY(Transient) TArray<TObjectPtr<UOGDefinitionReceiverComponent>> ActiveReceivers;
    TUniquePtr<FOGDefinitionConsumerLease> ActiveDefinitionLease;
    TWeakObjectPtr<UOGGameCoreSubsystem> BoundCore;
    friend struct FOGSystemBindingEventTestAccess;
    FDelegateHandle LibraryHandle,EntityFeedHandle;
    TSharedPtr<FOGWorldStoreCommittedEvents> CanonicalEntityFeed;
    FOGEntityId ObservedEntity;
    FName BoundEntityKind;
    bool bAutoRefreshEnabled=false;
    bool bRefreshRequested=false;
    uint64 BindingGeneration=0;
    FOGContentId BoundProfile;
    FString BoundSelectionKey;
    int64 BoundLibraryRevision=-1;
    bool bBinding=false;
    bool bAwaitingCanonicalRuntime=false;
    bool bHoldingWorldBody=false;
    bool bWorldBodyHidden=false, bWorldBodyCollision=false;
    TSharedPtr<FOGNativeMovementHullChange> ActiveHull;
    /** A reviewed transition may carry a prepared geometry witness through
     * the synchronous post-commit rebind. Nothing here grants canonical state. */
    TSharedPtr<FOGNativeMovementHullChange> ReviewedHull;
    void ReleaseMovementHull();
    void QueueRefresh();
    void ObserveCanonicalEntity(UOGGameCoreSubsystem& Core,const FOGEntityId& Entity);
    void StopCanonicalObservation();
    void HandleEntityCommitted(const TArray<FOGWorldEvent>& Events);
    void ReleaseActiveReceivers();
    void RetainWorldBodyFlags();
    void RestoreWorldBodyFlags();
    void HandleCanonicalRuntimeReleasing();
    void HandleLibraryChanged(int64 Revision);
};

UCLASS(BlueprintType)
class OFFLINEGAME_API UOGStaticMeshSystemDefinition : public UOGReusableDefinition
{
    GENERATED_BODY()
public:
    UOGStaticMeshSystemDefinition();
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TSoftObjectPtr<UStaticMesh> Mesh;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<TSoftObjectPtr<UMaterialInterface>> Materials;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FTransform RelativeTransform;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName CollisionProfile;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TEnumAsByte<ECollisionEnabled::Type> CollisionEnabled=ECollisionEnabled::NoCollision;
    /** Explicit replacement parts only; unrelated actor components remain untouched. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FName> ReplaceComponentNames;
    virtual bool ValidateDefinition_Implementation(FString& Error) const override;
};
UCLASS(ClassGroup=(OfflineGame))
class OFFLINEGAME_API UOGStaticMeshDefinitionReceiver : public UOGDefinitionReceiverComponent
{
    GENERATED_BODY()
public:
    UOGStaticMeshDefinitionReceiver();
    virtual bool PrepareDefinition_Implementation(UDataAsset*,const FOGDefinitionBindingContext&,FString&) override;
    virtual void ActivateDefinition_Implementation() override;
    virtual void ReleaseDefinition_Implementation() override;
private:
    struct FSavedPart { TWeakObjectPtr<UPrimitiveComponent> Part; bool Visible=false,Hidden=false; ECollisionEnabled::Type Collision=ECollisionEnabled::NoCollision; };
    UPROPERTY(Transient) TObjectPtr<UStaticMeshComponent> InstalledMesh;
    UPROPERTY(Transient) TObjectPtr<UOGStaticMeshSystemDefinition> Prepared;
    TArray<FSavedPart> Previous;
    bool bActive=false;
};

/** Native score director receiver: one shared score, no duplicate audio assets. */
UCLASS(ClassGroup=(OfflineGame))
class OFFLINEGAME_API UOGScoreDefinitionReceiver : public UOGDefinitionReceiverComponent
{
    GENERATED_BODY()
public:
    UOGScoreDefinitionReceiver();
    virtual bool PrepareDefinition_Implementation(UDataAsset*,const FOGDefinitionBindingContext&,FString&) override;
    virtual void ActivateDefinition_Implementation() override;
    virtual void ReleaseDefinition_Implementation() override;
private:
    UPROPERTY(Transient) TObjectPtr<UOGAdaptiveScoreComponent> InstalledScore;
};
