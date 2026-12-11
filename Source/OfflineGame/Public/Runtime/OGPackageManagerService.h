#pragma once

#include "CoreMinimal.h"
#include "Persistence/OGWorldStore.h"
#include "Runtime/OGPackageReportManagementRecords.h"

/**
 * Content-package lifecycle authority. Activation is dependency-aware and
 * refuses cycles, missing/old dependencies, or dependencies that are not
 * installed, validated and activated.
 */
class OFFLINEGAME_API FOGPackageManagerService
{
public:
    explicit FOGPackageManagerService(IOGWorldStore& InStore)
        : Store(InStore)
    {
    }

    bool RegisterPackage(
        const FOGContentPackageRecord& Package,
        FString& OutError);

    /** Embedded/legacy graph only. External dependencies come from their native manifest. */
    bool SetDependency(
        const FOGPackageDependencyRecord& Dependency,
        FString& OutError);

    /** Embedded compatibility only; external activation is owned by the verified host. */
    bool ActivatePackage(
        const FOGContentId& PackageId,
        FString& OutError);

    /** Embedded-only logical path; cannot invalidate active external dependents. */
    bool DeactivatePackage(
        const FOGContentId& PackageId,
        FString& OutError);

    bool MovePackageStorage(
        const FOGContentId& PackageId,
        const FString& DestinationRoot,
        FName DestinationStorageClass,
        FString& OutNewInstallUri,
        FString& OutError,
        const FOGContentPackageRecord* ExpectedSource=nullptr);

    bool ValidateDependencyGraph(
        FString& OutError) const;

    /** Explicit user withdrawal is independent of installation, release and activation. */
    bool ReadUserActivationCutoff(const FOGContentId& PackageId,bool& bSuppressed,
        int64& LastDecisionTick,FString& Error) const;

private:
    friend class FOGOptionalPackageHost;
    friend class FOGLocallyInstalledPackageProvider;
    /** Replace the installed revision and its complete trusted dependency declaration atomically. */
    bool RegisterPackageWithDependencies(const FOGContentPackageRecord& Package,
        const TArray<FOGPackageDependencyRecord>& Dependencies,const FOGContentPackageRecord* ExpectedPrior,
        FString& OutError,TFunctionRef<bool(FString&)> RecheckWorldClaims);


    /** Commit only the exact record verified by the native host, inside its outer transaction. */
    bool ActivateVerifiedPackage(const FOGContentPackageRecord& Verified,FString& OutError);
    bool DeactivateVerifiedClosure(const FOGContentId& PackageId,FString& OutError);
    bool SetUserActivationCutoff(const FOGContentId& PackageId,bool bSuppressed,int64 WorldTick,FString& Error);
    bool RegisterPackageInternal(const FOGContentPackageRecord& Package,bool bVerifiedRevision,FString& OutError);
    bool ActivatePackageInternal(const FOGContentId& PackageId,
        const FOGContentPackageRecord* Verified,FString& OutError);

    bool ValidateDependencyGraphInternal(
        const FOGContentId* GraphRoot,bool bRequireActivation,
        FString& OutError) const;

    bool DeactivatePackageAndDependents(
        const FOGContentId& PackageId,
        TSet<FOGContentId>& Visited,
        FString& OutError,bool bNativeWithdrawal=false);

    IOGWorldStore& Store;
};
