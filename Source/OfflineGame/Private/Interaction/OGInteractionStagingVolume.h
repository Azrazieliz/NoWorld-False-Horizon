#pragma once

#include "CoreMinimal.h"
#include "CollisionQueryParams.h"
#include "Engine/EngineTypes.h"

class AActor;
class UPrimitiveComponent;
class UWorld;

/** Transient projection of an existing body. No substitute capsule, collision
 * response override, actor creation or modification of canonical presence. */
struct FOGInteractionStagingVolume
{
    struct FPart
    {
        TWeakObjectPtr<UPrimitiveComponent> Component;
        FTransform Relative;
        ECollisionChannel Channel=ECC_MAX;
        FCollisionResponseContainer Responses;
        bool Resolve(UWorld& World,const FTransform& Placement,FTransform& Desired) const;
    };
    TArray<FPart> Parts;
    int32 Support=INDEX_NONE;
    double Radius=0;
    bool Capture(AActor& Actor,UWorld& World,FString& Error);
    bool FitSupport(UWorld& World,const FTransform& Candidate,const FComponentQueryParams& Query,double& Delta) const;
    bool Clear(UWorld& World,const FTransform& Candidate,const FComponentQueryParams& Query,bool Sweep,
        const UPrimitiveComponent* MovingSupport=nullptr) const;
};
