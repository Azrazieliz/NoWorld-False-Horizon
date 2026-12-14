#include "Narrative/OGNarrativeSessionSubsystem.h"

#include "Combat/OGTurnBattle.h"
#include "Combat/OGWorldActionRuntime.h"
#include "Characters/OGContentCharacterActors.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "Narrative/OGNarrativeWorldActor.h"
#include "Narrative/OGNarrativeFingerprint.h"
#include "Koikatsu/OGLuminousV3PlayableCharacter.h"
#include "Misc/CoreDelegates.h"
#include "UI/OGGate12OwnedWorldCharacterBinding.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "Runtime/OGWorldStrategicRuntime.h"
#include "Runtime/OGCanonicalCharacterPresentation.h"
#include "Runtime/OGNarrativePresentation.h"
#include "Runtime/OGGate12RulerSessionSubsystem.h"
#include "World/OGWorldSimulationReceiver.h"

namespace
{
bool IsNarrativePresenceAt(const FOGWorldPresenceRecord& Presence, const FOGEntityId& Entity, int64 Tick)
{
    return Entity.IsValid() && Presence.EntityId==Entity && Presence.LocationId.IsValid() &&
        !Presence.LocalPosition.ContainsNaN() && Presence.UpdatedWorldTick>=0 && Presence.UpdatedWorldTick<=Tick;
}
}

void UOGNarrativeSessionSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
    Super::Initialize(Collection);
    Collection.InitializeDependency<UOGGameCoreSubsystem>();
    Collection.InitializeDependency<UOGGate12RulerSessionSubsystem>();
    BoundCore = GetGameInstance()->GetSubsystem<UOGGameCoreSubsystem>();
    if (auto* Core = BoundCore.Get())
    {
        Core->OnCanonicalRuntimeReleasing.AddUObject(this, &ThisClass::HandleRuntimeReleasing);
        Core->OnCanonicalWorldEventsCommitted.AddUObject(this, &ThisClass::QueueQuestClosingEvents);
    }
    QuestLifecycleForegroundHandle = FCoreDelegates::ApplicationHasEnteredForegroundDelegate.AddUObject(
        this, &ThisClass::OnQuestLifecycleForeground);
    QuestLifecycleTicker = FTSTicker::GetCoreTicker().AddTicker(
        FTickerDelegate::CreateUObject(this, &ThisClass::TickQuestLifecycle), 0.5f);
}

void UOGNarrativeSessionSubsystem::Deinitialize()
{
    FTSTicker::GetCoreTicker().RemoveTicker(QuestLifecycleTicker);
    QuestLifecycleTicker.Reset();
    FCoreDelegates::ApplicationHasEnteredForegroundDelegate.Remove(QuestLifecycleForegroundHandle);
    QuestLifecycleForegroundHandle.Reset();
    if (auto* Core = BoundCore.Get())
    {
        Core->OnCanonicalWorldEventsCommitted.RemoveAll(this);
        Core->OnCanonicalRuntimeReleasing.RemoveAll(this);
    }
    HandleRuntimeReleasing();
    Super::Deinitialize();
}

void UOGNarrativeSessionSubsystem::HandleRuntimeReleasing()
{
    ClearAuthoredChoiceReview();
    ResetQuestLifecycle();
    CloseSubject();
}
void UOGNarrativeSessionSubsystem::ClearReview()
{
    ReviewedCommand = FOGNarrativeCommand();
    ReviewedToken.Reset();
    ReviewedRuler = FOGEntityId();
    bReviewedRequiresSubject = false;
}
void UOGNarrativeSessionSubsystem::CloseSubject()
{
    if (auto* Presenter=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGNativeNarrativePresenter>():nullptr)
        Presenter->CloseDialogue();
    ClearReview();
    SubjectActor.Reset();
    SubjectInteractor.Reset();
}

bool UOGNarrativeSessionSubsystem::CanOpenWorldSubject(const AActor& Subject,
    const AActor* Interactor, FString& Error) const
{
    FOGNarrativeContext Context;
    return ResolveWorldSubject(Subject, Interactor, Context, Error);
}

bool UOGNarrativeSessionSubsystem::ResolveWorldSubject(const AActor& Subject,
    const AActor* Interactor, FOGNarrativeContext& Out, FString& Error,bool bAllowActionTransaction) const
{
    Error.Reset();
    Out = FOGNarrativeContext();
    const auto* Placed = Cast<AOGNarrativeWorldActor>(&Subject);
    const auto* Npc = Cast<AOGNarrativeWorldCharacter>(&Subject);
    if (!Placed && !Npc)
    { Error = TEXT("The World actor has no narrative binding."); return false; }
    const FText& Prompt = Placed ? Placed->InteractionPrompt : Npc->InteractionPrompt;
    const float Range = Placed ? Placed->InteractionRangeCm : Npc->InteractionRangeCm;
    const APawn* Pawn = Cast<APawn>(Interactor);
    const UWorld* World = Subject.GetWorld();
    if (!IsInGameThread() || !World || !World->IsGameWorld() || !Pawn ||
        Pawn->GetWorld() != World || !Pawn->IsLocallyControlled() ||
        !Cast<APlayerController>(Pawn->GetController()) || Subject.IsActorBeingDestroyed() ||
        Prompt.IsEmpty() || !FMath::IsFinite(Range) || Range <= 0.f ||
        FVector::DistSquared(Subject.GetActorLocation(), Pawn->GetActorLocation()) > FMath::Square(Range))
    { Error = TEXT("An actual local character and nearby authored canonical subject are required."); return false; }
    const UGameInstance* Game = GetGameInstance();
    const UOGGameCoreSubsystem* Core = Game ? Game->GetSubsystem<UOGGameCoreSubsystem>() : nullptr;
    const UOGGate12RulerSessionSubsystem* Ruler = Game ? Game->GetSubsystem<UOGGate12RulerSessionSubsystem>() : nullptr;
    IOGWorldStore* Store = Core ? Core->GetWorldStore() : nullptr;
    if (!Core || !Core->IsCoreReady() || !Store || !Store->IsOpen() || (Store->IsWriteTransactionActive()&&!bAllowActionTransaction) ||
        !Ruler || !Ruler->IsBoundToStoredRuler())
    { Error = TEXT("Canonical narrative context is unavailable."); return false; }
    const FOGTurnBattle* Battle = Core->GetOwnedLuminousTurnBattle();
    if (Battle && Battle->GetState().Status == EOGTurnBattleStatus::Running)
    { Error = TEXT("Resolve the current battle before starting a conversation."); return false; }
    FCollisionQueryParams Query(SCENE_QUERY_STAT(OGNarrativeInteraction), false, Pawn);
    FHitResult Hit;
    if (World->LineTraceSingleByChannel(Hit, Pawn->GetActorLocation(), Subject.GetActorLocation(), ECC_Visibility, Query) &&
        Hit.GetActor() != &Subject)
    { Error = TEXT("The canonical subject is not within clear interaction reach."); return false; }
    const int64 Tick = Core->GetCanonicalWorldTick();
    if (Tick < 0)
    { Error = TEXT("Canonical time is unavailable for physical interaction."); return false; }
    const FOGEntityId Observer = Ruler->SelectedManifestationId.IsValid() ? Ruler->SelectedManifestationId : Ruler->BoundRulerId;
    bool bFound = false;
    if (Ruler->SelectedManifestationId.IsValid())
    {
        FOGCharacterManifestationRecord Owned;
        if (!Store->TryReadCharacterManifestation(Observer, bFound, Owned, Error) || !bFound ||
            Owned.OwningRulerId != Ruler->BoundRulerId || !Owned.IsLiveLifecycle() ||
            Owned.AcquisitionWorldTick < 0 || Owned.AcquisitionWorldTick > Tick)
        { if (Error.IsEmpty()) Error = TEXT("The interacting character is no longer an active owned copy."); return false; }
        const AOGContentPlayableCharacter* Content = Cast<AOGContentPlayableCharacter>(Pawn);
        const AOGLuminousV3PlayableCharacter* Legacy = Cast<AOGLuminousV3PlayableCharacter>(Pawn);
        const UOGWorldPartyRuntimeComponent* Party = Pawn->FindComponentByClass<UOGWorldPartyRuntimeComponent>();
        const bool bPartyMatches = Party && Party->GetSlots().IsValidIndex(Party->GetControlledSlot()) &&
            Party->GetSlots()[Party->GetControlledSlot()].Unit.UnitEntityId == Observer &&
            Party->GetSlots()[Party->GetControlledSlot()].Unit.SkillSet.CurrentForm == Owned.ActiveVersionId &&
            !Party->GetSlots()[Party->GetControlledSlot()].bDefeated &&
            Party->GetSlots()[Party->GetControlledSlot()].bAvailable;
        if (!(Content && Content->IsBoundToOwnedCombatUnit(Ruler->BoundRulerId, Observer, Owned.ActiveVersionId)) &&
            !(Legacy && Legacy->IsBoundToOwnedLuminousCombatUnit(Ruler->BoundRulerId, Observer, Owned.ActiveVersionId)) && !bPartyMatches)
        { Error = TEXT("The actual controlled World body does not match the selected owned character."); return false; }
    }
    else
    {
        const UOGCanonicalCharacterPresentation* Presentation = Pawn->FindComponentByClass<UOGCanonicalCharacterPresentation>();
        if (!Cast<AOGWorldPrototypeCharacter>(Pawn) ||
            Pawn->GetClass()->ImplementsInterface(UOGGate12OwnedWorldCharacterBinding::StaticClass()) ||
            !Presentation || !Presentation->HasProjection() ||
            Presentation->GetProjection().Context.EntityId != Ruler->BoundRulerId ||
            Presentation->GetProjection().Context.OwnerEntityId != Ruler->BoundRulerId ||
            Presentation->GetProjection().bHasManifestation)
        { Error = TEXT("The actual controlled World body is not bound to the selected Ruler."); return false; }
    }
    FOGWorldPresenceRecord SubjectPresence;
    if (Placed)
    {
        if (!Placed->CanonicalSubjectId.IsValid() || !Placed->CanonicalLocationId.IsValid() ||
            !Store->TryReadWorldPresence(Placed->CanonicalSubjectId, bFound, SubjectPresence, Error) || !bFound ||
            SubjectPresence.LocationId != Placed->CanonicalLocationId)
        { if (Error.IsEmpty()) Error = TEXT("The narrative subject does not occupy its authored location."); return false; }
    }
    else
    {
        const auto* Receiver = Npc->FindComponentByClass<UOGWorldSimulationReceiver>();
        if (!Receiver || !Receiver->TryReadResidentNpcPresence(SubjectPresence, Error))
        { if (Error.IsEmpty()) Error = TEXT("The NPC has no active canonical presence binding."); return false; }
    }

    const FOGEntityId SubjectId = Placed ? Placed->CanonicalSubjectId : SubjectPresence.EntityId;
    FOGWorldPresenceRecord ObserverPresence;
    if (!Store->TryReadWorldPresence(Observer, bFound, ObserverPresence, Error) || !bFound ||
        !IsNarrativePresenceAt(SubjectPresence, SubjectId, Tick) ||
        !IsNarrativePresenceAt(ObserverPresence, Observer, Tick) ||
        ObserverPresence.LocationId != SubjectPresence.LocationId)
    { if (Error.IsEmpty()) Error = TEXT("Canonical participants do not share a causally established location."); return false; }

    FOGLocationRecord Location;
    if (!Store->TryReadLocation(SubjectPresence.LocationId, bFound, Location, Error)) return false;
    if (!bFound || !Location.bPhysicallyAccessible || Location.LatestGeometryWorldTick > Tick)
    { Error = TEXT("The shared canonical Location is not physically accessible at this tick."); return false; }

    Out.RulerId = Ruler->BoundRulerId;
    Out.InteractorEntityId = Observer;
    Out.SubjectId = SubjectId;
    Out.LocationId = SubjectPresence.LocationId;
    return true;
}

bool UOGNarrativeSessionSubsystem::OpenWorldSubject(AActor* Subject, AActor* Interactor, FString& Error)
{
    if (!Subject || !CanOpenWorldSubject(*Subject, Interactor, Error)) return false;
    CloseSubject();
    SubjectActor = Subject;
    SubjectInteractor = Interactor;
    UOGGate12RulerSessionSubsystem* Ruler = GetGameInstance()->GetSubsystem<UOGGate12RulerSessionSubsystem>();
    const APawn* Pawn = Cast<APawn>(Interactor);
    APlayerController* Controller = Pawn ? Cast<APlayerController>(Pawn->GetController()) : nullptr;
    AOGWorldPresentationHud* Hud = Controller ? Cast<AOGWorldPresentationHud>(Controller->GetHUD()) : nullptr;
    if (!Hud || !Ruler->Navigate(EOGRulerPrimaryDestination::Records, Error) || !Hud->ShowNativeRulerSurface(Error))
    { CloseSubject(); return false; }
    return true;
}

bool UOGNarrativeSessionSubsystem::ResolveRuntime(UOGGameCoreSubsystem*& Core, IOGWorldStore*& Store,
    FOGNarrativeCatalog& Catalog, FOGNarrativeContext& Context, bool bUseSubject, FString& Error) const
{
    Error.Reset();
    Core = GetGameInstance() ? GetGameInstance()->GetSubsystem<UOGGameCoreSubsystem>() : nullptr;
    Store = Core ? Core->GetWorldStore() : nullptr;
    const UOGGate12RulerSessionSubsystem* Ruler = GetGameInstance()
        ? GetGameInstance()->GetSubsystem<UOGGate12RulerSessionSubsystem>() : nullptr;
    if (!Core || !Core->IsCoreReady() || !Store || !Store->IsOpen() || !Ruler || !Ruler->IsBoundToStoredRuler())
    { Error = TEXT("No canonical Ruler is available for the journal."); return false; }
    Context = FOGNarrativeContext();
    Context.RulerId = Ruler->BoundRulerId;
    Context.InteractorEntityId = Ruler->SelectedManifestationId.IsValid() ? Ruler->SelectedManifestationId : Ruler->BoundRulerId;
    if (bUseSubject && SubjectActor.IsValid())
    {
        if (!ResolveWorldSubject(*SubjectActor.Get(), SubjectInteractor.Get(), Context, Error)) return false;
    }
    else
    {
        bool bPresenceFound = false;
        FOGWorldPresenceRecord Presence;
        if (!Store->TryReadWorldPresence(Context.InteractorEntityId, bPresenceFound, Presence, Error)) return false;
        if (bPresenceFound && IsNarrativePresenceAt(Presence, Context.InteractorEntityId, Core->GetCanonicalWorldTick()))
            Context.LocationId = Presence.LocationId;
    }
    if (!FOGNarrativeCatalog::LoadInstalled(Catalog, Error)) return false;
    return true;
}

namespace
{
bool JournalObjectiveVisible(const FOGNarrativeQuestDefinition& Definition,
    const FOGNarrativeQuestState& State,const FOGNarrativeObjective& Objective)
{
    for (const auto& Need:Objective.RequiredEarlierObjectives)
    {
        const auto* Earlier=Definition.Objectives.FindByPredicate([&](const auto& O){return O.ObjectiveId==Need;});
        const auto* Credits=State.CreditedEvents.Find(Need);
        if (!Earlier || !Credits || Credits->Num()<Earlier->RequiredCount) return false;
    }
    return true;
}

FString PlayerQuestAction(EOGNarrativeCommand Kind,const FOGNarrativeQuestDefinition& Quest,const FOGContentId& Outcome)
{
    switch (Kind)
    {
    case EOGNarrativeCommand::AcceptQuest: return TEXT("Accept quest");
    case EOGNarrativeCommand::AdvanceQuest: return TEXT("Record progress");
    case EOGNarrativeCommand::CompleteQuest: return TEXT("Complete quest");
    case EOGNarrativeCommand::AbandonQuest: return TEXT("Abandon quest");
    case EOGNarrativeCommand::ResolveQuestOutcome:
        for (const auto& Row:Quest.Outcomes)
            if (Row.OutcomeId==Outcome && !Row.bAutomatic && Row.OutcomeId!=Quest.DeadlineOutcomeId)
                return Row.ChoiceText.TrimStartAndEnd();
        break;
    default: break;
    }
    return {};
}
}

bool UOGNarrativeSessionSubsystem::ReadJournal(TArray<FOGNarrativeJournalEntry>& Out, FString& Error,
    const FOGContentId& Focus) const
{
    Out.Reset();
    UOGGameCoreSubsystem* Core=nullptr; IOGWorldStore* Store=nullptr;
    FOGNarrativeCatalog Catalog; FOGNarrativeContext Context;
    if (!ResolveRuntime(Core,Store,Catalog,Context,false,Error)) return false;
    if (Store->IsWriteTransactionActive()) { Error=TEXT("The World is still recording a change. Reopen the journal."); return false; }
    const int64 Tick=Core->GetCanonicalWorldTick();
    FOGNarrativeService Service(*Store); FOGContentId Tracked;
    FString TrackingError;
    Service.ReadTrackedQuestId(Context.RulerId,Tracked,TrackingError,Tick);
    FOGNarrativeContext Local; FString SubjectError;
    const bool bLocal=SubjectActor.IsValid() && ResolveWorldSubject(*SubjectActor.Get(),SubjectInteractor.Get(),Local,SubjectError) &&
        Local.RulerId==Context.RulerId && Local.InteractorEntityId==Context.InteractorEntityId;
    using EState=EOGNarrativeJournalState;
    for (const auto& Definition:Catalog.Quests)
    {
        const bool bFocused=Focus.IsValid() && Focus==Definition.QuestId;
        if (Focus.IsValid() && !bFocused) continue;
        FOGNarrativeQuestState State; bool Missed=false;
        if (!Service.ReconcileQuestLifecycle(Definition,Context.RulerId,Tick,State,Missed,Error,nullptr,true)) return false;
        if (State.bExists && State.UpdatedWorldTick>Tick) continue;
        FOGNarrativeJournalEntry Entry; Entry.QuestId=Definition.QuestId;
        Entry.Result=State.CommittedOutcomeSummary;
        if ((State.bExists || State.bReviewedOffer) && State.RetainedDefinition!=OGNarrative::DefinitionHash(Definition))
        {
            // An updated package cannot narrate a different quest under a
            // saved identity. Keep only the earlier acknowledged title.
            if (State.RetainedTitle.IsEmpty()) continue;
            Entry.Title=State.RetainedTitle; Entry.State=EState::EditionUnavailable;
            Out.Add(MoveTemp(Entry)); continue;
        }
        Entry.Title=Definition.DisplayName;
        auto Record=[&](const FOGNarrativeCommand& Command,const FOGNarrativePreview& Quote)
        {
            if (!bFocused || !Quote.bCanApply || Quote.ConfirmationToken.IsEmpty()) return;
            const auto Text=PlayerQuestAction(Command.Kind,Definition,Command.ChoiceId);
            if (Text.IsEmpty()) return;
            auto& Action=Entry.Actions.AddDefaulted_GetRef();
            Action.RulerId=Context.RulerId; Action.QuestId=Definition.QuestId;
            Action.Kind=Command.Kind; Action.OutcomeId=Command.ChoiceId;
            Action.Text=Text; Action.SnapshotToken=Quote.ConfirmationToken;
        };
        if (State.bClosurePending) Entry.State=EState::Closing;
        else if (State.bAbandoned) Entry.State=EState::Abandoned;
        else if (State.bCompleted) Entry.State=EState::Completed;
        else if (State.bFailed) Entry.State=EState::Failed;
        else if (State.bResolvedByWorld) Entry.State=EState::WorldResolved;
        else if (Missed) Entry.State=EState::Missed;
        else if (State.bExists) Entry.State=EState::Active;
        else
        {
            const bool NeedsContact=!Definition.Subject.ActorId.IsEmpty() || !Definition.Subject.IdentityId.IsEmpty();
            if (NeedsContact && !bLocal)
            {
                if (!State.bReviewedOffer) continue;
                Entry.State=EState::Reviewed;
                Out.Add(MoveTemp(Entry)); continue;
            }
            FOGNarrativeCommand Command; Command.Context=NeedsContact?Local:Context;
            Command.Kind=EOGNarrativeCommand::AcceptQuest; Command.ContentId=Definition.QuestId;
            FOGNarrativePreview Offer; FString Unavailable;
            if (!Service.PreviewLoaded(&Definition,nullptr,Command,Tick,Offer,Unavailable) || !Offer.bCanApply)
            {
                if (!State.bReviewedOffer) continue;
                Entry.State=EState::Reviewed;
            }
            else { Entry.State=EState::Available; Record(Command,Offer); }
        }
        // A reviewed but never accepted offer is not an active quest and
        // does not expose its lost objectives or any future branches.
        if (!State.bExists && Entry.State!=EState::Available)
        {
            if (!State.bReviewedOffer) continue;
            Out.Add(MoveTemp(Entry)); continue;
        }
        Entry.Description=Definition.Description;
        bool MandatoryDone=true;
        for (const auto& Objective:Definition.Objectives)
        {
            const auto* Credits=State.CreditedEvents.Find(Objective.ObjectiveId);
            const int32 Count=Credits?Credits->Num():0;
            if (!Objective.bOptional && Count<Objective.RequiredCount) MandatoryDone=false;
            if (!JournalObjectiveVisible(Definition,State,Objective)) continue;
            Entry.Objectives.Add({Objective.DisplayName,Count,Objective.RequiredCount,Objective.bOptional});
        }
        if (Entry.State==EState::Active)
        {
            Entry.bTracked=Tracked==Definition.QuestId;
            Entry.bSubjectHere=State.SubjectId.IsValid() && bLocal && State.SubjectId==Local.SubjectId;
            Entry.bAutomaticProgress=Definition.bAutomaticProgress;
            Entry.bReturnToContact=MandatoryDone && Definition.bAllowStandardCompletion &&
                State.SubjectId.IsValid() && !Definition.bAllowRemoteCompletion && !Entry.bSubjectHere;
            if (Entry.bTracked || bFocused)
            {
                FString Unavailable; FOGEntityId Known;
                Entry.bKnownLocation=Service.ReadQuestGuidance(Definition,Context.RulerId,Tick,
                    Entry.GuidanceText,Known,Unavailable) && Known.IsValid();
            }
            if (bFocused)
            {
                // Expensive evidence matching and alternate endings run only
                // for the detail drawer. A failed preview reveals no reason,
                // hidden decision, price or alternative to the renderer.
                FOGNarrativeCommand Command;
                Command.Context=Context; Command.Context.SubjectId=State.SubjectId; Command.ContentId=Definition.QuestId;
                auto Offer=[&](EOGNarrativeCommand Kind,const FOGContentId& Choice)
                {
                    Command.Kind=Kind; Command.ChoiceId=Choice;
                    FOGNarrativePreview Quote; FString Unavailable;
                    if (Service.PreviewLoaded(&Definition,nullptr,Command,Tick,Quote,Unavailable)) Record(Command,Quote);
                };
                if (!Service.CollectQuestEvidence(Definition,Command.Context,State,Tick,false,Command.EvidenceEventIds,Error)) return false;
                if (!Command.EvidenceEventIds.IsEmpty()) Offer(EOGNarrativeCommand::AdvanceQuest,{});
                Command.EvidenceEventIds.Reset();
                for (const auto& Option:Definition.Outcomes)
                    if (!Option.ChoiceText.IsEmpty() && !Option.bAutomatic && Option.OutcomeId!=Definition.DeadlineOutcomeId)
                        Offer(EOGNarrativeCommand::ResolveQuestOutcome,Option.OutcomeId);
                if (MandatoryDone && Definition.bAllowStandardCompletion && !Entry.bReturnToContact)
                {
                    const auto Prior=Command.Context;
                    if (State.SubjectId.IsValid() && !Definition.bAllowRemoteCompletion) Command.Context=Local;
                    Offer(EOGNarrativeCommand::CompleteQuest,{});
                    Command.Context=Prior;
                }
                if (Definition.bAllowAbandon) Offer(EOGNarrativeCommand::AbandonQuest,{});
            }
        }
        Out.Add(MoveTemp(Entry));
    }
    return true;
}

bool UOGNarrativeSessionSubsystem::SetQuestTracking(const FOGEntityId& ExpectedRuler, const FOGContentId& QuestId,
    bool bTrack, FString& Error)
{
    UOGGameCoreSubsystem* Core = nullptr;
    IOGWorldStore* Store = nullptr;
    FOGNarrativeCatalog Catalog;
    FOGNarrativeContext Context;
    if (!ResolveRuntime(Core, Store, Catalog, Context, false, Error)) return false;
    if (Context.RulerId != ExpectedRuler)
    {
        Error = TEXT("The active Ruler changed. Open the journal again.");
        return false;
    }
    return FOGNarrativeService(*Store).SetTrackedQuest(
        Catalog, Context.RulerId, QuestId, bTrack, Core->GetCanonicalWorldTick(), Error);
}

bool UOGNarrativeSessionSubsystem::ReadSubjectDialogues(TArray<FOGNarrativeDialogueMenuEntry>& Out, FString& Error) const
{
    Out.Reset();
    if (!SubjectActor.IsValid()) return true;
    UOGGameCoreSubsystem* Core = nullptr;
    IOGWorldStore* Store = nullptr;
    FOGNarrativeCatalog Catalog;
    FOGNarrativeContext Context;
    if (!ResolveRuntime(Core, Store, Catalog, Context, true, Error)) return false;
    return FOGNarrativeService(*Store).ListVisibleDialogues(Catalog, Context, Core->GetCanonicalWorldTick(), Out, Error);
}

bool UOGNarrativeSessionSubsystem::ReadConversation(const FOGContentId& DialogueId,
    FOGNarrativeConversationView& Out, FString& Error) const
{
    UOGGameCoreSubsystem* Core = nullptr;
    IOGWorldStore* Store = nullptr;
    FOGNarrativeCatalog Catalog;
    FOGNarrativeContext Context;
    const bool Read=ResolveRuntime(Core, Store, Catalog, Context, true, Error) && Context.SubjectId.IsValid() &&
        FOGNarrativeService(*Store).GetConversation(Catalog, Context, DialogueId, Core->GetCanonicalWorldTick(), Out, Error);
    if (auto* Presenter=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGNativeNarrativePresenter>():nullptr)
    {
        if (Read) Presenter->PresentDialogue(Context,DialogueId,Out,SubjectActor.Get(),SubjectInteractor.Get());
        else Presenter->CloseDialogue();
    }
    return Read;
}

bool UOGNarrativeSessionSubsystem::PrepareQuestCommand(IOGWorldStore& Store,
    const FOGNarrativeCatalog& Catalog, FOGNarrativeContext Context, const FOGContentId& QuestId,
    EOGNarrativeCommand Kind, FOGNarrativeCommand& Out, FString& Error) const
{
    const FOGNarrativeQuestDefinition* Definition = Catalog.Quests.FindByPredicate(
        [&QuestId](const FOGNarrativeQuestDefinition& Q) { return Q.QuestId == QuestId; });
    if (!Definition || (Kind != EOGNarrativeCommand::AcceptQuest && Kind != EOGNarrativeCommand::AdvanceQuest && Kind != EOGNarrativeCommand::CompleteQuest &&
        Kind!=EOGNarrativeCommand::ResolveQuestOutcome && Kind!=EOGNarrativeCommand::AbandonQuest))
    { Error = TEXT("Select an installed quest command."); return false; }
    FOGNarrativeQuestState State;
    if (!FOGNarrativeService(Store).ReadQuest(Context.RulerId, QuestId, State, Error)) return false;
    if (State.bExists) Context.SubjectId = State.SubjectId;
    else if (Definition->Subject.ActorId.IsEmpty() && Definition->Subject.IdentityId.IsEmpty())
        Context.SubjectId={};
    if (Kind == EOGNarrativeCommand::CompleteQuest && State.SubjectId.IsValid() && !Definition->bAllowRemoteCompletion)
    {
        FOGNarrativeContext LocalContext;
        if (!SubjectActor.IsValid() || !ResolveWorldSubject(*SubjectActor.Get(), SubjectInteractor.Get(), LocalContext, Error) ||
            LocalContext.SubjectId != State.SubjectId || LocalContext.RulerId != Context.RulerId ||
            LocalContext.InteractorEntityId != Context.InteractorEntityId)
        { if (Error.IsEmpty()) Error = TEXT("Return to this quest's subject with the current character to complete it."); return false; }
        Context = LocalContext;
    }
    Out = FOGNarrativeCommand();
    Out.Context = Context;
    Out.Kind = Kind;
    Out.ContentId = QuestId;
    if (Kind == EOGNarrativeCommand::AdvanceQuest)
    {
        const int64 Tick=BoundCore.IsValid()?BoundCore->GetCanonicalWorldTick():-1;
        if (!FOGNarrativeService(Store).CollectQuestEvidence(*Definition,Context,State,Tick,false,Out.EvidenceEventIds,Error)) return false;
        if (Out.EvidenceEventIds.IsEmpty())
        { Error = TEXT("No new canonical progress is available for this quest."); return false; }
    }
    return true;
}

bool UOGNarrativeSessionSubsystem::ReviewQuest(const FOGContentId& QuestId, EOGNarrativeCommand Kind,
    FOGNarrativePreview& Out,FString& Error,const FOGContentId& OutcomeId,const FOGNarrativeQuestAction* Expected)
{
    ClearReview(); Out={};
    UOGGameCoreSubsystem* Core = nullptr;
    IOGWorldStore* Store = nullptr;
    FOGNarrativeCatalog Catalog;
    FOGNarrativeContext Context;
    FOGNarrativeCommand Command;
    if (!ResolveRuntime(Core,Store,Catalog,Context,false,Error)) return false;
    const auto* Definition=Catalog.Quests.FindByPredicate([&](const auto& Q){return Q.QuestId==QuestId;});
    if (!Definition) return false;
    if (Kind==EOGNarrativeCommand::AcceptQuest &&
        (!Definition->Subject.ActorId.IsEmpty() || !Definition->Subject.IdentityId.IsEmpty()))
    {
        FOGNarrativeContext Contact;
        if (!SubjectActor.IsValid() || !ResolveWorldSubject(*SubjectActor.Get(),SubjectInteractor.Get(),Contact,Error) ||
            Contact.RulerId!=Context.RulerId || Contact.InteractorEntityId!=Context.InteractorEntityId || !Contact.SubjectId.IsValid())
        { if (Error.IsEmpty()) Error=TEXT("Return to the person or place where this offer was made."); return false; }
        Context=Contact;
    }
    if (!PrepareQuestCommand(*Store,Catalog,Context,QuestId,Kind,Command,Error)) return false;
    const auto Title=PlayerQuestAction(Kind,*Definition,OutcomeId);
    if (Expected && (Expected->RulerId!=Context.RulerId || Expected->QuestId!=QuestId ||
        Expected->Kind!=Kind || Expected->OutcomeId!=OutcomeId || Expected->Text!=Title || Title.IsEmpty()))
    { Error=TEXT("The journal selection changed. Open the quest again."); return false; }
    if (Kind==EOGNarrativeCommand::ResolveQuestOutcome)
    {
        const auto* Outcome=Definition?Definition->Outcomes.FindByPredicate([&](const auto& O){return O.OutcomeId==OutcomeId;}):nullptr;
        if (!Outcome || Outcome->ChoiceText.IsEmpty() || Outcome->bAutomatic || OutcomeId==Definition->DeadlineOutcomeId)
        { Error=TEXT("Select an authored player quest outcome; World decisions follow their canonical execution."); return false; }
        Command.ChoiceId=OutcomeId;
    }
    else if (!OutcomeId.IsEmpty()) { Error=TEXT("This quest command does not accept an outcome selection."); return false; }
    if (!FOGNarrativeService(*Store).Preview(Catalog, Command, Core->GetCanonicalWorldTick(), Out, Error)) return false;
    if (Expected && (!Out.bCanApply || Expected->SnapshotToken.IsEmpty() || Out.ConfirmationToken!=Expected->SnapshotToken))
    { Out={}; Error=TEXT("The situation changed. Review the current options."); return false; }
    if (Out.bCanApply)
    {
        Out.ReviewedAction=Title;
        if (Kind==EOGNarrativeCommand::AdvanceQuest)
        {
            FOGNarrativeQuestState Before;
            if (!FOGNarrativeService(*Store).ReadQuest(Context.RulerId,QuestId,Before,Error)) { Out={}; return false; }
            for (const auto& Objective:Definition->Objectives)
            {
                if (!JournalObjectiveVisible(*Definition,Before,Objective)) continue;
                const auto* Prior=Before.CreditedEvents.Find(Objective.ObjectiveId);
                const auto* After=Out.Quest.CreditedEvents.Find(Objective.ObjectiveId);
                if (Prior && After && After->Num()>Prior->Num())
                    Out.ReviewedProgress.Add(FString::Printf(TEXT("%s   %d → %d / %d"),*Objective.DisplayName,
                        Prior->Num(),After->Num(),Objective.RequiredCount));
            }
        }
        if (Kind == EOGNarrativeCommand::AcceptQuest &&
            !FOGNarrativeService(*Store).RememberReviewedQuestOffer(Catalog, Command, Out.ConfirmationToken,
                Core->GetCanonicalWorldTick(), Error))
        {
            Out = FOGNarrativePreview();
            return false;
        }
        bReviewedRequiresSubject = Command.Context.SubjectId.IsValid() &&
            (Kind == EOGNarrativeCommand::AcceptQuest ||
             (Kind == EOGNarrativeCommand::CompleteQuest && Definition && !Definition->bAllowRemoteCompletion));
        ReviewedCommand = MoveTemp(Command); ReviewedToken = Out.ConfirmationToken; ReviewedRuler = Context.RulerId;
    }
    return true;
}

bool UOGNarrativeSessionSubsystem::ReviewDialogue(const FOGContentId& DialogueId,
    const FOGContentId& ChoiceId, FOGNarrativePreview& Out, FString& Error)
{
    ClearReview();
    UOGGameCoreSubsystem* Core = nullptr;
    IOGWorldStore* Store = nullptr;
    FOGNarrativeCatalog Catalog;
    FOGNarrativeContext Context;
    if (!ResolveRuntime(Core, Store, Catalog, Context, true, Error) || !Context.SubjectId.IsValid()) return false;
    FOGNarrativeCommand Command;
    Command.Context = Context;
    Command.ContentId = DialogueId;
    Command.ChoiceId = ChoiceId;
    Command.Kind = ChoiceId.IsValid() ? EOGNarrativeCommand::ChooseDialogue : EOGNarrativeCommand::StartDialogue;
    if (!FOGNarrativeService(*Store).Preview(Catalog, Command, Core->GetCanonicalWorldTick(), Out, Error)) return false;
    if (Out.bCanApply)
    { ReviewedCommand = MoveTemp(Command); ReviewedToken = Out.ConfirmationToken; ReviewedRuler = Context.RulerId; bReviewedRequiresSubject = true; }
    return true;
}

bool UOGNarrativeSessionSubsystem::ConfirmReview(const FString& Token, const FOGEntityId& RequestId, FString& Error)
{
    UOGGameCoreSubsystem* Core = nullptr;
    IOGWorldStore* Store = nullptr;
    FOGNarrativeCatalog Catalog;
    FOGNarrativeContext Context;
    if (Token.IsEmpty() || Token != ReviewedToken || !RequestId.IsValid() ||
        !ResolveRuntime(Core, Store, Catalog, Context, bReviewedRequiresSubject, Error) ||
        Context.RulerId != ReviewedRuler || Context.InteractorEntityId != ReviewedCommand.Context.InteractorEntityId)
    { if (Error.IsEmpty()) Error = TEXT("Narrative context changed; review the choice again."); ClearReview(); return false; }
    const FOGTurnBattle* Battle = Core->GetOwnedLuminousTurnBattle();
    if (Battle && Battle->GetState().Status == EOGTurnBattleStatus::Running)
    { Error = TEXT("Resolve the current battle before changing narrative state."); return false; }
    if (bReviewedRequiresSubject && (!Context.SubjectId.IsValid() ||
        Context.SubjectId != ReviewedCommand.Context.SubjectId || Context.LocationId != ReviewedCommand.Context.LocationId))
    { Error = TEXT("The narrative subject or location changed. Review the choice again."); ClearReview(); return false; }
    bool bAlreadyApplied = false;
    auto* Runtime=Core->GetWorldStrategicRuntime();
    if (!Runtime) { Error=TEXT("The canonical narrative gameplay runtime is unavailable."); return false; }
    if (!Runtime->ExecuteGameplayAction([&](int64 Tick,const FOGWorldStrategicEffectExecutor& Effects,FString& Failure)
    {
        return FOGNarrativeService(*Store).ApplyResolved(FOGNarrativeService::EOrigin::NativeReview,
            Catalog,ReviewedCommand,Token,RequestId,Tick,
            bAlreadyApplied,Failure,Effects,Core->GetCanonicalClockRuntime());
    },Error)) return false;
    ClearReview();
    return true;
}
