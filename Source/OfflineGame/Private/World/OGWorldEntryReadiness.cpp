#include "World/OGWorldModeInterfaces.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"

bool FOGWorldEntryReadiness::HasAdmittedSource(UWorld* World)
{
    if (!World) return false;
    for (TActorIterator<AActor> It(World); It; ++It)
        if (IsValid(*It))
            if (const auto* Provider = Cast<IOGWorldEntryProvider>(*It))
                if (Provider->HasAdmittedWorldContent()) return true;
    return false;
}

bool FOGWorldEntryReadiness::HasReadySource(UWorld* World)
{
    if (!World) return false;
    for (TActorIterator<AActor> It(World); It; ++It)
        if (IsValid(*It))
            if (const auto* Provider = Cast<IOGWorldEntryProvider>(*It))
                if (Provider->HasAdmittedWorldContent() &&
                    Provider->IsWorldContentReadyForEntry()) return true;
    return false;
}

bool FOGWorldEntryReadiness::AllowsDevelopmentFixtures()
{
#if UE_BUILD_SHIPPING
    return false;
#else
    return FParse::Param(FCommandLine::Get(), TEXT("FoundationFixtures"));
#endif
}

bool FOGWorldEntryReadiness::CanEnter(UWorld* World)
{
    return World && (HasReadySource(World) || AllowsDevelopmentFixtures());
}
