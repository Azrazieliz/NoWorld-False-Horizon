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
        FOGWorldEntryReadiness::FindEnvironmentProvider(World,GetActorLocation()));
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
    // A replacement surface is published atomically. Do not interpret its
    // temporary query withdrawal as evidence that the water physically vanished.
    if(Environment->IsGroundStreaming()) return;
    FOGWorldWaterState Water;
    const bool bRiverAtPlayer=Environment->QueryEnvironmentWaterState(GetActorLocation(),Water);
    const float WorldSurfaceZ=Water.SurfaceZ;
    const auto ApplyCurrent=[&]()
    {
        // Do not move a body owned by a different native action or suspended
        // interaction. The ordinary movement component integrates the force,
        // sweeps collision, and supplies the canonical presence checkpoint.
        if (!bRiverAtPlayer || CurrentCarrier.IsValid() || !IsFoundationWorldInputAllowed() ||
            Movement->MovementMode!=MOVE_Swimming || GetActorLocation().Z>WorldSurfaceZ) return;
        FVector Force;
        if (Water.TryCurrentForce(Movement->Velocity,Movement->Mass,Force) && !Force.IsZero())
            Movement->AddForce(Force);
    };
    const bool bSubmerged=bRiverAtPlayer &&
        WorldSurfaceZ > GetActorLocation().Z + 15.f;
    if(bEnvironmentWaterSwimActive)
    {
        // Only undo swimming mode that this admitted native environment installed.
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
        else ApplyCurrent();
        return;
    }
    if(!bSubmerged || !IsFoundationWorldInputAllowed() ||
       CurrentCarrier.IsValid() ||
       !TraversalCapabilities->HasCapability(FOGTraversalCapabilityIds::Swim) ||
       (Movement->MovementMode!=MOVE_Walking &&
        Movement->MovementMode!=MOVE_Falling) ||
       TraversalCapabilities->GetTraversalMode()!=EOGTraversalMode::Ground)
        return;
    // Character crossed a real admitted water surface. The existing
    // OnMovementModeChanged handler owns traversal capability and cancel
    // windows; no independent movement controller is instantiated.
    Movement->SetMovementMode(MOVE_Swimming);
    bEnvironmentWaterSwimActive=Movement->MovementMode==MOVE_Swimming;
    if (bEnvironmentWaterSwimActive) ApplyCurrent();
}
