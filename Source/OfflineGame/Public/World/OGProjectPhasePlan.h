#pragma once

#include "CoreMinimal.h"
#include "World/OGTerritoryStateRecords.h"
#include "OGProjectPhasePlan.generated.h"

class FJsonObject;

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
    /** An optional phase may be skipped when its conditions are unmet at its authored deadline. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly) bool bOptional = false;

    bool IsConfigured() const;
    bool Validate(FString& Error) const;
    void WriteTo(FJsonObject& Payload) const;
    static bool ReadFrom(const FString& Payload, FOGProjectPhasePlan& Out, FString& Error);
};
