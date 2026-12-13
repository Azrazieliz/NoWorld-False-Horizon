#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "Engine/DataAsset.h"
#include "Runtime/OGSemanticAudioRuntime.h"
#include "Content/OGDefinitionLibrary.h"
#include "OGAdaptiveScoreComponent.generated.h"

class UOGGameCoreSubsystem;
struct FOGEntityId;
struct FOGTurnBattleState;
struct FStreamableHandle;

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGAdaptiveScoreRule
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FName RuleId;
    /** Independent exclusive musical layer. None preserves the original
     * single-track lane; named layers may play together. Synchronized stems
     * still belong in one authored MetaSound rather than separate clocks. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FName Layer;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) int32 Priority = 0;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) TArray<FName> RequiredTags;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) TArray<FName> ExcludedTags;
    /** Authored sound/MetaSound owns looping and any synchronized stems. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FOGSemanticAudioEventDefinition Audio;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, meta=(ClampMin="0")) float FadeInSeconds = 0.f;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, meta=(ClampMin="0")) float FadeOutSeconds = 0.f;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, meta=(ClampMin="0")) float MinimumHoldSeconds = 0.f;
    /** Sources with a strict context boundary can forbid a fading tail.
     * World-only music always stops immediately when leaving World mode. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly) bool bImmediateStopOnContextLoss=false;
    /** Source-authored dialogue mix. Defaults leave the score unchanged.
     * Actual voice playback, never pending media or captions, activates it. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, meta=(ClampMin="0",ClampMax="1")) float VoiceDuckGain = 1.f;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, meta=(ClampMin="0")) float VoiceDuckAttackSeconds = 0.f;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, meta=(ClampMin="0")) float VoiceDuckReleaseSeconds = 0.f;
};

/** Original score/rules supplied by content production, no generated music or lore. */
UCLASS(BlueprintType)
class OFFLINEGAME_API UOGAdaptiveScoreDefinition : public UDataAsset
{
    GENERATED_BODY()
public:
    UPROPERTY(EditAnywhere, BlueprintReadOnly) TArray<FOGAdaptiveScoreRule> Rules;
    bool Validate(FString& Error) const;
    /** Equal priorities use the RuleId lexical order, independent of array order. */
    const FOGAdaptiveScoreRule* Select(const TSet<FName>& Tags, bool bWorldPresentation = true) const;
    const FOGAdaptiveScoreRule* SelectLayer(FName Layer,const TSet<FName>& Tags,bool bWorldPresentation=true) const;
};

/** Read-only adaptive soundtrack director using the pawn's existing semantic audio/profile. */
UCLASS(ClassGroup=(OfflineGame), meta=(BlueprintSpawnableComponent))
class OFFLINEGAME_API UOGAdaptiveScoreComponent : public UActorComponent
{
    GENERATED_BODY()
public:
    UOGAdaptiveScoreComponent();
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Audio|Score")
    TSoftObjectPtr<UOGAdaptiveScoreDefinition> Score;
    /** Named state from actual biome/faction/weather/cinematic presentation providers.
     * Native inputs include mode.*, battle.*, environment.water.swimming and environment.water.diving.
     * Authored float inputs OGSwimming, OGDiving, OGTurnBattle and OGWorldBattle mirror the
     * corresponding state as 0 or 1 on the existing semantic audio runtime. */
    UFUNCTION(BlueprintCallable, Category="Audio|Score")
    bool SetContextTags(FName Provider, const TArray<FName>& Tags);
    UFUNCTION(BlueprintCallable, Category="Audio|Score")
    void ClearContextTags(FName Provider);
    UFUNCTION(BlueprintPure, Category="Audio|Score")
    FName GetCurrentRule() const { return GetCurrentLayerRule(NAME_None); }
    UFUNCTION(BlueprintPure, Category="Audio|Score")
    FName GetCurrentLayerRule(FName Layer) const;
    /** Refresh now at a meaningful transition; does not mutate simulation. */
    UFUNCTION(BlueprintCallable, Category="Audio|Score")
    void RefreshScore();
protected:
    virtual void BeginPlay() override;
    virtual void EndPlay(const EEndPlayReason::Type Reason) override;
    virtual void TickComponent(float DeltaTime, ELevelTick TickType,
        FActorComponentTickFunction* ThisTickFunction) override;
private:
    UPROPERTY(Transient) TObjectPtr<UOGAdaptiveScoreDefinition> ActiveScore;
    TSharedPtr<FOGDefinitionConsumerLease> ActiveScoreLease;
    TSharedPtr<FOGDefinitionConsumerLease> PendingScoreLease;
    TSharedPtr<FStreamableHandle> ScoreLoad;
    FSoftObjectPath RequestedScorePath;
    uint64 LoadGeneration=0;
    UPROPERTY(Transient) TObjectPtr<UOGSemanticAudioRuntime> Audio;
    TWeakObjectPtr<UOGGameCoreSubsystem> ObservedCore;
    TMap<FName, TArray<FName>> ProviderTags;
    TMap<FName, FName> EventsByRule;
    TSet<FName> FadingEvents;
    TSet<FName> ReadyEvents;
    struct FLayerState
    {
        FName CurrentRule;
        FName PendingRule;
        double CurrentStartedAt=0.0;
    };
    TMap<FName,FLayerState> Layers;
    bool bRefreshing=false;
    bool bInstallingScore=false;
    bool bClearingScore=false;
    bool bEndingScore=false;
    bool bAttemptedLoad = false;
    int64 LastAttemptedScoreRevision = -2;
    void HandleBattleCommitted(const FOGTurnBattleState& State, const FOGEntityId& Receipt);
    void HandleEventPlayed(FName Event, UAudioComponent* Component);
    void FinishScoreLoad(uint64 Generation);
    void RefreshLayer(FName Layer,const TSet<FName>& Tags,bool bWorldPresentation);
    void CommitTransition(FName Layer,FName RuleId);
    void RefreshVoiceMix();
    void ClearOwnedScore();
};
