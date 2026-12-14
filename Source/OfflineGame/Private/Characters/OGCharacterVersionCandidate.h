#pragma once

#include "Characters/OGCharacterAppearanceComponent.h"
#include "Animation/OGSharedMotionControllerComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "UObject/StrongObjectPtr.h"

struct FOGVersionMechanicsReview;
struct FOGNativeAccessoryDynamics;
class FJsonObject;
class UOGSharedPoseAdaptationDefinition;
class UOGSharedPoseAdaptationReceiver;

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
    TSharedPtr<FOGNativeCharacterDetail> Detail;
    TSharedPtr<FOGNativeCharacterSurface> Surface;
    TArray<TStrongObjectPtr<USkeletalMeshComponent>> Parts;
    struct FAccessory
    {
        int32 Index=INDEX_NONE;
        FOGEntityId Item;
        TStrongObjectPtr<UStaticMeshComponent> Component;
        TSharedPtr<FOGNativeAccessoryDynamics> Dynamics;
    };
    TArray<FAccessory> Accessories;
    struct FPhase
    {
        TWeakObjectPtr<UOGSharedMotionControllerComponent> Motion;
        uint64 Playback=0,Rig=0;
        FName Action,SourceClip;
        double Elapsed=0;
        float Pace=0;
        bool bPlaying=false;
        bool Capture(UOGSharedMotionControllerComponent* Controller,FString& Error);
        bool Matches(const UOGSharedMotionControllerComponent* Controller,FString& Error) const;
    };
    struct FAnchor
    {
        TWeakObjectPtr<USceneComponent> Source,Target;
        FName Key,Socket;
    };
    TArray<FAnchor> Anchors;
    TWeakObjectPtr<UOGSharedPoseAdaptationReceiver> PreviousPose;
    TWeakObjectPtr<UOGSharedPoseAdaptationDefinition> TargetPose;
    FPhase Before,After;
    FString Continuity;
    bool bMotionPrepared=false,bResumed=false;
    TWeakObjectPtr<USceneComponent> Parent;
    FName Requested=NAME_None,Rendered=NAME_None;
    uint64 SourceSerial=0,RigRevision=0;
    bool bSafe=true,bReady=false;

    bool IsIntact(const UOGCharacterAppearanceComponent& Previous,FString& Error) const;
    bool PrepareMotion(const UOGCharacterAppearanceComponent& Previous,UOGSharedPoseAdaptationDefinition* Pose,FString& Error);
    USceneComponent* TransferAnchor(const UOGCharacterAppearanceComponent& Previous,USceneComponent* From,
        const FOGCharacterAppearanceWardrobe& Visual,FName Socket) const;
    bool CheckMotion(const UOGCharacterAppearanceComponent& Previous,FString& Error) const;
    bool PublishMotion(UOGCharacterAppearanceComponent& Installed,FString& Error) const;
    void DescribeMotion(FJsonObject& Payload) const;
    bool PrepareAccessories(const UOGCharacterAppearanceComponent& Previous,UOGGameCoreSubsystem& Core,
        const FOGVersionMechanicsReview& Review,FString& Error);
    bool CheckAccessories(const FOGCharacterAppearanceWardrobe& Visual,FString& Error) const;
    void CaptureAccessoryContinuity(const UOGCharacterAppearanceComponent& Previous,
        const FOGCharacterAppearanceWardrobe& Next);
    bool ProveAccessories(const TArray<FOGEquipmentBindingRecord>& Worn,
        const TSet<UPrimitiveComponent*>& Missing,FJsonObject& Payload,FString& Error) const;
    ~FVersionCandidate();
};
