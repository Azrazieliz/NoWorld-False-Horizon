#pragma once

#include "GameFramework/Actor.h"
#include "Content/OGContentId.h"
#include "World/OGEcologySourceProvider.h"
#include "OGPackagedEcologySource.generated.h"

class UStaticMeshComponent;
class UOGEcologyHarvestDefinition;

/** Reusable native source actor for an independently authored World package.
 * Its identity, mesh, location and harvest rule are authored, not generated
 * by the application. Presence is a projection of canonical ecology state. */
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

    virtual bool ResolveEcologyHit(const FHitResult& Hit,FString& OutSource,FString& Error) const override;
    virtual FString GetEcologyRuleId() const override { return HarvestDefinitionId.ToString(); }
    virtual bool CommitEcologyHarvest(const FString& Source,const UOGEcologyHarvestDefinition& Rule,
        const FOGEntityId& Ruler,const FOGEntityId& Unit,const FOGEntityId& Request,const FOGEcologyPhysicalContactAuthority&, FString& Error) override;
    virtual void BeginPlay() override;
    virtual void Tick(float DeltaSeconds) override;

private:
    const UOGEcologyHarvestDefinition* ReadBinding(FString& Error) const;
    void RefreshCanonicalPresence();
};
