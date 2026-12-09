// Native authored environment water traversal. Ordinary engine water bodies
// and unrelated traversal capabilities remain independently authoritative.
#include "World/OGStartingRegionPresentation.h"
#include "World/OGTraversalFramework.h"
#include "EngineUtils.h"
#include "Engine/World.h"
#include "GameFramework/CharacterMovementComponent.h"

void AOGWorldPrototypeCharacter::UpdateNativeEnvironmentWaterTraversal()
{
    UWorld* World=GetWorld();
    UCharacterMovementComponent* Movement=GetCharacterMovement();
    if(!World || !World->IsGameWorld() || !Movement ||
       !TraversalCapabilities || !bNativeWorldRuntimeInitialized)
        return;
    const auto* Environment=Cast<IOGWorldEnvironmentProvider>(
        FOGWorldEntryReadiness::FindEnvironment(World,GetActorLocation()));
    if(!Environment)
    {
        if(bEnvironmentWaterSwimActive)
        {
            bEnvironmentWaterSwimActive=false;
            if(Movement->MovementMode==MOVE_Swimming)
                Movement->SetMovementMode(MOVE_Falling);
        }
        return;
    }
    float WorldSurfaceZ=0.f;
    const bool bRiverAtPlayer=Environment->QueryEnvironmentWater(GetActorLocation(),WorldSurfaceZ);
    const bool bSubmerged=bRiverAtPlayer &&
        WorldSurfaceZ > GetActorLocation().Z + 15.f;
    if(bEnvironmentWaterSwimActive)
    {
        // Only undo swimming mode that this exact source river installed.
        // Other engine water bodies and traversal providers remain untouched.
        if(Movement->MovementMode!=MOVE_Swimming)
        {
            bEnvironmentWaterSwimActive=false;
            return;
        }
        if(!bRiverAtPlayer || WorldSurfaceZ<GetActorLocation().Z-25.f ||
           !TraversalCapabilities->HasCapability(FOGTraversalCapabilityIds::Swim))
        {
            bEnvironmentWaterSwimActive=false;
            Movement->SetMovementMode(MOVE_Falling);
        }
        return;
    }
    if(!bSubmerged || !IsFoundationWorldInputAllowed() ||
       CurrentCarrier.IsValid() ||
       !TraversalCapabilities->HasCapability(FOGTraversalCapabilityIds::Swim) ||
       (Movement->MovementMode!=MOVE_Walking &&
        Movement->MovementMode!=MOVE_Falling) ||
       TraversalCapabilities->GetTraversalMode()!=EOGTraversalMode::Ground)
        return;
    // Character crossed a real deep RiverVale surface. The existing
    // OnMovementModeChanged handler owns traversal capability and cancel
    // windows; no independent movement controller is instantiated.
    Movement->SetMovementMode(MOVE_Swimming);
    bEnvironmentWaterSwimActive=Movement->MovementMode==MOVE_Swimming;
}
