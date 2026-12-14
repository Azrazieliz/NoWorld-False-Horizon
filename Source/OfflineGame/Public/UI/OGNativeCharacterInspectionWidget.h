#pragma once

#include "CoreMinimal.h"
#include "Blueprint/UserWidget.h"
#include "Styling/SlateBrush.h"
#include "OGNativeCharacterInspectionWidget.generated.h"

class AOGGate12CharacterPreviewStage;
class UImage;

/** Mouse, touch/pinch, and gamepad inspection of the same source-backed preview.
 * Does not move the gameplay body, change appearance, or own the gameplay camera. */
UCLASS()
class OFFLINEGAME_API UOGNativeCharacterInspectionWidget : public UUserWidget
{
    GENERATED_BODY()
public:
    void BindPreview(AOGGate12CharacterPreviewStage* InStage,const FSlateBrush& Brush);
    void WithdrawPreview();
protected:
    virtual void NativeOnInitialized() override;
    virtual void NativeDestruct() override;
    virtual void NativeTick(const FGeometry&,float) override;
    virtual FReply NativeOnMouseButtonDown(const FGeometry&,const FPointerEvent&) override;
    virtual FReply NativeOnMouseButtonUp(const FGeometry&,const FPointerEvent&) override;
    virtual FReply NativeOnMouseMove(const FGeometry&,const FPointerEvent&) override;
    virtual FReply NativeOnMouseWheel(const FGeometry&,const FPointerEvent&) override;
    virtual FReply NativeOnMouseButtonDoubleClick(const FGeometry&,const FPointerEvent&) override;
    virtual FReply NativeOnTouchStarted(const FGeometry&,const FPointerEvent&) override;
    virtual FReply NativeOnTouchMoved(const FGeometry&,const FPointerEvent&) override;
    virtual FReply NativeOnTouchEnded(const FGeometry&,const FPointerEvent&) override;
    virtual FReply NativeOnKeyDown(const FGeometry&,const FKeyEvent&) override;
    virtual void NativeOnMouseCaptureLost(const FCaptureLostEvent&) override;
private:
    FReply BeginPointer(const FGeometry&,const FPointerEvent&);
    FReply MovePointer(const FGeometry&,const FPointerEvent&);
    FReply EndPointer(const FGeometry&,const FPointerEvent&);
    void ResetPointerOwnership();
    float PinchDistance() const;
    UPROPERTY(Transient) TObjectPtr<UImage> Image;
    TWeakObjectPtr<AOGGate12CharacterPreviewStage> Stage;
    TMap<int32,FVector2D> Pointers;
    int32 PointerUser=INDEX_NONE, LastTapUser=INDEX_NONE;
    bool bTouchOwned=false, bGestureMoved=false;
    FVector2D GestureStart=FVector2D::ZeroVector, LastTap=FVector2D::ZeroVector;
    double LastTapAt=-1.0;
};
