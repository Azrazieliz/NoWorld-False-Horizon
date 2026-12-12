#pragma once

#include "CoreMinimal.h"
#include "Blueprint/UserWidget.h"
#include "Subsystems/WorldSubsystem.h"
#include "World/OGPackagedWorldSubsystem.h"
#include "OGNativeWorldLoadingWidget.generated.h"

class UCanvasPanel;
class UCanvasPanelSlot;
class UTextBlock;
class UBorder;
class USizeBox;
class UOGNativePresentationBackdrop;

/** Observes real native streaming. Presentation dismissal never cancels travel,
 * changes canonical location, or releases a package still in use by the World. */
UCLASS()
class OFFLINEGAME_API UOGNativeWorldLoadingWidget : public UUserWidget
{
    GENERATED_BODY()
public:
    void Observe(EOGPackagedWorldLoadState State);
    void ReleasePresentation();
protected:
    virtual void NativeOnInitialized() override;
    virtual void NativeDestruct() override;
    virtual void NativeTick(const FGeometry& Geometry,float DeltaSeconds) override;
    virtual FReply NativeOnKeyDown(const FGeometry& Geometry,const FKeyEvent& Key) override;
private:
    UFUNCTION() void KeepBrowsing();
    void ApplyLayout(FVector2D Size);
    UPROPERTY(Transient) TObjectPtr<UCanvasPanel> Canvas;
    UPROPERTY(Transient) TObjectPtr<UOGNativePresentationBackdrop> Backdrop;
    UPROPERTY(Transient) TObjectPtr<UBorder> Card;
    UPROPERTY(Transient) TObjectPtr<USizeBox> CardBounds;
    UPROPERTY(Transient) TObjectPtr<UTextBlock> Heading;
    UPROPERTY(Transient) TObjectPtr<UTextBlock> Description;
    UPROPERTY(Transient) TObjectPtr<UWidget> BrowseAction;
    EOGPackagedWorldLoadState Observed=EOGPackagedWorldLoadState::Inactive;
    bool bCompact=false;
    FVector2D LastSize=FVector2D::ZeroVector;
};

/** One local presentation consumer. Native streaming retains all ownership. */
UCLASS()
class OFFLINEGAME_API UOGNativeWorldLoadingSubsystem : public UTickableWorldSubsystem
{
    GENERATED_BODY()
public:
    virtual bool ShouldCreateSubsystem(UObject* Outer) const override;
    virtual void Deinitialize() override;
    virtual void Tick(float DeltaSeconds) override;
    virtual TStatId GetStatId() const override
    { RETURN_QUICK_DECLARE_CYCLE_STAT(UOGNativeWorldLoadingSubsystem,STATGROUP_Tickables); }
private:
    UPROPERTY(Transient) TObjectPtr<UOGNativeWorldLoadingWidget> Screen;
    EOGPackagedWorldLoadState Previous=EOGPackagedWorldLoadState::Inactive;
};
