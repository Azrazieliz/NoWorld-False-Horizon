#pragma once
#include "CoreMinimal.h"
#include "Blueprint/UserWidget.h"
#include "OGGate12GothicChromeWidget.generated.h"

UENUM()
enum class EOGNativeSurface : uint8 { Automatic,Panel,Action,PrimaryAction,Hero,Navigation };
/** Presentation-only transition; never changes widget geometry or hit testing. */
struct OFFLINEGAME_API FOGNativeChromeMotion
{
    float Hover=0.f, Press=0.f, Selection=0.f;
    bool Advance(float Delta,bool bHover,bool bPress,bool bSelection,bool bReducedMotion);
};
/** Native presentation geometry. Original art, hit targets and gameplay stay independent. */
UCLASS()
class OFFLINEGAME_API UOGGate12GothicChromeWidget final : public UUserWidget
{
    GENERATED_BODY()
public:
    void Configure(const FLinearColor& InAccent,int32 InSigilIndex,bool bInSelected);
    void SetSurface(EOGNativeSurface InSurface,bool bInOpaque=true);
protected:
    virtual void NativeOnInitialized() override;
    virtual void NativeTick(const FGeometry&,float) override;
    virtual int32 NativePaint(const FPaintArgs&,const FGeometry&,const FSlateRect&,
        FSlateWindowElementList&,int32,const FWidgetStyle&,bool) const override;
private:
    FLinearColor Accent=FLinearColor(.72f,.62f,.44f,1);
    EOGNativeSurface Surface=EOGNativeSurface::Automatic;
    int32 Sigil=INDEX_NONE;
    bool bSelected=false,bOpaque=false;
    FOGNativeChromeMotion Motion;
    bool bHasPaintState=false,bLastEnabled=true,bLastFocused=false,bLastContrast=false,bLastReduced=false;
    FLinearColor LastMetal=FLinearColor::Transparent,LastRim=FLinearColor::Transparent,
        LastSurface=FLinearColor::Transparent,LastMuted=FLinearColor::Transparent;
    float LastGlow=-1.f,LastBreath=-1.f;
    void ReadControls(bool& bEnabled,bool& bHover,bool& bPressed,bool& bFocused) const;
    float ReadBreath() const;
};
