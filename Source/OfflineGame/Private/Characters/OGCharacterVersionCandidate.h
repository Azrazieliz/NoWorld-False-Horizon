#pragma once

#include "Characters/OGCharacterAppearanceComponent.h"
#include "Animation/OGSharedMotionControllerComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "UObject/StrongObjectPtr.h"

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
    TWeakObjectPtr<USceneComponent> Parent;
    FName Requested=NAME_None,Rendered=NAME_None;
    uint64 SourceSerial=0,RigRevision=0;
    bool bSafe=true,bReady=false;

    bool IsIntact(const UOGCharacterAppearanceComponent& Previous,FString& Error) const;
    ~FVersionCandidate();
};
