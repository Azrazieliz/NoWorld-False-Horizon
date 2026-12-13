#include "UI/OGGate12GothicChromeWidget.h"
#include "UI/OGReactiveUiSubsystem.h"
#include "Blueprint/WidgetTree.h"
#include "Components/Border.h"
#include "Components/Button.h"
#include "Components/PanelWidget.h"
#include "Rendering/DrawElements.h"
#include "Widgets/SWidget.h"

bool FOGNativeChromeMotion::Advance(float Delta,bool bHover,bool bPress,bool bSelection,bool bReducedMotion)
{
    if (!FMath::IsFinite(Delta)||Delta<0.f) return false;
    bool Changed=false;
    const auto Move=[&](float& Value,bool Target,float Rate)
    {
        const float Goal=Target?1.f:0.f;
        float Next=bReducedMotion?Goal:FMath::Lerp(Value,Goal,1.f-FMath::Exp(-Rate*FMath::Min(Delta,.1f)));
        if (FMath::Abs(Next-Goal)<.003f) Next=Goal;
        Changed|=Next!=Value; Value=Next;
    };
    Move(Hover,bHover,16.f); Move(Press,bPress,32.f); Move(Selection,bSelection,12.f);
    return Changed;
}
void UOGGate12GothicChromeWidget::ReadControls(bool& Enabled,bool& Hover,bool& Pressed,bool& Focused) const
{
    if (auto* Parent=Cast<UPanelWidget>(GetParent()))
        for (int32 I=0;I<Parent->GetChildrenCount();++I)
            if (auto* Button=Cast<UButton>(Parent->GetChildAt(I)))
            {
                Enabled&=Button->GetIsEnabled(); Hover|=Button->IsHovered();
                Focused|=Button->HasKeyboardFocus(); Pressed|=Button->IsPressed();
            }
    if (!Enabled) Hover=Pressed=Focused=false;
}
float UOGGate12GothicChromeWidget::ReadBreath() const
{
    const auto* Driver=UOGReactiveUiSubsystem::Find(this);
    if (!Driver||Driver->IsMotionReduced()||Driver->IsHighContrast()||!bSelected) return 1.f;
    // Quantise only decorative luminance, not input or animation time.
    return FMath::RoundToFloat((.96f+.04f*FMath::Sin(Driver->GetEffectPhase()))*128.f)/128.f;
}

void UOGGate12GothicChromeWidget::NativeOnInitialized()
{
    Super::NativeOnInitialized();
    if (!WidgetTree||WidgetTree->RootWidget) return;
    auto* Root=WidgetTree->ConstructWidget<UBorder>();
    Root->SetBrushColor(FLinearColor::Transparent); WidgetTree->RootWidget=Root;
    SetVisibility(ESlateVisibility::HitTestInvisible);
}
void UOGGate12GothicChromeWidget::NativeTick(const FGeometry& Geometry,float Delta)
{
    Super::NativeTick(Geometry,Delta);
    // Paint-only changes preserve every real widget, hitbox, focus and scroll position.
    bool Enabled=true,Hover=false,Pressed=false,Focused=false;
    ReadControls(Enabled,Hover,Pressed,Focused);
    const auto* Driver=UOGReactiveUiSubsystem::Find(this);
    const FOGReactiveUiPalette Palette=Driver?Driver->GetPalette():FOGReactiveUiPalette();
    const auto Metal=Driver?Driver->AccentFor(Accent,.85f):Accent;
    const bool Reduced=Driver&&Driver->IsMotionReduced(),Contrast=Driver&&Driver->IsHighContrast();
    const float Breath=ReadBreath();
    const bool Animated=Motion.Advance(Delta,Hover||Focused,Pressed,bSelected,Reduced);
    const bool Changed=Animated||!bHasPaintState||Enabled!=bLastEnabled||Focused!=bLastFocused||
        Contrast!=bLastContrast||Reduced!=bLastReduced||!Metal.Equals(LastMetal,.001f)||
        !Palette.Rim.Equals(LastRim,.001f)||!Palette.Surface.Equals(LastSurface,.001f)||
        !Palette.Muted.Equals(LastMuted,.001f)||!FMath::IsNearlyEqual(Palette.Glow,LastGlow,.001f)||Breath!=LastBreath;
    if (Changed)
    {
        bHasPaintState=true; bLastEnabled=Enabled; bLastFocused=Focused; bLastContrast=Contrast; bLastReduced=Reduced;
        LastMetal=Metal; LastRim=Palette.Rim; LastSurface=Palette.Surface; LastMuted=Palette.Muted;
        LastGlow=Palette.Glow; LastBreath=Breath;
        if (auto Cached=GetCachedWidget();Cached.IsValid()) Cached->Invalidate(EInvalidateWidgetReason::Paint);
    }
}
void UOGGate12GothicChromeWidget::Configure(const FLinearColor& Color,int32 Index,bool Selected)
{
    Accent=Color; Sigil=Index; bSelected=Selected; InvalidateLayoutAndVolatility();
}
void UOGGate12GothicChromeWidget::SetSurface(EOGNativeSurface Kind,bool Opaque)
{
    Surface=Kind; bOpaque=Opaque; InvalidateLayoutAndVolatility();
}
int32 UOGGate12GothicChromeWidget::NativePaint(const FPaintArgs& Args,const FGeometry& Geometry,
    const FSlateRect& Clip,FSlateWindowElementList& Elements,int32 Layer,const FWidgetStyle& Style,bool Enabled) const
{
    const int32 Base=Super::NativePaint(Args,Geometry,Clip,Elements,Layer,Style,Enabled);
    const FVector2D Size=Geometry.GetLocalSize(); const float W=Size.X,H=Size.Y;
    if (W<16||H<16) return Base;
    const auto* Driver=UOGReactiveUiSubsystem::Find(this);
    FOGReactiveUiPalette Palette=Driver?Driver->GetPalette():FOGReactiveUiPalette();
    auto Metal=Driver?Driver->AccentFor(Accent,.85f):Accent;
    const bool Contrast=Driver&&Driver->IsHighContrast();
    if (Contrast)
    {
        Metal=FLinearColor::White; Palette.Surface=FLinearColor(.005f,.008f,.012f,1.f);
        Palette.Rim=FLinearColor(.75f,.78f,.82f,1.f); Palette.Muted=FLinearColor(.86f,.88f,.90f,1.f);
        Palette.Glow=0.f;
    }
    bool Hover=false,Pressed=false,Focused=false;
    ReadControls(Enabled,Hover,Pressed,Focused);
    const bool Snap=!bHasPaintState||(Driver&&Driver->IsMotionReduced());
    const float Interaction=Snap?((Hover||Focused)?1.f:0.f):Motion.Hover;
    const float Depression=Snap?(Pressed?1.f:0.f):Motion.Press;
    const float Selected=Snap?(bSelected?1.f:0.f):Motion.Selection;
    const float Active=FMath::Max(Interaction,Selected);
    const float Opacity=Enabled?1.f:(Contrast?.65f:.38f);
    EOGNativeSurface Kind=Surface;
    if (Kind==EOGNativeSurface::Automatic)
        Kind=Sigil!=INDEX_NONE?EOGNativeSurface::Navigation:H<W*.42f?EOGNativeSurface::Action:EOGNativeSurface::Hero;
    const bool Primary=Kind==EOGNativeSurface::PrimaryAction;
    const bool Action=Primary||Kind==EOGNativeSurface::Action;
    const bool bNavigationSurface=Kind==EOGNativeSurface::Navigation;
    const float Breath=ReadBreath();
    const auto SurfaceInk=FMath::Lerp(Palette.Surface,Metal,FMath::Lerp(Primary?.085f:.015f,
        .13f,Depression)+(Primary?.0f:.035f)*Active*(1.f-Depression));
    auto Gradient=[&](FLinearColor Top,FLinearColor Bottom)
    {
        TArray<FSlateGradientStop> Stops;
        Stops.Emplace(FVector2D(0,0),Top); Stops.Emplace(FVector2D(0,H),Bottom);
        FSlateDrawElement::MakeGradient(Elements,Base+1,Geometry.ToPaintGeometry(),Stops,Orient_Vertical);
    };
    if (bOpaque)
    {
        auto Top=SurfaceInk; Top.A=(Action?.97f:.94f)*Opacity;
        auto Bottom=FMath::Lerp(SurfaceInk,FLinearColor::Black,.36f); Bottom.A=Top.A;
        Gradient(Top,Bottom);
    }
    else Gradient(FLinearColor(.07f,.07f,.09f,.045f),FLinearColor(0,0,0,.12f));
    auto Line=[&](float X,float Y,float X2,float Y2,FLinearColor Color,float Width=1.f)
    {
        Color.A*=Opacity;
        TArray<FVector2D,TInlineAllocator<2>> Vertices; Vertices.Add(FVector2D(X,Y));Vertices.Add(FVector2D(X2,Y2));
        // MakeLines takes a standard TArray; two points, no custom Slate resource or texture.
        TArray<FVector2D> Points; Points.Append(Vertices.GetData(),2);
        FSlateDrawElement::MakeLines(Elements,Base+3,Geometry.ToPaintGeometry(),Points,ESlateDrawEffect::None,Color,true,Width);
    };
    auto Rim=FMath::Lerp(Palette.Rim,Metal,FMath::Lerp(Primary?.5f:.12f,.72f,Active));
    Rim.A=Contrast?1.f:FMath::Lerp(.48f,.85f,Active);
    auto Bright=Metal; Bright.A=(Contrast?1.f:FMath::Lerp(Primary?.72f:.4f,.9f,Active))*Breath;
    const float Cut=FMath::Min(9.f,H*.12f);
    if (bNavigationSurface)
    {
        Line(8,1,W-8,1,FLinearColor(Palette.Rim.R,Palette.Rim.G,Palette.Rim.B,.28f));
        if (Selected>0.f||bSelected)
        {
            auto Marker=Bright; Marker.A*=FMath::Max(Selected,bSelected?.25f:0.f);
            const float Reach=W*FMath::Lerp(.12f,.22f,Selected);
            Line(W*.5f-Reach,2,W*.5f+Reach,2,Marker,2.f);
            Line(W*.38f,H-3,W*.62f,H-3,Marker,2.f);
        }
    }
    else
    {
        Line(Cut,1,W-1,1,Rim); Line(W-1,1,W-1,H-Cut,Rim);
        Line(W-1,H-Cut,W-Cut,H-1,Rim); Line(W-Cut,H-1,1,H-1,Rim);
        Line(1,H-1,1,Cut,Rim); Line(1,Cut,Cut,1,Rim);
        // Fine inset engraving and a restrained inlaid metal edge.
        Line(Cut+3,3,FMath::Min(W*.27f,110.f),3,Bright);
        if (Kind==EOGNativeSurface::Hero || (Kind==EOGNativeSurface::Panel && W>210 && H>96))
        {
            auto Engraving=Metal; Engraving.A=Kind==EOGNativeSurface::Hero?.36f:.20f;
            const float Reach=FMath::Min(48.f,FMath::Min(W,H)*.17f);
            for (int32 Corner=0;Corner<4;++Corner)
            {
                const float X=Corner%2?W-7:7,Y=Corner/2?H-7:7;
                const float DX=Corner%2?-1.f:1.f,DY=Corner/2?-1.f:1.f;
                const auto Stroke=[&](float A,float B,float C,float D,FLinearColor Color,float Width=1.f)
                { Line(X+A*DX,Y+B*DY,X+C*DX,Y+D*DY,Color,Width); };
                Stroke(0,Reach,0,Reach*.3f,Engraving);
                Stroke(0,Reach*.3f,Reach*.3f,0,Engraving);
                Stroke(Reach*.3f,0,Reach,0,Engraving);
                Stroke(5,Reach*.65f,5,Reach*.34f,Engraving);
                Stroke(5,Reach*.34f,Reach*.34f,5,Engraving);
                Stroke(Reach*.34f,5,Reach*.65f,5,Engraving);
                Stroke(Reach*.24f,Reach*.24f,Reach*.48f,Reach*.24f,Bright);
                Stroke(Reach*.24f,Reach*.24f,Reach*.24f,Reach*.48f,Bright);
            }
        }
        if (Kind==EOGNativeSurface::Hero) Line(W-3,H-Cut-3,W-3,FMath::Max(H*.74f,H-140.f),Bright);
    }
    if (Action&&Primary)
    {
        auto Halo=Metal; Halo.A=.10f*Palette.Glow*Opacity;
        Line(12,H-3,W-12,H-3,Halo,6.f); Line(12,H-2,W-12,H-2,Bright,1.5f);
    }
    if (Focused||Interaction>.003f)
    {
        auto Focus=Metal; Focus.A=Focused?1.f:.8f*Interaction;
        // A shape cue, not colour alone. Keyboard focus is visible immediately.
        Line(5,6,5,H-6,Focus,2.f); Line(W-5,6,W-5,H-6,Focus,2.f);
        if (Focused)
        {
            Line(5,6,13,6,Focus,2.f); Line(W-13,6,W-5,6,Focus,2.f);
            Line(5,H-6,13,H-6,Focus,2.f); Line(W-13,H-6,W-5,H-6,Focus,2.f);
        }
    }
    if (!bNavigationSurface&&bSelected&&W>32.f&&H>24.f)
    {
        auto Mark=Bright; Mark.A*=FMath::Max(.25f,Selected);
        Line(7,H-7,18,H-7,Mark,2.f); Line(7,H-7,7,H-18,Mark,2.f);
    }
    if (bNavigationSurface&&Sigil!=INDEX_NONE)
    {
        const float X=W*.5f,Y=H*.29f,R=FMath::Min(W*.12f,H*.15f);
        auto Icon=FMath::Lerp(FMath::Lerp(Palette.Muted,Metal,.12f),Metal,Active); Icon.A=FMath::Lerp(.7f,1.f,Active);
        const auto S=[&](float A,float B,float C,float D,float Weight=1.35f)
        { Line(X+A*R,Y+B*R,X+C*R,Y+D*R,Icon,Weight); };
        const auto Ring=[&](float CX,float CY,float Radius,int32 Sides=20)
        {
            for (int32 I=0;I<Sides;++I)
            {
                const float A=2.f*PI*I/Sides,B=2.f*PI*(I+1)/Sides;
                S(CX+Radius*FMath::Cos(A),CY+Radius*FMath::Sin(A),
                    CX+Radius*FMath::Cos(B),CY+Radius*FMath::Sin(B));
            }
        };
        switch (Sigil%5)
        {
        case 0: // Home: an arched throne with a three-point crown.
            S(-.86f,.76f,.86f,.76f); S(-.68f,.76f,-.68f,-.12f); S(.68f,.76f,.68f,-.12f);
            S(-.68f,-.12f,0,-.96f); S(0,-.96f,.68f,-.12f); S(-.48f,.22f,-.30f,.42f);
            S(-.30f,.42f,0,.03f); S(0,.03f,.30f,.42f); S(.30f,.42f,.48f,.22f); S(-.48f,.22f,.48f,.22f);
            break;
        case 1: // Characters: individual silhouette framed by an arc.
            Ring(0,-.36f,.35f); S(-.80f,.76f,-.63f,.35f); S(-.63f,.35f,-.30f,.13f);
            S(-.30f,.13f,.30f,.13f); S(.30f,.13f,.63f,.35f); S(.63f,.35f,.80f,.76f); S(-.80f,.76f,.80f,.76f);
            break;
        case 2: // Gacha: a radiant four-point star.
            for (int32 I=0;I<8;++I)
            {
                const float A=PI*.25f*I-PI*.5f,B=A+PI*.25f;
                const float RA=I%2?.28f:.93f,RB=I%2?.93f:.28f;
                S(RA*FMath::Cos(A),RA*FMath::Sin(A),RB*FMath::Cos(B),RB*FMath::Sin(B));
            }
            Ring(0,0,.68f,16); break;
        case 3: // Territory: a compass rose, not an invented map.
            Ring(0,0,.83f); S(0,-1.04f,0,-.62f); S(0,.62f,0,1.04f); S(-1.04f,0,-.62f,0); S(.62f,0,1.04f,0);
            S(0,-.62f,.34f,.34f); S(.34f,.34f,0,.14f); S(0,.14f,-.34f,.34f); S(-.34f,.34f,0,-.62f);
            break;
        case 4: // Records: an open volume and its ruled leaves.
            S(0,-.56f,-.42f,-.76f); S(-.42f,-.76f,-.88f,-.64f); S(-.88f,-.64f,-.88f,.58f);
            S(-.88f,.58f,-.42f,.48f); S(-.42f,.48f,0,.74f); S(0,.74f,.42f,.48f);
            S(.42f,.48f,.88f,.58f); S(.88f,.58f,.88f,-.64f); S(.88f,-.64f,.42f,-.76f); S(.42f,-.76f,0,-.56f);
            S(0,-.56f,0,.74f); S(-.67f,-.32f,-.25f,-.23f); S(-.67f,.02f,-.25f,.11f);
            S(.25f,-.23f,.67f,-.32f); S(.25f,.11f,.67f,.02f); break;
        }
    }
    return Base+3;
}
