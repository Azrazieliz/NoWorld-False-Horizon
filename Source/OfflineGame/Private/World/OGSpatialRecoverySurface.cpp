#include "World/OGStartingRegionPresentation.h"

#include "Blueprint/UserWidget.h"
#include "GameFramework/PlayerController.h"
#include "UI/OGNativeRecoveryWidget.h"

bool AOGWorldPresentationHud::SynchronizeSpatialRecovery(bool bShow)
{
    if (!bShow || FoundationSurface != TEXT("ruler"))
    {
        if (NativeRecoveryWidget)
        {
            DismissNativeWidget(NativeRecoveryWidget);
            PendingBackupRestoreId.Reset();
        }
        return false;
    }
    if (!PlayerOwner || !PlayerOwner->IsLocalController() || !PlayerOwner->GetLocalPlayer()) return false;
    if (!NativeRecoveryWidget)
    {
        NativeRecoveryWidget = CreateWidget<UOGNativeRecoveryWidget>(PlayerOwner);
        if (!NativeRecoveryWidget) return false;
        NativeRecoveryWidget->BindHud(this);
    }
    PresentNativeWidget(NativeRecoveryWidget, 135);
    return IsNativeWidgetPresented(NativeRecoveryWidget);
}
