#pragma once
#include "CoreMinimal.h"
#include "Content/OGContentId.h"
#include "Engine/DataAsset.h"
#include "Subsystems/EngineSubsystem.h"
#include "UObject/SoftObjectPath.h"
#include "UObject/StrongObjectPtr.h"
#include "OGDefinitionLibrary.generated.h"

class FOGOptionalPackageHost;
struct FOGContentPackageRecord;
class UOGDefinitionLibrary;

/** A game-thread consumer of the published definition closure. The runtime host
 * outlives every lease; release native object references before destroying it. */
class OFFLINEGAME_API FOGDefinitionConsumerLease
{
public:
    ~FOGDefinitionConsumerLease();
    FOGDefinitionConsumerLease(const FOGDefinitionConsumerLease&)=delete;
    FOGDefinitionConsumerLease& operator=(const FOGDefinitionConsumerLease&)=delete;
    /** Existing playback cannot rely on stale native dependency mounts. */
    bool ValidateResidency(FString& Error) const;
    bool ValidateAsset(const FSoftObjectPath& Path,FString& Error) const;
    /** A nested native consumer independently retains the same verified snapshot. */
    TUniquePtr<FOGDefinitionConsumerLease> Duplicate(FString& Error) const;
    bool DescribeClosure(TArray<FOGContentPackageRecord>& Out,FString& Error) const;
    /** Exact registered definitions, including embedded sources and transitive references. */
    const TArray<FString>& GetDefinitionSources() const { return DefinitionSources; }
    bool ValidateContentFile(const FString& Path,bool bRequireOwned,FString& Error) const;
    /** For non-UObject catalog fragments, whose owner is supplied by the published registry. */
    static TUniquePtr<FOGDefinitionConsumerLease> ForCatalogSource(FOGOptionalPackageHost* Host,
        const FOGContentId& Owner,FString& Error);
    static TUniquePtr<FOGDefinitionConsumerLease> ForBase(FOGOptionalPackageHost* Host,
        const FSoftObjectPath& Path,FString& Error);
private:
    friend class UOGDefinitionLibrary;
    explicit FOGDefinitionConsumerLease(FOGOptionalPackageHost* InHost):Host(InHost) {}
    FOGOptionalPackageHost* Host=nullptr;
    FOGContentId Owner;
    FGuid Lease;
    TWeakObjectPtr<UOGDefinitionLibrary> DefinitionLibrary;
    TArray<FString> DefinitionKeys;
    TArray<FString> DefinitionSources;
    TStrongObjectPtr<UDataAsset> DirectBaseAsset;
};

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGDefinitionReference
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadWrite) FName System;
    UPROPERTY(EditAnywhere,BlueprintReadWrite) FOGContentId Id;
    UPROPERTY(EditAnywhere,BlueprintReadWrite) int32 MinimumVersion=1;
};
using FOGDefinitionResolver=TFunction<UDataAsset*(FName,const FOGContentId&)>;
/** Reusable data for any subsystem. Mutable entity/ownership state never lives here. */
UCLASS(Abstract,BlueprintType,Blueprintable)
class OFFLINEGAME_API UOGReusableDefinition : public UDataAsset
{
    GENERATED_BODY()
public:
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName System;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId DefinitionId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGDefinitionReference> Dependencies;
    UFUNCTION(BlueprintNativeEvent,Category="Definitions")
    bool ValidateDefinition(FString& Error) const;
    virtual bool ValidateDefinition_Implementation(FString& Error) const;
    virtual void CollectRequiredDefinitions(TArray<FOGDefinitionReference>& Out) const
    {
        Out.Append(Dependencies);
        FName Variant;
        if (const auto* Base=GetPinnedEditionBase(Variant)) Out.Add(*Base);
    }
    virtual bool ValidateResolvedReferences(const FOGDefinitionResolver& Resolve,FString& Error) const { return true; }
    /** Only opt-in presentation supplements. For this one edge the target
     * version must be exact, not just at least the ordinary minimum. */
    virtual const FOGDefinitionReference* GetPinnedEditionBase(FName& Variant) const
    { Variant=NAME_None; return nullptr; }
};
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGDefinitionAssetEntry
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName System;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId Id;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 Version=1;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TSoftObjectPtr<UDataAsset> Asset;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGDefinitionReference> Dependencies;
};
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGDefinitionBundleDependency
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId BundleId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MinimumVersion=1;
};
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGDefinitionCatalogFragment
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName System;
    UPROPERTY(EditAnywhere,BlueprintReadOnly,meta=(MultiLine=true)) FString Json;
};
/** Install once; all existing consumers resolve shared immutable definitions by system/ID.
 * References remain cook-visible. Registration never creates owned instances. */
UCLASS(BlueprintType)
class OFFLINEGAME_API UOGDefinitionBundle : public UPrimaryDataAsset
{
    GENERATED_BODY()
public:
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId BundleId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 Version=1;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGDefinitionBundleDependency> Dependencies;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGDefinitionAssetEntry> Assets;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGDefinitionCatalogFragment> Catalogs;
};

struct OFFLINEGAME_API FOGPublishedCatalogFragment
{
    FOGContentId Owner;
    FString Json;
};
/** Value-only production input. Validation borrows these real asset objects;
 * it does not install, activate, publish or grant a native package lease. */
struct OFFLINEGAME_API FOGDefinitionProductionBundle
{
    UOGDefinitionBundle* Bundle=nullptr;
    FOGContentId PackageOwner;
    TArray<FOGContentId> AllowedPackageOwners;
};
using FOGDefinitionCatalogValidator=TFunction<bool(const FString&,FString&)>;
DECLARE_MULTICAST_DELEGATE_OneParam(FOGDefinitionLibraryChanged,int64);

/** One definition library across Worlds, actors and UI. Canonical instances stay in WorldStore. */
UCLASS()
class OFFLINEGAME_API UOGDefinitionLibrary : public UEngineSubsystem
{
    GENERATED_BODY()
public:
    static UOGDefinitionLibrary* Get();
    virtual void Initialize(FSubsystemCollectionBase& Collection) override;
    virtual void Deinitialize() override;
    /** Discovers cooked bundles under /Game/NoWorld/Definitions once, without loading per entity. */
    void EnsureDiscovered();
    /** Call after an installed package has registered its cooked asset registry. */
    UFUNCTION(BlueprintCallable,Category="Definitions") void RefreshDiscovery();
    UFUNCTION(BlueprintCallable,Category="Definitions") bool InstallBundle(UOGDefinitionBundle* Bundle,FString& Error);
    UFUNCTION(BlueprintCallable,Category="Definitions") bool RemoveBundle(const FOGContentId& BundleId,FString& Error);
    /** Host-only batch publication of a verified package's exact bundle assets. */
    bool InstallPackageBundles(const FOGContentId& PackageId,const TArray<FOGContentId>& AllowedPackages,
        const TArray<UOGDefinitionBundle*>& Bundles,FString& Error);
    bool RemovePackageBundles(const FOGContentId& PackageId,FString& Error);
    static bool IsOptionalBundlePath(const FString& Path);
    /** Stream native JSON before DOM parsing so duplicate fields cannot collapse. */
    static bool ValidateUnambiguousJson(const FString& Json,FString& Error);
    /** Same class, dependency, cycle and resolved-mechanics contracts used at
     * runtime admission, without changing the published library or WorldStore. */
    bool ValidateProductionBundles(const TArray<FOGDefinitionProductionBundle>& Sources,
        TMap<FString,FString>& DefinitionSources,FString& Error,
        TMap<FString,TArray<FOGDefinitionReference>>* RequiredReferences=nullptr,
        TMap<FString,TArray<FOGDefinitionReference>>* ObservedReferences=nullptr) const;
    UFUNCTION(BlueprintCallable,Category="Definitions") UDataAsset* Resolve(FName System,const FOGContentId& Id);
    void List(FName System,UClass* RequiredClass,TArray<UDataAsset*>& Out);
    /** Resolve ownership from the published entry, not caller package metadata. */
    TUniquePtr<FOGDefinitionConsumerLease> AcquireConsumer(FName System,const FOGContentId& Id,
        UDataAsset* Expected,FOGOptionalPackageHost* Host,FString& Error,bool bAllowUnregisteredBase=false);
    /** Reverse identity lookup for shared libraries whose original registered key is not a character ID. */
    TUniquePtr<FOGDefinitionConsumerLease> AcquireAssetConsumer(UDataAsset* Expected,
        FOGOptionalPackageHost* Host,FString& Error,bool bAllowUnregisteredBase=false);
    int64 GetRevision() const { return Revision; }
    FOGDefinitionLibraryChanged OnDefinitionsChanged;
    /** New subsystem schemas register one adapter; new entries require no code changes. */
    bool RegisterCatalogSystem(FName System,const FString& RelativeBasePath,const FString& EmptyJson,
        const TArray<FString>& ArrayFields,FOGDefinitionCatalogValidator Validator,FString& Error,
        const TArray<FString>& MetadataFields={});
    static bool LoadCatalog(FName System,const FString& BaseJson,FString& Out,FString& Error,bool bAllowDiscovery=true);
    /** Exactly the same sorted fragment order used by LoadCatalog. */
    void ListPublishedCatalogFragments(FName System,TArray<FOGPublishedCatalogFragment>& Out);
    static bool MergeCatalogDocuments(const FString& Base,const TArray<FString>& Fragments,
        const TArray<FString>& ArrayFields,FString& Out,FString& Error,const TArray<FString>& MetadataFields={});
private:
    friend class FOGCharacterConstitutionQuery;
    friend class FOGStrategicRuleExecution;
    friend class FOGHigherOrderProgressionService;
    friend class FOGGachaService;
    friend class FOGInstalledGachaBannerLibrary;
    friend class FOGDefinitionConsumerLease;
    bool RetainDefinitionClosure(const TArray<FString>& Roots,FOGDefinitionConsumerLease& Consumer,FString& Error);
    bool RetainDefinitionKeys(const TArray<FString>& Keys,FString& Error);
    void ReleaseDefinitionKeys(const TArray<FString>& Keys);
    TUniquePtr<FOGDefinitionConsumerLease> AcquireConsumerInternal(FName System,const FOGContentId& Id,
        UDataAsset* Expected,FOGOptionalPackageHost* Host,FString& Error,bool bAllowUnregisteredBase,bool bActionTransaction,
        const TArray<FString>* AliasKeys=nullptr);
    struct FCatalogAdapter
    {
        FString BasePath,EmptyJson;
        TArray<FString> Arrays,Metadata;
        FOGDefinitionCatalogValidator Validate;
    };
    struct FInstalledBundle
    {
        FOGContentId BundleId;
        FOGContentId PackageOwner;
        TSet<FOGContentId> AllowedPackageOwners;
        int32 Version=0;
        UOGDefinitionBundle* Source=nullptr;
        TArray<FOGDefinitionBundleDependency> Dependencies;
        TArray<FOGDefinitionAssetEntry> Assets;
        TArray<FOGDefinitionCatalogFragment> Catalogs;
    };
    TArray<FInstalledBundle> Installed;
    struct FResolvedEntry
    {
        FOGDefinitionAssetEntry Entry;
        UDataAsset* Asset=nullptr;
        FOGContentId PackageOwner;
        FOGContentId BundleId;
        int32 BundleVersion=0;
        TArray<FOGDefinitionReference> References;
        FString SourceDescriptor;
    };
    TMap<FString,int32> ActiveDefinitionConsumers;
    UPROPERTY(Transient) TArray<TObjectPtr<UOGDefinitionBundle>> ActiveBundles;
    UPROPERTY(Transient) TArray<TObjectPtr<UDataAsset>> RetainedAssets;
    TMap<FString,FResolvedEntry> Entries;
    TMap<FName,FCatalogAdapter> CatalogAdapters;
    TMap<FName,TArray<FString>> CatalogFragments;
    bool bDiscovered=false;
    bool bDiscovering=false;
    bool bPublishing=false;
    int64 Revision=0;
    bool BuildCandidate(const TArray<FInstalledBundle>& Bundles,
        TMap<FString,FResolvedEntry>& OutEntries,TMap<FName,TArray<FString>>& OutCatalogs,
        TArray<UDataAsset*>& OutAssets,FString& Error) const;
    bool Publish(const TArray<FInstalledBundle>& Bundles,FString& Error);
};
