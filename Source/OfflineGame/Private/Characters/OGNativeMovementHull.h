#pragma once

#include "Characters/OGCharacterMovementHull.h"

class FJsonObject;
class UShapeComponent;
class UMovementComponent;
class UPrimitiveComponent;

/** Short-lived actual movement/root witness. Reconstructed from the committed
 * constitution on spawn/import. No transform, velocity or capsule authority
 * ever comes from a wardrobe, native display report or caller-supplied flag. */
struct FOGNativeMovementHullChange
{
    FOGCharacterMovementHull Requested;
    EOGCharacterMovementShape Kind=EOGCharacterMovementShape::Inherit;
    TWeakObjectPtr<AActor> Actor;
    TWeakObjectPtr<UShapeComponent> Root;
    TWeakObjectPtr<UMovementComponent> Movement;
    TWeakObjectPtr<UPrimitiveComponent> Support;
    FTransform SupportAt=FTransform::Identity;
    FVector Original=FVector::ZeroVector,Before=FVector::ZeroVector,Target=FVector::ZeroVector;
    FTransform BeforeTransform=FTransform::Identity;
    FVector TargetCenter=FVector::ZeroVector;
    ECollisionChannel ObjectType=ECC_MAX;
    FCollisionResponseContainer Responses;
    EMovementMode Mode=MOVE_None;
    uint8 CustomMode=0;
    bool bPreserveSupport=false,bApplied=false,bHasMovement=false;

    static bool Stage(AActor* Owner,const FOGCharacterMovementHull& Wanted,
        const TSharedPtr<FOGNativeMovementHullChange>& Previous,
        TSharedPtr<FOGNativeMovementHullChange>& Out,FString& Error);
    bool ValidateBefore(FString& Error) const;
    bool MatchesActive() const;
    bool Apply(FString& Error);
    void Rollback();
    void Describe(FJsonObject& Payload) const;
};
