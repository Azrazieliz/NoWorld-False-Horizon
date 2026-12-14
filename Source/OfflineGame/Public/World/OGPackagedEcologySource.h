#pragma once

#include "GameFramework/Actor.h"
#include "Content/OGContentId.h"
#include "World/OGEcologySourceProvider.h"
#include "Persistence/OGWorldStore.h"
#include "OGPackagedEcologySource.generated.h"

class UStaticMeshComponent;
class UOGEcologyHarvestDefinition;
class UOGGameCoreSubsystem;
class UOGWorldConstructionComponent;
struct FOGEcologyActivity;

/** Reusable native source actor for an independently authored World package.
 * An authored package actor or a source-native constructed constituent may
 * supply the exact identity, mesh, Location and rule. Presence projects the
 * same canonical ecological authority in both paths. */
UCLASS(BlueprintType)
class OFFLINEGAME_API AOGPackagedEcologySource : public AActor, public IOGEcologySourceProvider
{
    GENERATED_BODY()
public:
    AOGPackagedEcologySource();
    UPROPERTY(VisibleAnywhere,BlueprintReadOnly,Category="NoWorld|Ecology") TObjectPtr<UStaticMeshComponent> SourceMesh;
    /** Globally stable ecology:<package-qualified-source-key>. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly,Category="NoWorld|Ecology") FOGContentId SourceIdentity;
    UPROPERTY(EditAnywhere,BlueprintReadOnly,Category="NoWorld|Ecology") FOGContentId HarvestDefinitionId;

    const UOGWorldConstructionComponent* GetConstructionAuthority() const;
    const FOGEntityId& GetConstructedLocation() const { return ConstructedLocation; }
    bool HasAdmittedBinding(const FOGEntityId& Location) const;
    virtual bool ResolveEcologyHit(const FHitResult& Hit,FString& OutSource,FString& Error) const override;
    virtual FString GetEcologyRuleId() const override { return HarvestDefinitionId.ToString(); }
    virtual bool CommitEcologyHarvest(const FString& Source,const UOGEcologyHarvestDefinition& Rule,
        const FOGEntityId& Ruler,const FOGEntityId& Unit,const FOGEntityId& Request,const FOGEcologyPhysicalContactAuthority&, FString& Error) override;
    virtual void BeginPlay() override;
    virtual void Tick(float DeltaSeconds) override;
    virtual void EndPlay(const EEndPlayReason::Type Reason) override;

private:
    friend class UOGWorldConstructionComponent;
    UPROPERTY(Transient) TWeakObjectPtr<UOGWorldConstructionComponent> ConstructionAuthority;
    FOGEntityId ConstructedLocation;
    bool bConstructionAffectsNavigation=false;
    TSharedPtr<FOGEcologyActivity> Activity;
    const UOGEcologyHarvestDefinition* ReadCanonicalBinding(FString& Error,FOGEntityId* OutLocation=nullptr) const;
    const UOGEcologyHarvestDefinition* ReadBinding(FString& Error,FOGEntityId* OutLocation=nullptr) const;
    TWeakObjectPtr<UOGGameCoreSubsystem> ObservedCore;
    TSharedPtr<FOGWorldStoreCommittedEvents> SourceFeed,LocationFeed;
    FDelegateHandle SourceHandle,LocationHandle,RuntimeHandle,DefinitionHandle;
    FOGEntityId ObservedLocation;
    bool bPresenceDirty=true,bProjectionWasReady=false;
    void ObserveRuntime();
    void Invalidate(const TArray<FOGWorldEvent>& Events);
    void DefinitionsChanged(int64 Revision);
    void ReleaseRuntime();
    void RefreshCanonicalPresence();
};
