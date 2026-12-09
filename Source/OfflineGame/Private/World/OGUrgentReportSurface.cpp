#include "World/OGStartingRegionPresentation.h"

#include "GameFramework/PlayerController.h"
#include "UI/OGUrgentReportWidget.h"

void AOGWorldPresentationHud::SynchronizeUrgentReportOverlay(bool bShow)
{
    if (!bShow || !PlayerOwner || !PlayerOwner->IsLocalController() || !PlayerOwner->GetLocalPlayer())
    {
        if (UrgentReportOverlay && UrgentReportOverlay->IsInViewport()) UrgentReportOverlay->RemoveFromParent();
        return;
    }
    if (!UrgentReportOverlay)
        UrgentReportOverlay = CreateWidget<UOGUrgentReportWidget>(PlayerOwner,UOGUrgentReportWidget::StaticClass());
    if (UrgentReportOverlay && !UrgentReportOverlay->IsInViewport()) UrgentReportOverlay->AddToViewport(205);
}
