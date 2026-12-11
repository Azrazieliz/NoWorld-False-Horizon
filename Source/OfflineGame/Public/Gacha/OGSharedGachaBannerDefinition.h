#pragma once
#include "CoreMinimal.h"
#include "Content/OGDefinitionLibrary.h"
#include "Gacha/OGApprovedGachaBannerCatalog.h"
#include "OGSharedGachaBannerDefinition.generated.h"

class IOGWorldStore;

/** Reusable acquisition definition; ownership/payment/pity remain in the existing Gacha service. */
UCLASS(BlueprintType)
class OFFLINEGAME_API UOGSharedGachaBannerDefinition : public UOGReusableDefinition
{
    GENERATED_BODY()
public:
    UOGSharedGachaBannerDefinition();
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FText DisplayName;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGInstalledScheduledGachaBanner Schedule;
    virtual bool ValidateDefinition_Implementation(FString& Error) const override;
    virtual void CollectRequiredDefinitions(TArray<FOGDefinitionReference>& Out) const override;
    virtual bool ValidateResolvedReferences(const FOGDefinitionResolver& Resolve,FString& Error) const override;
};
/** Collect current approved source schedules from shared bundles and the original installed catalog. */
class OFFLINEGAME_API FOGInstalledGachaBannerLibrary
{
public:
    /** Next future activation/expiry from the same installed schedules, or -1 if none. */
    static bool Collect(int64 WorldTick, TArray<FOGGachaBannerDefinition>& Out, FString& Error,
        int64* OutNextBoundaryWorldTick=nullptr,FOGOptionalPackageHost* Host=nullptr);
    static bool FilterSchedules(const TArray<FOGInstalledScheduledGachaBanner>& Schedules,int64 WorldTick,
        TArray<FOGGachaBannerDefinition>& Out,FString& Error);
    static FString DisplayName(const FOGGachaBannerDefinition& Banner,int64 Tick,FOGOptionalPackageHost* Host=nullptr);
    /** Both native acquisition routes retain the exact current published source.
     * An embedded legacy source needs no optional-package lease. */
    static bool AcquireDrawSource(const FOGGachaBannerDefinition& Banner,int64 Tick,
        FOGOptionalPackageHost* Host,TUniquePtr<FOGDefinitionConsumerLease>& Out,FString& Error);
private:
    friend class FOGGachaService;
    /** Acquisition inside a canonical strategic action retains the published
     * package closure in that same transaction; it never mutates residency. */
    static bool CollectForAction(IOGWorldStore& Store,int64 Tick,TArray<FOGGachaBannerDefinition>& Out,FString& Error,
        FOGOptionalPackageHost* Host,TMap<FOGContentId,TUniquePtr<FOGDefinitionConsumerLease>>& Sources);
    static bool CollectWithSources(int64 Tick,TArray<FOGGachaBannerDefinition>& Out,FString& Error,
        int64* NextBoundary,FOGOptionalPackageHost* Host,
        TMap<FOGContentId,TUniquePtr<FOGDefinitionConsumerLease>>* ActiveSources,bool bActionTransaction=false);
};
