#pragma once

#include "CoreMinimal.h"
#include "Camera/OGNativeCameraDirector.h"
#include "Content/OGSystemBindingComponent.h"
#include "Runtime/OGSemanticAudioRuntime.h"
#include "OGNativePresentationSequence.generated.h"

class UOGSharedMotionControllerComponent;
class UOGGameCoreSubsystem;
class APlayerController;
struct FStreamableHandle;

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGNativePresentationAudioCue
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName CueId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) float SourceSeconds=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGSemanticAudioEventDefinition Audio;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bPrivacySensitive=false;
    /** Empty means omit this private presentation cue; gameplay is unaffected. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGSemanticAudioEventDefinition PrivacyAudio;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bRepeatEachLoop=false;
    /** Explicit ambient/text cues may join a running source; intros normally do not. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bPlayOnLateJoin=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bFinishAfterNaturalMotionEnd=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) float FadeOutSeconds=0;
};

/** Shared semantic action plus optional exact source override. No individual
 * character IDs, duplicated clips, emitted contacts or gameplay consequences. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGNativePresentationSequenceRule
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName RuleId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName MotionAction;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName RequiredSourceClip;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bCameraEnabled=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGNativeCameraProfile Camera;
    /** Require the exact staged cast and its actual visible recipient bodies. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bFrameStagedTurnGroup=false;
    /** Opt into the existing player cinematic repeat/Auto preference. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bCinematic=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bPrivacySensitiveCamera=false;
    /** Explicit authored short presentation duration; zero skips an unprovided short cut. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) float ShortenedCameraSeconds=0;
    /** Only actual visible, unobstructed subjects may opt into camera/audio from another body. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bAllowObservedSubject=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGNativePresentationAudioCue> AudioCues;
};

UCLASS(BlueprintType)
class OFFLINEGAME_API UOGNativePresentationSequenceDefinition : public UOGReusableDefinition
{
    GENERATED_BODY()
public:
    UOGNativePresentationSequenceDefinition() { System=TEXT("presentation_sequence"); }
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString OriginalSourceReference;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGNativePresentationSequenceRule> Rules;
    virtual bool ValidateDefinition_Implementation(FString& Error) const override;
    const FOGNativePresentationSequenceRule* Select(FName MotionAction,FName SourceClip) const;
    void GatherAudioAssets(TArray<FSoftObjectPath>& Out) const;
};

/** Native audiovisual receiver for an actual shared motion controller. Uses its
 * source clock, generation and completion signals; never a parallel action timer.
 * One exact verified package closure survives camera and asynchronous audio use. */
UCLASS(ClassGroup=(OfflineGame),meta=(BlueprintSpawnableComponent))
class OFFLINEGAME_API UOGNativePresentationSequenceReceiver : public UOGDefinitionReceiverComponent
{
    GENERATED_BODY()
public:
    UOGNativePresentationSequenceReceiver();
    virtual bool PrepareDefinition_Implementation(UDataAsset*,const FOGDefinitionBindingContext&,FString&) override;
    virtual void ActivateDefinition_Implementation() override;
    virtual void ReleaseDefinition_Implementation() override;
    /** A source-authored shot owns the choice to play or to stay silent.
     * Generic combat framing cannot bypass privacy, repeat or viewer policy. */
    bool ClaimsFraming(const UOGSharedMotionControllerComponent& SourceMotion) const;
    UPROPERTY(BlueprintReadOnly) FString Status;
protected:
    virtual void TickComponent(float,ELevelTick,FActorComponentTickFunction*) override;
    virtual void EndPlay(const EEndPlayReason::Type) override;
    virtual void OnComponentDestroyed(bool bDestroyingHierarchy) override;
private:
    friend struct FOGNativePresentationSequenceLifecycleTestAccess;
    bool IsSequenceCurrent(uint64 Epoch) const;
    void FindMotion();
    void HandleMotionStarted(UOGSharedMotionControllerComponent*,uint64 Generation);
    void HandleMotionFinished(UOGSharedMotionControllerComponent*,FName Action,FName Source);
    void BeginSequence(uint64 Generation,bool bLateJoin);
    void EndSequence(bool bInterrupted,bool bImmediately=false);
    void AdvanceSequence(bool bInitial,bool bLateJoin,TOptional<double> CompletedSourceTime={});
    bool ResolveLocalViewer(const FOGNativePresentationSequenceRule&,APlayerController*& Out) const;
    bool EnsureAudio(APlayerController& Controller);
    bool PlayCue(const FOGNativePresentationAudioCue&);
    void RetireAudio(bool bAll,bool bInterrupted,bool bImmediately);
    void CollectFinishedAudio();
    void ApplyProfile(const FOGPlayerProfileSettings&);
    UFUNCTION() void HandlePresentationMode(EOGPresentationMode Mode);
    void MarkCinematicViewed();
    bool CameraAllowed(const FOGNativePresentationSequenceRule&) const;
    UPROPERTY(Transient) TObjectPtr<UOGNativePresentationSequenceDefinition> Prepared;
    UPROPERTY(Transient) TObjectPtr<UOGSemanticAudioRuntime> CreatedAudio;
    TWeakObjectPtr<UOGSemanticAudioRuntime> Audio;
    TWeakObjectPtr<UOGSharedMotionControllerComponent> Motion;
    TWeakObjectPtr<UOGNativeCameraDirector> Camera;
    TWeakObjectPtr<APlayerController> Viewer;
    TWeakObjectPtr<APawn> ViewerPawn;
    TWeakObjectPtr<AActor> ViewerTarget;
    TWeakObjectPtr<UOGGameCoreSubsystem> Core;
    TWeakObjectPtr<UOGPresentationModeSubsystem> PresentationMode;
    TSharedPtr<FOGDefinitionConsumerLease> Source;
    TSharedPtr<FStreamableHandle> Preload;
    FDelegateHandle MotionStartHandle,MotionFinishHandle,CoreReleaseHandle,ProfileHandle;
    FGuid CameraHandle;
    TWeakObjectPtr<class UOGTurnContactActionComponent> PendingTurnContact;
    FOGEntityId PendingTurnReceipt;
    struct FOwnedAudio
    {
        FName Event;
        TWeakObjectPtr<UOGSemanticAudioRuntime> Runtime;
        TWeakObjectPtr<APlayerController> Viewer;
        TWeakObjectPtr<APawn> ViewPawn;
        TWeakObjectPtr<AActor> ViewTarget;
        uint64 Generation=0;
        bool bMayFinish=false,bRetiring=false;
        float FadeOutSeconds=0;
    };
    TArray<FOwnedAudio> OwnedAudio;
    TMap<FName,int64> CueCycles;
    uint64 ObservedGeneration=0,ActiveGeneration=0,NextAudioId=1;
    uint64 SequenceEpoch=0;
    int32 ActiveRule=INDEX_NONE;
    double PreviousSourceSeconds=0;
    double SourceDuration=0;
    bool bPaused=false,bCameraPresented=false,bReleasing=false,bEnding=false,bPrivacy=false;
    FName CinematicPolicy=FName(TEXT("first_time"));
    TSet<FString> ViewedCinematics;
    FString CinematicKey;
};
