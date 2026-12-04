#include "World/OGStartingRegionPresentation.h"

#include "GameFramework/PlayerController.h"
#include "UI/OGUrgentReportWidget.h"

void AOGWorldPresentationHud::SynchronizeUrgentReportOverlay(bool bShow)
{
    if (!bShow || !PlayerOwner || !PlayerOwner->IsLocalController() || !PlayerOwner->GetLocalPlayer())
    {
        DismissNativeWidget(UrgentReportOverlay);
        return;
    }
    if (!UrgentReportOverlay)
        UrgentReportOverlay = CreateWidget<UOGUrgentReportWidget>(PlayerOwner);
    PresentNativeWidget(UrgentReportOverlay, 205);
}
