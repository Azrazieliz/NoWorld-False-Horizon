#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "Animation/OGSharedMotionLibrary.h"
#include "OGSharedMotionSceneComponent.generated.h"

class UOGSharedMotionControllerComponent;

/** Roles are defined by the source animation, not by actor identity or Version. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGSharedMotionParticipant
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Motion|Scene")
    TObjectPtr<UOGSharedMotionControllerComponent> Controller = nullptr;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Motion|Scene")
    FName SourceRole = NAME_None;
    /** Optional exact original from a retained action occurrence. */
    FOGSharedMotionSelection Selection;
    float ResumeSeconds=0;
};

/**
 * Synchronized real native AnimSequence playback across authored role tracks.
 * Authoritative scene/gameplay eligibility is verified by the caller; this
 * component independently requires compatible approved native source clips.
 */
UCLASS(ClassGroup=(OfflineGame), meta=(BlueprintSpawnableComponent))
class OFFLINEGAME_API UOGSharedMotionSceneComponent : public UActorComponent
{
    GENERATED_BODY()
public:
    UOGSharedMotionSceneComponent();

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Motion|Scene")
    TArray<FOGSharedMotionParticipant> Participants;

    UPROPERTY(BlueprintReadOnly, Category="Motion|Scene")
    FName ActiveSceneAction = NAME_None;

    UPROPERTY(BlueprintReadOnly,Category="Motion|Scene") FString Status;
    /** Pure preparation; preserves all current playback when a source role cannot bind. */
    bool CanStartSynchronizedScene(FName Action,FName Context,bool bAuthorizedAdultContext,FString& Error,
        bool bStagedRootPolicy=false) const;
    bool SelectStagedScene(FName Action,FName Context,bool Authorized,
        TArray<FOGSharedMotionSelection>& Selected,FString& Error) const;
    /** No partially animated scene: each role/rig and original source is checked first. */
    UFUNCTION(BlueprintCallable, Category="Motion|Scene")
    bool StartSynchronizedScene(FName Action, FName Context,
        bool bAuthorizedAdultContext = false);

    UFUNCTION(BlueprintCallable, Category="Motion|Scene")
    void StopSynchronizedScene();

    UFUNCTION(BlueprintPure, Category="Motion|Scene")
    bool IsScenePlaying() const { return bScenePlaying; }

protected:
    virtual void TickComponent(float DeltaSeconds, ELevelTick TickType,
        FActorComponentTickFunction* ThisTickFunction) override;
    virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;

private:
    friend struct FOGSharedSceneLifecycleTestAccess;
    bool bScenePlaying = false;
    bool bStarting=false,bStopping=false;
    uint64 SceneEpoch=0;
    TArray<TWeakObjectPtr<UOGSharedMotionControllerComponent>> ActiveControllers;
    TMap<TWeakObjectPtr<UOGSharedMotionControllerComponent>,uint64> ActiveGenerations;
    TSet<TWeakObjectPtr<UOGSharedMotionControllerComponent>> FinishedControllers;
    TMap<TWeakObjectPtr<UOGSharedMotionControllerComponent>,FName> ActiveSources;
    void HandleSourceFinished(UOGSharedMotionControllerComponent* Controller,FName Action,FName Source);
    bool PrepareScene(FName Action,FName Context,bool Authorized,
        TArray<UOGSharedMotionControllerComponent*>& Ready,TArray<FOGSharedMotionSelection>& Selected,
        FString& Error,bool bStagedRootPolicy=false) const;
};
