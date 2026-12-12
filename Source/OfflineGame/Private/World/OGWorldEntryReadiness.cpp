#include "World/OGWorldModeInterfaces.h"
#include "Engine/World.h"
#include "Engine/GameInstance.h"
#include "World/OGPackagedWorldSubsystem.h"
#include "World/OGWorldConstructionComponent.h"
#include "Components/ActorComponent.h"
#include "EngineUtils.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"

namespace
{
const UOGPackagedWorldSubsystem* ManagedWorldPackages(const UWorld* World)
{
    const auto* GI=World?World->GetGameInstance():nullptr;
    return GI?GI->GetSubsystem<UOGPackagedWorldSubsystem>():nullptr;
}
bool IsManagedWorldActor(const UOGPackagedWorldSubsystem* Packages,const AActor* Actor)
{
    return Packages && Actor && Packages->TracksStreamedLevel(Actor->GetLevel());
}
void VisitNativeProviders(AActor* Actor,TFunctionRef<void(UObject*)> Visit,bool bIncludeUnregistered=false)
{
    if (!IsValid(Actor) || Actor->IsActorBeingDestroyed()) return;
    Visit(Actor);
    TArray<UActorComponent*> Components; Actor->GetComponents(Components);
    for (auto* Component:Components)
        if (IsValid(Component) && (Component->IsRegistered() || bIncludeUnregistered) && Component->GetOwner()==Actor) Visit(Component);
}
}

bool FOGWorldEntryReadiness::HasAdmittedSource(UWorld* World)
{
    if (!World) return false;
    const auto* Packages=ManagedWorldPackages(World);
    if (Packages && Packages->HasAdmittedRegion(World)) return true;
    for (TActorIterator<AActor> It(World); It; ++It)
        if (IsValid(*It) && !IsManagedWorldActor(Packages,*It))
        {
            bool bAdmitted=false;
            VisitNativeProviders(*It,[&](UObject* Object)
            {
                if (const auto* Provider=Cast<IOGWorldEntryProvider>(Object))
                    bAdmitted |= Provider->HasAdmittedWorldContent();
            });
            if (bAdmitted) return true;
        }
    return false;
}

bool FOGWorldEntryReadiness::HasReadySource(UWorld* World)
{
    if (!World) return false;
    const auto* Packages=ManagedWorldPackages(World);
    if (Packages && Packages->HasAdmittedRegion(World)) return Packages->IsRegionReady(World);
    bool bAnyReady=false,bRequiredReady=true;
    for (TActorIterator<AActor> It(World); It; ++It)
        if (IsValid(*It) && !IsManagedWorldActor(Packages,*It))
        {
            VisitNativeProviders(*It,[&](UObject* Object)
            {
                if (const auto* Construction=Cast<UOGWorldConstructionComponent>(Object);
                    Construction && Construction->RequiresWorldEntryReadiness())
                    bRequiredReady &= Construction->IsWorldContentReadyForEntry();
                if (const auto* Component=Cast<UActorComponent>(Object); Component && !Component->IsRegistered()) return;
                if (const auto* Provider=Cast<IOGWorldEntryProvider>(Object))
                    bAnyReady |= Provider->HasAdmittedWorldContent() && Provider->IsWorldContentReadyForEntry();
            },true);
        }
    return bAnyReady && bRequiredReady;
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

UObject* FOGWorldEntryReadiness::FindEnvironmentProvider(UWorld* World,const FVector& Position,bool bAllowRecoveryFallback)
{
    if (!World) return nullptr;
    const auto* Packages=ManagedWorldPackages(World);
    // An admitted visible provider can report its own pending native surfaces.
    // Entry readiness must not erase that environment during reconstruction.
    const bool bManagedReady=Packages && Packages->IsRegionStreamVisible(World);
    UObject* Matching=nullptr; UObject* Fallback=nullptr; bool bAmbiguous=false,bFallbackAmbiguous=false;
    for (TActorIterator<AActor> It(World);It;++It)
    {
        if (!IsValid(*It) || (IsManagedWorldActor(Packages,*It) && !bManagedReady)) continue;
        VisitNativeProviders(*It,[&](UObject* Object)
        {
            if (const auto* Environment=Cast<IOGWorldEnvironmentProvider>(Object))
            {
                if (const auto* Entry=Cast<IOGWorldEntryProvider>(Object); Entry && !Entry->HasAdmittedWorldContent()) return;
                if (Environment->CoversWorldPosition(Position))
                { bAmbiguous |= Matching!=nullptr; Matching=Object; }
                if (bAllowRecoveryFallback)
                {
                    FVector Recovery;
                    if (Environment->ResolveRecoveryPosition(Recovery))
                    { bFallbackAmbiguous |= Fallback!=nullptr; Fallback=Object; }
                }
            }
        });
    }
    // Never choose an arbitrary environment if content overlaps ambiguously.
    if (bAmbiguous) return nullptr;
    return Matching ? Matching : (!bFallbackAmbiguous ? Fallback : nullptr);
}

AActor* FOGWorldEntryReadiness::FindEnvironment(UWorld* World,const FVector& Position,bool bAllowRecoveryFallback)
{
    auto* Provider=FindEnvironmentProvider(World,Position,bAllowRecoveryFallback);
    if (auto* Actor=Cast<AActor>(Provider)) return Actor;
    if (auto* Component=Cast<UActorComponent>(Provider)) return Component->GetOwner();
    return nullptr;
}
