#include "UI/OGGate12ExploredMapWidget.h"

#include "Blueprint/WidgetTree.h"
#include "Components/Border.h"
#include "Input/Events.h"
#include "Input/Reply.h"
#include "InputCoreTypes.h"
#include "Rendering/DrawElements.h"
#include "Styling/SlateBrush.h"
#include "Brushes/SlateColorBrush.h"
#include "Widgets/SWidget.h"

namespace
{
bool ClipAxis(double Position,double Direction,double Limit,double& Enter,double& Exit)
{
    if (Direction==0) return Position>=0 && Position<=Limit;
    const double AtStart=-Position/Direction,AtEnd=(Limit-Position)/Direction;
    Enter=FMath::Max(Enter,FMath::Min(AtStart,AtEnd));
    Exit=FMath::Min(Exit,FMath::Max(AtStart,AtEnd));
    return Enter<=Exit;
}
bool ClipTrailSegment(const FVector2D& From,const FVector2D& To,const FVector2D& Size,FVector2D& Start,FVector2D& End)
{
    if (From.ContainsNaN() || To.ContainsNaN()) return false;
    const FVector2D Delta=To-From;
    if (Delta.ContainsNaN()) return false;
    double Enter=0,Exit=1;
    if (!ClipAxis(From.X,Delta.X,Size.X,Enter,Exit) || !ClipAxis(From.Y,Delta.Y,Size.Y,Enter,Exit)) return false;
    Start=From+Delta*Enter; End=From+Delta*Exit;
    return !Start.ContainsNaN() && !End.ContainsNaN() && !Start.Equals(End);
}
}

void UOGGate12ExploredMapWidget::NativeOnInitialized()
{
    Super::NativeOnInitialized();
    if (!WidgetTree || WidgetTree->RootWidget) return;
    UBorder* Black = WidgetTree->ConstructWidget<UBorder>(
        UBorder::StaticClass(), TEXT("ExploredWorldTrueBlackMap"));
    Black->SetBrushColor(FLinearColor(.006f,.006f,.010f,1.f));
    WidgetTree->RootWidget = Black;
}

void UOGGate12ExploredMapWidget::NativeDestruct()
{
    MouseUser=MousePointer=TouchUser=INDEX_NONE; ActiveTouches.Reset();
    Super::NativeDestruct();
}

void UOGGate12ExploredMapWidget::NativeOnMouseCaptureLost(const FCaptureLostEvent& Event)
{
    if (Event.UserIndex==MouseUser && Event.PointerIndex==MousePointer) MouseUser=MousePointer=INDEX_NONE;
    if (Event.UserIndex==TouchUser)
    {
        ActiveTouches.Remove(Event.PointerIndex);
        if (ActiveTouches.IsEmpty()) TouchUser=INDEX_NONE;
    }
    Super::NativeOnMouseCaptureLost(Event);
}

void UOGGate12ExploredMapWidget::SetAtlasConnections(const TArray<FVector2D>& Anchors,const FLinearColor& Ink)
{
    AtlasAnchors=Anchors; AtlasInk=Ink;
    SetVisibility(ESlateVisibility::HitTestInvisible);
    InvalidateLayoutAndVolatility();
}

void UOGGate12ExploredMapWidget::SetKnownWorldTrail(
    const TArray<FVector2D>& WorldPoints,
    const FVector2D& ActualPlayerPosition)
{
    KnownTrail = WorldPoints;
    KnownPlayer = ActualPlayerPosition;
    bHasKnownPlayer = true;
    InvalidateLayoutAndVolatility();
}

void UOGGate12ExploredMapWidget::StepZoom(float ZoomFactor)
{
    if (!FMath::IsFinite(ZoomFactor) || ZoomFactor<=0) return;
    Zoom = FMath::Clamp(Zoom * ZoomFactor, .40f, 8.f);
    InvalidateLayoutAndVolatility();
}

void UOGGate12ExploredMapWidget::ZoomAt(float Factor,const FVector2D& ViewCenter,const FVector2D& From,const FVector2D& To)
{
    if (!FMath::IsFinite(Factor) || Factor<=0 || From.ContainsNaN() || To.ContainsNaN()) return;
    const float NewZoom=FMath::Clamp(Zoom*Factor,.40f,8.f);
    ViewOffset=To+(ViewCenter+ViewOffset-From)*(NewZoom/Zoom)-ViewCenter;
    Zoom=NewZoom;
    InvalidateLayoutAndVolatility();
}

void UOGGate12ExploredMapWidget::RecenterView()
{
    ViewOffset = FVector2D::ZeroVector;
    Zoom = 1.f;
    InvalidateLayoutAndVolatility();
}

void UOGGate12ExploredMapWidget::RestoreViewState(const FOGExploredMapViewState& State)
{
    if (!FMath::IsFinite(State.Offset.X) || !FMath::IsFinite(State.Offset.Y) || !FMath::IsFinite(State.Zoom)) return;
    ViewOffset=State.Offset;
    Zoom=FMath::Clamp(State.Zoom,.40f,8.f);
    InvalidateLayoutAndVolatility();
}

int32 UOGGate12ExploredMapWidget::NativePaint(
    const FPaintArgs& Args, const FGeometry& Geometry,
    const FSlateRect& CullingRect, FSlateWindowElementList& DrawElements,
    int32 LayerId, const FWidgetStyle& Style, bool bParentEnabled) const
{
    const int32 Base = Super::NativePaint(
        Args, Geometry, CullingRect, DrawElements, LayerId, Style, bParentEnabled);
    const FVector2D Size = Geometry.GetLocalSize();
    if (Size.ContainsNaN() || Size.X < 32.f || Size.Y < 32.f) return Base;
    if (AtlasInk.IsSet())
    {
        const auto Ink=AtlasInk.GetValue();
        const FVector2D Hub=Size*.5;
        for (int32 Ring=1;Ring<=3;++Ring)
        {
            TArray<FVector2D> Arc;
            for (int32 I=0;I<=96;++I)
            {
                const double Angle=2.0*PI*I/96.0;
                Arc.Add(Hub+FVector2D(FMath::Cos(Angle),FMath::Sin(Angle))*Size*(.15*Ring));
            }
            FSlateDrawElement::MakeLines(DrawElements,Base+1,Geometry.ToPaintGeometry(),Arc,
                ESlateDrawEffect::None,FLinearColor(Ink.R,Ink.G,Ink.B,.17f),true,1.f);
        }
        for (const auto& Anchor:AtlasAnchors)
        {
            const FVector2D End=Anchor*Size, Knot=Hub+(End-Hub)*.5;
            FSlateDrawElement::MakeLines(DrawElements,Base+2,Geometry.ToPaintGeometry(),{Hub,End},
                ESlateDrawEffect::None,FLinearColor(Ink.R,Ink.G,Ink.B,.7f),true,1.6f);
            FSlateDrawElement::MakeLines(DrawElements,Base+3,Geometry.ToPaintGeometry(),
                {Knot+FVector2D(0,-5),Knot+FVector2D(5,0),Knot+FVector2D(0,5),Knot+FVector2D(-5,0),Knot+FVector2D(0,-5)},
                ESlateDrawEffect::None,Ink,true,1.4f);
        }
        return Base+3;
    }
    const FVector2D Center = Size * .5f + ViewOffset;
    // Geographic content is unknown until actually discovered. Render only
    // a nonsemantic projected coordinate grid, not fabricated continents,
    // locations, ownership or a baked concept-map screenshot.
    const float Spacing = FMath::Max(36.f, 106.f * Zoom);
    const FLinearColor GridInk(.42f,.40f,.49f,.67f);
    for (double X = FMath::Fmod(Center.X,static_cast<double>(Spacing)); X <= Size.X; X += Spacing)
    {
        FSlateDrawElement::MakeLines(DrawElements,Base+1,
            Geometry.ToPaintGeometry(),
            {FVector2D(X,0.f),FVector2D(X,Size.Y)},
            ESlateDrawEffect::None,GridInk,true,.7f);
    }
    for (double Y = FMath::Fmod(Center.Y,static_cast<double>(Spacing)); Y <= Size.Y; Y += Spacing)
    {
        FSlateDrawElement::MakeLines(DrawElements,Base+1,
            Geometry.ToPaintGeometry(),
            {FVector2D(0.f,Y),FVector2D(Size.X,Y)},
            ESlateDrawEffect::None,GridInk,true,.7f);
    }
    if (KnownTrail.IsEmpty() && !bHasKnownPlayer) return Base+1;
    const float WorldToPixel = FMath::Min(Size.X,Size.Y) * Zoom / 10000.f;
    TArray<FVector2D> Points;
    Points.Reserve(KnownTrail.Num());
    const auto Flush=[&]
    {
        if (Points.Num()>=2)
            FSlateDrawElement::MakeLines(DrawElements,Base+1,Geometry.ToPaintGeometry(),Points,
                ESlateDrawEffect::None,FLinearColor(.73f,.69f,.81f,.90f),true,1.75f);
        Points.Reset();
    };
    TOptional<FVector2D> Previous;
    for (const FVector2D& Location : KnownTrail)
    {
        const FVector2D Screen(
            Center.X + (Location.X - KnownPlayer.X) * WorldToPixel,
            Center.Y - (Location.Y - KnownPlayer.Y) * WorldToPixel);
        FVector2D Start,End;
        if (Previous && ClipTrailSegment(Previous.GetValue(),Screen,Size,Start,End))
        {
            if (!Points.IsEmpty() && !Points.Last().Equals(Start)) Flush();
            if (Points.IsEmpty()) Points.Add(Start);
            Points.Add(End);
        }
        else Flush();
        Previous=Screen;
    }
    Flush();
    // Only the actual current player position is used as a center marker.
    static const FSlateColorBrush CurrentMarker(
        FLinearColor(.87f,.78f,.54f,1.f));
    if (bHasKnownPlayer && Center.X>=0 && Center.X<=Size.X && Center.Y>=0 && Center.Y<=Size.Y)
    {
        const FVector2D MarkerSize(8.f,8.f);
        FSlateDrawElement::MakeBox(
            DrawElements, Base+2,
            Geometry.ToPaintGeometry(
                FVector2f(MarkerSize),
                FSlateLayoutTransform(FVector2f(Center - MarkerSize*.5f))),
            &CurrentMarker, ESlateDrawEffect::None);
    }
    return Base+2;
}

FReply UOGGate12ExploredMapWidget::NativeOnMouseButtonDown(
    const FGeometry&, const FPointerEvent& Event)
{
    const auto Slate=GetCachedWidget();
    if (!Slate.IsValid() || Event.IsTouchEvent() || !ActiveTouches.IsEmpty() || MouseUser!=INDEX_NONE ||
        Event.GetEffectingButton()!=EKeys::LeftMouseButton) return FReply::Unhandled();
    MouseUser=Event.GetUserIndex(); MousePointer=Event.GetPointerIndex();
    LastPointer=Event.GetScreenSpacePosition();
    return FReply::Handled().CaptureMouse(Slate.ToSharedRef());
}
FReply UOGGate12ExploredMapWidget::NativeOnMouseMove(
    const FGeometry& Geometry, const FPointerEvent& Event)
{
    if (Event.IsTouchEvent() || Event.GetUserIndex()!=MouseUser || Event.GetPointerIndex()!=MousePointer)
        return FReply::Unhandled();
    const FVector2D Current=Event.GetScreenSpacePosition();
    ViewOffset+=FVector2D(Geometry.AbsoluteToLocal(Current))-FVector2D(Geometry.AbsoluteToLocal(LastPointer));
    LastPointer=Current;
    InvalidateLayoutAndVolatility();
    return FReply::Handled();
}
FReply UOGGate12ExploredMapWidget::NativeOnMouseButtonUp(
    const FGeometry&,const FPointerEvent& Event)
{
    if (Event.IsTouchEvent() || Event.GetEffectingButton()!=EKeys::LeftMouseButton ||
        Event.GetUserIndex()!=MouseUser || Event.GetPointerIndex()!=MousePointer) return FReply::Unhandled();
    MouseUser=MousePointer=INDEX_NONE;
    return FReply::Handled().ReleaseMouseCapture();
}
FReply UOGGate12ExploredMapWidget::NativeOnMouseWheel(
    const FGeometry& Geometry, const FPointerEvent& Event)
{
    if (!FMath::IsFinite(Event.GetWheelDelta()) || Event.GetWheelDelta()==0) return FReply::Unhandled();
    const FVector2D Focus=Geometry.AbsoluteToLocal(Event.GetScreenSpacePosition());
    ZoomAt(Event.GetWheelDelta()>0.f?1.25f:.8f,FVector2D(Geometry.GetLocalSize())*.5,Focus,Focus);
    return FReply::Handled();
}
FReply UOGGate12ExploredMapWidget::NativeOnTouchStarted(
    const FGeometry&,const FPointerEvent& Event)
{
    const auto Slate=GetCachedWidget();
    if (!Slate.IsValid() || MouseUser!=INDEX_NONE || (TouchUser!=INDEX_NONE && TouchUser!=Event.GetUserIndex()) ||
        ActiveTouches.Num()>=2) return FReply::Unhandled();
    TouchUser=Event.GetUserIndex(); ActiveTouches.Add(Event.GetPointerIndex(),Event.GetScreenSpacePosition());
    return FReply::Handled().CaptureMouse(Slate.ToSharedRef());
}
FReply UOGGate12ExploredMapWidget::NativeOnTouchMoved(
    const FGeometry& Geometry,const FPointerEvent& Event)
{
    if (Event.GetUserIndex()!=TouchUser) return FReply::Unhandled();
    FVector2D* Prior=ActiveTouches.Find(Event.GetPointerIndex());
    if (!Prior) return FReply::Unhandled();
    const FVector2D Point=Event.GetScreenSpacePosition();
    const FVector2D Current=Geometry.AbsoluteToLocal(Point),Previous=Geometry.AbsoluteToLocal(*Prior);
    if (ActiveTouches.Num()==2)
    {
        for (const TPair<int32,FVector2D>& Other : ActiveTouches)
        {
            if (Other.Key==Event.GetPointerIndex()) continue;
            const FVector2D Anchor=Geometry.AbsoluteToLocal(Other.Value);
            const double Before=FVector2D::Distance(Previous,Anchor),After=FVector2D::Distance(Current,Anchor);
            const float Factor=Before>8.0 && After>8.0?static_cast<float>(FMath::Clamp(After/Before,.66,1.5)):1.f;
            ZoomAt(Factor,FVector2D(Geometry.GetLocalSize())*.5,(Previous+Anchor)*.5,(Current+Anchor)*.5);
            break;
        }
    }
    else if (ActiveTouches.Num()==1)
    {
        ViewOffset+=Current-Previous;
        InvalidateLayoutAndVolatility();
    }
    *Prior=Point;
    return FReply::Handled();
}
FReply UOGGate12ExploredMapWidget::NativeOnTouchEnded(
    const FGeometry&,const FPointerEvent& Event)
{
    if (Event.GetUserIndex()!=TouchUser || !ActiveTouches.Remove(Event.GetPointerIndex())) return FReply::Unhandled();
    if (ActiveTouches.IsEmpty()) TouchUser=INDEX_NONE;
    return FReply::Handled().ReleaseMouseCapture();
}
