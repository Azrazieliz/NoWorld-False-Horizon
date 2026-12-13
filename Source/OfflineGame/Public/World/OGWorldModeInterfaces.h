#pragma once

#include "CoreMinimal.h"
#include "UObject/Interface.h"
#include "OGWorldModeInterfaces.generated.h"

UINTERFACE(BlueprintType)
class OFFLINEGAME_API UOGWorldInteractable : public UInterface
{
    GENERATED_BODY()
};

class OFFLINEGAME_API IOGWorldInteractable
{
    GENERATED_BODY()

public:
    UFUNCTION(BlueprintNativeEvent, BlueprintCallable, Category="OfflineGame|World|Interaction")
    bool CanInteract(AActor* Interactor) const;

    UFUNCTION(BlueprintNativeEvent, BlueprintCallable, Category="OfflineGame|World|Interaction")
    FText GetInteractionPrompt(AActor* Interactor) const;

    UFUNCTION(BlueprintNativeEvent, BlueprintCallable, Category="OfflineGame|World|Interaction")
    void Interact(AActor* Interactor);
};

UINTERFACE(BlueprintType)
class OFFLINEGAME_API UOGWorldTargetable : public UInterface
{
    GENERATED_BODY()
};

class OFFLINEGAME_API IOGWorldTargetable
{
    GENERATED_BODY()

public:
    UFUNCTION(BlueprintNativeEvent, BlueprintCallable, Category="OfflineGame|World|Targeting")
    bool CanBeTargeted(AActor* Requester) const;

    UFUNCTION(BlueprintNativeEvent, BlueprintCallable, Category="OfflineGame|World|Targeting")
    FVector GetTargetPoint(AActor* Requester) const;
};

/**
 * Map-authored playable-boundary contract. Implementations own the shape and
 * may intentionally allow arbitrarily deep vertical traversal; Foundation only
 * asks whether an XY/world location is legal and whether it is a stable rollback
 * point.
 */
UINTERFACE(BlueprintType)
class OFFLINEGAME_API UOGPlayableBoundaryProvider : public UInterface
{
    GENERATED_BODY()
};

class OFFLINEGAME_API IOGPlayableBoundaryProvider
{
    GENERATED_BODY()

public:
    UFUNCTION(BlueprintNativeEvent, BlueprintCallable, Category="OfflineGame|World|Safety")
    bool IsInsidePlayableBoundary(const FVector& WorldLocation) const;

    UFUNCTION(BlueprintNativeEvent, BlueprintCallable, Category="OfflineGame|World|Safety")
    bool IsInsideStableGroundRegion(const FVector& WorldLocation) const;
};

// A native World content adapter reports admission and actual entry readiness.
// The opening flow neither names a World nor manufactures one from a fixture.
UINTERFACE(meta=(CannotImplementInterfaceInBlueprint))
class OFFLINEGAME_API UOGWorldEntryProvider : public UInterface
{
    GENERATED_BODY()
};

class OFFLINEGAME_API IOGWorldEntryProvider
{
    GENERATED_BODY()
public:
    virtual bool HasAdmittedWorldContent() const = 0;
    virtual bool IsWorldContentReadyForEntry() const = 0;
};

/** Sample of the same actually contacted medium used by water traversal.
 * No global current law or inferred body of water is supplied by Foundation. */
struct OFFLINEGAME_API FOGWorldWaterState
{
    float SurfaceZ=0.f;
    double DepthCentimeters=0.0;
    FVector CurrentWorldCentimetersPerSecond=FVector::ZeroVector;
    double CurrentResponsePerSecond=0.0;

    /** Convert the source-authored velocity response into a physical force
     * for the existing movement component. Zero response is inert. */
    bool TryCurrentForce(const FVector& BodyVelocity,double BodyMass,FVector& OutForce) const
    {
        OutForce=FVector::ZeroVector;
        if (BodyVelocity.ContainsNaN() || CurrentWorldCentimetersPerSecond.ContainsNaN() ||
            !FMath::IsFinite(BodyMass) || BodyMass<=0.0 || !FMath::IsFinite(CurrentResponsePerSecond) ||
            CurrentResponsePerSecond<0.0) return false;
        if (CurrentResponsePerSecond==0.0) return true;
        const FVector Force=(CurrentWorldCentimetersPerSecond-BodyVelocity)*(BodyMass*CurrentResponsePerSecond);
        if (Force.ContainsNaN()) return false;
        OutForce=Force; return true;
    }
};

/** Terrain/water and recovery are supplied by the admitted environment,
 * not by a particular World generator. */
UINTERFACE(meta=(CannotImplementInterfaceInBlueprint))
class OFFLINEGAME_API UOGWorldEnvironmentProvider : public UInterface
{
    GENERATED_BODY()
};
class OFFLINEGAME_API IOGWorldEnvironmentProvider
{
    GENERATED_BODY()
public:
    virtual bool CoversWorldPosition(const FVector& Position) const=0;
    virtual bool ResolveRecoveryPosition(FVector& Out) const=0;
    virtual bool TraceEnvironmentGround(const FVector& Position,FHitResult& OutHit) const=0;
    virtual bool QueryEnvironmentWater(const FVector& Position,float& OutSurfaceZ) const=0;
    virtual bool QueryEnvironmentWaterState(const FVector& Position,FOGWorldWaterState& Out) const
    {
        Out={}; return QueryEnvironmentWater(Position,Out.SurfaceZ);
    }
    virtual bool IsGroundStreaming() const { return false; }
};
class UWorld;

struct OFFLINEGAME_API FOGWorldEntryReadiness
{
    static bool HasAdmittedSource(UWorld* World);
    static bool HasReadySource(UWorld* World);
    static bool AllowsDevelopmentFixtures();
    static bool CanEnter(UWorld* World);
    /** Environment authority may reside on an actor or a registered native
     * construction component; consumers must retain that exact interface owner. */
    static UObject* FindEnvironmentProvider(UWorld* World,const FVector& Position,bool bAllowRecoveryFallback=false);
    static AActor* FindEnvironment(UWorld* World,const FVector& Position,bool bAllowRecoveryFallback=false);
};
