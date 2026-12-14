#pragma once

#include "CoreMinimal.h"
#include "Content/OGContentId.h"
#include "Core/OGEntityId.h"

class FJsonObject;
class IOGWorldStore;
class UOGEcologyHarvestDefinition;
struct FOGWorldConstructionArchetype;

/** Source opt-in inside the existing, versioned construction grammar.
 * A unit is one member yielding the installed harvest contract. Energy is
 * the local population's assimilated reserve, not player inventory. */
struct FOGEcologyFoodLink
{
    FOGContentId Rule;
    int64 Units=0,Protected=0,EnergyPerUnit=0;
    int32 Sites=0;
    FString Requirements;
};

struct FOGEcologyPopulation
{
    int64 Initial=0,Capacity=0,StressedCapacity=0,Interval=0;
    int64 InitialEnergy=0,EnergyCapacity=0,Maintenance=0,HabitatSupply=0,MaximumDecline=0;
    int64 Breeders=0,Recruitment=0,BirthEnergy=0;
    FString BirthRequirements;
    TArray<FOGEcologyFoodLink> Food;
    FOGContentId Channel;
    int32 AncestorDepth=0,DestinationChecks=0;
    int64 MovementLimit=0,Retain=0,PassageTicks=0;
    TSet<FName> TraversableKinds;
    FString TravelRequirements,ArrivalRequirements;

    static bool Parse(const TSharedPtr<FJsonObject>& Object,FOGEcologyPopulation& Out,FString& Error);
    static bool Validate(const FOGWorldConstructionArchetype& Archetype,
        const TSharedPtr<FJsonObject>& Properties,const UOGEcologyHarvestDefinition* Rule,FString& Error);
    /** A scope is an actual common geographic ancestor, not a string match
     * between independent Realities. The full path is rechecked at migration. */
    bool Bind(IOGWorldStore& Store,const FOGEntityId& Location,int64 At,
        const TSharedPtr<FJsonObject>& Payload,FString& Error) const;
};
