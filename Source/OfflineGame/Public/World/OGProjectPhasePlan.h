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

/** Authored changes to a persistent facility, independent of order completion. */
UENUM(BlueprintType)
enum class EOGProjectFacilityChange : uint8
{
    None, Commission, Withdraw, Restore
};

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGProjectFacilityPlan
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere, BlueprintReadOnly) EOGProjectFacilityChange Operation = EOGProjectFacilityChange::None;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FOGEntityId FacilityId;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FOGContentId FacilityTypeId;

    bool IsConfigured() const { return Operation != EOGProjectFacilityChange::None; }
    const TCHAR* OperationId() const;
};

/** An optional conditional stage in an existing Project order. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGProjectPhasePlan
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, BlueprintReadOnly) TArray<FOGContentId> RequiredEarlierPhases;
    /** Historical completed-order requirements do not prove a live facility. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly) TArray<FOGContentId> RequiredFacilityOrders;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) TArray<FOGEntityId> RequiredOperationalFacilities;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FOGProjectFacilityPlan FacilityChange;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) TArray<FOGContentId> RequiredAssignmentRoles;
    /** Only duties whose authored work occupies the character exclude another
     * concurrent physical assignment. Remote/advisory roles remain possible. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly) TArray<FOGContentId> ExclusiveAssignmentRoles;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) TArray<FOGProjectResourceCost> MinimumBalances;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) TArray<FOGProjectResourceCost> Consumes;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) TArray<FOGProjectResourceCost> Produces;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FOGEcologyRestorationPlan EcologyRestoration;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FOGProjectTrainingPlan Training;
    /** Canonical technology, knowledge, capacity, world-law and environment requirements. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, meta=(MultiLine=true)) FString RequirementsJson;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, meta=(MultiLine=true)) FString InterruptedWhenJson;
    /** Consequences are published only by successful actual phase execution. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, meta=(MultiLine=true)) FString TerritorialOutcomesJson = TEXT("[]");
    UPROPERTY(EditAnywhere, BlueprintReadOnly) int32 RequestedIrreversibleLossBps = 0;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) int32 MaximumOfflineLossBps = 0;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) bool bProtectedCatastrophicOutcome = false;
    /** An optional phase may be skipped when its conditions are unmet at its authored deadline. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly) bool bOptional = false;

    bool IsConfigured() const;
    bool HasFacilityAuthority() const { return !RequiredOperationalFacilities.IsEmpty() || FacilityChange.IsConfigured(); }
    bool Validate(FString& Error) const;
    void WriteTo(FJsonObject& Payload) const;
    static bool ReadFrom(const FString& Payload, FOGProjectPhasePlan& Out, FString& Error);
};
