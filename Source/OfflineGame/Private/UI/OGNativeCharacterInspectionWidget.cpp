#include "UI/OGNativeCharacterInspectionWidget.h"
#include "UI/OGGate12CharacterPreviewStage.h"
#include "Blueprint/WidgetTree.h"
#include "Components/Image.h"
#include "InputCoreTypes.h"

void UOGNativeCharacterInspectionWidget::NativeOnInitialized()
{
    Super::NativeOnInitialized();
    SetIsFocusable(true);
    Image=WidgetTree->ConstructWidget<UImage>();
    Image->SetVisibility(ESlateVisibility::HitTestInvisible);
    WidgetTree->RootWidget=Image;
    SetToolTipText(NSLOCTEXT("NoWorld","InspectHelp","Drag to turn. Pinch or scroll to zoom. Double-tap to reset."));
}
void UOGNativeCharacterInspectionWidget::BindPreview(AOGGate12CharacterPreviewStage* InStage,const FSlateBrush& Brush)
{
    Stage=InStage; Pointers.Reset();
    if (Image) Image->SetBrush(Brush);
}
void UOGNativeCharacterInspectionWidget::NativeTick(const FGeometry& Geometry,float Delta)
{
    Super::NativeTick(Geometry,Delta);
    if (Stage.IsValid()&&Geometry.GetLocalSize().Y>UE_SMALL_NUMBER)
        Stage->SetInspectionAspect(Geometry.GetLocalSize().X/Geometry.GetLocalSize().Y);
}
float UOGNativeCharacterInspectionWidget::PinchDistance() const
{
    if (Pointers.Num()!=2) return 0.f;
    auto Iterator=Pointers.CreateConstIterator();
    const FVector2D First=Iterator.Value(); ++Iterator;
    return FVector2D::Distance(First,Iterator.Value());
}
FReply UOGNativeCharacterInspectionWidget::BeginPointer(const FGeometry& Geometry,const FPointerEvent& Event)
{
    if (!Stage.IsValid()) return FReply::Unhandled();
    Pointers.Add(Event.GetPointerIndex(),Geometry.AbsoluteToLocal(Event.GetScreenSpacePosition()));
    return FReply::Handled().CaptureMouse(TakeWidget()).SetUserFocus(TakeWidget());
}
FReply UOGNativeCharacterInspectionWidget::MovePointer(const FGeometry& Geometry,const FPointerEvent& Event)
{
    auto* Previous=Pointers.Find(Event.GetPointerIndex());
    if (!Stage.IsValid()||!Previous) return FReply::Unhandled();
    const float Before=PinchDistance();
    const FVector2D Position=Geometry.AbsoluteToLocal(Event.GetScreenSpacePosition());
    const FVector2D Delta=Position-*Previous;
    *Previous=Position;
    const float After=PinchDistance();
    if (Before>UE_SMALL_NUMBER&&After>UE_SMALL_NUMBER)
        Stage->ZoomInspection(FMath::Log2(After/Before));
    else if (Pointers.Num()==1)
    {
        const FVector2D Size=Geometry.GetLocalSize();
        if (Size.X>0.f&&Size.Y>0.f) Stage->OrbitInspection(FVector2D(Delta.X/Size.X,Delta.Y/Size.Y));
    }
    return FReply::Handled();
}
FReply UOGNativeCharacterInspectionWidget::EndPointer(const FPointerEvent& Event)
{
    if (!Pointers.Remove(Event.GetPointerIndex())) return FReply::Unhandled();
    return Pointers.IsEmpty()?FReply::Handled().ReleaseMouseCapture():FReply::Handled();
}
FReply UOGNativeCharacterInspectionWidget::NativeOnMouseButtonDown(const FGeometry& G,const FPointerEvent& E)
{ return E.GetEffectingButton()==EKeys::LeftMouseButton?BeginPointer(G,E):Super::NativeOnMouseButtonDown(G,E); }
FReply UOGNativeCharacterInspectionWidget::NativeOnMouseButtonUp(const FGeometry& G,const FPointerEvent& E)
{ return E.GetEffectingButton()==EKeys::LeftMouseButton?EndPointer(E):Super::NativeOnMouseButtonUp(G,E); }
FReply UOGNativeCharacterInspectionWidget::NativeOnMouseMove(const FGeometry& G,const FPointerEvent& E) { return MovePointer(G,E); }
FReply UOGNativeCharacterInspectionWidget::NativeOnTouchStarted(const FGeometry& G,const FPointerEvent& E) { return BeginPointer(G,E); }
FReply UOGNativeCharacterInspectionWidget::NativeOnTouchMoved(const FGeometry& G,const FPointerEvent& E) { return MovePointer(G,E); }
FReply UOGNativeCharacterInspectionWidget::NativeOnTouchEnded(const FGeometry&,const FPointerEvent& E) { return EndPointer(E); }
FReply UOGNativeCharacterInspectionWidget::NativeOnMouseWheel(const FGeometry& G,const FPointerEvent& E)
{
    if (!Stage.IsValid()) return Super::NativeOnMouseWheel(G,E);
    Stage->ZoomInspection(E.GetWheelDelta()*.15f); return FReply::Handled();
}
FReply UOGNativeCharacterInspectionWidget::NativeOnMouseButtonDoubleClick(const FGeometry&,const FPointerEvent&)
{ if (!Stage.IsValid()) return FReply::Unhandled(); Stage->ResetInspection(); return FReply::Handled(); }
FReply UOGNativeCharacterInspectionWidget::NativeOnKeyDown(const FGeometry& G,const FKeyEvent& E)
{
    if (!Stage.IsValid()) return Super::NativeOnKeyDown(G,E);
    const FKey Key=E.GetKey();
    if (Key==EKeys::Left||Key==EKeys::Gamepad_DPad_Left) Stage->OrbitInspection(FVector2D(-.05f,0));
    else if (Key==EKeys::Right||Key==EKeys::Gamepad_DPad_Right) Stage->OrbitInspection(FVector2D(.05f,0));
    else if (Key==EKeys::Up||Key==EKeys::Gamepad_DPad_Up) Stage->OrbitInspection(FVector2D(0,-.05f));
    else if (Key==EKeys::Down||Key==EKeys::Gamepad_DPad_Down) Stage->OrbitInspection(FVector2D(0,.05f));
    else if (Key==EKeys::Gamepad_LeftShoulder||Key==EKeys::Subtract) Stage->ZoomInspection(-.15f);
    else if (Key==EKeys::Gamepad_RightShoulder||Key==EKeys::Add) Stage->ZoomInspection(.15f);
    else if (Key==EKeys::Home||Key==EKeys::Gamepad_FaceButton_Top) Stage->ResetInspection();
    else return Super::NativeOnKeyDown(G,E);
    return FReply::Handled();
}
void UOGNativeCharacterInspectionWidget::NativeOnMouseCaptureLost(const FCaptureLostEvent& Event)
{ Pointers.Reset(); Super::NativeOnMouseCaptureLost(Event); }
