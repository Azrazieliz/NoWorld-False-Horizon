#pragma once

#include "CoreMinimal.h"
#include "Blueprint/UserWidget.h"
#include "OGGate12ExploredMapWidget.generated.h"

/** Local viewport preference only; never geographic discovery or movement. */
struct FOGExploredMapViewState
{
    FVector2D Offset=FVector2D::ZeroVector;
    float Zoom=1.f;
};

/**
 * Live spatial projection of locations ACTUALLY traversed by the World Pawn.
 * No illustrative map pixels, synthetic discovered sites or terrain claims.
 * Zoom/pan is viewport-only; it does not mutate saved gameplay state.
 */
UCLASS()
class OFFLINEGAME_API UOGGate12ExploredMapWidget : public UUserWidget
{
    GENERATED_BODY()
public:
    /** Normalized layout points for the schematic view, never World positions. */
    void SetAtlasConnections(const TArray<FVector2D>& Anchors,const FLinearColor& Ink);
    void SetKnownWorldTrail(
        const TArray<FVector2D>& WorldPoints,
        const FVector2D& ActualPlayerPosition);

    UFUNCTION(BlueprintCallable, Category="OfflineGame|Ruler|Territory")
    void StepZoom(float ZoomFactor);

    UFUNCTION(BlueprintCallable, Category="OfflineGame|Ruler|Territory")
    void RecenterView();
    FOGExploredMapViewState GetViewState() const { return {ViewOffset,Zoom}; }
    void RestoreViewState(const FOGExploredMapViewState& State);

    UFUNCTION(BlueprintPure, Category="OfflineGame|Ruler|Territory")
    bool HasKnownTrail() const { return !KnownTrail.IsEmpty(); }

protected:
    virtual void NativeOnInitialized() override;
    virtual void NativeDestruct() override;
    virtual void NativeOnMouseCaptureLost(const FCaptureLostEvent& Event) override;
    virtual int32 NativePaint(
        const FPaintArgs& Args, const FGeometry& AllottedGeometry,
        const FSlateRect& MyCullingRect,
        FSlateWindowElementList& OutDrawElements,
        int32 LayerId, const FWidgetStyle& InWidgetStyle,
        bool bParentEnabled) const override;
    virtual FReply NativeOnMouseButtonDown(
        const FGeometry& Geometry, const FPointerEvent& Event) override;
    virtual FReply NativeOnMouseMove(
        const FGeometry& Geometry, const FPointerEvent& Event) override;
    virtual FReply NativeOnMouseButtonUp(
        const FGeometry& Geometry, const FPointerEvent& Event) override;
    virtual FReply NativeOnMouseWheel(
        const FGeometry& Geometry, const FPointerEvent& Event) override;
    virtual FReply NativeOnTouchStarted(
        const FGeometry& Geometry, const FPointerEvent& Event) override;
    virtual FReply NativeOnTouchMoved(
        const FGeometry& Geometry, const FPointerEvent& Event) override;
    virtual FReply NativeOnTouchEnded(
        const FGeometry& Geometry, const FPointerEvent& Event) override;

private:
    void ZoomAt(float Factor,const FVector2D& ViewCenter,const FVector2D& From,const FVector2D& To);
    UPROPERTY(Transient)
    TArray<FVector2D> KnownTrail;
    TArray<FVector2D> AtlasAnchors;
    TOptional<FLinearColor> AtlasInk;
    FVector2D KnownPlayer = FVector2D::ZeroVector;
    bool bHasKnownPlayer = false;
    FVector2D ViewOffset = FVector2D::ZeroVector;
    FVector2D LastPointer = FVector2D::ZeroVector;
    float Zoom = 1.f;
    int32 MouseUser = INDEX_NONE;
    int32 MousePointer = INDEX_NONE;
    int32 TouchUser = INDEX_NONE;
    TMap<int32, FVector2D> ActiveTouches;
};
