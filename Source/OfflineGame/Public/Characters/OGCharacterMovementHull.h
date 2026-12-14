#pragma once

#include "CoreMinimal.h"
#include "Engine/EngineTypes.h"
#include "OGCharacterMovementHull.generated.h"

/** Movement owns its native component identity. A plan replaces its geometry
 * in place; a CharacterMovement capsule cannot silently become a box. */
UENUM(BlueprintType)
enum class EOGCharacterMovementShape : uint8 { Inherit, Capsule, Sphere, Box };

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGCharacterMovementHull
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere,BlueprintReadOnly) EOGCharacterMovementShape Shape=EOGCharacterMovementShape::Inherit;
    /** Unscaled local cm: capsule (radius,half-height,0); sphere
     * (radius,0,0); box (half-x,half-y,half-z). No inferred dimensions. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FVector Dimensions=FVector::ZeroVector;
    /** Preserve the local bottom of a grounded movement shape. Never search
     * for a free position, displace another body or switch movement mode. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bKeepGroundSupport=false;
    /** Optional admission restrictions, not a grant of any movement ability. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<TEnumAsByte<EMovementMode>> CompatibleMovementModes;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<uint8> CompatibleCustomModes;

    bool Validate(FString& Error) const;
    bool Matches(const FOGCharacterMovementHull& Other) const;
};
