#pragma once
#include "CoreMinimal.h"
#include "Core/OGEntityId.h"
#include "Content/OGContentId.h"
#include "Combat/OGNativeMechanicalCondition.h"
#include "Engine/EngineTypes.h"
#include "Components/ActorComponent.h"
#include "OGWorldEncounterFlow.generated.h"

UENUM(BlueprintType)
enum class EOGWorldWithdrawalScope : uint8 { Individual, ImmediateParty, Team };

/** An authored situational retreat contract. There is no universal enemy leash,
 * distance, wait period, healing/reset or victory reward hidden in this rule. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGWorldDisengagementRule
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId RuleId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString OriginalSourceReference;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) EOGWorldWithdrawalScope Scope=EOGWorldWithdrawalScope::Individual;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) float MinimumSeparationCentimeters=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bRequireBrokenLineOfSight=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TEnumAsByte<ECollisionChannel> VisibilityChannel=ECC_Visibility;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 ContinuousEligibilityMilliseconds=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGNativeMechanicalCondition Condition;
    bool Validate(FString& Error) const;
};

USTRUCT()
struct OFFLINEGAME_API FOGWorldWithdrawalRequest
{
    GENERATED_BODY()
    UPROPERTY() FOGEntityId InitiatorId;
    UPROPERTY() FOGWorldDisengagementRule Rule;
    UPROPERTY() TArray<FOGEntityId> WithdrawingUnits;
    /** -1 means the physical conditions have not continuously held. */
    UPROPERTY() int64 EligibleSinceMilliseconds=-1;
};


/** A genuine placed destination for authored autonomous withdrawal movement. */
UCLASS(ClassGroup=(OfflineGame),meta=(BlueprintSpawnableComponent))
class OFFLINEGAME_API UOGWorldRetreatAnchorComponent : public UActorComponent
{
    GENERATED_BODY()
public:
    UPROPERTY(EditInstanceOnly,BlueprintReadOnly) FOGEntityId LocationId;
    UPROPERTY(EditInstanceOnly,BlueprintReadOnly) FName DestinationTag;
};
