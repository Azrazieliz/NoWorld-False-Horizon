#include "World/OGStartingRegionPresentation.h"

#include "Blueprint/UserWidget.h"
#include "Engine/GameInstance.h"
#include "Runtime/OGImmersivePresentationSubsystem.h"

namespace
{
UOGImmersivePresentationSubsystem* ImmersiveFor(const AOGWorldPresentationHud& Hud)
{
    UGameInstance* Game = Hud.GetGameInstance();
    return Game ? Game->GetSubsystem<UOGImmersivePresentationSubsystem>() : nullptr;
}
}

void AOGWorldPresentationHud::PresentNativeWidget(UUserWidget* Widget, int32 ZOrder)
{
    if (!Widget) return;
    if (auto* VR = ImmersiveFor(*this); VR && VR->PresentWidget(Widget, ZOrder)) return;
    if (!Widget->IsInViewport()) Widget->AddToViewport(ZOrder);
}

void AOGWorldPresentationHud::DismissNativeWidget(UUserWidget* Widget)
{
    if (!Widget) return;
    if (auto* VR = ImmersiveFor(*this)) VR->DismissWidget(Widget);
    if (Widget->IsInViewport() || Widget->GetParent()) Widget->RemoveFromParent();
}

bool AOGWorldPresentationHud::IsNativeWidgetPresented(const UUserWidget* Widget) const
{
    if (!Widget) return false;
    const auto* VR = ImmersiveFor(*this);
    return VR && VR->IsImmersive() ? VR->IsWidgetPresented(Widget) : Widget->IsInViewport();
}
