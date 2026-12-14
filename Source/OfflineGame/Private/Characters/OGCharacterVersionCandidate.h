#pragma once

#include "Characters/OGCharacterAppearanceComponent.h"
#include "Animation/OGSharedMotionControllerComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "UObject/StrongObjectPtr.h"

struct FOGVersionMechanicsReview;
class FJsonObject;

/** Game-thread only, one synchronous reviewed change. Until committed none of
 * these physical parts can render, participate in collision or answer commands.
 * The owner does not see this controller through its normal accessors. */
struct UOGCharacterAppearanceComponent::FVersionCandidate
{
    TUniquePtr<FOGDefinitionConsumerLease> Source;
    TStrongObjectPtr<UOGCharacterAppearanceDefinition> Target;
    TStrongObjectPtr<UOGSharedMotionLibrary> Library;
    TStrongObjectPtr<UOGSharedMotionControllerComponent> Controller;
    TSharedPtr<FOGNativeArticulation> Articulation;
    TArray<TStrongObjectPtr<USkeletalMeshComponent>> Parts;
    struct FAccessory
    {
        int32 Index=INDEX_NONE;
        FOGEntityId Item;
        TStrongObjectPtr<UStaticMeshComponent> Component;
    };
    TArray<FAccessory> Accessories;
    TWeakObjectPtr<USceneComponent> Parent;
    FName Requested=NAME_None,Rendered=NAME_None;
    uint64 SourceSerial=0,RigRevision=0;
    bool bSafe=true,bReady=false;

    bool IsIntact(const UOGCharacterAppearanceComponent& Previous,FString& Error) const;
    bool PrepareAccessories(const UOGCharacterAppearanceComponent& Previous,UOGGameCoreSubsystem& Core,
        const FOGVersionMechanicsReview& Review,FString& Error);
    bool CheckAccessories(const FOGCharacterAppearanceWardrobe& Visual,FString& Error) const;
    bool ProveAccessories(const TArray<FOGEquipmentBindingRecord>& Worn,
        const TSet<UPrimitiveComponent*>& Missing,FJsonObject& Payload,FString& Error) const;
    ~FVersionCandidate();
};
