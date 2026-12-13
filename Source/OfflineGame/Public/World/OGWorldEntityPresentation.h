#pragma once
#include "CoreMinimal.h"
#include "Content/OGDefinitionLibrary.h"
#include "Core/OGEntityId.h"
#include "Persistence/OGWorldStore.h"
#include "Components/ActorComponent.h"
#include "OGWorldEntityPresentation.generated.h"
class UStaticMesh;
class UMaterialInterface;
class UStaticMeshComponent;
class UOGWorldSimulationLocationComponent;
class UOGGameCoreSubsystem;
struct FOGWorldEvent;
struct FStreamableHandle;
UENUM(BlueprintType)
enum class EOGWorldEntityPresentationSource : uint8 { Settlement,Facility,Ecology };
/** Source-owned native representation selected from actual canonical state. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGWorldEntityPresentationVariant
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName Key;
    /** Canonical predicate over the captured fact object only; no independent simulation clock. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly,meta=(MultiLine=true)) FString VisibleWhen=TEXT("{\"constant\":false}");
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TSoftObjectPtr<UStaticMesh> Mesh;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<TSoftObjectPtr<UMaterialInterface>> Materials;
    /** Source-local placement relative to the real canonical Location frame. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FTransform LocalTransform;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName CollisionProfile;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bAffectsNavigation=false;
};
UCLASS(BlueprintType)
class OFFLINEGAME_API UOGWorldEntityPresentationDefinition : public UOGReusableDefinition
{
    GENERATED_BODY()
public:
    UOGWorldEntityPresentationDefinition() { System=SystemId(); }
    static FName SystemId() { return TEXT("world_entity_presentation"); }
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString OriginalSourceReference;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) EOGWorldEntityPresentationSource Source=EOGWorldEntityPresentationSource::Facility;
    /** Exact civilization development, operational facility or harvest source. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGDefinitionReference CanonicalDefinition;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bAbsentWhenNoVariant=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGWorldEntityPresentationVariant> Variants;
    virtual bool ValidateDefinition_Implementation(FString& Error) const override;
    virtual void CollectRequiredDefinitions(TArray<FOGDefinitionReference>& Out) const override;
    virtual bool ValidateResolvedReferences(const FOGDefinitionResolver& Resolve,FString& Error) const override;
};
/** Projects actual settlement/facility/ecological state onto an authored native
 * mesh. It creates no people, resources, production or ownership. Existing
 * interaction providers retain their actual component identity. */
UCLASS(ClassGroup=(OfflineGame),meta=(BlueprintSpawnableComponent))
class OFFLINEGAME_API UOGWorldEntityPresentationComponent : public UActorComponent
{
    GENERATED_BODY()
public:
    UOGWorldEntityPresentationComponent();
    UPROPERTY(EditInstanceOnly,BlueprintReadOnly) FOGContentId PresentationDefinitionId;
    UPROPERTY(EditInstanceOnly,BlueprintReadOnly) FOGEntityId SubjectId;
    UPROPERTY(EditInstanceOnly,BlueprintReadOnly) FOGEntityId LocationId;
    UPROPERTY(EditInstanceOnly,BlueprintReadOnly) FOGContentId EcologySourceIdentity;
    UPROPERTY(EditInstanceOnly,BlueprintReadOnly) FName MeshComponentName;
    bool IsPresentationReady() const { return bPublished && !bDirty && !Loading.IsValid(); }
    bool OwnsEcologySource(const FOGContentId& Source,const FOGContentId& Rule,const FOGEntityId& Location) const;
protected:
    virtual void BeginPlay() override;
    virtual void TickComponent(float Delta,ELevelTick TickType,FActorComponentTickFunction* Tick) override;
    virtual void EndPlay(const EEndPlayReason::Type Reason) override;
    virtual void OnComponentDestroyed(bool bDestroyingHierarchy) override;
private:
    UPROPERTY(Transient) TObjectPtr<UOGWorldEntityPresentationDefinition> Definition;
    TWeakObjectPtr<UStaticMeshComponent> Mesh;
    TWeakObjectPtr<UOGWorldSimulationLocationComponent> Frame;
    TWeakObjectPtr<UOGGameCoreSubsystem> Core;
    TUniquePtr<FOGDefinitionConsumerLease> Consumer;
    TSharedPtr<FStreamableHandle> Loading;
    FDelegateHandle DefinitionsHandle;
    FName SelectedVariant;
    FString SourceStamp,StateStamp,TechnicalFailure;
    FTransform AcceptedFrameTransform;
    TSharedPtr<FOGWorldStoreCommittedEvents> SubjectFeed,LocationFeed;
    FDelegateHandle SubjectHandle,LocationHandle,ReleaseHandle;
    uint64 Generation=1;
    bool bDirty=true,bPublished=false,bRefreshing=false;
    void ObserveRuntime();
    void Observe(const TArray<FOGWorldEvent>& Events);
    void DefinitionsChanged(int64 Revision);
    void ReleaseWorld();
    void Release();
    void Withdraw();
    bool ReadProjection(FString& State,FName& Variant,FString& Error);
    bool ResolveNative(FString& Error);
    void Refresh();
    void CompleteLoad(uint64 ExpectedGeneration);
};
