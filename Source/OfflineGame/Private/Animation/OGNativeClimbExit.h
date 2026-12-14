#pragma once

#include "World/OGTraversalFramework.h"
#include "Engine/HitResult.h"

class AController;
class UPrimitiveComponent;
class AOGWorldPrototypeCharacter;
class UOGCharacterAppearanceComponent;
class UOGSharedMotionControllerComponent;
class UAnimSequence;
class USkeletalMeshComponent;
struct FOGSharedMotionEntry;

/** A one-use traversal command, never an authority flag on the wardrobe.
 * Only the actor that made both existing climb probes may issue this. */
struct FOGNativeClimbExit
{
    bool Owns(const UOGSharedMotionControllerComponent& Controller) const;
    bool CanAdvance(const UOGSharedMotionControllerComponent& Controller) const;
    bool Allows(const FTransform& Destination) const;
    bool DidMove(const FTransform& Destination);
    bool Prepare(UOGSharedMotionControllerComponent& Controller,const FOGSharedMotionEntry& Entry,
        USkeletalMeshComponent* Driver,UAnimSequence* Sequence);
    void Arm(uint64 Playback);
    bool CanLand(const UOGSharedMotionControllerComponent& Controller) const;
    bool Land();
private:
    friend class AOGWorldPrototypeCharacter;
    bool Start(AOGWorldPrototypeCharacter& Character,const FHitResult& Lower,const FHitResult& Top,
        const FVector& Lift,const FVector& Landing);
    bool Current() const;
    bool Reprobe() const;
    bool LandingFits(const FVector& Location) const;
    void Cancel();

    TWeakObjectPtr<AOGWorldPrototypeCharacter> Owner;
    TWeakObjectPtr<AController> Player;
    TWeakObjectPtr<UOGTraversalCapabilityComponent> Permission;
    TWeakObjectPtr<UOGCharacterAppearanceComponent> Appearance;
    TWeakObjectPtr<UOGSharedMotionControllerComponent> Motion;
    TWeakObjectPtr<UPrimitiveComponent> Root;
    FOGClimbExitPerformance Policy;
    FHitResult Wall,Floor;
    FVector StartCenter,LiftCenter,LandingCenter;
    FTransform Expected;
    float Radius=0.f,HalfHeight=0.f;
    uint64 Publication=0,Generation=0,Rig=0;
    bool bArmed=false,bCancelled=false;
};
