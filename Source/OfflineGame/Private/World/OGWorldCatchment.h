#pragma once

#include "World/OGWorldConstruction.h"

/** Optional versioned properties inside the existing, provenance-bound
 * construction grammar. Numeric inputs are supplied by the source, not a
 * Foundation climate, gameplay balance table or a second simulation clock. */
struct FOGWorldTerrainProfile
{
    // catchment_v1: one physical height-field tile in a named layer network.
    FString Network,Biome;
    double Seam=0,Rain=0,Infiltration=0,Evaporation=0;
    double DatumZ=0,DatumTemperature=0,Gradient=0;
    bool RequireConnected=false;
    TSet<int32> Outlets;
    TMap<int32,double> Springs;
    bool IsSurface() const { return !Network.IsEmpty(); }

    // terrain_dependency_v1: a child sampling the actual parent triangle.
    TMap<FString,FVector2D> Ranges;
    TOptional<bool> OpenOutlet;
    TArray<FString> AdjacentBiomes;
    double CurrentWidth=0,WaterDepth=0;
};

struct FOGWorldTerrainRevision
{
    FVector RootOffset=FVector::ZeroVector;
    bool Supported=true;
    TArray<FOGWorldSurfacePatch> Patches;
};

struct FOGWorldDrainageGraph;
namespace OGWorldCatchment
{
    bool Capture(const FOGWorldConstructionArchetype& Archetype,
        TSharedPtr<const FOGWorldTerrainProfile>& Out,FString& Error);
    bool Validate(const UOGWorldConstructionDefinition& Definition,FString& Error);

    /** One graph per source layer. Rebuilds use the same source faces,
     * transforms, seed and authored drainage values as initial placement. */
    bool Solve(const FOGWorldConstructionPlanInput& Input,const TArray<FOGConstructedWorldNode>& Nodes,
        FName Layer,const TMap<FOGEntityId,FOGWorldTerrainRevision>* Revisions,
        TSharedPtr<const FOGWorldDrainageGraph>& Out,FString& Error,const FThreadSafeBool* Cancellation=nullptr);
    bool Sample(const FOGWorldDrainageGraph& Graph,const FOGEntityId& Parent,
        const FVector2D& Position,const FOGWorldTerrainProfile& Profile,
        FString& Observation,bool& Suitable,FString& Error);
}
