#pragma once

#include "CoreMinimal.h"
#include "Core/OGEntityId.h"
#include "Content/OGContentId.h"
#include "Engine/EngineTypes.h"

class AActor;
class UPrimitiveComponent;
class UOGWorldEntityPresentationComponent;
struct FOGInteractionActionNode;
struct FOGInteractionEntry;

/** Disposable native attachment observation. Only Identity, an equality
 * witness over the approved frame and source, crosses a save boundary. */
struct FOGInteractionSupportWitness
{
    FString Identity;
    FTransform Frame=FTransform::Identity;
    TWeakObjectPtr<AActor> Actor;
    TWeakObjectPtr<UPrimitiveComponent> Component;
    TWeakObjectPtr<UObject> Geometry;
    ECollisionChannel Channel=ECC_MAX;
    FCollisionResponseContainer Responses;
    TWeakObjectPtr<UOGWorldEntityPresentationComponent> Presentation;
    FOGEntityId Subject,Location;
    FOGContentId Definition;
    static TSharedPtr<const FOGInteractionSupportWitness> Bind(const FOGInteractionActionNode& Node,
        const FOGInteractionEntry& Entry,AActor& Anchor);
    bool Observe(const FOGInteractionActionNode& Node,const FOGInteractionEntry& Entry,
        FOGInteractionSupportWitness& Current) const;
};
