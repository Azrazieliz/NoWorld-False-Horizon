#pragma once

#include "CoreMinimal.h"
#include "HAL/ThreadSafeBool.h"
#include "Content/OGDefinitionLibrary.h"
#include "World/OGStrategicRuleExecution.h"
#include "OGWorldSurface.generated.h"

class IOGWorldStore;
class FOGOptionalPackageHost;
class UOGWorldConstructionDefinition;

UENUM(BlueprintType)
enum class EOGWorldSurfaceTopology : uint8 { None, HeightField, IndexedSurface };

/** Values are authored geometric measurements, never gameplay balancing laws. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGWorldHeightBand
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) double WavelengthCentimeters=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) double AmplitudeCentimeters=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 SeedOffset=0;
};

/** A continuous ridge, riverbed, road or other sourced elevation constraint.
 * XYZ uses the construction root frame, including the authored elevation.
 * No physical water, route ownership or resource is inferred from this shape. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGWorldElevationPath
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FVector> Points;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) double InnerWidthCentimeters=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) double OuterWidthCentimeters=0;
};

/** Triangle material selection follows explicit source ranges in source space.
 * The first matching rule wins; ordinary fallback remains DefaultMaterialSlot. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGWorldSurfaceMaterialRegion
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) double MinimumElevation=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) double MaximumElevation=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) double MinimumSlopeDegrees=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) double MaximumSlopeDegrees=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MaterialSlot=0;
};

/** Real native topology owned by a world_construction archetype. Height fields
 * share the original construction seed/root sampling domain across tiles.
 * Indexed surfaces express caves, overhangs, interiors and other non-heightfield
 * topology using actual source vertices; this does not invent an imported mesh. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGWorldSurfaceDefinition
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) EOGWorldSurfaceTopology Topology=EOGWorldSurfaceTopology::None;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 Columns=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 Rows=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FVector2D CellSizeCentimeters=FVector2D::ZeroVector;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) double BaseElevationCentimeters=0;
    /** Optional exact row-major local elevations. Otherwise the root-frame
     * elevation comes from authored base/bands/paths and is transformed back
     * into the tile. Procedural tiles keep their vertical axis aligned to root. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<double> HeightSamples;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGWorldHeightBand> HeightBands;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGWorldElevationPath> ElevationPaths;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FVector> Vertices;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<int32> Indices;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FVector2D> UVs;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<int32> TriangleMaterialSlots;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGWorldSurfaceMaterialRegion> MaterialRegions;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 DefaultMaterialSlot=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) double UVWorldSizeCentimeters=0;
    /** A geometric partition, not a population or World-size cap. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 QuadsPerNativeSection=32;
};

UENUM(BlueprintType)
enum class EOGWorldSurfaceChange : uint8 { Displace, RestoreGeometry, RemoveFaces, RestoreFaces };

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGWorldSurfacePatch
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) EOGWorldSurfaceChange Operation=EOGWorldSurfaceChange::Displace;
    /** Ellipsoidal source-local mask. Source coordinates select the same
     * physical region after earlier deformation; faces use source centroids. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FVector Center=FVector::ZeroVector;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FVector Extent=FVector::ZeroVector;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FVector Displacement=FVector::ZeroVector;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bSmoothBoundary=true;
};

/** Canonical effects may select this actual installed geometric operation.
 * Geometry does not silently imply casualties, resources or political loss. */
UCLASS(BlueprintType)
class OFFLINEGAME_API UOGWorldSurfaceAlterationDefinition : public UOGReusableDefinition
{
    GENERATED_BODY()
public:
    UOGWorldSurfaceAlterationDefinition() { System=SystemId(); }
    static FName SystemId() { return TEXT("world_surface_alteration"); }
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString OriginalSourceReference;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId ConstructionDefinitionId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FName> Archetypes;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FName> AllowedCauseEventTypes;
    UPROPERTY(EditAnywhere,BlueprintReadOnly,meta=(MultiLine=true)) FString EligibilityJson=TEXT("{\"constant\":false}");
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGWorldSurfacePatch> Patches;
    virtual bool ValidateDefinition_Implementation(FString& Error) const override;
    virtual void CollectRequiredDefinitions(TArray<FOGDefinitionReference>& Out) const override;
};

struct OFFLINEGAME_API FOGWorldSurfaceSection
{
    int32 MaterialSlot=0;
    TArray<FVector> Vertices,Normals;
    TArray<FVector2D> UVs;
    TArray<int32> Indices;
    /** Original source face for each native triangle; never a fabricated hit. */
    TArray<int32> SourceFaces;
};

struct OFFLINEGAME_API FOGWorldSurfaceGeometry
{
    TArray<FVector> SourceVertices,Vertices;
    TArray<FVector2D> UVs;
    TArray<int32> Indices;
    TArray<bool> FacePresent;
};

/** Pure source-compatible construction; no UObjects, Actors or WorldStore are
 * consulted by geometric computation. Native publication remains separate. */
class OFFLINEGAME_API FOGWorldSurfaceBuilder
{
public:
    static bool Validate(const FOGWorldSurfaceDefinition& Definition,int32 MaterialCount,FString& Error);
    static bool ValidatePatch(const FOGWorldSurfacePatch& Patch,FString& Error);
    /** Samples the exact original tessellated height field, not the continuous
     * noise between native vertices. Outside the source footprint is not ground.
     * Caller supplies already validated immutable surface source. */
    static bool SampleHeightField(const FOGWorldSurfaceDefinition& Definition,int64 Seed,
        const FTransform& RootTransform,const FVector2D& LocalXY,double& OutLocalZ,double* OutRootSlopeDegrees=nullptr);
    static bool Build(const FOGWorldSurfaceDefinition& Definition,int64 Seed,const FTransform& RootTransform,
        FOGWorldSurfaceGeometry& Out,FString& Error,const FThreadSafeBool* Cancellation=nullptr);
    static bool Apply(const TArray<FOGWorldSurfacePatch>& Patches,FOGWorldSurfaceGeometry& Geometry,FString& Error,
        const FThreadSafeBool* Cancellation=nullptr);
    static bool Sections(const FOGWorldSurfaceDefinition& Definition,const FOGWorldSurfaceGeometry& Geometry,
        TArray<FOGWorldSurfaceSection>& Out,FString& Error,const FThreadSafeBool* Cancellation=nullptr);
};

struct OFFLINEGAME_API FOGWorldSurfaceAlterationRequest
{
    FOGEntityId RequestId,ConstructionId,LocationId,CauseEventId;
    FOGContentId DefinitionId;
};

struct OFFLINEGAME_API FOGWorldSurfaceState
{
    FOGEntityId LastReceiptId;
    int64 Revision=0,UpdatedWorldTick=0;
    TArray<FOGWorldSurfacePatch> Patches;
};

/** Source geometry is immutable. Parent-relative anchors follow their actual
 * source triangles even when a patch changes several ancestors in sequence. */
struct OFFLINEGAME_API FOGWorldSiteGround
{
    FOGEntityId Receipt;
    // Changes only on loss or restoration. Moving a continuously supported
    // site must not restart its ecology or a facility's operating interval.
    FOGEntityId SupportEpoch;
    int64 WorldTick=-1;
    FVector AnchorOffset=FVector::ZeroVector;
    FVector RootOffset=FVector::ZeroVector;
    bool bAnchorPresent=true;
    bool bPlacementPresent=true;
    bool bSurfacePresent=true;
    bool CanRealize() const { return bPlacementPresent && bSurfacePresent; }
};

/** Uses the existing canonical transaction, immutable event history and entity
 * store. Restoring geometry is another causal change, never history rollback. */
class OFFLINEGAME_API FOGWorldSurfaceService
{
public:
    static bool Read(IOGWorldStore& Store,const FOGEntityId& Construction,const FOGEntityId& Location,
        int64 Tick,FOGWorldSurfaceState& Out,FString& Error);
    static bool ReadGround(IOGWorldStore& Store,const FOGEntityId& Construction,const FOGEntityId& Location,
        int64 Tick,FOGWorldSiteGround& Out,FString& Error);
    /** Support of an already resolved Location. A non-generated Location has
     * no construction constraint; access, jurisdiction and travel permissions
     * remain separate decisions of the calling authority. */
    static bool ReadSupportAt(IOGWorldStore& Store,const FOGEntityId& Location,
        int64 Tick,FOGWorldSiteGround& Out,FString& Error);
    static bool Alter(IOGWorldStore& Store,FOGOptionalPackageHost* Host,const FOGWorldSurfaceAlterationRequest& Request,
        const FOGStrategicRuleContext& Context,FOGEntityId& Receipt,FString& Error);
};
