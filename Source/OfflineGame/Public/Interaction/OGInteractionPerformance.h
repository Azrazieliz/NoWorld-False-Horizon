#pragma once

#include "CoreMinimal.h"
#include "Animation/OGSharedMotionLibrary.h"
#include "OGInteractionPerformance.generated.h"

class AActor;
class USceneComponent;

/** Performed by an existing, source-authored PhysicalAnchor chain on this
 * participant's actual rig. The socket offset is local to the measured target,
 * not a world-space fallback point. Binding a target is never a contact fact. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGInteractionConstraint
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName ParticipantRole;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName TargetRole;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName Effector;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FVector TargetOffset=FVector::ZeroVector;
    /** A tagged native skeletal part, or a component of the chosen real environment anchor. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName TargetPart;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName TargetSocket;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bEnvironment=false;
    bool IsNative() const { return bEnvironment || !TargetPart.IsNone() || !TargetSocket.IsNone(); }
    USceneComponent* ResolveEnvironment(AActor* Anchor,FName AnchorTag) const;
};

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGInteractionSemanticExpression
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName Semantic;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGSharedMorphKey> Keys;
};

/** One source-owned semantic performance layer. Existing raw morph channels
 * remain available independently. Gaze follows one exact observed part. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGInteractionFaceLayer
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName ParticipantRole;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName Layer;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGInteractionSemanticExpression> Expressions;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName LookAtRole;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName LookAtPart;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName LookAtSocket;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGSharedMorphKey> Gaze;
};
