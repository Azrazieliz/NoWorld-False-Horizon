#include "Animation/OGSharedMotionSceneComponent.h"
#include "Animation/OGSharedMotionControllerComponent.h"
#include "Engine/World.h"

UOGSharedMotionSceneComponent::UOGSharedMotionSceneComponent()
{
    PrimaryComponentTick.bCanEverTick=true; PrimaryComponentTick.bStartWithTickEnabled=false;
}
bool UOGSharedMotionSceneComponent::PrepareScene(FName Action,FName Context,bool Authorized,
    TArray<UOGSharedMotionControllerComponent*>& Ready,TArray<FOGSharedMotionSelection>& Selected,
    FString& Error,bool Staged) const
{
    Ready.Reset(); Selected.Reset(); Error.Reset();
    const auto Requested=Participants;
    const int32 Count=Requested.Num();
    if (!IsInGameThread() || !GetWorld() || Action.IsNone() || Context.IsNone() || Count<2)
    { Error=TEXT("A shared scene requires its source action/context and actual participant tracks."); return false; }
    TSet<UOGSharedMotionControllerComponent*> Controllers;
    TSet<FName> Roles;
    FName Group;
    bool Agree=true;
    for (const auto& Participant:Requested)
    {
        auto* Controller=Participant.Controller.Get();
        const FName Role=Participant.SourceRole;
        const auto& Original=Participant.Selection;
        if (!IsValid(Controller) || !Controller->GetOwner() || Role.IsNone() || Controller->GetWorld()!=GetWorld() ||
            Controllers.Contains(Controller) || Roles.Contains(Role) || !FMath::IsFinite(Participant.ResumeSeconds) ||
            Participant.ResumeSeconds<0 || Participant.ResumeSeconds!=Requested[0].ResumeSeconds ||
            (Participant.ResumeSeconds>0 && !Original.IsSet()) ||
            (!Original.IsEmpty() && (!Original.IsSet() || Original.Scene.IsNone())))
        { Error=TEXT("A native scene requires distinct actual bodies, source roles and complete original bindings."); return false; }
        Controllers.Add(Controller); Roles.Add(Role);
        FOGSharedMotionSelection Current;
        if (!Controller->SelectPerformance(Action,Context,Authorized,Count,Role,Original.Clip,Staged,Current) ||
            Current.Scene.IsNone() || (Original.IsSet() && !(Current==Original)))
        { Error=TEXT("An original scene track is missing or incompatible with its actual role and rig."); return false; }
        if (!Group.IsNone() && Current.Scene!=Group) Agree=false;
        Group=Current.Scene; Ready.Add(Controller); Selected.Add(MoveTemp(Current));
    }
    if (!Agree)
    {
        // Independent best-ranked tracks can belong to different takes. Join
        // their original grouped scene IDs before resolving any lower-ranked
        // candidates. Never enumerate the Cartesian product of participant clips.
        using FChoices=TMap<FName,TMap<FName,int32>>;
        TArray<FChoices> Choices;
        TMap<FName,int64> Scores;
        for (int32 I=0;I<Count;++I)
        {
            if (!IsValid(Ready[I])) { Error=TEXT("A participating body is no longer available."); return false; }
            auto& All=Choices.AddDefaulted_GetRef();
            const auto& Original=Requested[I].Selection;
            if (Original.IsSet()) All.FindOrAdd(Original.Scene).Add(Original.Clip,0);
            else Ready[I]->ListSceneSources(Action,Context,Count,Requested[I].SourceRole,All);
            if (I==0) for (const auto& Candidate:All) Scores.Add(Candidate.Key,0);
            for (auto It=Scores.CreateIterator();It;++It)
            {
                const auto* Tracks=All.Find(It.Key());
                if (!Tracks || Tracks->IsEmpty()) { It.RemoveCurrent(); continue; }
                int32 Best=MIN_int32;
                for (const auto& Track:*Tracks) Best=FMath::Max(Best,Track.Value);
                It.Value()+=Best;
            }
        }
        TArray<FName> Ordered; Scores.GetKeys(Ordered);
        Ordered.Sort([&](FName A,FName B)
        {
            const auto L=Scores.FindChecked(A),R=Scores.FindChecked(B);
            return L!=R?L>R:A.LexicalLess(B);
        });
        for (const auto Scene:Ordered)
        {
            TArray<FOGSharedMotionSelection> Common;
            for (int32 I=0;I<Count;++I)
            {
                if (!IsValid(Ready[I])) break;
                if (Selected[I].Scene==Scene) { Common.Add(Selected[I]); continue; }
                const auto& Options=Choices[I].FindChecked(Scene);
                TArray<FName> Keys; Options.GetKeys(Keys);
                Keys.Sort([&](FName A,FName B)
                {
                    const auto L=Options.FindChecked(A),R=Options.FindChecked(B);
                    return L!=R?L>R:A.LexicalLess(B);
                });
                for (const auto Clip:Keys)
                {
                    FOGSharedMotionSelection Exact;
                    if (Ready[I]->SelectPerformance(Action,Context,Authorized,Count,Requested[I].SourceRole,
                        Clip,Staged,Exact) && Exact.Scene==Scene)
                    { Common.Add(MoveTemp(Exact)); break; }
                }
                if (Common.Num()!=I+1) break;
            }
            if (Common.Num()==Count) { Selected=MoveTemp(Common); Agree=true; break; }
        }
        if (!Agree) { Error=TEXT("These native roles have no complete, jointly playable original take."); return false; }
    }
    if (Participants.Num()!=Count) { Error=TEXT("Scene membership changed during source preparation."); return false; }
    for (int32 I=0;I<Count;++I)
        if (!IsValid(Ready[I]) || Participants[I].Controller.Get()!=Ready[I] ||
            Participants[I].SourceRole!=Requested[I].SourceRole || Participants[I].ResumeSeconds!=Requested[I].ResumeSeconds ||
            !(Participants[I].Selection==Requested[I].Selection))
        { Error=TEXT("A scene role changed during source preparation."); return false; }
    return true;
}
bool UOGSharedMotionSceneComponent::CanStartSynchronizedScene(FName Action,FName Context,bool Authorized,FString& Error,bool Staged) const
{
    TArray<UOGSharedMotionControllerComponent*> Ready;
    TArray<FOGSharedMotionSelection> Sources;
    return PrepareScene(Action,Context,Authorized,Ready,Sources,Error,Staged);
}
bool UOGSharedMotionSceneComponent::SelectStagedScene(FName Action,FName Context,bool Authorized,
    TArray<FOGSharedMotionSelection>& Selected,FString& Error) const
{
    TArray<UOGSharedMotionControllerComponent*> Ready;
    return PrepareScene(Action,Context,Authorized,Ready,Selected,Error,true);
}
bool UOGSharedMotionSceneComponent::StartSynchronizedScene(FName Action,FName Context,bool Authorized)
{
    if (bStarting || bStopping) return false;
    TGuardValue<bool> StartGuard(bStarting,true);
    TArray<UOGSharedMotionControllerComponent*> Ready;
    TArray<FOGSharedMotionSelection> Selected;
    const auto Before=SceneEpoch;
    if (!PrepareScene(Action,Context,Authorized,Ready,Selected,Status) || SceneEpoch!=Before) return false;
    const auto Resume=Participants[0].ResumeSeconds;
    TArray<FName> Roles;
    for (const auto& Participant:Participants) Roles.Add(Participant.SourceRole);
    StopSynchronizedScene();
    if (SceneEpoch!=Before+1 || !GetWorld()) return false;
    const auto Attempt=SceneEpoch;
    ActiveSceneAction=Action; const float Start=GetWorld()->GetTimeSeconds();
    for (int32 I=0;I<Ready.Num();++I)
    {
        auto* Controller=Ready[I];
        if (!IsValid(Controller) || !Controller->PlayResolvedAction(Action,Context,Authorized,Ready.Num(),
                Roles[I],Selected[I].Clip,false,&Selected[I],Resume))
        {
            Status=TEXT("A prepared original scene track could not start.");
            if (SceneEpoch==Attempt) StopSynchronizedScene();
            return false;
        }
        if (!IsValid(Controller))
        { if (SceneEpoch==Attempt) StopSynchronizedScene(); return false; }
        if (SceneEpoch!=Attempt)
        {
            // A callback cancelled this start before its controller could
            // enter the active set. Retire only that exact playback.
            if (IsValid(Controller)) Controller->StopOwnedPresentationAction(Controller->GetPlaybackGeneration());
            return false;
        }
        Controller->SynchronizeToWorldTime(Start);
        Controller->SceneAnchorElapsed=Resume;
        Controller->ElapsedSeconds+=Resume;
        ActiveControllers.Add(Controller); ActiveGenerations.Add(Controller,Controller->GetPlaybackGeneration());
        ActiveSources.Add(Controller,Controller->CurrentMotionId);
        Controller->OnNativeMotionFinished.AddUObject(this,&ThisClass::HandleSourceFinished);
    }
    for (int32 I=0;I<Ready.Num();++I)
    {
        auto* Controller=Ready[I];
        const auto* Generation=ActiveGenerations.Find(Controller);
        if (!IsValid(Controller) || !Generation || Controller->GetPlaybackGeneration()!=*Generation ||
            Controller->CurrentSourceClipId!=Selected[I].Clip ||
            !Controller->IsPlayingAction() || !Controller->IsSceneTimeLocked())
        { Status=TEXT("A participant changed during synchronized source binding."); StopSynchronizedScene(); return false; }
    }
    for (auto* Controller:Ready)
        for (int32 I=0;I<Ready.Num();++I) if (Controller!=Ready[I])
        {
            auto& Other=Controller->ScenePartners.Add(Roles[I]);
            Other.Motion=Ready[I]; Other.Generation=Ready[I]->GetPlaybackGeneration();
        }
    Status.Reset(); bScenePlaying=true; SetComponentTickEnabled(true); return true;
}
void UOGSharedMotionSceneComponent::StopSynchronizedScene()
{
    ++SceneEpoch;
    if (bStopping) return;
    TGuardValue<bool> Stopping(bStopping,true);
    auto Releasing=MoveTemp(ActiveControllers);
    auto Generations=MoveTemp(ActiveGenerations);
    ActiveSources.Reset(); FinishedControllers.Reset();
    ActiveSceneAction=NAME_None; bScenePlaying=false; SetComponentTickEnabled(false);
    for (const auto& Ref:Releasing)
        if (auto* Controller=Ref.Get())
        {
            Controller->OnNativeMotionFinished.RemoveAll(this);
            if (const auto* Generation=Generations.Find(Ref); Generation &&
                Controller->GetPlaybackGeneration()==*Generation && Controller->IsPlayingAction())
                Controller->StopOwnedPresentationAction(*Generation);
        }
}
void UOGSharedMotionSceneComponent::HandleSourceFinished(UOGSharedMotionControllerComponent* Controller,FName Action,FName Source)
{
    if (!bScenePlaying || !Controller || Action!=ActiveSceneAction) return;
    const auto* Generation=ActiveGenerations.Find(Controller); const auto* ExpectedSource=ActiveSources.Find(Controller);
    if (!Generation || !ExpectedSource || *ExpectedSource!=Source || Controller->IsPlayingAction() ||
        Controller->GetPlaybackGeneration()!=*Generation+1) return;
    // Genuine shorter source tracks may finish while the other roles continue.
    FinishedControllers.Add(Controller); ActiveGenerations.Add(Controller,Controller->GetPlaybackGeneration());
}
void UOGSharedMotionSceneComponent::TickComponent(float Delta,ELevelTick Tick,FActorComponentTickFunction* Function)
{
    Super::TickComponent(Delta,Tick,Function); if (!bScenePlaying) return;
    for (const auto& Ref:ActiveControllers)
    {
        auto* Controller=Ref.Get(); const auto* Generation=ActiveGenerations.Find(Ref);
        if (!Controller || !Generation || Controller->GetPlaybackGeneration()!=*Generation ||
            (FinishedControllers.Contains(Ref)?Controller->IsPlayingAction():!Controller->IsPlayingAction()))
        { StopSynchronizedScene(); return; }
    }
    if (FinishedControllers.Num()==ActiveControllers.Num()) StopSynchronizedScene();
}
void UOGSharedMotionSceneComponent::EndPlay(const EEndPlayReason::Type Reason)
{ StopSynchronizedScene(); Super::EndPlay(Reason); }
