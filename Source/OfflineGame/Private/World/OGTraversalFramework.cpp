#include "World/OGTraversalFramework.h"
#include "Characters/OGCharacterConstitution.h"
#include "World/OGDomainPowerExecution.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"

const FName FOGTraversalCapabilityIds::Sprint(TEXT("traversal.sprint"));
const FName FOGTraversalCapabilityIds::Climb(TEXT("traversal.climb"));
const FName FOGTraversalCapabilityIds::Swim(TEXT("traversal.swim"));
const FName FOGTraversalCapabilityIds::Dive(TEXT("traversal.dive"));
const FName FOGTraversalCapabilityIds::Flight(TEXT("traversal.flight"));
const FName FOGTraversalCapabilityIds::Mount(TEXT("traversal.mount"));
const FName FOGTraversalCapabilityIds::Vehicle(TEXT("traversal.vehicle"));
const FName FOGTraversalCapabilityIds::Teleport(TEXT("traversal.teleport"));
const FName FOGTraversalCapabilityIds::Phase(TEXT("traversal.phase"));
const FName FOGTraversalCapabilityIds::Tunnel(TEXT("traversal.tunnel"));
const FName FOGTraversalCapabilityIds::DimensionalTravel(TEXT("traversal.dimensional"));
const FName FOGTraversalCapabilityIds::PressureResistance(TEXT("environment.pressure_resistance"));
const FName FOGTraversalCapabilityIds::UnderwaterAdaptation(TEXT("environment.underwater_adaptation"));
const FName FOGTraversalCapabilityIds::VacuumSurvival(TEXT("environment.vacuum_survival"));
const FName FOGTraversalCapabilityIds::HeatResistance(TEXT("environment.heat_resistance"));
const FName FOGTraversalCapabilityIds::ColdResistance(TEXT("environment.cold_resistance"));
const FName FOGTraversalCapabilityIds::RadiationResistance(TEXT("environment.radiation_resistance"));
const FName FOGTraversalCapabilityIds::DimensionalStability(TEXT("environment.dimensional_stability"));
const FName FOGTraversalCapabilityIds::Authority(TEXT("world.authority"));
const FName FOGTraversalCapabilityIds::Coordinates(TEXT("world.coordinates"));
const FName FOGTraversalCapabilityIds::SafeTransport(TEXT("world.safe_transport"));
const FName FOGTraversalCapabilityIds::PhysicalForce(TEXT("world.physical_force"));

UOGTraversalCapabilityComponent::UOGTraversalCapabilityComponent()
{
    PrimaryComponentTick.bCanEverTick = false;

    // Baseline mortal traversal. Exotic routes remain content-granted.
    Capabilities = {
        FOGTraversalCapabilityIds::Sprint,
        FOGTraversalCapabilityIds::Climb,
        FOGTraversalCapabilityIds::Swim,
        FOGTraversalCapabilityIds::Dive,
        FOGTraversalCapabilityIds::Mount,
        FOGTraversalCapabilityIds::Vehicle
    };
}

void UOGTraversalCapabilityComponent::SetTraversalMode(EOGTraversalMode NewMode)
{
    if (bCanonicalConstitutionRequired && !CanCommandMode(NewMode)) return;
    CurrentMode = NewMode;
}

bool UOGTraversalCapabilityComponent::HasCapability(FName CapabilityId) const
{
    if (CapabilityId.IsNone()) return false;
    return GetEffectiveCapabilities().Contains(CapabilityId);
}

bool UOGTraversalCapabilityComponent::CanCommandMode(EOGTraversalMode Mode) const
{
    const FName Required = RequiredCapabilityForMode(Mode);
    return (Required.IsNone() || HasCapability(Required)) &&
        (Mode != EOGTraversalMode::Diving || HasCapability(FOGTraversalCapabilityIds::Swim));
}

TArray<FName> UOGTraversalCapabilityComponent::GetEffectiveCapabilities() const
{
    if (!bCanonicalConstitutionRequired) return Capabilities;
    auto* Source=Constitution.Get();
    CapabilityReadError.Reset(); FOGCharacterConstitutionProjection Projection;
    if (!Source || !Source->ReadProjection(Projection,CapabilityReadError)) return {};
    TArray<FName> Effective=Projection.Capabilities;
    auto* Game=GetWorld()?GetWorld()->GetGameInstance():nullptr;
    auto* Core=Game?Game->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
    if (Core && Core->IsCoreReady() && Core->GetWorldStore() && Source->BoundContext.EntityId.IsValid())
    {
        FOGDomainCombatProjection Domain;
        if (FOGDomainPowerExecution::ReadForEntity(*Core->GetWorldStore(),Source->BoundContext.EntityId,
            Core->GetCanonicalWorldTick(),Domain,CapabilityReadError,Core->GetOptionalPackageHost()))
            for (const auto& Capability:Domain.Capabilities) Effective.AddUnique(Capability);
    }
    return Effective;
}
bool UOGTraversalCapabilityComponent::AttachConstitution(UOGCharacterConstitutionReceiver* Source)
{
    if (!IsValid(Source) || Source->GetOwner()!=GetOwner() ||
        (Constitution.IsValid() && Constitution.Get()!=Source)) return false;
    bCanonicalConstitutionRequired=true; Constitution=Source; return true;
}
bool UOGTraversalCapabilityComponent::OwnsConstitution(const UOGCharacterConstitutionReceiver* Source) const
{ return bCanonicalConstitutionRequired && Constitution.Get()==Source; }
void UOGTraversalCapabilityComponent::DetachConstitution(const UOGCharacterConstitutionReceiver* Source)
{
    if (Constitution.Get()==Source) Constitution.Reset();
    // A withdrawn or temporarily unavailable required profile does not
    // silently restore mortal defaults.
}
void UOGTraversalCapabilityComponent::UseLegacyCapabilitySource()
{
    if (!Constitution.IsValid()) bCanonicalConstitutionRequired=false;
}
void UOGTraversalCapabilityComponent::GrantCapability(FName CapabilityId)
{
    if (!bCanonicalConstitutionRequired && !CapabilityId.IsNone())
    {
        Capabilities.AddUnique(CapabilityId);
    }
}

void UOGTraversalCapabilityComponent::RevokeCapability(FName CapabilityId)
{
    if (!bCanonicalConstitutionRequired) Capabilities.Remove(CapabilityId);
}

bool UOGTraversalCapabilityComponent::SatisfiesRequirement(
    const FOGTraversalRequirement& Requirement) const
{
    const TArray<FName> Effective=GetEffectiveCapabilities();
    for (const FName Capability : Requirement.RequiredAll)
    {
        if (Capability.IsNone() || !Effective.Contains(Capability))
        {
            return false;
        }
    }

    if (Requirement.RequiredAny.IsEmpty())
    {
        return true;
    }

    for (const FName Capability : Requirement.RequiredAny)
    {
        if (!Capability.IsNone() && Effective.Contains(Capability))
        {
            return true;
        }
    }

    return false;
}

FName UOGTraversalCapabilityComponent::RequiredCapabilityForMode(
    EOGTraversalMode Mode)
{
    switch (Mode)
    {
        case EOGTraversalMode::Climbing:
            return FOGTraversalCapabilityIds::Climb;
        case EOGTraversalMode::Swimming:
            return FOGTraversalCapabilityIds::Swim;
        case EOGTraversalMode::Diving:
            return FOGTraversalCapabilityIds::Dive;
        case EOGTraversalMode::Flying:
            return FOGTraversalCapabilityIds::Flight;
        case EOGTraversalMode::Mounted:
            return FOGTraversalCapabilityIds::Mount;
        case EOGTraversalMode::Vehicle:
            return FOGTraversalCapabilityIds::Vehicle;
        default:
            return NAME_None;
    }
}
