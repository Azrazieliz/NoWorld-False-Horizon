#pragma once

#include "Blueprint/UserWidget.h"
#include "Core/OGEntityId.h"
#include "OGUrgentReportWidget.generated.h"

class UBorder;
class UTextBlock;

/** Compact live overlay. Opening details leaves the current gameplay mode active. */
UCLASS()
class OFFLINEGAME_API UOGUrgentReportWidget final : public UUserWidget
{
    GENERATED_BODY()

protected:
    virtual void NativeOnInitialized() override;
    virtual void NativeTick(const FGeometry& Geometry, float DeltaSeconds) override;

private:
    UFUNCTION() void ToggleAnalysis();
    UFUNCTION() void Acknowledge();
    void Refresh();

    UPROPERTY(Transient) TObjectPtr<UBorder> Panel;
    UPROPERTY(Transient) TObjectPtr<UTextBlock> Summary;
    UPROPERTY(Transient) TObjectPtr<UTextBlock> Deadline;
    UPROPERTY(Transient) TObjectPtr<UTextBlock> Analysis;
    UPROPERTY(Transient) TObjectPtr<UTextBlock> ExpandLabel;
    FOGEntityId CurrentOwner;
    FOGEntityId CurrentReport;
    float Elapsed = .8f;
    bool bExpanded = false;
};
