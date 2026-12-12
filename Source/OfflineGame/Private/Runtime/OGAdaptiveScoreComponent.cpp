#include "Runtime/OGAdaptiveScoreComponent.h"

#include "Combat/OGTurnBattle.h"
#include "Components/AudioComponent.h"
#include "Engine/AssetManager.h"
#include "Engine/StreamableManager.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "Runtime/OGPresentationModeSubsystem.h"
#include "Sound/SoundAttenuation.h"
#include "Sound/SoundBase.h"
#include "World/OGTraversalFramework.h"

namespace
{
const FName SwimmingTag(TEXT("environment.water.swimming"));
const FName DivingTag(TEXT("environment.water.diving"));
const FName TurnBattleTag(TEXT("battle.turn"));
const FName WorldBattleTag(TEXT("battle.world"));

bool VerifyScoreAudioSources(const FOGSemanticAudioEventDefinition& Definition,
    const FOGDefinitionConsumerLease& Lease,FString& Error)
{
    // Rule metadata is not authority over a dynamically selected Sound or
    // attenuation asset. Validate both hard and soft authored references.
    return (!Definition.Sound || Lease.ValidateAsset(FSoftObjectPath(Definition.Sound.Get()),Error)) &&
        (Definition.SoftSound.IsNull() || Lease.ValidateAsset(Definition.SoftSound.ToSoftObjectPath(),Error)) &&
        (!Definition.Attenuation || Lease.ValidateAsset(FSoftObjectPath(Definition.Attenuation.Get()),Error)) &&
        (Definition.SoftAttenuation.IsNull() || Lease.ValidateAsset(Definition.SoftAttenuation.ToSoftObjectPath(),Error));
}

bool ReservedScoreTag(FName Tag)
{
    const FString Name = Tag.ToString();
    return Name.StartsWith(TEXT("mode.")) || Name.StartsWith(TEXT("battle.")) ||
        Tag == SwimmingTag || Tag == DivingTag;
}

void ApplyNativeAudioContext(UOGSemanticAudioRuntime& Audio, const FOGTurnBattleState* Battle,
    const UOGTraversalCapabilityComponent* Traversal, TSet<FName>* Tags = nullptr)
{
    const bool bRunning = Battle && Battle->Status == EOGTurnBattleStatus::Running;
    const EOGTraversalMode TraversalMode = Traversal ? Traversal->GetTraversalMode() : EOGTraversalMode::Ground;
    const struct
    {
        FName Tag;
        FName Parameter;
        bool bActive;
    } States[] = {
        { SwimmingTag, FName(TEXT("OGSwimming")), TraversalMode == EOGTraversalMode::Swimming },
        { DivingTag, FName(TEXT("OGDiving")), TraversalMode == EOGTraversalMode::Diving },
        { TurnBattleTag, FName(TEXT("OGTurnBattle")), bRunning && Battle->ExecutionMode == EOGCombatExecutionMode::Turn },
        { WorldBattleTag, FName(TEXT("OGWorldBattle")), bRunning && Battle->ExecutionMode == EOGCombatExecutionMode::World }
    };
    for (const auto& State : States)
    {
        Audio.SetEnvironmentState(State.Parameter, State.bActive ? 1.f : 0.f);
        if (Tags && State.bActive) Tags->Add(State.Tag);
    }

    if (!Tags) return;
    Tags->Add(bRunning ? FName(TEXT("battle.running")) : FName(TEXT("battle.idle")));
    if (bRunning && Battle->EncounterDefinitionId.IsValid())
    {
        const FString EncounterTag = TEXT("battle.encounter.") + Battle->EncounterDefinitionId.Value;
        if (EncounterTag.Len() < NAME_SIZE) Tags->Add(FName(*EncounterTag));
    }
}
}

bool UOGAdaptiveScoreDefinition::Validate(FString& Error) const
{
    Error.Reset();
    TSet<FName> Ids;
    for (const FOGAdaptiveScoreRule& Rule : Rules)
    {
        if (Rule.RuleId.IsNone() || Ids.Contains(Rule.RuleId) ||
            Rule.Audio.Category != EOGSemanticAudioCategory::Music || Rule.Audio.bSpatial ||
            (!Rule.Audio.Sound && Rule.Audio.SoftSound.IsNull()) ||
            Rule.Audio.Haptic || !Rule.Audio.SoftHaptic.IsNull() ||
            !FMath::IsFinite(Rule.Audio.Gain) || Rule.Audio.Gain < 0.f || Rule.Audio.Gain > 1.f ||
            !FMath::IsFinite(Rule.FadeInSeconds) || Rule.FadeInSeconds < 0.f ||
            !FMath::IsFinite(Rule.FadeOutSeconds) || Rule.FadeOutSeconds < 0.f ||
            !FMath::IsFinite(Rule.MinimumHoldSeconds) || Rule.MinimumHoldSeconds < 0.f ||
            !FMath::IsFinite(Rule.VoiceDuckGain) || Rule.VoiceDuckGain<0.f || Rule.VoiceDuckGain>1.f ||
            !FMath::IsFinite(Rule.VoiceDuckAttackSeconds) || Rule.VoiceDuckAttackSeconds<0.f ||
            !FMath::IsFinite(Rule.VoiceDuckReleaseSeconds) || Rule.VoiceDuckReleaseSeconds<0.f ||
            Rule.Audio.CooldownSeconds != 0.f)
        {
            Error = TEXT("Score rules need unique IDs, real nonspatial music, finite envelopes and no haptic/cooldown.");
            return false;
        }
        Ids.Add(Rule.RuleId);
        TSet<FName> Seen;
        for (FName Tag : Rule.RequiredTags)
        {
            if (Tag.IsNone() || Seen.Contains(Tag)) { Error = TEXT("Duplicate/empty required score tag."); return false; }
            Seen.Add(Tag);
        }
        for (FName Tag : Rule.ExcludedTags)
        {
            if (Tag.IsNone() || Seen.Contains(Tag)) { Error = TEXT("Duplicate/contradictory score tag."); return false; }
            Seen.Add(Tag);
        }
    }
    return true;
}

const FOGAdaptiveScoreRule* UOGAdaptiveScoreDefinition::Select(const TSet<FName>& Tags, bool bWorldPresentation) const
{
    return SelectLayer(NAME_None,Tags,bWorldPresentation);
}

const FOGAdaptiveScoreRule* UOGAdaptiveScoreDefinition::SelectLayer(FName Layer,const TSet<FName>& Tags,bool bWorldPresentation) const
{
    const FOGAdaptiveScoreRule* Selected = nullptr;
    for (const FOGAdaptiveScoreRule& Rule : Rules)
    {
        if (Rule.Layer!=Layer) continue;
        if (Rule.Audio.bWorldOnly && !bWorldPresentation) continue;
        bool bMatches = true;
        for (FName Tag : Rule.RequiredTags) if (!Tags.Contains(Tag)) { bMatches = false; break; }
        if (!bMatches) continue;
        for (FName Tag : Rule.ExcludedTags) if (Tags.Contains(Tag)) { bMatches = false; break; }
        if (bMatches && (!Selected || Rule.Priority > Selected->Priority ||
            (Rule.Priority == Selected->Priority && Rule.RuleId.LexicalLess(Selected->RuleId)))) Selected = &Rule;
    }
    return Selected;
}

UOGAdaptiveScoreComponent::UOGAdaptiveScoreComponent()
{
    PrimaryComponentTick.bCanEverTick = true;
    PrimaryComponentTick.TickInterval = 0.25f;
    ComponentTags.Add(TEXT("OG.PresentationPersistent"));
}

bool UOGAdaptiveScoreComponent::SetContextTags(FName Provider, const TArray<FName>& Tags)
{
    if (Provider.IsNone()) return false;
    TSet<FName> Seen;
    for (FName Tag : Tags)
    {
        if (Tag.IsNone() || ReservedScoreTag(Tag) || Seen.Contains(Tag)) return false;
        Seen.Add(Tag);
    }
    ProviderTags.Add(Provider, Tags);
    RefreshScore();
    return true;
}

void UOGAdaptiveScoreComponent::ClearContextTags(FName Provider)
{
    ProviderTags.Remove(Provider);
    RefreshScore();
}

void UOGAdaptiveScoreComponent::BeginPlay()
{
    Super::BeginPlay();
    Audio = GetOwner() ? GetOwner()->FindComponentByClass<UOGSemanticAudioRuntime>() : nullptr;
    if (Audio) Audio->OnSemanticEventPlayed.AddUObject(this, &ThisClass::HandleEventPlayed);
    if (UGameInstance* GI = GetWorld() ? GetWorld()->GetGameInstance() : nullptr)
    {
        if (UOGGameCoreSubsystem* Core = GI->GetSubsystem<UOGGameCoreSubsystem>())
        {
            ObservedCore = Core;
            Core->OnNativeBattleStateCommitted.AddUObject(this, &ThisClass::HandleBattleCommitted);
            Core->OnCanonicalRuntimeReleasing.AddUObject(this, &ThisClass::ClearOwnedScore);
        }
    }
    RefreshScore();
}

void UOGAdaptiveScoreComponent::HandleBattleCommitted(const FOGTurnBattleState&, const FOGEntityId&)
{
    RefreshScore();
}

void UOGAdaptiveScoreComponent::RefreshScore()
{
    if (bRefreshing || bInstallingScore || bClearingScore || bEndingScore ||
        !GetWorld() || !Audio || !GetWorld()->IsGameWorld()) return;
    TGuardValue<bool> RefreshGuard(bRefreshing,true);
    const APawn* Pawn = Cast<APawn>(GetOwner());
    if (Pawn && !Pawn->IsLocallyControlled()) { ClearOwnedScore(); return; }
    UGameInstance* GI = GetWorld()->GetGameInstance();
    const UOGGameCoreSubsystem* Core = GI ? GI->GetSubsystem<UOGGameCoreSubsystem>() : nullptr;
    if (!Core || !Core->IsCoreReady()) { ClearOwnedScore(); return; }

    auto* Library=UOGDefinitionLibrary::Get();
    const int64 DefinitionRevision=Library?Library->GetRevision():-1;
    auto* Host=Core->GetOptionalPackageHost();
    const FSoftObjectPath ScorePath=Score.ToSoftObjectPath();
    if (RequestedScorePath!=ScorePath)
    {
        const auto* Store=Core->GetWorldStore();
        ClearOwnedScore();
        if (bEndingScore || !IsValid(Core) || !Core->IsCoreReady() ||
            Core->GetWorldStore()!=Store || Score.ToSoftObjectPath()!=ScorePath) return;
        RequestedScorePath=ScorePath;
    }
    if (Pawn && (!IsValid(Pawn) || !Pawn->IsLocallyControlled())) return;
    TSet<FName> Tags;
    const UOGPresentationModeSubsystem* Modes = GI->GetSubsystem<UOGPresentationModeSubsystem>();
    const bool bWorld = !Modes || Modes->GetMode() == EOGPresentationMode::World;
    Tags.Add(bWorld ? FName(TEXT("mode.world")) : FName(TEXT("mode.ruler")));
    const auto* Traversal = bWorld && Pawn ? Pawn->FindComponentByClass<UOGTraversalCapabilityComponent>() : nullptr;
    const FOGTurnBattle* Battle = Core->GetOwnedNativeEncounter();
    ApplyNativeAudioContext(*Audio,Battle?&Battle->GetState():nullptr,Traversal,&Tags);
    if (!bAttemptedLoad || (!ActiveScore && !ScoreLoad && LastAttemptedScoreRevision!=DefinitionRevision))
    {
        bAttemptedLoad=true;
        LastAttemptedScoreRevision=DefinitionRevision;
        if (Score.IsNull()) return;
        FString Error;
        TUniquePtr<FOGDefinitionConsumerLease> Lease;
        if (auto* Published=Score.Get(); Library && Published)
            Lease=Library->AcquireAssetConsumer(Published,Host,Error,true);
        else Lease=FOGDefinitionConsumerLease::ForBase(Host,ScorePath,Error);
        if (!Lease || !Lease->ValidateAsset(ScorePath,Error))
        { UE_LOG(LogTemp,Warning,TEXT("Adaptive score has no verified source: %s"),*Error); return; }
        PendingScoreLease=MakeShareable(Lease.Release());
        const uint64 Generation=++LoadGeneration;
        if (Score.Get()) FinishScoreLoad(Generation);
        else
        {
            ScoreLoad=UAssetManager::GetStreamableManager().RequestAsyncLoad(ScorePath,
                FStreamableDelegate::CreateUObject(this,&ThisClass::FinishScoreLoad,Generation),
                FStreamableManager::DefaultAsyncLoadPriority,false,true);
            if (!ScoreLoad) { PendingScoreLease.Reset(); return; }
            const auto StartedLoad=ScoreLoad;
            StartedLoad->StartStalledHandle();
        }
    }
    if (!ActiveScore) return;
    FString ResidencyError;
    if (!ActiveScoreLease || FSoftObjectPath(ActiveScore.Get())!=ScorePath ||
        !ActiveScoreLease->ValidateAsset(ScorePath,ResidencyError))
    { ClearOwnedScore(); return; }
    const uint64 Generation=LoadGeneration;
    for (const auto& Pair : ProviderTags) for (FName Tag : Pair.Value) Tags.Add(Tag);
    for (auto It=FadingEvents.CreateIterator();It;++It)
        if (!Audio->IsSemanticSoundActiveOrPending(*It)) { ReadyEvents.Remove(*It); It.RemoveCurrent(); }
    for (const auto& Rule:ActiveScore->Rules)
    {
        const FName Event=EventsByRule.FindRef(Rule.RuleId);
        if (!FadingEvents.Contains(Event)) continue;
        bool ContextValid=true;
        for (FName Tag:Rule.RequiredTags) ContextValid&=Tags.Contains(Tag);
        for (FName Tag:Rule.ExcludedTags) ContextValid&=!Tags.Contains(Tag);
        if ((Rule.Audio.bWorldOnly && !bWorld) || (Rule.bImmediateStopOnContextLoss && !ContextValid))
        {
            FadingEvents.Remove(Event); ReadyEvents.Remove(Event);
            Audio->StopSemanticEvent(Event);
            if (Generation!=LoadGeneration || !ActiveScore) return;
        }
    }
    TArray<FName> LayerNames;
    Layers.GetKeys(LayerNames);
    LayerNames.Sort(FNameLexicalLess());
    for (FName Layer:LayerNames)
    {
        RefreshLayer(Layer,Tags,bWorld);
        if (Generation!=LoadGeneration || !ActiveScore) return;
    }
    RefreshVoiceMix();
}

void UOGAdaptiveScoreComponent::FinishScoreLoad(uint64 Generation)
{
    if (bEndingScore || bClearingScore || Generation!=LoadGeneration ||
        !PendingScoreLease || RequestedScorePath!=Score.ToSoftObjectPath()) return;
    auto* Core=ObservedCore.Get();
    const APawn* Pawn=Cast<APawn>(GetOwner());
    if (!Core || !Core->IsCoreReady() || (Pawn && !Pawn->IsLocallyControlled()))
    { ClearOwnedScore(); return; }
    FString Error;
    auto* Candidate=Score.Get();
    if (!Audio || !Candidate || FSoftObjectPath(Candidate)!=RequestedScorePath ||
        !PendingScoreLease->ValidateAsset(RequestedScorePath,Error) || !Candidate->Validate(Error))
    {
        ScoreLoad.Reset(); PendingScoreLease.Reset();
        UE_LOG(LogTemp,Warning,TEXT("Exact authored adaptive score unavailable: %s"),*Error);
        return;
    }
    for (const auto& Rule:Candidate->Rules)
        if (!VerifyScoreAudioSources(Rule.Audio,*PendingScoreLease,Error))
        {
            ScoreLoad.Reset(); PendingScoreLease.Reset();
            UE_LOG(LogTemp,Warning,TEXT("Adaptive score rule has no verified native source: %s"),*Error);
            return;
        }
    {
        TGuardValue<bool> Installing(bInstallingScore,true);
        ActiveScore=Candidate;
        ActiveScoreLease=MoveTemp(PendingScoreLease);
        const auto Lease=ActiveScoreLease;
        ScoreLoad.Reset();
        auto* Dispatcher=Audio.Get();
        for (int32 Index=0;Index<Candidate->Rules.Num();++Index)
        {
            const auto Rule=Candidate->Rules[Index];
            // Old cleanup must never unregister a later source instance.
            const FName Event(*FString::Printf(TEXT("Score.%u.%llu.%d"),GetUniqueID(),
                static_cast<unsigned long long>(Generation),Index));
            const bool Registered=Dispatcher->RegisterVerifiedEventDefinition(Event,Rule.Audio,Lease,Error);
            if (Generation!=LoadGeneration || ActiveScore.Get()!=Candidate || Audio.Get()!=Dispatcher)
            {
                if (Registered && IsValid(Dispatcher)) Dispatcher->UnregisterEventDefinition(Event);
                return;
            }
            if (!Registered) { ClearOwnedScore(); return; }
            EventsByRule.Add(Rule.RuleId,Event);
            Layers.FindOrAdd(Rule.Layer);
        }
    }
    RefreshScore();
}

FName UOGAdaptiveScoreComponent::GetCurrentLayerRule(FName Layer) const
{
    const auto* State=Layers.Find(Layer);
    return State?State->CurrentRule:NAME_None;
}

void UOGAdaptiveScoreComponent::RefreshLayer(FName Layer,const TSet<FName>& Tags,bool bWorld)
{
    if (!ActiveScore || !Audio || !GetWorld()) return;
    const uint64 Generation=LoadGeneration;
    auto* State=Layers.Find(Layer);
    if (!State) return;
    const auto* Desired=ActiveScore->SelectLayer(Layer,Tags,bWorld);
    const FName DesiredId = Desired ? Desired->RuleId : NAME_None;
    const double Now = GetWorld()->GetTimeSeconds();
    const FOGAdaptiveScoreRule* Current = ActiveScore->Rules.FindByPredicate(
        [State](const FOGAdaptiveScoreRule& R) { return R.RuleId == State->CurrentRule; });
    // Losing an authored context never waits for a musical minimum hold.
    bool bCurrentEligible = Current && (!Current->Audio.bWorldOnly || bWorld);
    if (Current)
    {
        for (FName Tag : Current->RequiredTags) bCurrentEligible &= Tags.Contains(Tag);
        for (FName Tag : Current->ExcludedTags) bCurrentEligible &= !Tags.Contains(Tag);
    }
    const bool bHoldingCurrent = Current && bCurrentEligible && DesiredId != State->CurrentRule &&
        Audio->IsSemanticSoundActiveOrPending(EventsByRule.FindRef(State->CurrentRule)) &&
        Now - State->CurrentStartedAt < Current->MinimumHoldSeconds;
    // Cancel an obsolete async load even when the new selection is the
    // currently audible track. Its completion must not change the score later.
    if (!State->PendingRule.IsNone() && (State->PendingRule != DesiredId || bHoldingCurrent))
    {
        const FName Obsolete=EventsByRule.FindRef(State->PendingRule);
        State->PendingRule = NAME_None; ReadyEvents.Remove(Obsolete);
        Audio->StopSemanticEvent(Obsolete);
        if (Generation!=LoadGeneration) return;
    }
    if (bHoldingCurrent) return;
    // Release an ineligible current selection while the replacement loads.
    // World-only and explicitly strict contexts forbid an outgoing tail;
    // other sources use the actual authored fade without a replacement wait.
    if (Current && !bCurrentEligible)
    {
        const FName Invalid=EventsByRule.FindRef(State->CurrentRule);
        if ((Current->Audio.bWorldOnly && !bWorld) || Current->bImmediateStopOnContextLoss)
        {
            State->CurrentRule=NAME_None;
            FadingEvents.Remove(Invalid); ReadyEvents.Remove(Invalid);
            Audio->StopSemanticEvent(Invalid);
            if (Generation!=LoadGeneration) return;
        }
        else
        {
            FadingEvents.Add(Invalid); State->CurrentRule=NAME_None;
            Audio->TransitionSemanticEvent(Invalid,0.f,Current->FadeOutSeconds,true);
            if (Generation!=LoadGeneration) return;
        }
    }
    if (DesiredId == State->CurrentRule && !State->CurrentRule.IsNone() &&
        Audio->IsSemanticSoundActiveOrPending(EventsByRule.FindRef(State->CurrentRule))) return;
    if (DesiredId == State->PendingRule && !State->PendingRule.IsNone() &&
        Audio->IsSemanticSoundActiveOrPending(EventsByRule.FindRef(State->PendingRule)))
    {
        if (ReadyEvents.Contains(EventsByRule.FindRef(State->PendingRule))) CommitTransition(Layer,State->PendingRule);
        return;
    }
    if (!State->PendingRule.IsNone())
    {
        const FName Pending=EventsByRule.FindRef(State->PendingRule);
        State->PendingRule=NAME_None; ReadyEvents.Remove(Pending);
        Audio->StopSemanticEvent(Pending);
        if (Generation!=LoadGeneration) return;
    }
    if (!Desired)
    {
        CommitTransition(Layer,NAME_None);
        return;
    }
    const FName Event = EventsByRule.FindRef(DesiredId);
    // A fast reversal can reuse the still-fading original sound without restarting it.
    if (FadingEvents.Remove(Event) > 0 && Audio->IsSemanticSoundActiveOrPending(Event))
    {
        CommitTransition(Layer,DesiredId);
        return;
    }
    if (Audio->IsSemanticEventActiveOrPending(Event) && !Audio->IsSemanticSoundActiveOrPending(Event))
    {
        Audio->StopSemanticEvent(Event);
        if (Generation!=LoadGeneration) return;
    }
    State->PendingRule = DesiredId;
    ReadyEvents.Remove(Event);
    const bool Started=Audio->PlaySemanticEventWithEnvelope(Event,GetOwner()->GetActorLocation(),0.f);
    if (Generation!=LoadGeneration) return;
    if (!Started || !Audio->IsSemanticSoundActiveOrPending(Event))
    {
        State->PendingRule=NAME_None;
        if (Started) Audio->StopSemanticEvent(Event);
    }
    else if (ReadyEvents.Contains(Event)) CommitTransition(Layer,DesiredId);
}

void UOGAdaptiveScoreComponent::HandleEventPlayed(FName Event, UAudioComponent* Component)
{
    if (!IsValid(Component) || !Component->IsPlaying()) return;
    for (const auto& Pair:Layers)
        if (!Pair.Value.PendingRule.IsNone() && EventsByRule.FindRef(Pair.Value.PendingRule)==Event)
        { ReadyEvents.Add(Event); break; }
    // Also reacts to actual voice starts on the shared semantic dispatcher.
    // A reentrant synchronous start is consumed by its outer RefreshLayer.
    RefreshScore();
}

void UOGAdaptiveScoreComponent::CommitTransition(FName Layer,FName RuleId)
{
    if (!Audio || !ActiveScore) return;
    auto* State=Layers.Find(Layer);
    if (!State) return;
    const uint64 Generation=LoadGeneration;
    if (!State->CurrentRule.IsNone() && State->CurrentRule != RuleId)
    {
        const FOGAdaptiveScoreRule* Previous = ActiveScore->Rules.FindByPredicate(
            [State](const FOGAdaptiveScoreRule& R) { return R.RuleId == State->CurrentRule; });
        const FName Old = EventsByRule.FindRef(State->CurrentRule);
        Audio->TransitionSemanticEvent(Old, 0.f, Previous ? Previous->FadeOutSeconds : 0.f, true);
        if (Generation!=LoadGeneration) return;
        FadingEvents.Add(Old);
    }
    State->CurrentRule = RuleId;
    State->PendingRule = NAME_None;
    State->CurrentStartedAt = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.0;
    if (!RuleId.IsNone())
    {
        const FOGAdaptiveScoreRule* Next = ActiveScore->Rules.FindByPredicate(
            [RuleId](const FOGAdaptiveScoreRule& R) { return R.RuleId == RuleId; });
        const FName Event=EventsByRule.FindRef(RuleId);
        const bool VoicePlaying=Audio->IsCategoryPlaying(EOGSemanticAudioCategory::Voice);
        Audio->TransitionSemanticMix(Event,Next && VoicePlaying?Next->VoiceDuckGain:1.f,0.f);
        Audio->TransitionSemanticEvent(Event,1.f,Next?Next->FadeInSeconds:0.f,false);
        if (Generation!=LoadGeneration) return;
        ReadyEvents.Remove(Event);
    }
}

void UOGAdaptiveScoreComponent::RefreshVoiceMix()
{
    if (!Audio || !ActiveScore) return;
    const bool Playing=Audio->IsCategoryPlaying(EOGSemanticAudioCategory::Voice);
    for (const auto& Rule:ActiveScore->Rules)
        Audio->TransitionSemanticMix(EventsByRule.FindRef(Rule.RuleId),Playing?Rule.VoiceDuckGain:1.f,
            Playing?Rule.VoiceDuckAttackSeconds:Rule.VoiceDuckReleaseSeconds);
}

void UOGAdaptiveScoreComponent::ClearOwnedScore()
{
    if (bClearingScore) return;
    TGuardValue<bool> Clearing(bClearingScore,true);
    ++LoadGeneration;
    auto Cancelled=MoveTemp(ScoreLoad);
    auto PendingLease=MoveTemp(PendingScoreLease);
    auto RetiredLease=MoveTemp(ActiveScoreLease);
    auto RetiredEvents=MoveTemp(EventsByRule); EventsByRule.Reset();
    bAttemptedLoad=false;
    RequestedScorePath.Reset();
    ActiveScore=nullptr;
    Layers.Reset(); ReadyEvents.Reset();
    FadingEvents.Reset();
    if (Cancelled) Cancelled->CancelHandle();
    if (IsValid(Audio.Get()))
    {
        // Retain original leases through stopping native owned instances.
        for (const auto& Pair:RetiredEvents) Audio->UnregisterEventDefinition(Pair.Value);
        ApplyNativeAudioContext(*Audio,nullptr,nullptr);
    }
    PendingLease.Reset(); RetiredLease.Reset();
}

void UOGAdaptiveScoreComponent::TickComponent(float DeltaTime, ELevelTick TickType,
    FActorComponentTickFunction* ThisTickFunction)
{
    Super::TickComponent(DeltaTime, TickType, ThisTickFunction);
    RefreshScore();
}

void UOGAdaptiveScoreComponent::EndPlay(const EEndPlayReason::Type Reason)
{
    bEndingScore=true;
    if (UOGGameCoreSubsystem* Core = ObservedCore.Get())
    {
        Core->OnNativeBattleStateCommitted.RemoveAll(this);
        Core->OnCanonicalRuntimeReleasing.RemoveAll(this);
    }
    ObservedCore.Reset();
    if (Audio) Audio->OnSemanticEventPlayed.RemoveAll(this);
    ClearOwnedScore();
    Super::EndPlay(Reason);
}
