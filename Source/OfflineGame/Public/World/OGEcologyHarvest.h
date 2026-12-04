#pragma once

#include "Components/ActorComponent.h"
#include "Content/OGDefinitionLibrary.h"
#include "Core/OGEntityId.h"
#include "OGEcologyHarvest.generated.h"

class AOGStartingRegionGenerator;
class AOGWorldPrototypeCharacter;
class UOGSharedMotionControllerComponent;
class USkeletalMeshComponent;
class IOGWorldStore;
class UOGGameCoreSubsystem;
class UStaticMesh;

struct FOGEcologyItemYield
{
    FOGEntityId Owner;
    FOGContentId Definition;
    FOGContentId ContainerType;
};

/** Authored collection rules for an existing physical ecology mesh. */
UCLASS(BlueprintType)
class OFFLINEGAME_API UOGEcologyHarvestDefinition final : public UOGReusableDefinition
{
    GENERATED_BODY()

public:
    UOGEcologyHarvestDefinition() { System = SystemId(); }
    static FName SystemId() { return TEXT("ecology_harvest"); }
    UPROPERTY(EditAnywhere, BlueprintReadOnly) TSoftObjectPtr<UStaticMesh> SourceMesh;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FText DisplayName;
    /** Canonical locations for exact original population members that can be surveyed. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly) TMap<FString, FOGEntityId> SurveySites;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) bool bAllowMigration = false;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) bool bAllowReproduction = false;
    /** A held resource representing viable stock of this population. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FOGContentId ReintroductionStock;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) int64 ReintroductionStockAmount = 0;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FOGContentId RewardResource;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FOGContentId RewardItem;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FOGContentId RewardContainerType;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) int64 RewardAmount = 0;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FOGContentId RequiredTool;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FOGContentId RequiredSkill;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FName RequiredSkillState;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) float ReachCm = 0.f;
    /** Direct collection uses the confirmed aim hit. Other actions use their source impact and tool path. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly) bool bDirectCollection = false;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FName MotionSemantic;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FName MotionContext;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FName ToolSocket;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) float ContactRadiusCm = 0.f;

    virtual bool ValidateDefinition_Implementation(FString& Error) const override;
    bool ReadQualification(IOGWorldStore& Store, const FOGEntityId& Ruler, const FOGEntityId& Unit,
        FString& Unmet, FString& Error) const;
};

/** Local physical input adapter. Settlement stays in the original WorldStore harvest transaction. */
UCLASS()
class OFFLINEGAME_API UOGEcologyHarvestComponent final : public UActorComponent
{
    GENERATED_BODY()

public:
    UOGEcologyHarvestComponent();
    /** Returns true when this hit belongs to an admitted harvest interaction. */
    bool TryHarvest(const FHitResult& Hit);
    bool TryHarvestFromView();
    FString ReadPrompt();
    FString ReadFeedback() const;

protected:
    virtual void EndPlay(const EEndPlayReason::Type Reason) override;
    virtual void TickComponent(float DeltaTime, ELevelTick TickType,
        FActorComponentTickFunction* ThisTickFunction) override;

private:
    bool TraceAim(FHitResult& Out) const;
    UOGEcologyHarvestDefinition* FindDefinition(const FHitResult& Hit) const;
    UOGGameCoreSubsystem* ResolveWorldAuthority(FOGEntityId& Ruler, FOGEntityId& Unit, FString& Error) const;
    bool CanHarvest(const UOGEcologyHarvestDefinition& Definition, FOGEntityId& Ruler,
        FOGEntityId& ControlledUnit, FString& Error) const;
    void ClearPending();

    UFUNCTION() void OnSourceContact(FName Action, FName Motion);
    void OnSourceFinished(UOGSharedMotionControllerComponent* MotionSource, FName Action, FName Motion);

    TWeakObjectPtr<AOGStartingRegionGenerator> TargetGenerator;
    TWeakObjectPtr<UOGEcologyHarvestDefinition> ActiveDefinition;
    TWeakObjectPtr<UOGSharedMotionControllerComponent> SourceMotion;
    TMap<TWeakObjectPtr<USkeletalMeshComponent>, FVector> PriorSockets;
    FOGEntityId PendingOwner;
    FOGEntityId PendingUnit;
    FOGEntityId Request;
    FString PendingSource;
    FString Feedback;
    FString Prompt;
    uint64 PlaybackGeneration = 0;
    double PromptCheck = -1.;
    double FeedbackUntil = -1.;
};
