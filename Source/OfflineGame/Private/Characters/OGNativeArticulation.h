#pragma once

#include "Characters/OGCharacterAppearanceDefinition.h"

class FJsonObject;
class USkeletalMeshComponent;
class UPrimitiveComponent;

/** Per-assembly ownership of measured rigid branches. Kinematic until the
 * committed owner publishes them. No canonical state is written here. */
struct FOGNativeArticulation
{
    struct FBody
    {
        FTransform Transform=FTransform::Identity;
        FVector Linear=FVector::ZeroVector,Angular=FVector::ZeroVector;
    };
    struct FBranch
    {
        TWeakObjectPtr<USkeletalMeshComponent> Mesh;
        TWeakObjectPtr<USkeletalMesh> SourceMesh;
        TWeakObjectPtr<UPhysicsAsset> SourcePhysics;
        FName Part;
        FOGCharacterArticulatedBranch Contract;
        FTransform PriorFrame=FTransform::Identity;
        TArray<FBody> Continuity;
        float PreviousWeight=0.f,Weight=0.f;
        bool bSimulating=false;
    };
    TArray<FBranch> Branches;

    static bool Validate(const FOGCharacterAppearancePart& Part,const UPhysicsAsset* Asset,FString& Error);
    static ECollisionEnabled::Type Collision(const FOGCharacterAppearancePart& Part);
    static bool Independent(const FOGCharacterAppearanceWardrobe& Wardrobe);
    bool Stage(USkeletalMeshComponent& Component,const FOGCharacterAppearancePart& Part,
        const FOGNativeArticulation* Previous,FString& Error);
    bool Owns(const UPrimitiveComponent* Part) const;
    void Describe(FJsonObject& Payload) const;
    bool Update(float Seconds,bool bThermal,FString& Error);
    void Stop(const UPrimitiveComponent* Part=nullptr);
};
