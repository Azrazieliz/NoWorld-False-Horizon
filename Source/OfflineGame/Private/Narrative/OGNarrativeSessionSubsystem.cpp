#include "Narrative/OGNarrativeSessionSubsystem.h"

#include "Combat/OGTurnBattle.h"
#include "Combat/OGWorldActionRuntime.h"
#include "Characters/OGContentCharacterActors.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "Narrative/OGNarrativeWorldActor.h"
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

bool UOGNarrativeSessionSubsystem::ReadJournal(TArray<FOGNarrativeJournalEntry>& Out, FString& Error) const
{
    Out.Reset();
    UOGGameCoreSubsystem* Core = nullptr;
    IOGWorldStore* Store = nullptr;
    FOGNarrativeCatalog Catalog;
    FOGNarrativeContext Context;
    if (!ResolveRuntime(Core, Store, Catalog, Context, false, Error)) return false;
    FOGNarrativeService Service(*Store);
    FOGContentId TrackedQuest;
    FString TrackingError;
    // A failed preference read should still leave the quest journal usable.
    Service.ReadTrackedQuestId(Context.RulerId, TrackedQuest, TrackingError, Core->GetCanonicalWorldTick());
    FOGNarrativeContext AvailableContext = Context;
    FString SubjectError;
    FOGNarrativeContext LocalContext;
    const bool bLocalSubject = SubjectActor.IsValid() &&
        ResolveWorldSubject(*SubjectActor.Get(), SubjectInteractor.Get(), LocalContext, SubjectError);
    if (bLocalSubject) AvailableContext = LocalContext;
    for (const FOGNarrativeQuestDefinition& Definition : Catalog.Quests)
    {
        FOGNarrativeJournalEntry Entry;
        Entry.Definition = Definition;
        // Exact unseen content is not part of the player-facing journal.
        Entry.Definition.Guidance=FOGNarrativeQuestGuidance();
        bool bMissed = false;
        if (!Service.ReconcileQuestLifecycle(Definition, Context.RulerId, Core->GetCanonicalWorldTick(),
                Entry.State, bMissed, Error)) return false;
        Entry.bExpired = Entry.State.bFailed || Entry.State.bResolvedByWorld;
        // Unaccepted story text is revealed only when its authored conditions
        // actually permit acceptance in this context. A catalog is not a Codex.
        if (!Entry.State.bExists)
        {
            FOGNarrativeCommand Command;
            Command.Context = AvailableContext;
            Command.Kind = EOGNarrativeCommand::AcceptQuest;
            Command.ContentId = Definition.QuestId;
            FOGNarrativePreview Preview;
            FString AvailabilityError;
            const bool bAvailable = Service.Preview(Catalog, Command, Core->GetCanonicalWorldTick(),
                Preview, AvailabilityError) && Preview.bCanApply;
            if (!bAvailable)
            {
                if (!bMissed && !Entry.State.bResolvedByWorld) continue;
                // The journal has a durable closed row for this known offer.
                // The quest service still reports that it was never accepted.
                Entry.State.bExists = true;
                Entry.bExpired = true;
            }
        }
        Entry.bTracked = TrackedQuest == Definition.QuestId &&
            Entry.State.bExists && !Entry.State.bCompleted && !Entry.bExpired;
        Entry.bTrackedSubjectHere = Entry.bTracked && bLocalSubject &&
            Entry.State.SubjectId.IsValid() && Entry.State.SubjectId == LocalContext.SubjectId;
        if (Entry.State.bExists && !Entry.State.bCompleted && !Entry.bExpired)
        {
            FString GuidanceError;
            if (!Service.ReadQuestGuidance(Definition,Context.RulerId,Core->GetCanonicalWorldTick(),
                    Entry.GuidanceText,Entry.KnownGuidanceLocationId,GuidanceError))
                Entry.KnownGuidanceLocationId=FOGEntityId(); // Keep only the safe clue.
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
        TArray<TArray<FOGEntityId>> CandidateEvents;
        const int64 Tick = BoundCore.IsValid() ? BoundCore->GetCanonicalWorldTick() : -1;
        for (const FOGNarrativeObjective& Objective : Definition->Objectives)
        {
            const TArray<FOGEntityId>* Credits = State.CreditedEvents.Find(Objective.ObjectiveId);
            if (Credits && Credits->Num() >= Objective.RequiredCount) continue;
            const FOGEntityId Subject = Objective.Event.bSubjectIsRuler ? Context.RulerId : State.SubjectId;
            if (!Subject.IsValid()) continue;
            TArray<FOGEntityId> Eligible;
            FOGWorldEventCursor Cursor;
            const int32 Needed = FMath::Min(256, Objective.RequiredCount - (Credits ? Credits->Num() : 0));
            bool bReachedStart = false;
            while (Eligible.Num() < Needed && !bReachedStart)
            {
                TArray<FOGWorldEvent> Events;
                FOGWorldEventCursor Next;
                if (!Store.ListWorldEventsPage(Subject, Objective.Event.EventType, false, 256, Cursor, Events, Next, Error)) return false;
                for (const FOGWorldEvent& Event : Events)
                {
                    if (Event.WorldTick > Tick) continue;
                    if (!Objective.bAllowHistoricalEvents && Event.WorldTick < State.StartedWorldTick)
                    { bReachedStart = true; break; }
                    if ((Credits && Credits->Contains(Event.EventId)) ||
                        !FOGNarrativeService::MatchesQuestObjectiveEvidence(Event,Objective,Context.RulerId,State,Tick)) continue;
                    Eligible.Add(Event.EventId);
                    if (Eligible.Num() >= Needed) break;
                }
                if (!Next.EventId.IsValid()) break;
                if (Cursor.EventId.IsValid() && (Next.WorldTick > Cursor.WorldTick ||
                    (Next.WorldTick == Cursor.WorldTick && Next.EventId.ToString() >= Cursor.EventId.ToString())))
                { Error = TEXT("Canonical event history did not advance its page cursor."); return false; }
                Cursor = Next;
            }
            if (!Eligible.IsEmpty()) CandidateEvents.Add(MoveTemp(Eligible));
        }
        // Each unfinished objective receives evidence before another consumes
        // the shared batch. Subsequent reviews skip all already credited IDs.
        for (int32 Round = 0; Round < 256 && Out.EvidenceEventIds.Num() < 256; ++Round)
            for (const TArray<FOGEntityId>& Events : CandidateEvents)
                if (Events.IsValidIndex(Round) && Out.EvidenceEventIds.Num() < 256) Out.EvidenceEventIds.AddUnique(Events[Round]);
        if (Out.EvidenceEventIds.IsEmpty())
        { Error = TEXT("No new canonical progress is available for this quest."); return false; }
    }
    return true;
}

bool UOGNarrativeSessionSubsystem::ReviewQuest(const FOGContentId& QuestId, EOGNarrativeCommand Kind,
    FOGNarrativePreview& Out, FString& Error,const FOGContentId& OutcomeId)
{
    ClearReview();
    UOGGameCoreSubsystem* Core = nullptr;
    IOGWorldStore* Store = nullptr;
    FOGNarrativeCatalog Catalog;
    FOGNarrativeContext Context;
    FOGNarrativeCommand Command;
    if (!ResolveRuntime(Core, Store, Catalog, Context, Kind == EOGNarrativeCommand::AcceptQuest, Error) ||
        !PrepareQuestCommand(*Store, Catalog, Context, QuestId, Kind, Command, Error)) return false;
    if (Kind==EOGNarrativeCommand::ResolveQuestOutcome)
    {
        const auto* Definition=Catalog.Quests.FindByPredicate([&](const auto& Q){return Q.QuestId==QuestId;});
        const auto* Outcome=Definition?Definition->Outcomes.FindByPredicate([&](const auto& O){return O.OutcomeId==OutcomeId;}):nullptr;
        if (!Outcome || Outcome->bAutomatic || OutcomeId==Definition->DeadlineOutcomeId)
        { Error=TEXT("Select an authored player quest outcome; World decisions follow their canonical execution."); return false; }
        Command.ChoiceId=OutcomeId;
    }
    else if (!OutcomeId.IsEmpty()) { Error=TEXT("This quest command does not accept an outcome selection."); return false; }
    if (!FOGNarrativeService(*Store).Preview(Catalog, Command, Core->GetCanonicalWorldTick(), Out, Error)) return false;
    if (Out.bCanApply)
    {
        const FOGNarrativeQuestDefinition* Definition = Catalog.Quests.FindByPredicate(
            [&QuestId](const FOGNarrativeQuestDefinition& Q) { return Q.QuestId == QuestId; });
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
        return FOGNarrativeService(*Store).Apply(Catalog,ReviewedCommand,Token,RequestId,Tick,
            bAlreadyApplied,Failure,Effects,Core->GetCanonicalClockRuntime());
    },Error)) return false;
    ClearReview();
    return true;
}
