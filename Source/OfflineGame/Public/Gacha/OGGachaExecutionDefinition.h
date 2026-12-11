#pragma once

#include "Content/OGDefinitionLibrary.h"
#include "World/OGTerritoryStateRecords.h"
#include "OGGachaExecutionDefinition.generated.h"

/** Actual Rulers use the same published banners, balances, pity and independent
 * copies as player acquisition. Content selects priority and the real trigger. */
UCLASS(BlueprintType)
class OFFLINEGAME_API UOGGachaExecutionDefinition : public UOGReusableDefinition
{
    GENERATED_BODY()
public:
    UOGGachaExecutionDefinition() { System=TEXT("gacha_execution"); }
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString OriginalSourceReference;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FName> AcceptedSourceEventTypes;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGContentId> BannerPriority;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 PullCount=1;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId BatchTicketId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId DesignatedVersionId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString RequirementsJson=TEXT("{\"constant\":true}");
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGProjectResourceCost> MinimumBalancesAfter;
    virtual bool ValidateDefinition_Implementation(FString& Error) const override;
};
