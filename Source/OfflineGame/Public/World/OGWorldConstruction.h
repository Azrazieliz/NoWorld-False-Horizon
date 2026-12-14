#pragma once
#include "CoreMinimal.h"
#include "HAL/ThreadSafeBool.h"
#include "Content/OGDefinitionLibrary.h"
#include "World/OGStrategicRuleExecution.h"
#include "World/OGWorldStateRecords.h"
#include "World/OGWorldSurface.h"
#include "OGWorldConstruction.generated.h"

class IOGWorldStore;
class FOGOptionalPackageHost;
class UStaticMesh;
class UMaterialInterface;
struct FOGWorldTerrainProfile;
struct FOGWorldEvent;

UENUM(BlueprintType)
enum class EOGWorldPlacement : uint8
{
    AuthoredAnchors, UniformVolume,
    /** Anchor Z is an offset from the original parent height-field triangles. */
    ParentHeightFieldAnchors,
    /** Bounds XY are in parent coordinates; bounds Z are surface-relative offsets. */
    ParentHeightFieldVolume
};

/** An explicit native environment domain in the existing parent Location's
 * coordinate frame. It is not a World-size limit or a generated spawn point. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGWorldConstructionEnvironment
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bEnabled=false;
    /** A local construction does not admit World entry unless its source
     * expressly makes the complete published construction an entry provider. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bProvidesWorldEntry=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FVector BoundsMinimum=FVector::ZeroVector;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FVector BoundsMaximum=FVector::ZeroVector;
    /** Physical query distances in World centimeters, independent of artwork scale. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) double GroundTraceAboveCentimeters=0.0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) double GroundTraceBelowCentimeters=0.0;
};

/** A reusable geographic constituent, not an individual World or settlement. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGWorldConstructionArchetype
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName Key;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName LocationKind;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FName> Tags;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FName> RequiredParentTags;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FName> ExcludedParentTags;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bPhysicallyAccessible=true;
    /** Climate, terrain, material, ecology and other declared operational properties. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly,meta=(MultiLine=true)) FString PropertiesJson=TEXT("{}");
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGDefinitionReference> OperationalDefinitions;
    /** Actual population constituent; exact native mesh must match its
     * installed harvest source. Initial occupancy is part of this grammar. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId EcologyDefinitionId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bInitialEcologyOccupied=true;
    /** Optional authentic modular native representation. Empty is semantic geography only. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TSoftObjectPtr<UStaticMesh> Mesh;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<TSoftObjectPtr<UMaterialInterface>> Materials;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FTransform MeshTransform;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName CollisionProfile;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bAffectsNavigation=false;
    /** Optional native terrain or arbitrary indexed surface. Its source
     * topology shares the same canonical Location, materials and collision.
     * A modular mesh and procedural surface are distinct authored choices. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGWorldSurfaceDefinition Surface;
    /** An actual native surface bounds this water body's footprint and height.
     * Its explicit depth is physical World centimeters below that surface.
     * This declares neither resources, damage nor ecological outcomes. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bWaterSurface=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) double WaterDepthCentimeters=0.0;
    /** Source-local physical current and response; use the Location rotation,
     * not the decorative mesh scale. Zero response preserves still-water behavior. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FVector WaterCurrentLocalCentimetersPerSecond=FVector::ZeroVector;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) double WaterCurrentResponsePerSecond=0.0;
};
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGWorldConstructionChoice
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName Archetype;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 Weight=0;
};
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGWorldConstructionLayer
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName Key;
    /** Empty attaches to the actual existing parent Location. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName ParentLayer;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MinimumCountPerParent=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MaximumCountPerParent=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) EOGWorldPlacement Placement=EOGWorldPlacement::AuthoredAnchors;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FTransform> Anchors;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FVector BoundsMinimum=FVector::ZeroVector;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FVector BoundsMaximum=FVector::ZeroVector;
    /** Optional geographic suitability on the parent source's actual face.
     * Elevation and slope are measured in the construction root frame before
     * the child offset. No Foundation biome bands or settlement policy. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bRequireParentSurfaceSuitability=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) double MinimumParentSurfaceElevationCentimeters=0.0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) double MaximumParentSurfaceElevationCentimeters=0.0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) double MinimumParentSurfaceSlopeDegrees=0.0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) double MaximumParentSurfaceSlopeDegrees=180.0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) float MinimumSeparationCentimeters=0;
    /** Explicit work budget for rejection sampling. Exhaustion fails the plan;
     * it never silently deletes requested geography or changes the seed. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 PlacementAttemptsPerNode=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGWorldConstructionChoice> Choices;
};

UCLASS(BlueprintType)
class OFFLINEGAME_API UOGWorldConstructionDefinition : public UOGReusableDefinition
{
    GENERATED_BODY()
public:
    UOGWorldConstructionDefinition() { System=SystemId(); }
    static FName SystemId() { return TEXT("world_construction"); }
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString OriginalSourceReference;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FName> AllowedCauseEventTypes;
    UPROPERTY(EditAnywhere,BlueprintReadOnly,meta=(MultiLine=true)) FString EligibilityJson=TEXT("{\"constant\":false}");
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FName> RootTags;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGWorldConstructionEnvironment Environment;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGWorldConstructionArchetype> Archetypes;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGWorldConstructionLayer> Layers;
    virtual bool ValidateDefinition_Implementation(FString& Error) const override;
    virtual void CollectRequiredDefinitions(TArray<FOGDefinitionReference>& Out) const override;
    virtual bool ValidateResolvedReferences(const FOGDefinitionResolver& Resolve,FString& Error) const override;
};

USTRUCT()
struct OFFLINEGAME_API FOGConstructedWorldNode
{
    GENERATED_BODY()
    UPROPERTY() FOGEntityId LocationId;
    UPROPERTY() FOGEntityId ParentLocationId;
    UPROPERTY() FName Layer;
    UPROPERTY() FName Archetype;
    UPROPERTY() FTransform RootLocalTransform;
    /** Original source-space attachment, never a new authored transform.
     * Ground displacement is a transient projection of committed receipts. */
    TOptional<FVector2D> AcceptedParentXY;
    FVector GroundOffset=FVector::ZeroVector;
    FOGEntityId GroundReceipt;
    /** Original site observation is carried by the construction receipt.
     * Live placement and native current are projections, not source edits. */
    FString TerrainObservationJson;
    FVector CatchmentCurrentRoot=FVector::ZeroVector;
    FOGEntityId TerrainReceipt;
    FTransform PhysicalFrame() const
    {
        FTransform Frame=RootLocalTransform;
        Frame.AddToTranslation(GroundOffset);
        return Frame;
    }
};
struct OFFLINEGAME_API FOGWorldConstructionRequest
{
    FOGEntityId RequestId,ParentLocationId,RealityId,TimeDomainId,CauseEventId;
    FOGContentId DefinitionId;
    int64 Seed=0;
};
struct OFFLINEGAME_API FOGWorldConstructionSnapshot
{
    FOGWorldConstructionRequest Request;
    FOGEntityId ReceiptId;
    int64 CreatedWorldTick=0;
    FString DefinitionProvenanceJson;
    TArray<FOGConstructedWorldNode> Nodes;
};

/** Immutable worker input contains only copied value data. Neither a source
 * UObject, package host, Actor nor SQLite connection crosses into planning. */
struct OFFLINEGAME_API FOGWorldConstructionPlanningArchetype
{
    FName Key;
    TArray<FName> Tags,RequiredParentTags,ExcludedParentTags;
    // Copied value-only height-field input, never a UObject or native scene.
    FOGWorldSurfaceDefinition Surface;
    TSharedPtr<const FOGWorldTerrainProfile> Terrain;
};
struct OFFLINEGAME_API FOGWorldConstructionPlanInput
{
    FOGWorldConstructionRequest Request;
    TArray<FName> RootTags;
    TArray<FOGWorldConstructionPlanningArchetype> Archetypes;
    TArray<FOGWorldConstructionLayer> Layers;
};
struct FOGWorldConstructionPlannerCache;
struct OFFLINEGAME_API FOGWorldConstructionPlanProgress
{
    TArray<FOGConstructedWorldNode> Nodes;
    /** Exact source anchor selections are planning evidence, not gameplay IDs. */
    TArray<int32> Anchors;
    TArray<FVector> ParentLocalPositions;
    int32 Layer=0,Parent=0,Ordinal=0,ParentStart=0;
    bool bComplete=false;
    /** Rebuilt from durable progress after recovery; never canonical authority. */
    TSharedPtr<FOGWorldConstructionPlannerCache> Cache;
};
struct FOGWorldConstructionReadCursor;
struct OFFLINEGAME_API FOGWorldConstructionPreparedWork
{
    FOGEntityId WorkId;
    FOGWorldConstructionPlanInput Input;
    FOGWorldConstructionPlanProgress Progress;
    int64 Revision=0,Checkpoint=0;
    int32 RetainedNodes=0;
    uint64 RetainedTextBytes=0;
    bool bRetryOnClockChange=false;
    FString AdmissionJson;
    /** Game-thread-only reader. A partial reopening is never eligible for
     * worker planning, publication or reuse as an admitted warm frontier. */
    TSharedPtr<FOGWorldConstructionReadCursor> Reopening;
    TUniquePtr<FOGDefinitionConsumerLease> Consumer;
};

/** Pure seeded planning and actual publication into the existing WorldStore.
 * It creates neither artistic assets nor player knowledge/ownership. */
class OFFLINEGAME_API FOGWorldConstructionService
{
public:
    static bool CapturePlanInput(const UOGWorldConstructionDefinition& Definition,
        const FOGWorldConstructionRequest& Request,FOGWorldConstructionPlanInput& Out,FString& Error);
    /** Budget is worker scheduling only. Every accepted node keeps the same
     * deterministic substream and order regardless of slice or process restart. */
    static bool BuildSlice(const FOGWorldConstructionPlanInput& Input,FOGWorldConstructionPlanProgress& Progress,
        int32 MaximumNodes,FString& Error,const FThreadSafeBool* Cancellation=nullptr);
    static bool PrepareWork(IOGWorldStore& Store,FOGOptionalPackageHost* Host,const FOGEntityId& Work,
        int64 Tick,FOGWorldConstructionPreparedWork& Out,FString& Error);
    static bool CheckpointWork(IOGWorldStore& Store,FOGOptionalPackageHost* Host,FOGWorldConstructionPreparedWork& Work,
        int64 Tick,const FString& PlanningFailure,bool& Published,FString& Error);
    static bool Build(const UOGWorldConstructionDefinition& Definition,const FOGWorldConstructionRequest& Request,
        TArray<FOGConstructedWorldNode>& Out,FString& Error);
    /** Admits durable work. Created contains committed locations on replay,
     * otherwise the admitted work identity; it never claims pending geography. */
    static bool Construct(IOGWorldStore& Store,FOGOptionalPackageHost* Host,const FOGWorldConstructionRequest& Request,
        const FOGStrategicRuleContext& Context,TArray<FOGEntityId>& Created,FString& Error);
    static bool Read(IOGWorldStore& Store,const FOGEntityId& Request,int64 Tick,
        bool& Found,FOGWorldConstructionSnapshot& Out,FString& Error);
private:
    friend class UOGWorldConstructionSubsystem;
    static FOGEntityId RequestedWork(const FOGWorldEvent& Event);
    static bool OpenWork(IOGWorldStore& Store,FOGOptionalPackageHost* Host,const FOGEntityId& Work,
        int64 Tick,FOGWorldConstructionPreparedWork& Out,FString& Error,FOGWorldConstructionPreparedWork* Warm,
        TSet<FOGEntityId>* WaitFor=nullptr);
    static bool RestorePage(IOGWorldStore& Store,int64 Tick,FOGWorldConstructionPreparedWork& Out,FString& Error);
};
