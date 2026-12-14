#include "UI/OGNativeCharacterInspectionWidget.h"
#include "UI/OGGate12CharacterPreviewStage.h"
#include "Blueprint/WidgetTree.h"
#include "Components/Image.h"
#include "InputCoreTypes.h"
#include "HAL/PlatformTime.h"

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
    if (!IsValid(InStage) || !Image) { WithdrawPreview(); return; }
    Stage=InStage; ResetPointerOwnership(); LastTapAt=-1.0; LastTapUser=INDEX_NONE;
    Image->SetBrush(Brush);
    SetVisibility(ESlateVisibility::Visible);
}
void UOGNativeCharacterInspectionWidget::WithdrawPreview()
{
    ResetPointerOwnership(); LastTapAt=-1.0; LastTapUser=INDEX_NONE;
    Stage.Reset();
    SetVisibility(ESlateVisibility::Hidden);
    if (Image) Image->SetBrush(FSlateBrush());
}
void UOGNativeCharacterInspectionWidget::ResetPointerOwnership()
{
    Pointers.Reset(); PointerUser=INDEX_NONE; bTouchOwned=false; bGestureMoved=false;
}
void UOGNativeCharacterInspectionWidget::NativeDestruct()
{
    WithdrawPreview();
    Super::NativeDestruct();
}
void UOGNativeCharacterInspectionWidget::NativeTick(const FGeometry& Geometry,float Delta)
{
    Super::NativeTick(Geometry,Delta);
    if (!Stage.IsValid()) { WithdrawPreview(); return; }
    if (Geometry.GetLocalSize().Y>UE_SMALL_NUMBER)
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
    const auto Slate=GetCachedWidget();
    if (!Stage.IsValid() || !Slate.IsValid()) return FReply::Unhandled();
    const FVector2D Position=Geometry.AbsoluteToLocal(Event.GetScreenSpacePosition());
    if (Position.ContainsNaN()) return FReply::Unhandled();
    if (!Pointers.IsEmpty() && (PointerUser!=Event.GetUserIndex() ||
        bTouchOwned!=Event.IsTouchEvent() || !bTouchOwned || Pointers.Num()>=2 ||
        Pointers.Contains(Event.GetPointerIndex()))) return FReply::Handled();
    if (Pointers.IsEmpty())
    {
        PointerUser=Event.GetUserIndex(); bTouchOwned=Event.IsTouchEvent();
        bGestureMoved=false; GestureStart=Position;
    }
    else
    {
        bGestureMoved=true; LastTapAt=-1.0;
    }
    Pointers.Add(Event.GetPointerIndex(),Position);
    return FReply::Handled().CaptureMouse(Slate.ToSharedRef()).SetUserFocus(Slate.ToSharedRef());
}
FReply UOGNativeCharacterInspectionWidget::MovePointer(const FGeometry& Geometry,const FPointerEvent& Event)
{
    if (PointerUser!=Event.GetUserIndex() || bTouchOwned!=Event.IsTouchEvent()) return FReply::Unhandled();
    auto* Previous=Pointers.Find(Event.GetPointerIndex());
    if (!Stage.IsValid()||!Previous) return FReply::Unhandled();
    const float Before=PinchDistance();
    const FVector2D Position=Geometry.AbsoluteToLocal(Event.GetScreenSpacePosition());
    if (Position.ContainsNaN()) return FReply::Handled();
    const FVector2D Delta=Position-*Previous;
    *Previous=Position;
    bGestureMoved |= FVector2D::DistSquared(Position,GestureStart)>FMath::Square(12.0);
    const float After=PinchDistance();
    if (Pointers.Num()==2)
    {
        if (Before>4.f && After>4.f)
            Stage->ZoomInspection(FMath::Log2(FMath::Clamp(After/Before,.5f,2.f)));
    }
    else if (Pointers.Num()==1 && bGestureMoved)
    {
        const FVector2D Size=Geometry.GetLocalSize();
        if (Size.X>0.f&&Size.Y>0.f)
            Stage->OrbitInspection(FVector2D(FMath::Clamp(Delta.X/Size.X,-1.0,1.0),
                FMath::Clamp(Delta.Y/Size.Y,-1.0,1.0)));
    }
    return FReply::Handled();
}
FReply UOGNativeCharacterInspectionWidget::EndPointer(const FGeometry& Geometry,const FPointerEvent& Event)
{
    if (PointerUser!=Event.GetUserIndex() || bTouchOwned!=Event.IsTouchEvent() ||
        !Pointers.Remove(Event.GetPointerIndex())) return FReply::Unhandled();
    if (!Pointers.IsEmpty()) return FReply::Handled();
    const FVector2D End=Geometry.AbsoluteToLocal(Event.GetScreenSpacePosition());
    if (Stage.IsValid() && bTouchOwned && !bGestureMoved && !End.ContainsNaN() &&
        FVector2D::DistSquared(End,GestureStart)<=FMath::Square(12.0))
    {
        const double Now=FPlatformTime::Seconds();
        if (LastTapUser==PointerUser && LastTapAt>=0.0 && Now-LastTapAt<=.35 &&
            FVector2D::DistSquared(End,LastTap)<=FMath::Square(24.0))
        {
            Stage->ResetInspection(); LastTapAt=-1.0; LastTapUser=INDEX_NONE;
        }
        else { LastTap=End; LastTapAt=Now; LastTapUser=PointerUser; }
    }
    else { LastTapAt=-1.0; LastTapUser=INDEX_NONE; }
    ResetPointerOwnership();
    return FReply::Handled().ReleaseMouseCapture();
}
FReply UOGNativeCharacterInspectionWidget::NativeOnMouseButtonDown(const FGeometry& G,const FPointerEvent& E)
{ return E.GetEffectingButton()==EKeys::LeftMouseButton?BeginPointer(G,E):Super::NativeOnMouseButtonDown(G,E); }
FReply UOGNativeCharacterInspectionWidget::NativeOnMouseButtonUp(const FGeometry& G,const FPointerEvent& E)
{ return E.GetEffectingButton()==EKeys::LeftMouseButton?EndPointer(G,E):Super::NativeOnMouseButtonUp(G,E); }
FReply UOGNativeCharacterInspectionWidget::NativeOnMouseMove(const FGeometry& G,const FPointerEvent& E) { return MovePointer(G,E); }
FReply UOGNativeCharacterInspectionWidget::NativeOnTouchStarted(const FGeometry& G,const FPointerEvent& E) { return BeginPointer(G,E); }
FReply UOGNativeCharacterInspectionWidget::NativeOnTouchMoved(const FGeometry& G,const FPointerEvent& E) { return MovePointer(G,E); }
FReply UOGNativeCharacterInspectionWidget::NativeOnTouchEnded(const FGeometry& G,const FPointerEvent& E) { return EndPointer(G,E); }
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
{
    if (Event.UserIndex==PointerUser && Pointers.Contains(Event.PointerIndex))
    { ResetPointerOwnership(); LastTapAt=-1.0; LastTapUser=INDEX_NONE; }
    Super::NativeOnMouseCaptureLost(Event);
}
