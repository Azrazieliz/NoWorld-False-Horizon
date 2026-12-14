#pragma once
#include "CoreMinimal.h"
#include "Combat/OGWorldAbilityDefinition.h"

class UPrimitiveComponent;
class UWorld;

/** Physical evidence only; cost and permission belong to the accepted battle. */
namespace OGWorldSolidTraversal
{
    bool Witness(const FHitResult& Hit,const FVector& Velocity,double Radius,FOGWorldSolidTraversal& Out);
    UPrimitiveComponent* Resolve(UWorld* World,const FOGWorldSolidTraversal& Saved);
}
