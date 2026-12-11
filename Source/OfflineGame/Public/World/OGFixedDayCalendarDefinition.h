#pragma once

#include "Content/OGDefinitionLibrary.h"
#include "OGFixedDayCalendarDefinition.generated.h"

/** Optional authored fixed-day grammar for a canonical Time Domain's exact calendar ID.
 * Other calendar grammars retain the existing explicit resolver contract. */
UCLASS(BlueprintType)
class OFFLINEGAME_API UOGFixedDayCalendarDefinition final : public UOGReusableDefinition
{
    GENERATED_BODY()

public:
    UOGFixedDayCalendarDefinition() { System = SystemId(); }
    static FName SystemId() { return TEXT("world_fixed_day_calendar"); }

    UPROPERTY(EditAnywhere, BlueprintReadOnly) int64 LocalTicksPerDay = 0;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) int64 DaysPerMonth = 0;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FString OriginalSourceReference;

    virtual bool ValidateDefinition_Implementation(FString& Error) const override
    {
        if (!Super::ValidateDefinition_Implementation(Error)) return false;
        if (System != SystemId() || LocalTicksPerDay <= 0 || DaysPerMonth <= 0 ||
            OriginalSourceReference.TrimStartAndEnd().IsEmpty())
        {
            Error = TEXT("A fixed-day calendar requires sourced, positive, exact local day and month lengths.");
            return false;
        }
        return true;
    }
};
