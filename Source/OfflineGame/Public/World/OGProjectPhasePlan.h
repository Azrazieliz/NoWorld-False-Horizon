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

/** Authored training can establish one exact technique and its causal source.
 * It does not award generic Class XP, overwrite learned state or infer mastery. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGProjectTrainingPlan
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, BlueprintReadOnly) FOGContentId LearnerRoleId;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FOGContentId SkillId;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) TArray<FOGContentId> RequiredLearnerSkills;
    /** Authored minimum uninterrupted assignment time during this phase. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly) int64 MinimumAssignmentWorldTicks = 0;

    bool IsConfigured() const
    {
        return !LearnerRoleId.Value.IsEmpty() || !SkillId.Value.IsEmpty() ||
            !RequiredLearnerSkills.IsEmpty() || MinimumAssignmentWorldTicks != 0;
    }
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
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FOGProjectTrainingPlan Training;
    /** An optional phase may be skipped when its conditions are unmet at its authored deadline. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly) bool bOptional = false;

    bool IsConfigured() const;
    bool Validate(FString& Error) const;
    void WriteTo(FJsonObject& Payload) const;
    static bool ReadFrom(const FString& Payload, FOGProjectPhasePlan& Out, FString& Error);
};
