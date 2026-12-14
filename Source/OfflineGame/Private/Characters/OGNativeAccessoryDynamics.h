#pragma once

#include "Characters/OGCharacterAppearanceDefinition.h"
#include "UObject/StrongObjectPtr.h"

class UPhysicsConstraintComponent;
class USceneComponent;
class USkeletalMeshComponent;
class UStaticMeshComponent;

/** Per-published-component constraint lifetime. Never an equipment or contact
 * authority. The released or suspended state has no surviving physics joint. */
struct FOGNativeAccessoryDynamics
{
    static bool ValidSource(const FOGCharacterEquipmentAppearance& Rule,const UStaticMesh* Mesh,
        const UPhysicalMaterial* Material);
    static bool Prepare(const FOGCharacterEquipmentAppearance& Rule,USkeletalMeshComponent* Parent,
        UStaticMeshComponent* Body,TSharedPtr<FOGNativeAccessoryDynamics>& Out);
    bool Matches(const FOGCharacterEquipmentAppearance& Rule,const USkeletalMeshComponent* Parent,
        const UStaticMeshComponent* Body,bool bStaged) const;
    bool Update(bool bThermal,const USceneComponent* PublishedRoot);
    void CaptureFrom(const FOGNativeAccessoryDynamics& From);
    void Release();
    ~FOGNativeAccessoryDynamics();

private:
    FOGCharacterAccessorySuspension Policy;
    TWeakObjectPtr<USkeletalMeshComponent> Support;
    TWeakObjectPtr<UStaticMeshComponent> Piece;
    TWeakObjectPtr<UStaticMesh> Original;
    TWeakObjectPtr<UPhysicsConstraintComponent> Joint;
    TStrongObjectPtr<UPhysicalMaterial> Material;
    FName Socket;
    FTransform Rest;
    FTransform LastPin;
    struct FContinuity
    {
        FTransform Pin,Pose;
        FVector Scale,Linear,Angular;
    };
    TOptional<FContinuity> Continuity;
    bool bReleased=false;
    bool bDynamic=false;
    bool bPreviewOnly=false;

    bool ReadPin(FTransform& Out) const;
    bool HasBodyAndJoint(bool bLive) const;
    bool Start(bool bLive);
    bool Park();
    void Disarm();
};
