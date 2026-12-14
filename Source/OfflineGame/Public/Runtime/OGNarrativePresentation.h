#pragma once

#include "CoreMinimal.h"
#include "Camera/OGNativeCameraDirector.h"
#include "Content/OGDefinitionLibrary.h"
#include "Intelligence/OGNarrativeAuthorshipService.h"
#include "Narrative/OGNarrativeService.h"
#include "Runtime/OGSemanticAudioRuntime.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "Tickable.h"
#include "OGNarrativePresentation.generated.h"

class UOGGameCoreSubsystem;
class UOGNativeDiscourseWidget;
class USkeletalMeshComponent;
class UOGSharedMotionControllerComponent;
class USkeletalMesh;
class UOGCharacterAppearanceComponent;
class UAudioComponent;
class USoundWave;
class IOGWorldStore;

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGSpeechShapeKey
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) float SourceSeconds=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) float Weight=0;
};

/** Actual author-supplied waveform alignment; never amplitude-to-speech or a
 * generated transcript. Morph names belong to the compatible native face. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGSpeechShapeTrack
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName MorphTarget;
    /** A nonempty tag binds exactly one native part. Empty retains explicitly shared legacy channels. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName ComponentTag;
    /** Exact native morph instead of the wardrobe-wide source alias. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bExactNativeMorph=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGSpeechShapeKey> Keys;
};

/** A measured vocal articulation or emotional performance using the actual
 * wardrobe's named semantic (morphs, skeletal channels, or both). */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGSpeechExpressionTrack
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName Semantic;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGSpeechShapeKey> Keys;
};

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGNarrativeMediaCue
{
    GENERATED_BODY()
    FOGNarrativeMediaCue() { Voice.Category=EOGSemanticAudioCategory::Voice; }
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName CueId;
    /** Existing conversations bind exact canonical dialogue and node IDs. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId DialogueId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId NodeId;
    /** Exact UTF-8 SHA256 prevents a recording speaking a different revision. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString TranscriptSha256;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName SpokenLanguage=FName(TEXT("ja"));
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId SpeakerIdentity;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId SpeakerVersionId;
    /** Optional canonical voice_family of the actual individual. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName VoiceFamily;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGSemanticAudioEventDefinition Voice;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGSpeechShapeTrack> SpeechShapes;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGSpeechExpressionTrack> SpeechExpressions;
    /** Optional coordinated gaze at the actual listener's measured socket. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName ListenerPartTag;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName ListenerSocket;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGSpeechShapeKey> ListenerGaze;
    /** Optional contact-free source used only on an otherwise idle body.
     * Existing gameplay motion is never replaced to accommodate a line. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName DeliveryAction;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName DeliveryContext;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName DeliverySourceClip;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bCameraEnabled=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGNativeCameraProfile Camera;
    /** Soundless cinematography uses this authored presentation duration. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) float CameraSeconds=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bAutoAdvanceAfterVoice=false;
    bool NeedsWaveform() const;
    bool ValidateTimedWave(const USoundWave* Wave,FString& Error) const;
};

/** Source compatibility only. Does not acquire a media lease, inspect an
 * Actor, open a session, issue a presentation receipt or advance a line. */
struct OFFLINEGAME_API FOGNarrativeDeliveryEvidence
{
    static FString TranscriptHash(const FString& Text);
    /** A valid read with no compatible speaker is success + Matches=false.
     * Tick is the current admission frontier, not a reconstruction of past state. */
    static bool MatchesSpeakerAt(const IOGWorldStore& Store,const FOGEntityId& Speaker,
        const FOGNarrativeMediaCue& Cue,int64 Tick,bool& Matches,FString& Error);
};

/** Reusable discourse/voice-family/cinematic source; compatible packages use the
 * existing native compiler and authenticated definition library. */
UCLASS(BlueprintType)
class OFFLINEGAME_API UOGNarrativePresentationDefinition : public UOGReusableDefinition
{
    GENERATED_BODY()
public:
    UOGNarrativePresentationDefinition() { System=SystemId(); }
    static FName SystemId() { return TEXT("narrative_presentation"); }
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString OriginalSourceReference;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGNarrativeMediaCue> Cues;
    /** Optional recordings for one additional language. This exact
     * reference is to the original text/speaker definition, not an alias. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGDefinitionReference StandardEdition;
    virtual bool ValidateDefinition_Implementation(FString& Error) const override;
    virtual const FOGDefinitionReference* GetPinnedEditionBase(FName& Variant) const override;
    virtual bool ValidateResolvedReferences(const FOGDefinitionResolver& Resolve,FString& Error) const override;
};

/** Presents accepted discourse and optional adaptive in-engine media. Explicit
 * choices delegate to the existing canonical session/command service. Reading
 * and skipping never select an action or invent physical placement/outcomes. */
UCLASS()
class OFFLINEGAME_API UOGNativeNarrativePresenter : public UGameInstanceSubsystem,public FTickableGameObject
{
    GENERATED_BODY()
public:
    virtual void Initialize(FSubsystemCollectionBase&) override;
    virtual void Deinitialize() override;
    virtual void Tick(float) override;
    virtual bool IsTickable() const override;
    virtual TStatId GetStatId() const override;
    virtual UWorld* GetTickableGameObjectWorld() const override { return GetWorld(); }
    bool OpenDocument(const FOGEntityId&,FString& Error);
    void NextLine();
    void DismissDocument();
    void PausePresentation(bool bPause);
    void ReviewAuthoredChoice(const FString& ChoiceId);
    void ConfirmAuthoredChoice();
    void CancelAuthoredChoiceReview();
    bool HasDocument() const { return Active.DocumentId.IsValid(); }
    /** Called after the real narrative service has admitted this conversation.
     * Repeated view refreshes do not restart the same line. */
    void PresentDialogue(const FOGNarrativeContext&,const FOGContentId&,
        const FOGNarrativeConversationView&,AActor* Speaker,AActor* Observer);
    void CloseDialogue();
private:
    void Observe(const TArray<FOGWorldEvent>&);
    void ReleaseWorld();
    void SuspendDocument(bool Requeue=true);
    void Background();
    void Foreground();
    void ShowLine();
    void StopMedia();
    bool StartMedia(const FOGContentId&,FName Cue,const FString& Text,const FOGEntityId& Speaker,
        const FOGContentId& Dialogue={},const FOGContentId& Node={},AActor* Subject=nullptr,AActor* Observer=nullptr);
    bool MatchesSpeaker(const FOGNarrativeMediaCue&,const FOGEntityId&) const;
    AActor* FindBody(const FOGEntityId&) const;
    bool SaveProgress(int32 Next,bool Dismissed,FString& Error);
    bool ReadProgress(const FOGAuthoredNarrativePresentation&,int32& Next,bool& Finished,FString& Error) const;
    void RestoreFace();
    void UpdateFace(double NativeSeconds);
    void AttachVoiceObserver(FName Event,UAudioComponent* Component);
    void ObserveVoicePercent(const UAudioComponent* Component,const USoundWave* Wave,float Percent);
    bool VerifyDialogueActors(AActor* Subject,AActor* Observer,const FOGEntityId& Speaker,
        const FOGContentId& Dialogue,const FOGContentId& Node) const;
    bool HasSpeakerBinding(AActor* Actor,const FOGEntityId& Entity) const;
    bool RetainPerformer(const FOGCanonicalReadStamp& Stamp,APlayerController* Viewer,const FOGNarrativeMediaCue& Cue);
    USkeletalMeshComponent* ObserveListener(const FOGNarrativeMediaCue& Cue) const;
    bool UpdateDelivery(UOGSharedMotionControllerComponent& Motion,const FOGNarrativeMediaCue& Cue,double Seconds);
    void StopDelivery();
    TWeakObjectPtr<UOGGameCoreSubsystem> Core;
    IOGWorldStore* BoundStore=nullptr;
    uint64 BoundDatabaseEpoch=0;
    FOGEntityId BoundRuler;
    FOGAuthoredNarrativePresentation Active;
    TArray<FOGEntityId> Pending;
    TSet<FOGEntityId> Observed;
    int32 LineIndex=0;
    FString PendingChoiceId,PendingChoiceToken;
    FOGEntityId PendingChoiceRequest;
    bool bApplyingAuthoredChoice=false;
    int32 PendingCursor=0;
    FOGEntityId MediaSpeaker;
    FOGEntityId OpeningAnchor;
    bool bRefreshLineMedia=false;
    FString DialogueWitness;
    UPROPERTY(Transient) TObjectPtr<UOGNativeDiscourseWidget> Widget;
    UPROPERTY(Transient) TObjectPtr<UOGSemanticAudioRuntime> CreatedAudio;
    UPROPERTY(Transient) TObjectPtr<UOGNarrativePresentationDefinition> MediaDefinition;
    TWeakObjectPtr<UOGSemanticAudioRuntime> Audio;
    TWeakObjectPtr<AActor> SpeakerBody;
    TWeakObjectPtr<APawn> ViewerPawn;
    TWeakObjectPtr<AActor> ViewerTarget;
    TSharedPtr<FOGDefinitionConsumerLease> MediaSource;
    TArray<TSharedPtr<FOGDefinitionConsumerLease>> DocumentSources;
    FGuid CameraHandle;
    FName AudioEvent;
    int32 MediaCueIndex=INDEX_NONE;
    double CameraElapsed=0;
    uint64 NextMediaId=1;
    bool bInitialized=false,bBackground=false,bPaused=false,bSawPlayingVoice=false,bNeedsRecovery=true;
    FDelegateHandle BackgroundHandle,ForegroundHandle,ProfileHandle;
    FOGPlayerProfileSettings Profile;
    struct FFaceValue
    {
        TWeakObjectPtr<USkeletalMeshComponent> Mesh;
        TWeakObjectPtr<USkeletalMesh> Asset;
        FName Morph;
        int32 TrackIndex=INDEX_NONE;
        float Original=0,Last=0;
    };
    TArray<FFaceValue> FaceValues;
    TWeakObjectPtr<UOGSharedMotionControllerComponent> FaceController;
    TWeakObjectPtr<UOGCharacterAppearanceComponent> FaceAppearance;
    TWeakObjectPtr<UOGSharedMotionControllerComponent> Delivery;
    uint64 DeliveryGeneration=0;
    TWeakObjectPtr<UAudioComponent> VoicePlayer;
    TWeakObjectPtr<USoundWave> VerifiedWave;
    TOptional<FOGCanonicalReadStamp> MediaObservation;
    FOGEntityId ObservedListener;
    FVector LastSubjectLocation=FVector::ZeroVector,LastObserverLocation=FVector::ZeroVector;
    double WaveDuration=0,LastNativeSeconds=-1;
    uint64 VoiceInstance=0;
    bool bSawWaveEnd=false,bTimingInvalid=false,bStoppingMedia=false;
};
