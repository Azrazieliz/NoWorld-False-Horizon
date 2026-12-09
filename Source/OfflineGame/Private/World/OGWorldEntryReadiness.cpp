#include "World/OGWorldModeInterfaces.h"
#include "Engine/World.h"
#include "Engine/GameInstance.h"
#include "World/OGPackagedWorldSubsystem.h"
#include "EngineUtils.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"

bool FOGWorldEntryReadiness::HasAdmittedSource(UWorld* World)
{
    if (!World) return false;
    if (auto* GI=World->GetGameInstance())
        if (auto* Packages=GI->GetSubsystem<UOGPackagedWorldSubsystem>(); Packages && Packages->HasAdmittedRegion(World)) return true;
    for (TActorIterator<AActor> It(World); It; ++It)
        if (IsValid(*It))
            if (const auto* Provider = Cast<IOGWorldEntryProvider>(*It))
                if (Provider->HasAdmittedWorldContent()) return true;
    return false;
}

bool FOGWorldEntryReadiness::HasReadySource(UWorld* World)
{
    if (!World) return false;
    if (auto* GI=World->GetGameInstance())
        if (auto* Packages=GI->GetSubsystem<UOGPackagedWorldSubsystem>(); Packages && Packages->HasAdmittedRegion(World))
            return Packages->IsRegionReady(World);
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

AActor* FOGWorldEntryReadiness::FindEnvironment(UWorld* World,const FVector& Position,bool bAllowRecoveryFallback)
{
    if (!World) return nullptr;
    AActor* Matching=nullptr; AActor* Fallback=nullptr; bool bAmbiguous=false,bFallbackAmbiguous=false;
    for (TActorIterator<AActor> It(World);It;++It)
        if (IsValid(*It))
            if (const auto* Environment=Cast<IOGWorldEnvironmentProvider>(*It))
            {
                if (const auto* Entry=Cast<IOGWorldEntryProvider>(*It); Entry && !Entry->HasAdmittedWorldContent()) continue;
                if (Environment->CoversWorldPosition(Position))
                { bAmbiguous |= Matching!=nullptr; Matching=*It; }
                if (bAllowRecoveryFallback)
                {
                    FVector Recovery;
                    if (Environment->ResolveRecoveryPosition(Recovery))
                    { bFallbackAmbiguous |= Fallback!=nullptr; Fallback=*It; }
                }
            }
    // Never choose an arbitrary environment if content overlaps ambiguously.
    if (bAmbiguous) return nullptr;
    return Matching ? Matching : (!bFallbackAmbiguous ? Fallback : nullptr);
}
