#pragma once

#include "CoreMinimal.h"
#include "World/OGTerritoryStateRecords.h"
#include "OGProjectPhasePlan.generated.h"

class FJsonObject;

UENUM(BlueprintType)
enum class EOGEcologyRestorationCause : uint8
{
    None,
    Migration,
    Reproduction,
    PreservedStock
};

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGEcologyRestorationPlan
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, BlueprintReadOnly) EOGEcologyRestorationCause Cause = EOGEcologyRestorationCause::None;
    /** Exact original population member in the Project's canonical location. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FString DestinationSourceId;
    /** A different known, living member for migration or reproduction. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FString DonorSourceId;

    bool IsConfigured() const { return Cause != EOGEcologyRestorationCause::None; }
    const TCHAR* CauseId() const;
    const TCHAR* ReviewText() const;
};

/** An optional conditional stage in an existing Project order. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGProjectPhasePlan
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, BlueprintReadOnly) TArray<FOGContentId> RequiredEarlierPhases;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) TArray<FOGContentId> RequiredFacilityOrders;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) TArray<FOGContentId> RequiredAssignmentRoles;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) TArray<FOGProjectResourceCost> MinimumBalances;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) TArray<FOGProjectResourceCost> Consumes;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) TArray<FOGProjectResourceCost> Produces;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FOGEcologyRestorationPlan EcologyRestoration;
    /** An optional phase may be skipped when its conditions are unmet at its authored deadline. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly) bool bOptional = false;

    bool IsConfigured() const;
    bool Validate(FString& Error) const;
    void WriteTo(FJsonObject& Payload) const;
    static bool ReadFrom(const FString& Payload, FOGProjectPhasePlan& Out, FString& Error);
};
