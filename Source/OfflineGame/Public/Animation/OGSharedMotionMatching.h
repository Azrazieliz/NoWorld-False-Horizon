#pragma once

#include "CoreMinimal.h"
#include "Animation/OGSharedReferenceMotion.h"
#include "HAL/ThreadSafeBool.h"
#include "OGSharedMotionMatching.generated.h"

class UOGSharedMotionControllerComponent;

/** Source-authored pose-search measurements and operational work choices.
 * These tune presentation search, never movement capability or game rules. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGSharedMotionFeatureProgram
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName ComponentTag;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName RootBone;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FName> FeatureBones;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FVector FacingAxis=FVector::ForwardVector;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<double> TrajectorySeconds;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) double BonePositionWeight=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) double BoneVelocityWeight=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) double TrajectoryPositionWeight=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) double TrajectoryFacingWeight=0;
    /** Optional original catalog measurement for an in-place source. Zero or
     * absent data remains zero; gait speed is never guessed from a clip name. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bUseDeclaredTravelSpeed=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 SourceFrameStride=1;
    /** Explicit memory budget. Exhaustion reports unavailable, never truncates
     * the candidate set and claims a complete nearest-neighbour search. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 MaximumIndexBytes=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) double SearchIntervalSeconds=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) double MinimumSwitchIntervalSeconds=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) double MinimumImprovementRatio=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) double TransitionSeconds=0;
};

UCLASS(BlueprintType)
class OFFLINEGAME_API UOGSharedMotionMatchingDefinition : public UOGReusableDefinition
{
    GENERATED_BODY()
public:
    UOGSharedMotionMatchingDefinition() { System=TEXT("motion_matching"); }
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString OriginalSourceReference;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FName> CompatibleRigProfiles;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGSharedMotionFeatureProgram Program;
    virtual bool ValidateDefinition_Implementation(FString& Error) const override;
};

struct OFFLINEGAME_API FOGSharedMotionSearchRig
{
    TArray<int32> Parents,Bones;
    TArray<FTransform> Reference;
    int32 Root=INDEX_NONE;
    FTransform PhysicalFrame=FTransform::Identity;
};
struct OFFLINEGAME_API FOGSharedMotionSearchSource
{
    TSharedPtr<const FOGReferenceMotionClip,ESPMode::ThreadSafe> Clip;
    TArray<FOGReferenceBoneConnection> Mapping;
    double PlayRate=1,TravelSpeed=0;
    bool bLoop=false;
};
struct OFFLINEGAME_API FOGSharedMotionSearchRow
{
    int32 Source=INDEX_NONE;
    double Seconds=0;
    TArray<double> Values;
};
struct OFFLINEGAME_API FOGSharedMotionSearchIndex
{
    struct FNode { int32 Row=INDEX_NONE,Axis=0,Left=INDEX_NONE,Right=INDEX_NONE; };
    TArray<FOGSharedMotionSearchRow> Rows;
    TArray<double> Mean,Scale;
    TArray<FNode> Nodes;
    int32 Root=INDEX_NONE;
};

/** Exact nearest-neighbour search over features measured from real source
 * poses. No UObjects or canonical state are accessed by these operations. */
class OFFLINEGAME_API FOGSharedMotionSearch
{
public:
    static bool Build(const FOGSharedMotionFeatureProgram&,const FOGSharedMotionSearchRig&,
        const TArray<FOGSharedMotionSearchSource>&,FOGSharedMotionSearchIndex&,FString&,const FThreadSafeBool* Cancellation=nullptr);
    static bool SourceFeatures(const FOGSharedMotionFeatureProgram&,const FOGSharedMotionSearchRig&,
        const FOGSharedMotionSearchSource&,double Seconds,TArray<double>& Out,FString& Error);
    static bool NativeFeatures(const FOGSharedMotionFeatureProgram&,const FOGSharedMotionSearchRig&,
        const TArray<FTransform>& Current,const TArray<FTransform>& Previous,double Delta,
        const FVector& Velocity,const FVector& Acceleration,const FVector& Facing,TArray<double>& Out,FString& Error);
    static bool Nearest(const FOGSharedMotionSearchIndex&,const TArray<double>& Query,int32& Row,double& Cost,FString& Error);
    static bool Cost(const FOGSharedMotionSearchIndex&,const TArray<double>& A,const TArray<double>& B,double& Cost,FString& Error);
};

/** Stateful native automatic-motion consumer. Its dataset is a disposable
 * index of retained original clips for one actual rig and semantic route. */
class OFFLINEGAME_API FOGSharedMotionMatcher
{
public:
    FOGSharedMotionMatcher();
    ~FOGSharedMotionMatcher();
    bool Update(UOGSharedMotionControllerComponent&,const FOGContentId& Definition,FName Action,FName Context,
        bool bOwnsCurrentAutomaticMotion,bool& bStarted,uint64& StartedGeneration,FString& Status);
    void ResetObservation();
private:
    struct FState;
    TSharedPtr<FState> State;
};
