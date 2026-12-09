#include "OfflineGame.h"
#include "Modules/ModuleManager.h"
#include "Combat/OGLuminousBattleCommandProvider.h"

DEFINE_LOG_CATEGORY(LogOfflineGame);

class FOfflineGameModule final : public FDefaultGameModuleImpl
{
    bool bLegacyCommandsRegistered=false;
public:
    void StartupModule() override
    {
        FDefaultGameModuleImpl::StartupModule();
        bLegacyCommandsRegistered=RegisterLuminousBattleCommandProviders();
        if (!bLegacyCommandsRegistered)
            UE_LOG(LogOfflineGame,Error,TEXT("Could not register the legacy native command projection."));
    }
    void ShutdownModule() override
    {
        if (bLegacyCommandsRegistered) UnregisterLuminousBattleCommandProviders();
        FDefaultGameModuleImpl::ShutdownModule();
    }
};

IMPLEMENT_PRIMARY_GAME_MODULE(FOfflineGameModule, OfflineGame, "OfflineGame");
