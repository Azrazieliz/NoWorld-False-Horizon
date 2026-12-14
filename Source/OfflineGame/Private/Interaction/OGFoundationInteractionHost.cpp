#include "Interaction/OGFoundationInteractionHost.h"
#include "Runtime/OGGate12RulerSessionSubsystem.h"
#include "UI/OGGate12NativeRulerWidget.h"
#include "Blueprint/WidgetBlueprintLibrary.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

#include "Content/OGDefinitionLibrary.h"
#include "Interaction/OGInteractionParticipantComponent.h"
#include "Combat/OGCanonicalCombatActorBindingComponent.h"
#include "Narrative/OGNarrativeWorldActor.h"
#include "Objects/OGObjectOfferDefinition.h"
#include "Runtime/OGCanonicalCharacterPresentation.h"
#include "EngineUtils.h"
#include "Combat/OGDiagnosticCombatComponent.h"
#include "Combat/OGTurnBattle.h"
#include "Combat/OGDiagnosticHumanoid.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "Runtime/OGGate12RulerSessionSubsystem.h"
#include "World/OGStartingRegionPresentation.h"
#include "World/OGIndividualAutonomyService.h"
#include "Components/SkeletalMeshComponent.h"
#include "Animation/AnimSequence.h"
#include "Animation/OGSharedMotionControllerComponent.h"
#include "Animation/OGSharedMotionSceneComponent.h"
#include "Animation/Skeleton.h"
#include "Animation/AnimSingleNodeInstance.h"
#include "Misc/CoreDelegates.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "GameFramework/Character.h"
#include "GameFramework/PlayerController.h"
#include "Camera/PlayerCameraManager.h"
#include "Camera/OGNativeCameraDirector.h"

namespace
{
    const FName InteractionClip(TEXT("FoundationInteraction.Optional"));
    TUniquePtr<FOGDefinitionConsumerLease> AcquireInteractionDefinitionSource(
        UOGInteractionDefinition* Definition,FOGOptionalPackageHost* Host,FString& Error)
    {
        if (!IsValid(Definition))
        { Error=TEXT("The interaction definition is no longer available."); return nullptr; }
        if (auto* Library=UOGDefinitionLibrary::Get())
            return Library->AcquireAssetConsumer(Definition,Host,Error,true);
        return FOGDefinitionConsumerLease::ForBase(Host,FSoftObjectPath(Definition),Error);
    }
    bool ValidateUniqueAuthoredBodies(const FOGInteractionEntry& Entry,FString& Error)
    {
        TSet<FOGEntityId> Selected;
        for (const auto& Binding:Entry.Participants)
            if (Binding.Role!=TEXT("player")) Selected.Add(Binding.Character.EntityId);
        if (Selected.IsEmpty()) return true;

        TMap<FOGEntityId,AActor*> Claims;
        TSet<FOGEntityId> Ambiguous;
        for (TActorIterator<AActor> It(Entry.World.Get()); It; ++It)
        {
            AActor* Actor=*It;
            if (!IsValid(Actor) || Actor->IsActorBeingDestroyed()) continue;
            const auto Observe=[&](const FOGEntityId& Id)
            {
                if (!Selected.Contains(Id)) return;
                if (const auto* Previous=Claims.Find(Id); Previous && *Previous!=Actor) Ambiguous.Add(Id);
                else Claims.Add(Id,Actor);
            };
            TArray<UOGInteractionParticipantComponent*> Bindings;
            Actor->GetComponents(Bindings);
            for (const auto* Binding:Bindings) Observe(Binding->GetBoundCanonicalEntityId());
            TArray<UOGCanonicalCharacterPresentation*> Canonicals;
            Actor->GetComponents(Canonicals);
            for (const auto* Canonical:Canonicals)
                if (Canonical->HasProjection()) Observe(Canonical->GetProjection().Context.EntityId);
        }
        for (const auto& Binding:Entry.Participants)
        {
            if (Binding.Role==TEXT("player")) continue;
            auto* Actor=Binding.Actor.Get();
            const auto Id=Binding.Character.EntityId;
            if (!IsValid(Actor) || Ambiguous.Contains(Id) || Claims.FindRef(Id)!=Actor)
            { Error=TEXT("Authored interaction requires an unambiguous current body for each selected participant."); return false; }
            const auto* Component=Actor->FindComponentByClass<UOGInteractionParticipantComponent>();
            FOGInteractionParticipant Current;
            if (!Component || !Component->BuildParticipant(Binding.Role,Current,Error) ||
                Current.Character.EntityId!=Id || Current.Actor!=Binding.Actor ||
                Current.Character.OwnerEntityId!=Binding.Character.OwnerEntityId ||
                Current.Character.ManifestationId!=Binding.Character.ManifestationId ||
                Current.RigFamilyId!=Binding.RigFamilyId)
            { if (Error.IsEmpty()) Error=TEXT("An authored participant's current native binding changed."); return false; }
        }
        return true;
    }

    // Match the World's explicit -FoundationFixtures switch. Shipping builds
    // never expose authored-content substitutes, even if diagnostic combat
    // happens to be active during an actual encounter.
    bool HasExplicitFoundationFixtures()
    {
#if UE_BUILD_SHIPPING
        return false;
#else
        return FParse::Param(FCommandLine::Get(), TEXT("FoundationFixtures"));
#endif
    }
    bool IsEntry(FName Id)
    {
        return Id == TEXT("world") || Id == TEXT("ruler") || Id == TEXT("roster") ||
            Id == TEXT("npc") || Id == TEXT("event") || Id == TEXT("post_combat");
    }
}

UOGFoundationInteractionHost::UOGFoundationInteractionHost()
{
    PrimaryComponentTick.bCanEverTick = true;
}
UOGFoundationInteractionHost::~UOGFoundationInteractionHost() = default;

bool UOGFoundationInteractionHost::Initialize()
{
    if (!GetOwner() || !GetWorld() || !GetWorld()->GetGameInstance()) return false;
    UOGGameCoreSubsystem* Current = GetWorld()->GetGameInstance()->GetSubsystem<UOGGameCoreSubsystem>();
    if (Core.Get() != Current)
    {
        FString Error;
        if (!SuspendForRecovery(TEXT("core_rebind"),Error) && IsActive()) return false;
        Runtime.Reset(); BoundStore = nullptr;
        if (Core.IsValid())
        { Core->OnCanonicalRuntimeReleasing.Remove(ReleaseHandle); Core->OnNativeBattleStateCommitted.RemoveAll(this); }
        ReleaseHandle.Reset(); Core = Current;
        if (Current)
        {
            ReleaseHandle=Current->OnCanonicalRuntimeReleasing.AddUObject(this,&ThisClass::HandleCanonicalRuntimeReleasing);
            Current->OnNativeBattleStateCommitted.AddUObject(this,&ThisClass::HandleBattleCommitted);
        }
    }
    Combat = GetOwner()->FindComponentByClass<UOGDiagnosticCombatComponent>();
    if (!DeactivateHandle.IsValid()) DeactivateHandle = FCoreDelegates::ApplicationWillDeactivateDelegate.AddUObject(
        this, &UOGFoundationInteractionHost::HandleApplicationDeactivated);
    if (!BackgroundHandle.IsValid()) BackgroundHandle = FCoreDelegates::ApplicationWillEnterBackgroundDelegate.AddUObject(
        this, &UOGFoundationInteractionHost::HandleApplicationDeactivated);
    if (!EnsureRuntime()) return false;
    if (!IsActive()) RefreshProductionSelection();
    return true;
}

bool UOGFoundationInteractionHost::EnsureRuntime()
{
    const UOGGate12RulerSessionSubsystem* Session =
        GetWorld() && GetWorld()->GetGameInstance()
            ? GetWorld()->GetGameInstance()->GetSubsystem<UOGGate12RulerSessionSubsystem>()
            : nullptr;
    if (!Core.IsValid() || !Core->IsCoreReady() || !Core->GetWorldStore() ||
        Core->GetCanonicalWorldTick() < 0 || !Session ||
        !Session->IsBoundToStoredRuler() || !Session->BoundRulerId.IsValid())
    { SetStatus(EOGPlayerActivityStatus::Loading, TEXT("Canonical world, clock and persisted Ruler are not ready.")); return false; }
    if (Runtime && (BoundStore != Core->GetWorldStore() || BoundRulerId != Session->BoundRulerId))
    {
        FString Error;
        if (!SuspendForRecovery(TEXT("canonical_binding_changed"),Error) && IsActive()) return false;
        Runtime.Reset(); SelectedParticipants.Reset(); ClearRecoverySelection();
    }
    if (!Runtime)
    {
        BoundRulerId = Session->BoundRulerId;
        BoundStore = Core->GetWorldStore();
        Runtime = MakeUnique<FOGSystemicInteractionRuntime>(
            *BoundStore, Session->BoundRulerId, Core->GetOptionalPackageHost());
        Runtime->SetPresentationBridge(this);
    }
    // The release delegate clears the runtime before a Store can be destroyed.
    if (BoundStore != Core->GetWorldStore())
    { SetStatus(EOGPlayerActivityStatus::Interrupted, TEXT("Canonical runtime changed; reinitialize the interaction host.")); return false; }
    if (!Runtime->IsActive())
    {
        FString HostError;
        if (!Runtime->SetOptionalPackageHost(Core->GetOptionalPackageHost(), HostError))
        { SetStatus(EOGPlayerActivityStatus::MissingContent, HostError); return false; }
    }
    LastTick = Core->GetCanonicalWorldTick();
    return true;
}

bool UOGFoundationInteractionHost::IsActive() const
{ return Runtime && Runtime->IsActive(); }

FString UOGFoundationInteractionHost::GetStatus() const
{
    if (!IsActive()) return Status;
    return FString::Printf(TEXT("%s | %s | %d participants | %.2fx | tick %lld"), *Status,
        Runtime->IsAwaitingAction() ? TEXT("Choose / ") : *Runtime->GetCurrentNode().ToString(),
        Runtime->GetParticipants().Num(), Runtime->GetPacing(), LastTick);
}

void UOGFoundationInteractionHost::SetStatus(EOGPlayerActivityStatus State, const FString& Diagnostic)
{
    if (PlayerStatus != State || Status != Diagnostic)
        UE_LOG(LogTemp, Verbose, TEXT("Interaction status [%d]: %s"), static_cast<int32>(State), *Diagnostic);
    PlayerStatus = State;
    Status = Diagnostic;
}

FOGPlayerActivityStatus UOGFoundationInteractionHost::GetPlayerStatus() const
{
    FOGPlayerActivityStatus Out;
    Out.State = PlayerStatus;
    Out.bPrivacyPresentation = bPrivacy;
    Out.ParticipantCount = IsActive() ? Runtime->GetParticipants().Num() : SelectedParticipants.Num();
    if (IsActive() && (PlayerStatus == EOGPlayerActivityStatus::Active || PlayerStatus == EOGPlayerActivityStatus::Ready))
        Out.State = Runtime->GetPacing() == 0 ? EOGPlayerActivityStatus::Paused :
            Runtime->IsAwaitingAction() ? EOGPlayerActivityStatus::Ready : EOGPlayerActivityStatus::Active;
    return Out;
}

void UOGFoundationInteractionHost::HandleApplicationDeactivated()
{ FString Error; if (!SuspendForRecovery(TEXT("application_deactivated"),Error)) SetStatus(EOGPlayerActivityStatus::SavePending, Error); }

void UOGFoundationInteractionHost::HandleCanonicalRuntimeReleasing()
{
    FString Error;
    if (!SuspendForRecovery(TEXT("canonical_world_releasing"),Error))
    { SetStatus(EOGPlayerActivityStatus::SavePending, Error); UE_LOG(LogTemp,Error,TEXT("Interaction release refused: %s"),*Error); return; }
    Runtime.Reset(); BoundStore = nullptr; SelectedParticipants.Reset();
    SetStatus(EOGPlayerActivityStatus::Interrupted, TEXT("Canonical world released; interaction restored ordinary gameplay."));
}

void UOGFoundationInteractionHost::SetSelectedParticipants(const TArray<FOGInteractionParticipant>& Selection)
{
    if (IsActive()) { SetStatus(EOGPlayerActivityStatus::RequirementsChanged, TEXT("Exit the current interaction before changing participant bindings.")); return; }
    SelectedParticipants = Selection;
    SetStatus(EOGPlayerActivityStatus::Selecting, FString::Printf(TEXT("%d selected participant bindings."), SelectedParticipants.Num()));
}

AActor* UOGFoundationInteractionHost::FindBoundActor(const FOGEntityId& Entity) const
{
    const TWeakObjectPtr<AActor>* Actor = BoundActors.Find(Entity);
    return Actor ? Actor->Get() : nullptr;
}

void UOGFoundationInteractionHost::BuildDiagnosticSelection(bool bAll)
{
    if (!HasExplicitFoundationFixtures() || !Combat.IsValid() || !Combat->IsActive() || !BoundStore) return;
    TArray<FOGInteractionParticipant> Candidates;
    FOGEntityId Controlled; FOGContentId Identity; FOGCharacterManifestationRecord Copy;
    bool bCopy = false; FString Error;
    Combat->TryGetControlledContext(Controlled, Identity, bCopy, Copy, Error);
    for (const FOGCombatUnitState& Unit : Combat->GetWorldParticipantsForInteraction())
    {
        if (Unit.UnitEntityId == Combat->GetRulerId() || !Unit.UnitEntityId.IsValid()) continue;
        FOGInteractionParticipant Binding;
        Binding.Role = TEXT("participant"); Binding.Character.EntityId = Unit.UnitEntityId;
        Binding.Character.OwnerEntityId = Combat->GetRulerId();
        bool bFoundCopy = false; FOGCharacterManifestationRecord Manifestation;
        if (!BoundStore->TryReadCharacterManifestation(Unit.UnitEntityId, bFoundCopy, Manifestation, Error)) continue;
        if (bFoundCopy) Binding.Character.ManifestationId = Manifestation.ManifestationId;
        else Binding.Character.OwnerEntityId = Unit.UnitEntityId;
        if (Unit.UnitEntityId == Controlled) Binding.Actor = GetOwner();
        else for (TWeakObjectPtr<AActor> Actor : Combat->GetScenarioActors())
            if (AOGDiagnosticHumanoid* Humanoid = Cast<AOGDiagnosticHumanoid>(Actor.Get()))
                if (Humanoid->GetCombatState()->GetSnapshot().UnitEntityId == Unit.UnitEntityId)
                { Binding.Actor = Humanoid; break; }
        if (ACharacter* Character = Cast<ACharacter>(Binding.Actor.Get()))
            if (Character->GetMesh() && Character->GetMesh()->GetSkeletalMeshAsset() &&
                Character->GetMesh()->GetSkeletalMeshAsset()->GetSkeleton())
                Binding.RigFamilyId = FOGContentId(TEXT("rig:") + Character->GetMesh()->GetSkeletalMeshAsset()->GetSkeleton()->GetPathName().ToLower());
        Candidates.Add(MoveTemp(Binding));
    }
    if (bAll) SelectedParticipants = MoveTemp(Candidates);
    else if (!Candidates.IsEmpty())
    {
        SelectionIndex %= Candidates.Num(); SelectedParticipants = {Candidates[SelectionIndex]};
        SelectionIndex = (SelectionIndex + 1) % Candidates.Num();
    }
    else SelectedParticipants.Reset();
    SetStatus(EOGPlayerActivityStatus::Selecting, FString::Printf(TEXT("Selected %d"), SelectedParticipants.Num()));
}

void UOGFoundationInteractionHost::RefreshProductionSelection()
{
    AvailableParticipants.Reset(); AvailableDefinitions.Reset();
    if (!BoundStore || !GetWorld()) return;
    TSet<FOGEntityId> ObservedBodies,AmbiguousBodies;
    for (TActorIterator<AActor> It(GetWorld()); It; ++It)
    {
        AActor* Actor = *It;
        if (!IsValid(Actor) || Actor->IsActorBeingDestroyed()) continue;
        auto* Component = Actor->FindComponentByClass<UOGInteractionParticipantComponent>();
        FOGInteractionParticipant Participant; FString Error;
        if (!Component || !Component->BuildParticipant(TEXT("participant"), Participant, Error))
        {
            // Reuse existing factual identity evidence. Never create an NPC,
            // infer identity from an actor name, or relabel the possessed pawn.
            FOGEntityId Entity;
            if (const auto* Canonical = Actor->FindComponentByClass<UOGCanonicalCharacterPresentation>();
                Canonical && Canonical->HasProjection()) Entity = Canonical->GetProjection().Context.EntityId;
            else if (const auto* Body = Actor->FindComponentByClass<UOGCanonicalCombatActorBindingComponent>();
                Body && Core->GetOwnedLuminousTurnBattle() &&
                Body->IsBoundTo(Core->GetOwnedLuminousTurnBattle()->GetState().BattleId, Body->GetBoundUnitId()))
                Entity = Body->GetBoundUnitId();
            else if (const auto* Subject = Cast<AOGNarrativeWorldActor>(Actor)) Entity = Subject->CanonicalSubjectId;
            if (!Entity.IsValid()) continue;
            TArray<USkeletalMeshComponent*> Parts; UOGSharedMotionControllerComponent* Motion = nullptr;
            if (!UOGInteractionParticipantComponent::DiscoverNativeBinding(Actor, Parts, Motion, Error)) continue;
            FString Rig = Motion && !Motion->RigProfile.IsNone() ? Motion->RigProfile.ToString().ToLower() :
                Parts[0]->GetSkeletalMeshAsset()->GetSkeleton()->GetPathName().ToLower();
            const FOGContentId Family = FOGContentId(Rig).IsValid() ? FOGContentId(Rig) : FOGContentId(TEXT("rig:") + Rig);
            const bool bCreated = !Component;
            if (!Component)
            {
                Component = NewObject<UOGInteractionParticipantComponent>(Actor);
                Actor->AddInstanceComponent(Component); Component->RegisterComponent();
            }
            if (!Component->BindActualNativeParticipant(Entity, Family, Error) ||
                !Component->BuildParticipant(TEXT("participant"), Participant, Error))
            { if (bCreated) Component->DestroyComponent(); continue; }
        }
        if (Participant.Character.EntityId != BoundRulerId)
        {
            if (ObservedBodies.Contains(Participant.Character.EntityId)) AmbiguousBodies.Add(Participant.Character.EntityId);
            else ObservedBodies.Add(Participant.Character.EntityId);
            AvailableParticipants.Add(MoveTemp(Participant));
        }
    }
    AvailableParticipants.RemoveAll([&](const auto& Participant)
        { return AmbiguousBodies.Contains(Participant.Character.EntityId); });
    AvailableParticipants.Sort([](const auto& A, const auto& B)
        { return A.Character.EntityId.ToString() < B.Character.EntityId.ToString(); });
    SelectedParticipants.RemoveAll([this](const auto& P)
        { return !AvailableParticipants.ContainsByPredicate([&](const auto& A)
            { return A.Character.EntityId == P.Character.EntityId && A.Actor == P.Actor; }); });
    auto* PackageHost = Core->GetOptionalPackageHost();
    const FSoftObjectPath CatalogPath = Catalog.IsNull()
        ? FSoftObjectPath(TEXT("/Game/NoWorld/Interactions/DA_NoWorld_InteractionCatalog.DA_NoWorld_InteractionCatalog"))
        : Catalog.ToSoftObjectPath();
    FString AssetError;
    const auto CatalogConsumer = FOGDefinitionConsumerLease::ForBase(PackageHost, CatalogPath, AssetError);
    const auto* Content = CatalogConsumer ? Cast<UOGInteractionCatalog>(CatalogPath.TryLoad()) : nullptr;
    TArray<UDataAsset*> Shared;
    if (auto* Library=UOGDefinitionLibrary::Get())
        Library->List(TEXT("interaction"),UOGInteractionDefinition::StaticClass(),Shared);
    TArray<UOGInteractionDefinition*> Definitions;
    for (auto* Asset:Shared) Definitions.AddUnique(CastChecked<UOGInteractionDefinition>(Asset));
    if (Content && Content->GetPathName() == CatalogPath.ToString())
        for (const auto& Reference:Content->Definitions)
        {
            const FSoftObjectPath Path = Reference.ToSoftObjectPath();
            if (!CatalogConsumer->ValidateAsset(Path, AssetError)) continue;
            auto* Definition = Reference.LoadSynchronous();
            if (Definition && Definition->GetPathName() == Path.ToString()) Definitions.AddUnique(Definition);
        }
    TSet<FOGContentId> Ids;
    TSet<FOGContentId> Ambiguous;
    for (auto* Definition:Definitions)
    {
        FOGInteractionActionGraph Checked; FString Error;
        const auto Source=AcquireInteractionDefinitionSource(Definition,PackageHost,Error);
        if (!Source || !Definition->BuildGraph(Checked, Error)) continue;
        if (Ids.Contains(Definition->GraphId)) Ambiguous.Add(Definition->GraphId);
        Ids.Add(Definition->GraphId); AvailableDefinitions.Add(Definition);
    }
    AvailableDefinitions.RemoveAll([&](const auto& Definition)
        { return !Definition.IsValid() || Ambiguous.Contains(Definition->GraphId); });
    if (!AvailableDefinitions.Contains(SelectedDefinition))
    {
        SelectedDefinition.Reset();
        if (const auto* Restored = AvailableDefinitions.FindByPredicate([this](const auto& Definition)
            { return Definition->GraphId == SelectedGraphId; }))
            SelectedDefinition = *Restored;
        else if (!SelectedGraphId.IsValid() && !AvailableDefinitions.IsEmpty())
        {
            SelectedDefinition = AvailableDefinitions[0];
            SelectedGraphId = SelectedDefinition->GraphId;
        }
    }
    if (!SelectedDefinition.IsValid() && !(HasExplicitFoundationFixtures() && Combat.IsValid() && Combat->IsActive()))
        SetStatus(EOGPlayerActivityStatus::MissingContent, SelectedGraphId.IsValid() ? TEXT("The selected interaction definition is unavailable.")
            : TEXT("No original interaction definitions installed."));
}

bool UOGFoundationInteractionHost::BeginContext(FName Context,
    const TArray<FOGInteractionParticipant>& Participants, const FOGEntityId& ContextEvent)
{
    if (!Initialize() || IsActive()) return false;
    FOGInteractionParticipant Ruler; FString Error;
    if (!UOGInteractionParticipantComponent::ResolveActualRulerParticipant(
        GetWorld(), *BoundStore, BoundRulerId, Ruler, Error))
    { SetStatus(EOGPlayerActivityStatus::RequirementsChanged, Error); return false; }
    FOGInteractionEntry Entry; Entry.Context = Context; Entry.ContextEventId = ContextEvent;
    Entry.World = GetWorld(); Entry.PreferredLocation = Ruler.Actor->GetActorLocation();
    if (APawn* Pawn = Cast<APawn>(GetOwner())) Entry.ReturnController = Cast<APlayerController>(Pawn->GetController());
    if (const auto* Player = Cast<AOGWorldPrototypeCharacter>(GetOwner())) Entry.bPrivacyPresentation = Player->GetSfwPresentation();
    bool bPresence = false; FOGWorldPresenceRecord Presence;
    if (!BoundStore->TryReadWorldPresence(BoundRulerId, bPresence, Presence, Error)) { SetStatus(EOGPlayerActivityStatus::RequirementsChanged, Error); return false; }
    if (bPresence) Entry.LocationId = Presence.LocationId;
    Entry.Participants.Add(Ruler);
    const auto& Others = Participants.IsEmpty() ? SelectedParticipants : Participants;
    for (const auto& Binding : Others) if (Binding.Character.EntityId != BoundRulerId) Entry.Participants.Add(Binding);
    FOGInteractionActionGraph Graph;
    TUniquePtr<FOGDefinitionConsumerLease> DefinitionConsumer;
    if (auto* Definition = SelectedDefinition.Get())
    {
        DefinitionConsumer=AcquireInteractionDefinitionSource(Definition,Core->GetOptionalPackageHost(),Error);
        if (!DefinitionConsumer) { SetStatus(EOGPlayerActivityStatus::RequirementsChanged, Error); return false; }
        TArray<FOGInteractionParticipant> Bound;
        if (!Definition->BuildGraph(Graph, Error) || !Definition->BindRoles(Entry.Participants, Bound, Error))
        { SetStatus(EOGPlayerActivityStatus::RequirementsChanged, Error); return false; }
        Entry.Participants = MoveTemp(Bound);
        // Source lore classification only. General mature/violence graphs do not consume this check.
        if (Definition->bContainsAdultSource)
            for (const auto& P : Entry.Participants)
            {
                auto* Source = P.Actor->FindComponentByClass<UOGInteractionParticipantComponent>();
                if (!Source || !Source->HasCanonicalAdultSource(Error))
                { SetStatus(EOGPlayerActivityStatus::RequirementsChanged, Error.IsEmpty() ? TEXT("Original adult source metadata is unavailable for this participant.") : Error); return false; }
            }
    }
    else if (HasExplicitFoundationFixtures() && Combat.IsValid() && Combat->IsActive())
        Graph = FOGSystemicInteractionRuntime::MakeNeutralDiagnosticGraph();
    else { SetStatus(EOGPlayerActivityStatus::MissingContent, TEXT("Install the approved original action definition before starting interaction.")); return false; }
    ActiveDefinitionConsumer = MoveTemp(DefinitionConsumer);
    if (!EnterAuthored(Entry, Graph))
    { if (!IsActive()) ActiveDefinitionConsumer.Reset(); return false; }
    return true;
}

bool UOGFoundationInteractionHost::BeginIndividualAction(const FOGEntityId& Individual,FString& Error)
{
    if (!Initialize() || IsActive())
    { Error=IsActive()?TEXT("Finish the active interaction before joining another individual action."):Status; return false; }
    FOGIndividualInteractionRequest Request;
    if (!FOGIndividualAutonomyService(*BoundStore).ReadInteractionRequest(Individual,BoundRulerId,
        Core->GetCanonicalWorldTick(),Request,Error,Core->GetOptionalPackageHost())) { SetStatus(EOGPlayerActivityStatus::RequirementsChanged, Error); return false; }
    auto* Library=UOGDefinitionLibrary::Get();
    auto* Definition=Library?Cast<UOGInteractionDefinition>(Library->Resolve(TEXT("interaction"),Request.GraphId)):nullptr;
    if (!Definition) { Error=TEXT("The individual's original native action graph is unavailable."); SetStatus(EOGPlayerActivityStatus::MissingContent, Error); return false; }
    TArray<FOGInteractionParticipant> Participants;
    for (const auto& Role:Request.Roles)
    {
        if (Role.Key==TEXT("player")) continue;
        const auto* Actual=AvailableParticipants.FindByPredicate([&](const auto& P)
            { return P.Character.EntityId==Role.Value && P.Actor.IsValid(); });
        const auto* Binding=Actual?Actual->Actor->FindComponentByClass<UOGInteractionParticipantComponent>():nullptr;
        FOGInteractionParticipant Participant;
        if (!Binding || !Binding->BuildParticipant(Role.Key,Participant,Error) || Participant.Character.EntityId!=Role.Value)
        { if (Error.IsEmpty()) Error=TEXT("A required contextual participant has no current unambiguous native body."); SetStatus(EOGPlayerActivityStatus::RequirementsChanged, Error); return false; }
        Participant.bExplicitSourceRole=true; Participants.Add(MoveTemp(Participant));
    }
    const auto PreviousDefinition=SelectedDefinition; const auto PreviousGraph=SelectedGraphId;
    SelectedDefinition=Definition; SelectedGraphId=Request.GraphId;
    if (!BeginContext(TEXT("npc"),Participants,Request.CauseEventId))
    { Error=Status; SelectedDefinition=PreviousDefinition; SelectedGraphId=PreviousGraph; return false; }
    return true;
}

FOGEntityId UOGFoundationInteractionHost::GetAcceptedContextEvent(bool bCompletedBattle) const
{
    if (Core.IsValid() && BoundStore)
    {
        const auto Event=Core->GetLastNativeCombatEventProvenance();
        if (Event.EventId.IsValid() && Event.BattleId.IsValid() && Event.OwningRulerId==BoundRulerId &&
            Event.WorldTick>=0 && Event.WorldTick<=Core->GetCanonicalWorldTick() &&
            (!bCompletedBattle || Event.BattleStatus==EOGTurnBattleStatus::Completed))
        {
            FOGWorldEvent Receipt; bool Found=false; FString Error;
            TSharedPtr<FJsonObject> Root; FString Battle; double Status=-1;
            if (BoundStore->TryReadWorldEvent(Event.EventId,Found,Receipt,Error) && Found &&
                Receipt.EventId==Event.EventId && Receipt.PrimaryEntity==BoundRulerId &&
                Receipt.WorldTick==Event.WorldTick && Receipt.RelatedEntities.Contains(Event.BattleId) &&
                Receipt.EventType.ToString().StartsWith(TEXT("combat.")) &&
                FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Receipt.PayloadJson),Root) && Root &&
                Root->TryGetStringField(TEXT("battle_id"),Battle) && Battle==Event.BattleId.ToString() &&
                Root->TryGetNumberField(TEXT("battle_status_after"),Status) &&
                Status==static_cast<uint8>(Event.BattleStatus))
                return Receipt.EventId;
        }
    }
    // A diagnostic receipt can only drive the explicitly selected neutral
    // fixture; it is not a production source for an installed authored graph.
    return !SelectedDefinition.IsValid() && HasExplicitFoundationFixtures() && Combat.IsValid() && Combat->IsActive()
        ? Combat->GetResolvedEncounterEventId() : FOGEntityId();
}

bool UOGFoundationInteractionHost::EnterAuthored(const FOGInteractionEntry& Entry,
    const FOGInteractionActionGraph& Graph)
{
    if (!Initialize() || IsActive()) return false;
    if (!Runtime->ValidateCombatAvailability(Entry,Status)) return false;
    if (!PendingResumeSession.IsValid() && Entry.Context==TEXT("post_combat") &&
        (!Entry.ContextEventId.IsValid() || Entry.ContextEventId!=GetAcceptedContextEvent(true)))
    {
        SetStatus(EOGPlayerActivityStatus::RequirementsChanged, TEXT("Post-combat interaction requires the Ruler's canonical completed battle receipt."));
        return false;
    }
    if (Entry.World.IsValid())
    {
        FOGInteractionParticipant RealRuler; FString Error;
        if (Entry.World.Get() != GetWorld() || !UOGInteractionParticipantComponent::ResolveActualRulerParticipant(
            GetWorld(), *BoundStore, BoundRulerId, RealRuler, Error)) { SetStatus(EOGPlayerActivityStatus::RequirementsChanged, Error); return false; }
        for (const auto& Binding : Entry.Participants)
            if (Binding.Role == TEXT("player") && Binding.Actor != RealRuler.Actor)
            { SetStatus(EOGPlayerActivityStatus::ParticipantsUnavailable, TEXT("Player-side participant must be the actual canonical Ruler body.")); return false; }
        const bool bNeutralFixture=HasExplicitFoundationFixtures() && !SelectedDefinition.IsValid() &&
            Graph.GraphId==FOGContentId(TEXT("foundation:interaction.diagnostic"));
        if (!bNeutralFixture && !ValidateUniqueAuthoredBodies(Entry,Error)) { SetStatus(EOGPlayerActivityStatus::RequirementsChanged, Error); return false; }
    }
    if (auto* Controller = Entry.ReturnController.Get())
        if (auto* Hud = Cast<AOGWorldPresentationHud>(Controller->GetHUD()))
        {
            InteractionHud = Hud; SavedHudSurface = Hud->GetInteractionReturnSurface();
            Hud->SetInteractionSurface(TEXT("world"));
        }
    // Reveal ordinary World presentation before native entry captures visibility.
    // Otherwise a Ruler-hidden participant would be saved as permanently hidden,
    // and Privacy toggles/exit could restore that suspension inside the scene.
    // Failure and every native exit route restore the previous presentation mode.
    if (Entry.World.IsValid() && Entry.World->GetGameInstance())
    {
        PresentationMode = Entry.World->GetGameInstance()->GetSubsystem<UOGPresentationModeSubsystem>();
        if (PresentationMode.IsValid())
        {
            SavedPresentationMode = PresentationMode->GetMode();
            bOwnsPresentationMode = SavedPresentationMode != EOGPresentationMode::World;
            if (bOwnsPresentationMode) PresentationMode->SetMode(EOGPresentationMode::World);
        }
    }
    BoundActors.Reset(); MeshRestores.Reset(); ActiveGraph = Graph;
    for (const auto& Binding : Entry.Participants) BoundActors.Add(Binding.Character.EntityId, Binding.Actor);
    bPrivacy = Entry.bPrivacyPresentation;
    if (const AOGWorldPrototypeCharacter* Player = Cast<AOGWorldPrototypeCharacter>(GetOwner()))
        bLastProfilePrivacy = Player->GetSfwPresentation();
    FString Error;
    APlayerController* Controller = Entry.ReturnController.Get();
    APawn* RulerPawn = Cast<APawn>(FindBoundActor(BoundRulerId));
    TWeakObjectPtr<APawn> PreviousPawn = Controller ? Controller->GetPawn() : nullptr;
    if (Controller && (!RulerPawn || !Controller->IsLocalController()))
    { RestoreGameplay(); SetStatus(EOGPlayerActivityStatus::ControlUnavailable, TEXT("The real Ruler pawn must be locally controllable.")); return false; }
    const bool bSwitch = Controller && PreviousPawn.Get() != RulerPawn;
    if (bSwitch)
    {
        if (auto* Hud = Cast<AOGWorldPresentationHud>(Controller->GetHUD()))
            Hud->RememberEmbodiedOwnedCharacter(Cast<AOGWorldPrototypeCharacter>(PreviousPawn.Get()));
        Controller->Possess(RulerPawn);
        if (Controller->GetPawn() != RulerPawn)
        { if (PreviousPawn.IsValid()) Controller->Possess(PreviousPawn.Get()); RestoreGameplay(); SetStatus(EOGPlayerActivityStatus::ControlUnavailable, TEXT("Ruler control could not be transferred; previous character retained.")); return false; }
    }
    const bool Entered=PendingResumeSession.IsValid()?Runtime->Resume(PendingResumeSession,Entry,Graph,LastTick,Error):
        Runtime->Enter(Entry,Graph,LastTick,Error);
    if (!Entered)
    {
        // A committed entry can trigger combat before its source action starts.
        // A pending handoff keeps the exact coordinator/lease for retry.
        if (Runtime->IsActive()) { SetStatus(EOGPlayerActivityStatus::RequirementsChanged, Error); return false; }
        if (bSwitch && PreviousPawn.IsValid() && !Core->IsNativeCombatHandoffPending()) Controller->Possess(PreviousPawn.Get());
        RestoreGameplay(); SetStatus(EOGPlayerActivityStatus::RequirementsChanged, Error); return false;
    }
    if (Controller && GetWorld()->GetGameInstance())
        if (auto* Session = GetWorld()->GetGameInstance()->GetSubsystem<UOGGate12RulerSessionSubsystem>())
            if (!Session->SelectRulerForWorld(Error))
            {
                Cancel(TEXT("ruler_selection_failed"));
                if (bSwitch && PreviousPawn.IsValid()) Controller->Possess(PreviousPawn.Get());
                SetStatus(EOGPlayerActivityStatus::RequirementsChanged, Error); return false;
            }
    SetStatus(EOGPlayerActivityStatus::Active, FString::Printf(TEXT("%s: %d canonical participants. World time continues."),
        *Entry.Context.ToString(), Entry.Participants.Num()));
    return true;
}

FString UOGFoundationInteractionHost::ReadControlWitness() const
{
    FOGCanonicalReadStamp Stamp;
    if (!Core.IsValid() || !Core->IsCoreReady() || Core->GetWorldStore()!=BoundStore ||
        !BoundStore || !BoundStore->TryGetCanonicalReadStamp(Stamp)) return FString();
    FString W=LexToString(Stamp.DatabaseEpoch)+TEXT("|")+BoundRulerId.ToString();
    if (IsActive())
    {
        W+=TEXT("|")+Runtime->GetSessionId().ToString()+TEXT("|")+LexToString(Runtime->GetActionOccurrence())+
            TEXT("|")+Runtime->GetCurrentNode().ToString()+TEXT("|")+LexToString(Runtime->GetPacing())+
            (bPrivacy?TEXT("|masked"):TEXT("|visible"));
        if (!PendingSuspensionReason.IsNone()) W+=TEXT("|suspending");
        for (const auto& Node:Runtime->GetQueuedActions()) W+=TEXT("|q:")+Node.ToString();
        for (const auto& Node:Runtime->GetAvailableActions()) W+=TEXT("|a:")+Node.ToString();
    }
    else
    {
        W+=TEXT("|")+SelectedGraphId.ToString();
        if (const auto* D=SelectedDefinition.Get()) W+=TEXT("|")+LexToString(D->GetUniqueID());
        for (const auto& P:SelectedParticipants)
            W+=TEXT("|s:")+P.Character.EntityId.ToString()+TEXT(":")+
                LexToString(P.Actor.IsValid()?P.Actor->GetUniqueID():0);
        if (bRecoveryOpen)
        {
            W+=TEXT("|recovery:")+LexToString(RecoveryPage)+TEXT("|")+PendingAbandonReview.Frontier.ToString();
            for (const auto& V:RecoveryViews) W+=TEXT("|")+V.Session.ToString()+TEXT(":")+V.Frontier.ToString();
        }
    }
    return W;
}

FOGInteractionPlayerView UOGFoundationInteractionHost::ReadPlayerView() const
{
    FOGInteractionPlayerView V; V.bActive=IsActive();
    if (!V.bActive) return V;
    const auto Name=[&](FName Id)
    {
        const auto* N=ActiveGraph.Nodes.FindByPredicate([&](const auto& Row){return Row.NodeId==Id;});
        return N && !N->DisplayName.IsEmpty()?N->DisplayName:FString(TEXT("Activity"));
    };
    V.ActiveLabel=Runtime->IsAwaitingAction()?TEXT("Choose the next action"):Name(Runtime->GetCurrentNode());
    V.bHasProgress=Runtime->ReadActionProgress(V.Progress);
    for (const auto& Id:Runtime->GetQueuedActions()) V.Queue.Add(Name(Id));
    for (const auto& P:Runtime->GetParticipants())
    {
        FString Label;
        const auto* Actor=P.Binding.Actor.Get();
        const auto* Source=Actor?Actor->FindComponentByClass<UOGInteractionParticipantComponent>():nullptr;
        if (Source && !Source->DisplayName.IsEmpty()) Label=Source->DisplayName.ToString();
        if (Label.IsEmpty()) Label=FString::Printf(TEXT("Participant %d"),V.Participants.Num()+1);
        Label+=Actor?TEXT(" · present"):TEXT(" · represented");
        // Only display one's own actual equipment condition; never enumerate
        // private physical records or source graphs belonging to other actors.
        if (P.Character.Context.EntityId==BoundRulerId || P.Character.Context.OwnerEntityId==BoundRulerId)
        {
            int32 Broken=0; for (const auto& Item:P.Character.Equipment) if (Item.bBroken) ++Broken;
            if (Broken>0) Label+=FString::Printf(TEXT(" · %d damaged equipment pieces"),Broken);
        }
        V.Participants.Add(MoveTemp(Label));
    }
    return V;
}

void UOGFoundationInteractionHost::ClearRecoverySelection()
{ bRecoveryOpen=false; RecoveryPage=0; RecoveryViews.Reset(); PendingAbandonReview={}; }

bool UOGFoundationInteractionHost::RefreshRecoveryPage(int32 Page,FString& Error)
{
    if (!Runtime || IsActive() || !BoundStore || !Core.IsValid()) return false;
    TArray<FOGEntityId> Ids;
    if (!FOGSystemicInteractionRuntime::ListRecoverableSessions(*BoundStore,BoundRulerId,Ids,Error)) return false;
    const auto Tick=Core->GetCanonicalWorldTick(); TArray<FOGInteractionRecoveryView> Next;
    // Keep an exact saved session per row. Browse only validated canonical frontiers.
    for (const auto& Id:Ids)
    {
        FOGInteractionRecoveryView V; FString Failure;
        if (Runtime->ReadRecoverablePresentation(Id,Tick,V,Failure)) Next.Add(MoveTemp(V));
    }
    Next.Sort([](const auto& A,const auto& B)
    { return A.UpdatedTick==B.UpdatedTick?A.Session.ToString()<B.Session.ToString():A.UpdatedTick>B.UpdatedTick; });
    RecoveryViews=MoveTemp(Next); PendingAbandonReview={};
    RecoveryPage=FMath::Clamp(Page,0,FMath::Max(0,(RecoveryViews.Num()-1)/12)); bRecoveryOpen=true;
    return true;
}

FString UOGFoundationInteractionHost::RecoveryLabel(const FOGInteractionRecoveryView& View,int32 Index) const
{
    FString Title=FString::Printf(TEXT("Saved activity %d"),Index+1);
    auto* Library=UOGDefinitionLibrary::Get();
    auto* Definition=Library?Cast<UOGInteractionDefinition>(Library->Resolve(TEXT("interaction"),View.GraphId)):nullptr;
    if (Definition && Core.IsValid())
    {
        FString Error; auto Source=AcquireInteractionDefinitionSource(Definition,Core->GetOptionalPackageHost(),Error);
        FOGInteractionActionGraph Graph;
        if (Source && Definition->BuildGraph(Graph,Error) && Graph.SourceRevision==View.SourceRevision &&
            Graph.SourceContractHash==View.SourceContractHash && !Definition->DisplayName.IsEmpty())
            Title=Definition->DisplayName.ToString();
    }
    return Title+FString::Printf(TEXT(" · %d participants"),View.ParticipantCount);
}

TArray<FOGFoundationInteractionRow> UOGFoundationInteractionHost::GetRows() const
{
    TArray<FOGFoundationInteractionRow> Rows;
    if (!IsActive())
    {
        const bool bReady = Core.IsValid() && Core->IsCoreReady() && BoundRulerId.IsValid();
        if (bRecoveryOpen)
        {
            if (PendingAbandonReview.Session.IsValid())
            {
                const int32 Index=RecoveryViews.IndexOfByPredicate([&](const auto& V){return V.Session==PendingAbandonReview.Session;});
                Rows.Add({FName(*(TEXT("abandon.")+PendingAbandonReview.Session.ToString()+TEXT(".")+PendingAbandonReview.Frontier.ToString())),
                    TEXT("End saved activity without completing its interrupted action"),bReady && Index!=INDEX_NONE});
                Rows.Add({TEXT("recovery_cancel"),TEXT("Keep saved activity"),true});
                return Rows;
            }
            const int32 First=RecoveryPage*12,Last=FMath::Min(First+12,RecoveryViews.Num());
            for (int32 I=First;I<Last;++I)
            {
                const auto& V=RecoveryViews[I]; const FString Key=V.Session.ToString()+TEXT(".")+V.Frontier.ToString();
                const FString Label=RecoveryLabel(V,I);
                Rows.Add({FName(*(TEXT("resume.")+Key)),TEXT("Resume / ")+Label,bReady});
                Rows.Add({FName(*(TEXT("review_abandon.")+Key)),TEXT("Review ending / ")+Label,bReady});
            }
            if (RecoveryViews.IsEmpty()) Rows.Add({TEXT("recovery_empty"),TEXT("No recoverable activities"),false});
            if (RecoveryPage>0) Rows.Add({TEXT("recovery_previous"),TEXT("Newer saved activities"),true});
            if (Last<RecoveryViews.Num()) Rows.Add({TEXT("recovery_next"),TEXT("Older saved activities"),true});
            Rows.Add({TEXT("recovery_refresh"),TEXT("Refresh saved activities"),bReady});
            Rows.Add({TEXT("recovery_back"),TEXT("Back to activities"),true}); return Rows;
        }
        Rows.Add({TEXT("recovery_refresh"),TEXT("Saved activities"),bReady});
        bool bSelectedSourceReady=false;
        if (bReady)
            for (const auto& Available : AvailableDefinitions)
                if (auto* Definition=Available.Get())
                {
                    FString Error;
                    const auto Source=AcquireInteractionDefinitionSource(Definition,Core->GetOptionalPackageHost(),Error);
                    if (!Source) continue;
                    const bool bSelected=Definition==SelectedDefinition.Get();
                    bSelectedSourceReady|=bSelected;
                    Rows.Add({FName(*(TEXT("definition.") + Definition->GraphId.ToString())),
                        (bSelected?TEXT("Selected / "):TEXT("Choose / "))+Definition->DisplayName.ToString(),true});
                }
        for (int32 I = 0; I < AvailableParticipants.Num(); ++I)
        {
            const auto& P = AvailableParticipants[I];
            const bool Selected = SelectedParticipants.ContainsByPredicate([&](const auto& S) { return S.Character.EntityId == P.Character.EntityId; });
            const auto* Source = P.Actor.IsValid() ? P.Actor->FindComponentByClass<UOGInteractionParticipantComponent>() : nullptr;
            const FString Name = Source && !Source->DisplayName.IsEmpty() ? Source->DisplayName.ToString() : FString::Printf(TEXT("Character %d"), I + 1);
            Rows.Add({FName(*(TEXT("participant.") + P.Character.EntityId.ToString())),
                FString(Selected ? TEXT("Remove / ") : TEXT("Include / ")) + Name, bReady});
            if (bReady && P.Actor.IsValid())
            {
                FOGIndividualInteractionRequest Request; FString Error;
                if (FOGIndividualAutonomyService(*BoundStore).ReadInteractionRequest(P.Character.EntityId,BoundRulerId,
                    Core->GetCanonicalWorldTick(),Request,Error,Core->GetOptionalPackageHost()))
                    Rows.Add({FName(*(TEXT("individual_action.")+P.Character.EntityId.ToString())),TEXT("Join action / ")+Name,true});
            }
            if (bReady && P.Actor.IsValid())
            {
                auto* Game=GetWorld()?GetWorld()->GetGameInstance():nullptr;
                auto* Session=Game?Game->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
                auto* Receiver=P.Actor->FindComponentByClass<UOGObjectOfferDefinitionReceiver>();
                FGuid Lease;
                TArray<FOGObjectActionPreview> Offers; FString Error;
                if (Receiver && Receiver->ReadActiveWorldOfferLease(P.Character.EntityId, Lease) &&
                    Session && Session->ReadOwnedObjectActions(FOGEntityId(),P.Character.EntityId,Offers,Error) &&
                    Offers.ContainsByPredicate([&](const auto& Offer)
                    { return Receiver->MatchesActiveWorldOfferQuote(P.Character.EntityId, Lease, Offer.ActionId, Offer.OfferStateJson); }))
                    Rows.Add({FName(*(TEXT("object_offers.")+P.Character.EntityId.ToString())),TEXT("Trade / ")+Name,true});
            }
        }
        Rows.Add({TEXT("refresh"), TEXT("Find nearby characters"), bReady});
        Rows.Add({TEXT("clear_participants"), TEXT("Clear participant selection"), !SelectedParticipants.IsEmpty()});
        const bool bContent = bSelectedSourceReady ||
            (HasExplicitFoundationFixtures() && Combat.IsValid() && Combat->IsActive());
        Rows.Add({TEXT("world"), TEXT("Begin World interaction"), bReady && bContent});
        Rows.Add({TEXT("ruler"), TEXT("Begin Ruler interaction"), bReady && bContent});
        Rows.Add({TEXT("roster"), TEXT("Begin character interaction"), bReady && bContent});
        Rows.Add({TEXT("npc"), TEXT("Begin selected NPC interaction"), bReady && bContent && !SelectedParticipants.IsEmpty()});
        const bool bEvent = GetAcceptedContextEvent(false).IsValid();
        Rows.Add({TEXT("event"), TEXT("Event interaction"), bContent && bEvent});
        Rows.Add({TEXT("post_combat"), TEXT("Post-combat interaction"), bContent && GetAcceptedContextEvent(true).IsValid()});
        if (HasExplicitFoundationFixtures() && Combat.IsValid() && Combat->IsActive())
        {
            Rows.Add({TEXT("select_next"), TEXT("Diagnostic: next canonical participant"), true});
            Rows.Add({TEXT("select_all"), TEXT("Diagnostic: available group"), true});
        }
    }
    else
    {
        if (!PendingSuspensionReason.IsNone())
        {
            Rows.Add({TEXT("suspend"),TEXT("Retry saving activity and return to World"),true});
            Rows.Add({TEXT("exit"),TEXT("End activity and return to World"),true});
            return Rows;
        }
        TArray<FName> Next = Runtime->GetAvailableActions();
        const auto& Queue = Runtime->GetQueuedActions();
        if (!Queue.IsEmpty())
            if (const auto* Tail = ActiveGraph.Nodes.FindByPredicate([&](const auto& N) { return N.NodeId == Queue.Last(); })) Next = Tail->NextNodes;
        for (FName Id : Next)
            if (const auto* Node = ActiveGraph.Nodes.FindByPredicate([Id](const auto& N) { return N.NodeId == Id; }))
                Rows.Add({FName(*(TEXT("action.") + Id.ToString())),
                    FString(Runtime->IsAwaitingAction() && Queue.IsEmpty() ? TEXT("Play / ") : TEXT("Queue / ")) +
                    (Node->DisplayName.IsEmpty() ? TEXT("Continue activity") : Node->DisplayName), true});
        Rows.Add({TEXT("clear_queue"), FString::Printf(TEXT("Clear sequence (%d queued)"), Queue.Num()), !Queue.IsEmpty()});
        Rows.Add({TEXT("queue_remove_last"),TEXT("Remove last queued action"),!Queue.IsEmpty()});
        Rows.Add({TEXT("pace_pause"),TEXT("Pause action"),Runtime->GetPacing()!=0});
        Rows.Add({TEXT("pace_half"),TEXT("Play at half speed"),Runtime->GetPacing()!=0.5});
        Rows.Add({TEXT("pace_normal"),TEXT("Play at normal speed"),Runtime->GetPacing()!=1.0});
        Rows.Add({TEXT("pace_double"),TEXT("Play at double speed"),Runtime->GetPacing()!=2.0});
        Rows.Add({TEXT("camera"), TEXT("Orbit camera"), true});
        Rows.Add({TEXT("restage"), TEXT("Adapt staging to nearby space"), true});
        Rows.Add({TEXT("privacy"), bPrivacy ? TEXT("Presentation: masked") : TEXT("Presentation: visible"), true});
        Rows.Add({TEXT("suspend"),TEXT("Save activity and return to World"),true});
        Rows.Add({TEXT("exit"), TEXT("End activity and return to World"), true});
    }
    return Rows;
}

bool UOGFoundationInteractionHost::ActivateRow(FName Id,const FString& ReviewedWitness)
{
    if (!Initialize()) return false;
    if (!ReviewedWitness.IsEmpty() && ReviewedWitness!=ReadControlWitness())
    { SetStatus(EOGPlayerActivityStatus::RequirementsChanged,TEXT("The displayed activity changed.")); return false; }
    const auto Rows = GetRows();
    const auto* Row = Rows.FindByPredicate([Id](const auto& Value) { return Value.Id == Id; });
    if (!Row || !Row->bEnabled) { SetStatus(EOGPlayerActivityStatus::RequirementsChanged, TEXT("This control is unavailable in the current state.")); return false; }
    const FString Key = Id.ToString();
    if (!IsActive() && (Id==TEXT("recovery_refresh") || Id==TEXT("recovery_previous") || Id==TEXT("recovery_next")))
    {
        FString Error;
        const int32 Page=Id==TEXT("recovery_previous")?RecoveryPage-1:Id==TEXT("recovery_next")?RecoveryPage+1:RecoveryPage;
        const bool Ok=RefreshRecoveryPage(Page,Error);
        SetStatus(Ok?EOGPlayerActivityStatus::Selecting:EOGPlayerActivityStatus::Unavailable,Error); return Ok;
    }
    if (Id==TEXT("recovery_back")) { ClearRecoverySelection(); return true; }
    if (Id==TEXT("recovery_cancel")) { PendingAbandonReview={}; return true; }
    if (bRecoveryOpen && !IsActive() &&
        (Key.StartsWith(TEXT("resume.")) || Key.StartsWith(TEXT("review_abandon.")) || Key.StartsWith(TEXT("abandon."))))
    {
        const auto* Selected=RecoveryViews.FindByPredicate([&](const auto& V)
        {
            const FString Token=V.Session.ToString()+TEXT(".")+V.Frontier.ToString();
            return Key==TEXT("resume.")+Token || Key==TEXT("review_abandon.")+Token || Key==TEXT("abandon.")+Token;
        });
        FOGInteractionRecoveryView V; FString Error;
        if (!Selected || !Runtime->ReadRecoverablePresentation(Selected->Session,Core->GetCanonicalWorldTick(),V,Error) ||
            V.Frontier!=Selected->Frontier)
        { RefreshRecoveryPage(RecoveryPage,Error); SetStatus(EOGPlayerActivityStatus::RequirementsChanged,TEXT("Saved activity changed.")); return false; }
        if (Key.StartsWith(TEXT("review_abandon."))) { PendingAbandonReview=V; return true; }
        if (Key.StartsWith(TEXT("abandon.")) &&
            (PendingAbandonReview.Session!=V.Session || PendingAbandonReview.Frontier!=V.Frontier)) return false;
        const bool Resume=Key.StartsWith(TEXT("resume."));
        const bool Ok=Resume?ResumeSession(V.Session,Error):AbandonSession(V.Session,Error);
        if (Ok && Resume) ClearRecoverySelection();
        else
        {
            FString RefreshError; RefreshRecoveryPage(RecoveryPage,RefreshError);
            if (!Ok) SetStatus(EOGPlayerActivityStatus::RequirementsChanged,Error);
        }
        return Ok;
    }
    if (Key.StartsWith(TEXT("individual_action.")))
    {
        const auto* Participant=AvailableParticipants.FindByPredicate([&](const auto& P)
            { return P.Actor.IsValid() && Key==TEXT("individual_action.")+P.Character.EntityId.ToString(); });
        if (!Participant) { SetStatus(EOGPlayerActivityStatus::ParticipantsUnavailable, TEXT("The requesting individual is no longer physically available.")); return false; }
        FString Error; const auto Individual=Participant->Character.EntityId;
        return BeginIndividualAction(Individual,Error);
    }
    if (Key.StartsWith(TEXT("object_offers.")))
    {
        const auto* Participant=AvailableParticipants.FindByPredicate([&](const auto& P)
            { return P.Actor.IsValid() && Key==TEXT("object_offers.")+P.Character.EntityId.ToString(); });
        if (!Participant) { SetStatus(EOGPlayerActivityStatus::ParticipantsUnavailable, TEXT("This counterparty is no longer nearby.")); return false; }
        TArray<UUserWidget*> Widgets; UWidgetBlueprintLibrary::GetAllWidgetsOfClass(GetWorld(),Widgets,UOGGate12NativeRulerWidget::StaticClass(),false);
        UOGGate12NativeRulerWidget* Screen=nullptr;
        for (auto* Widget:Widgets)
            if (auto* Candidate=Cast<UOGGate12NativeRulerWidget>(Widget); Candidate && Candidate->GetWorld()==GetWorld())
            { if (Screen) { SetStatus(EOGPlayerActivityStatus::Unavailable, TEXT("Trade interface is unavailable.")); return false; } Screen=Candidate; }
        FString Error;
        auto* Receiver=Participant->Actor->FindComponentByClass<UOGObjectOfferDefinitionReceiver>();
        const bool Opened=Screen && Receiver && Screen->OpenWorldObjectActions(Participant->Character.EntityId,Receiver,Error);
        SetStatus(Opened?EOGPlayerActivityStatus::Completed:EOGPlayerActivityStatus::Unavailable, Opened?TEXT("Trade opened."):Error.IsEmpty()?TEXT("Trade interface is unavailable."):Error);
        return Opened;
    }
    if (Key.StartsWith(TEXT("definition.")))
    {
        for (const auto& Available : AvailableDefinitions)
            if (auto* Definition=Available.Get())
            {
                FString Error;
                const auto Source=AcquireInteractionDefinitionSource(Definition,Core->GetOptionalPackageHost(),Error);
                if (!Source || Key!=TEXT("definition.")+Definition->GraphId.ToString()) continue;
                SelectedDefinition=Available;
                SelectedGraphId=Definition->GraphId;
                SetStatus(EOGPlayerActivityStatus::Ready, Definition->Description.ToString());
                return true;
            }
        return false;
    }
    if (Key.StartsWith(TEXT("participant.")))
    {
        const auto* P = AvailableParticipants.FindByPredicate([&](const auto& A) { return Key == TEXT("participant.") + A.Character.EntityId.ToString(); });
        if (!P) return false;
        const int32 Index = SelectedParticipants.IndexOfByPredicate([&](const auto& A) { return A.Character.EntityId == P->Character.EntityId; });
        if (Index == INDEX_NONE) SelectedParticipants.Add(*P); else SelectedParticipants.RemoveAt(Index);
        SetStatus(EOGPlayerActivityStatus::Selecting, FString::Printf(TEXT("%d actual participants selected, plus the canonical Ruler."), SelectedParticipants.Num())); return true;
    }
    if (Id == TEXT("refresh")) { RefreshProductionSelection(); return true; }
    if (Id == TEXT("clear_participants")) { SelectedParticipants.Reset(); SetStatus(EOGPlayerActivityStatus::Selecting, TEXT("Participant selection cleared.")); return true; }
    if (IsEntry(Id)) return BeginContext(Id, {}, (Id == TEXT("event") || Id == TEXT("post_combat")) ? GetAcceptedContextEvent(Id == TEXT("post_combat")) : FOGEntityId());
    if (Id == TEXT("select_next") || Id == TEXT("select_all")) { BuildDiagnosticSelection(Id == TEXT("select_all")); return true; }
    if (Id == TEXT("exit")) { Cancel(); return !IsActive(); }
    if (Id == TEXT("suspend")) { FString Failure; return SuspendForRecovery(TEXT("player_suspended"),Failure); }
    FString Error; bool bResult = false;
    if (Key.StartsWith(TEXT("action.")))
    {
        const FName Node(*Key.Mid(7));
        if (Runtime->IsAwaitingAction() && Runtime->GetQueuedActions().IsEmpty()) bResult = Runtime->SelectAction(Node, Error);
        else { auto Queue = Runtime->GetQueuedActions(); Queue.Add(Node); bResult = Runtime->SetSequence(Queue, Error); }
    }
    else if (Id == TEXT("clear_queue")) bResult = Runtime->SetSequence({}, Error);
    else if (Id==TEXT("queue_remove_last"))
    {
        auto Queue=Runtime->GetQueuedActions();
        if (!Queue.IsEmpty()) { Queue.Pop(); bResult=Runtime->SetSequence(Queue,Error); }
    }
    else if (Id==TEXT("pace_pause") || Id==TEXT("pace_half") || Id==TEXT("pace_normal") || Id==TEXT("pace_double"))
    {
        const double Rate=Id==TEXT("pace_pause")?0.0:Id==TEXT("pace_half")?0.5:Id==TEXT("pace_normal")?1.0:2.0;
        bResult=Runtime->SetPacing(Rate,Error); UpdateAnimationPacing();
    }
    else if (Id == TEXT("camera"))
    {
        auto* Controller=GetWorld()?GetWorld()->GetFirstPlayerController():nullptr;
        TArray<AActor*> Subjects;
        for (const auto& Participant:Runtime->GetParticipants())
            if (Participant.Binding.Actor.IsValid() && (Participant.bActionRelevant || Participant.bCameraRelevant))
                Subjects.AddUnique(Participant.Binding.Actor.Get());
        if (Subjects.IsEmpty())
            for (const auto& Participant:Runtime->GetParticipants())
                if (Participant.Binding.Actor.IsValid()) Subjects.AddUnique(Participant.Binding.Actor.Get());
        if (Controller && Controller->IsLocalController() && Controller->PlayerCameraManager && !Subjects.IsEmpty())
        {
            FMinimalViewInfo Base,Framed;
            Controller->GetPlayerViewPoint(Base.Location,Base.Rotation);
            Base.FOV=Controller->PlayerCameraManager->GetFOVAngle();
            int32 Width=0,Height=0; Controller->GetViewportSize(Width,Height);
            if (Height>0) Base.AspectRatio=static_cast<float>(Width)/Height;
            FOGNativeCameraProfile Profile; Profile.bRelativeToFirstSubject=true;
            FOGNativeCameraKey Key; CameraAngle+=PI/4;
            Key.Orbit=FRotator(-12.f,FMath::RadiansToDegrees(CameraAngle),0.f);
            Profile.Keys.Add(Key);
            if (FOGNativeCameraFraming::Frame(*GetWorld(),Subjects,Base,Profile,0,Framed,Error))
                bResult=Runtime->SetCamera(FTransform(Framed.Rotation,Framed.Location),Error,TOptional<float>(Framed.FOV));
        }
        else Error=TEXT("Interaction camera requires the current local view and actual participants.");
    }
    else if (Id == TEXT("restage")) bResult = Runtime->Restage(GetOwner()->GetActorLocation() + GetOwner()->GetActorRightVector() * 150, Error);
    else if (Id == TEXT("privacy")) { bPrivacy = !bPrivacy; Runtime->SetPrivacyPresentation(bPrivacy); bResult = true; }
    SetStatus(bResult?EOGPlayerActivityStatus::Active:EOGPlayerActivityStatus::RequirementsChanged, bResult ? FString::Printf(TEXT("%s accepted."), *Row->Label) : Error); return bResult;
}

void UOGFoundationInteractionHost::Cancel(FName Reason)
{
    if (Runtime && Runtime->IsActive())
    {
        FString Error;
        const int64 Tick = Core.IsValid() && Core->GetCanonicalWorldTick() >= 0 ? Core->GetCanonicalWorldTick() : LastTick;
        const bool bSaved = Runtime->Exit(Reason, Tick, Error);
        SetStatus(bSaved?EOGPlayerActivityStatus::Completed:EOGPlayerActivityStatus::SavePending, bSaved ? TEXT("Returned to ordinary gameplay.") : Error);
        if (Runtime->IsActive()) return;
    }
    RestoreGameplay();
}

void UOGFoundationInteractionHost::TickComponent(float Delta, ELevelTick Tick,
    FActorComponentTickFunction* Function)
{
    Super::TickComponent(Delta, Tick, Function);
    if (!IsActive()) return;
    if (!EnsureRuntime())
    {
        FString Error;
        SuspendForRecovery(TEXT("core_unavailable"),Error);
        return;
    }
    if (const auto* Battle=Core->GetOwnedLuminousTurnBattle(); Core->IsNativeCombatHandoffPending() &&
        Battle && Runtime->HasCombatParticipants(Battle->GetState()))
    { SetStatus(EOGPlayerActivityStatus::SavePending, TEXT("Interaction is waiting for its committed combat handoff to be saved.")); return; }
    if (const auto* Battle = Core->GetOwnedLuminousTurnBattle();
        Battle && Battle->GetState().Status==EOGTurnBattleStatus::Running && Runtime->HasCombatParticipants(Battle->GetState()))
    {
        HandleBattleCommitted(Battle->GetState(),Core->GetLastNativeBattleReceipt());
        return;
    }
    if (!PendingSuspensionReason.IsNone())
    {
        FString Error;
        SuspendForRecovery(PendingSuspensionReason,Error);
        return;
    }
    if (const AOGWorldPrototypeCharacter* Player = Cast<AOGWorldPrototypeCharacter>(GetOwner()))
        if (Player->GetSfwPresentation() != bLastProfilePrivacy)
        {
            bLastProfilePrivacy = Player->GetSfwPresentation();
            Runtime->SetPrivacyPresentation(bLastProfilePrivacy);
        }
    FString Error;
    // Only action progress uses pacing. The independent Core ticker remains the
    // sole canonical time authority, including when selected pacing is zero.
    if (!Runtime->Advance(Delta, LastTick, Error))
    {
        // Interruption is not withdrawal. Preserve the last accepted action
        // occurrence and exact source, never close its history or retry effects.
        FString Recovery;
        if (SuspendForRecovery(TEXT("presentation_interrupted"),Recovery))
            SetStatus(EOGPlayerActivityStatus::Interrupted,Error);
        return;
    }
    else if (!Runtime->IsActive())
    {
        // Advance can suspend a session when a real participant streams out
        // or a battle takes over. Neither path is an authored completion.
        SetStatus(EOGPlayerActivityStatus::Interrupted,TEXT("Interaction suspended. Resume when the original participants are available."));
        return;
    }
    UpdateAnimationPacing();
}

void UOGFoundationInteractionHost::ApplyCharacter(const FOGInteractionParticipantState& State)
{
    ACharacter* Actor = Cast<ACharacter>(FindBoundActor(State.Binding.Character.EntityId));
    if (Actor && Actor->GetMesh() && !MeshRestores.Contains(State.Binding.Character.EntityId))
    {
        FMeshRestore Saved; Saved.Mesh = Actor->GetMesh();
        Saved.TickPolicy = static_cast<uint8>(Saved.Mesh->VisibilityBasedAnimTickOption);
        Saved.bUpdateRateOptimization = Saved.Mesh->bEnableUpdateRateOptimizations;
        Saved.Animation = Actor->FindComponentByClass<UOGDiagnosticAnimationPresentation>();
        if (Saved.Animation.IsValid())
            if (const auto* Previous = Saved.Animation->Clips.Find(InteractionClip))
            {
                Saved.bHadClip = true; Saved.PreviousClip = *Previous;
                Saved.PreviousSequence = TStrongObjectPtr<UAnimSequence>(Previous->Sequence.Get());
            }
        MeshRestores.Add(State.Binding.Character.EntityId, Saved);
        // Embodied staging takes ownership from ordinary diagnostic locomotion/actions.
        if (Saved.Animation.IsValid()) Saved.Animation->ResetPresentation();
    }
    // Character refresh marks an action boundary: optional clips from the
    // completed action must not leak into a subsequent unbound action.
    if (FMeshRestore* Saved = MeshRestores.Find(State.Binding.Character.EntityId);
        Saved && Saved->bOwnsClip && Saved->Animation.IsValid())
    {
        if (Saved->Animation->GetPresentedState()==InteractionClip) Saved->Animation->SetPresentedState(NAME_None);
        Saved->bOwnsClip=false;
    }
    if (AActor* Physical = FindBoundActor(State.Binding.Character.EntityId))
        if (auto* Participant = Physical->FindComponentByClass<UOGInteractionParticipantComponent>())
        { FString Error; if (!Participant->RefreshFromCanonical(Error)) SetStatus(EOGPlayerActivityStatus::RequirementsChanged, Error); }
    OnCharacterPresentation.Broadcast(State);
}

void UOGFoundationInteractionHost::SetSignificance(const FOGEntityId& Entity, bool bAction, bool bCamera)
{
    if (Runtime && Runtime->IsCombatTakeoverBody(Entity)) return;
    if (AActor* Physical = FindBoundActor(Entity))
        if (auto* Participant = Physical->FindComponentByClass<UOGInteractionParticipantComponent>())
            Participant->SetInteractionSignificance(bAction, bCamera);
    if (FMeshRestore* Saved = MeshRestores.Find(Entity); Saved && Saved->Mesh.IsValid())
    {
        Saved->Mesh->bEnableUpdateRateOptimizations = !(bAction || bCamera);
        Saved->Mesh->VisibilityBasedAnimTickOption = bAction || bCamera ?
            EVisibilityBasedAnimTickOption::AlwaysTickPoseAndRefreshBones : EVisibilityBasedAnimTickOption::OnlyTickPoseWhenRendered;
    }
}

void UOGFoundationInteractionHost::ApplyConstraint(const FOGInteractionConstraint& Constraint,
    const TArray<FOGInteractionParticipantState>& Participants)
{
    if (Constraint.IsNative()) bAcceptStagedTargets=true;
    else OnConstraintPresentation.Broadcast(Constraint, Participants);
}

UOGSharedMotionControllerComponent* UOGFoundationInteractionHost::FindMotionController(AActor* Actor) const
{
    if (!Actor) return nullptr;
    if (auto* Participant = Actor->FindComponentByClass<UOGInteractionParticipantComponent>())
        return Participant->GetMotionController();
    TArray<USkeletalMeshComponent*> Parts; UOGSharedMotionControllerComponent* Motion = nullptr; FString Error;
    return UOGInteractionParticipantComponent::DiscoverNativeBinding(Actor, Parts, Motion, Error) ? Motion : nullptr;
}

void UOGFoundationInteractionHost::OwnMotion(UOGSharedMotionControllerComponent* Motion)
{
    if (!Motion || OwnedMotions.ContainsByPredicate([Motion](const auto& M) { return M.Motion.Get() == Motion; })) return;
    FMotionRestore Saved; Saved.Motion = Motion;
    Saved.bRootMotion = Motion->bPermitAuthoritativeRootMotion; Saved.Pacing = Motion->GetExternalPacing();
    Saved.Generation=Motion->GetPlaybackGeneration();
    OwnedMotions.Add(Saved); Motion->bPermitAuthoritativeRootMotion=false;
    Motion->OnNativeMotionFinished.AddUObject(this,&ThisClass::HandleOwnedMotionFinished);
    Motion->AddTickPrerequisiteComponent(this);
}

bool UOGFoundationInteractionHost::PlaySharedAction(const FOGEntityId& Entity, FName Action, FName Context)
{
    auto* Motion = FindMotionController(FindBoundActor(Entity));
    const auto* Role=Runtime?Runtime->GetParticipants().FindByPredicate([&](const auto& P)
        {return P.Binding.Character.EntityId==Entity;}):nullptr;
    if (!Motion || !Role || !Role->OriginalMotion.IsSet() || Runtime->GetActionElapsedSeconds()>MAX_flt) return false;
    const auto Selection=Role->OriginalMotion;
    const float Resume=static_cast<float>(Runtime->GetActionElapsedSeconds());
    OwnMotion(Motion);
    const bool Played=Motion->PlayStagedPerformance(Action,Context,false,1,NAME_None,Selection,Resume);
    if (Played) { MarkOwnedPlayback(Motion); UpdateAnimationPacing(); }
    return Played;
}

bool UOGFoundationInteractionHost::PlaySharedScene(
    const FOGInteractionActionNode& Node,
    const TArray<FOGInteractionParticipantState>& SourceParticipants)
{
    if (!GetWorld() || !GetOwner() || Node.SharedSceneAction.IsNone() ||
        Node.SharedSceneContext.IsNone() || SourceParticipants.Num() < 2) return false;

    TArray<FOGSharedMotionParticipant> Roles;
    Roles.Reserve(SourceParticipants.Num());
    for (const FOGInteractionParticipantState& Participant : SourceParticipants)
    {
        // Observers retain canonical state and ordinary LOD; only active original tracks animate.
        if (!Node.RequiredRoles.Contains(Participant.Binding.Role)) continue;
        const FOGInteractionAnimationBinding* Authored=nullptr; FString BindingError;
        if (!Node.ResolveAnimationBinding(Participant,Authored,BindingError) ||
            !Authored || Authored->SharedSceneRole.IsNone()) return false;
        AActor* Actor = FindBoundActor(Participant.Binding.Character.EntityId);
        if (!Actor || Actor->GetWorld() != GetWorld()) return false;
        UOGSharedMotionControllerComponent* Controller = FindMotionController(Actor);
        if (!Controller) return false;
        FOGSharedMotionParticipant& Role = Roles.AddDefaulted_GetRef();
        Role.Controller = Controller;
        Role.SourceRole = Authored->SharedSceneRole;
        if (!Runtime || Runtime->GetActionElapsedSeconds()>MAX_flt || !Participant.OriginalMotion.IsSet()) return false;
        Role.Selection=Participant.OriginalMotion;
        Role.ResumeSeconds=static_cast<float>(Runtime->GetActionElapsedSeconds());
    }

    if (Roles.Num() < 2 || Roles.Num() != Node.RequiredRoles.Num()) return false;
    if (!IsValid(ActiveSharedScene))
    {
        ActiveSharedScene = NewObject<UOGSharedMotionSceneComponent>(GetOwner());
        if (!ActiveSharedScene) return false;
        ActiveSharedScene->RegisterComponent();
    }
    ActiveSharedScene->Participants = MoveTemp(Roles);
    // Existing shared scene component preflights ALL authored source roles,
    // native Skeletons and grouped original scene IDs atomically. A rejected
    // clip is not silently substituted, including for mature interactions.
    const auto Requested=ActiveSharedScene->Participants;
    for (const auto& Role : Requested) OwnMotion(Role.Controller);
    const bool Played = ActiveSharedScene->StartSynchronizedScene(Node.SharedSceneAction, Node.SharedSceneContext, false);
    if (Played) { for (const auto& Role:Requested) MarkOwnedPlayback(Role.Controller); UpdateAnimationPacing(); }
    return Played;
}

void UOGFoundationInteractionHost::StopSharedScene()
{
    ClearActionExpressions();
    auto Releasing=MoveTemp(OwnedMotions);
    for (const auto& Saved:Releasing) if (auto* Motion=Saved.Motion.Get())
    {
        Motion->OnNativeMotionFinished.RemoveAll(this); Motion->RemoveTickPrerequisiteComponent(this);
        // A later combat/interaction owner must never be stopped by an old session.
        if (Motion->GetPlaybackGeneration()!=Saved.Generation) continue;
        Motion->bPermitAuthoritativeRootMotion=Saved.bRootMotion; Motion->SetExternalPacing(Saved.Pacing);
        if (Saved.bOwnsPlayback && Motion->IsPlayingAction()) Motion->StopOwnedPresentationAction(Saved.Generation);
    }
    if (IsValid(ActiveSharedScene)) ActiveSharedScene->StopSynchronizedScene();
}

void UOGFoundationInteractionHost::ApplyAnimation(const FOGEntityId& Entity, UObject* Asset)
{
    UAnimSequence* Sequence = Cast<UAnimSequence>(Asset);
    // This binding names an exact loaded native asset, not a semantic search.
    // The shared-action resolver may select another reference or derivative
    // under the same action/context. Explicit shared bindings use that resolver
    // separately; raw optional sequences use the existing exact mesh bridge.
    FMeshRestore* Saved = MeshRestores.Find(Entity);
    if (!Saved || !Saved->Mesh.IsValid() || !Saved->Animation.IsValid() || !Sequence ||
        !Saved->Mesh->GetSkeletalMeshAsset() ||
        Sequence->GetSkeleton() != Saved->Mesh->GetSkeletalMeshAsset()->GetSkeleton()) return;
    FOGDiagnosticAnimationClip Clip; Clip.Sequence = Sequence; Clip.bLoop = true;
    Saved->Animation->Clips.Add(InteractionClip, Clip); Saved->bOwnsClip = true; Saved->OwnedSequence=Sequence;
    Saved->Animation->SetPresentedState(NAME_None);
    Saved->Animation->SetPresentedState(InteractionClip);
    UpdateAnimationPacing();
}

void UOGFoundationInteractionHost::EndAction()
{
    ClearActionExpressions();
    for (auto& Pair : MeshRestores)
        if (Pair.Value.bOwnsClip && Pair.Value.Animation.IsValid())
        {
            if (Pair.Value.Animation->GetPresentedState()==InteractionClip) Pair.Value.Animation->SetPresentedState(NAME_None);
            Pair.Value.bOwnsClip=false;
        }
}

void UOGFoundationInteractionHost::ApplyReaction(const FOGEntityId& Entity, UObject* Expression, UObject* Reaction)
{ OnReactionPresentation.Broadcast(Entity, Expression, Reaction); }

void UOGFoundationInteractionHost::SetPrivacy(bool Privacy)
{
    bPrivacy = Privacy;
    // The runtime owns masking and restores each actor's original visibility.
    // No canonical state command is issued by this presentation callback.
}

void UOGFoundationInteractionHost::UpdateAnimationPacing()
{
    if (!Runtime) return;
    const float Rate=PendingSuspensionReason.IsNone()
        ?static_cast<float>(FMath::Min(Runtime->GetPacing(),static_cast<double>(MAX_flt))):0.f;
    for (const auto& Saved : OwnedMotions)
        if (auto* Motion = Saved.Motion.Get(); Motion && Motion->GetPlaybackGeneration()==Saved.Generation)
            Motion->SetExternalPacing(Rate);
    for (auto& Pair : MeshRestores)
        if (Pair.Value.bOwnsClip && Pair.Value.Mesh.IsValid() && Pair.Value.Animation.IsValid())
            if (const auto* Clip = Pair.Value.Animation->Clips.Find(InteractionClip))
                if (auto* Instance = Pair.Value.Mesh->GetSingleNodeInstance();
                    Instance && Instance->GetCurrentAsset() == Clip->Sequence)
                    Pair.Value.Mesh->SetPlayRate(Rate);
}

void UOGFoundationInteractionHost::RestoreGameplay()
{
    PendingSuspensionReason=NAME_None;
    const bool CombatHandoff=Runtime && Runtime->IsHandingOffToCombat();
    StopSharedScene();
    for (const auto& Pair : BoundActors) if (auto* Actor = Pair.Value.Get())
        if (auto* Participant = Actor->FindComponentByClass<UOGInteractionParticipantComponent>())
            Participant->RestoreSignificance(!(Runtime && Runtime->IsCombatTakeoverBody(Pair.Key)));
    // Restore ALL participant native motion tracks before the canonical
    // interaction returns the characters to ordinary World control.
    if (IsValid(ActiveSharedScene))
    {
        ActiveSharedScene->StopSynchronizedScene();
        ActiveSharedScene->Participants.Reset();
    }
    for (auto& Pair : MeshRestores)
    {
        FMeshRestore& Saved = Pair.Value;
        if (Saved.Animation.IsValid())
        {
            if (Saved.bOwnsClip && Saved.Animation->GetPresentedState()==InteractionClip)
                Saved.Animation->SetPresentedState(NAME_None);
            const auto* Current=Saved.Animation->Clips.Find(InteractionClip);
            if (Saved.OwnedSequence.IsValid() && Current && Current->Sequence==Saved.OwnedSequence.Get())
            {
                if (Saved.bHadClip) Saved.Animation->Clips.Add(InteractionClip, Saved.PreviousClip);
                else Saved.Animation->Clips.Remove(InteractionClip);
            }
        }
        if (Saved.Mesh.IsValid() && !(Runtime && Runtime->IsCombatTakeoverBody(Pair.Key)))
        {
            Saved.Mesh->VisibilityBasedAnimTickOption = static_cast<EVisibilityBasedAnimTickOption>(Saved.TickPolicy);
            Saved.Mesh->bEnableUpdateRateOptimizations = Saved.bUpdateRateOptimization;
        }
    }
    MeshRestores.Reset(); BoundActors.Reset();
    if (bOwnsPresentationMode)
    {
        bOwnsPresentationMode = false;
        if (!CombatHandoff && PresentationMode.IsValid()) PresentationMode->SetMode(SavedPresentationMode);
    }
    PresentationMode.Reset();
    if (InteractionHud.IsValid())
    {
        if (CombatHandoff) InteractionHud->CloseInteractionForCombat();
        else InteractionHud->SetInteractionSurface(SavedHudSurface);
    }
    InteractionHud.Reset(); SavedHudSurface = NAME_None;
    ActiveDefinitionConsumer.Reset();
}

void UOGFoundationInteractionHost::EndPlay(const EEndPlayReason::Type Reason)
{
    FString Error; SuspendForRecovery(TEXT("host_end_play"),Error); Runtime.Reset(); BoundStore = nullptr;
    if (Core.IsValid())
    { Core->OnCanonicalRuntimeReleasing.Remove(ReleaseHandle); Core->OnNativeBattleStateCommitted.RemoveAll(this); }
    ReleaseHandle.Reset(); Core.Reset();
    FCoreDelegates::ApplicationWillDeactivateDelegate.Remove(DeactivateHandle);
    FCoreDelegates::ApplicationWillEnterBackgroundDelegate.Remove(BackgroundHandle);
    DeactivateHandle.Reset(); BackgroundHandle.Reset();
    Super::EndPlay(Reason);
}

void UOGFoundationInteractionHost::HandleBattleCommitted(const FOGTurnBattleState& State,const FOGEntityId& Receipt)
{
    if (!IsActive() || State.Status!=EOGTurnBattleStatus::Running || !Runtime->HasCombatParticipants(State)) return;
    if (Core->IsNativeCombatHandoffPending())
    { SetStatus(EOGPlayerActivityStatus::SavePending, TEXT("Interaction is waiting for its committed combat handoff to be saved.")); return; }
    FString Error;
    const bool Saved=Runtime->SuspendForCombat(State,Receipt,Core->GetCanonicalWorldTick(),Error);
    SetStatus(Saved?EOGPlayerActivityStatus::Interrupted:EOGPlayerActivityStatus::SavePending, Saved?TEXT("Interaction suspended for its participant's combat encounter; its original action can be recovered."):Error);
}

void UOGFoundationInteractionHost::MarkOwnedPlayback(UOGSharedMotionControllerComponent* Motion)
{
    if (auto* Saved=OwnedMotions.FindByPredicate([&](const auto& V){return V.Motion.Get()==Motion;}))
    {
        Saved->Generation=Motion->GetPlaybackGeneration(); Saved->Action=Motion->CurrentAction;
        Saved->Source=Motion->CurrentMotionId; Saved->bOwnsPlayback=true; Saved->bFinished=false;
    }
}
void UOGFoundationInteractionHost::HandleOwnedMotionFinished(UOGSharedMotionControllerComponent* Motion,FName Action,FName Source)
{
    if (auto* Saved=OwnedMotions.FindByPredicate([&](const auto& V){return V.Motion.Get()==Motion;}))
        if (Saved->bOwnsPlayback && Saved->Action==Action && Saved->Source==Source &&
            Motion->GetPlaybackGeneration()==Saved->Generation+1)
        {
            Saved->bFinished=true; Saved->Generation=Motion->GetPlaybackGeneration();
            ReleaseNativePerformance(Motion);
        }
}
void UOGFoundationInteractionHost::ClearActionExpressions()
{
    ReleaseNativePerformance(); bAcceptStagedTargets=false;
    for (const auto& Saved:ActionExpressionLayers) if (auto* Motion=Saved.Motion.Get()) Motion->ClearMorphLayer(Saved.Layer);
    ActionExpressionLayers.Reset();
}
bool UOGFoundationInteractionHost::PrepareActionPresentation(const FOGInteractionActionNode& Node,
    const TArray<FOGInteractionParticipantState>& SourceParticipants,bool Privacy,FString& Error)
{
    Error.Reset();
    if (Privacy) return true;
    if (!OnConstraintPresentation.IsBound() && Node.Constraints.ContainsByPredicate([](const auto& C){return !C.IsNative();}))
    { Error=TEXT("This source action requires its installed native effector/constraint adapter."); return false; }
    TSet<FName> SceneRoles;
    FName Scene;
    for (const auto& Participant:SourceParticipants)
    {
        const FOGInteractionAnimationBinding* Binding=nullptr;
        if (!Node.ResolveAnimationBinding(Participant,Binding,Error)) return false;
        const bool ActiveScene=!Node.SharedSceneAction.IsNone() && Node.RequiredRoles.Contains(Participant.Binding.Role);
        if (!Binding)
        {
            if (ActiveScene) { Error=TEXT("An active source scene role has no compatible original track."); return false; }
            continue;
        }
        auto* Motion=FindMotionController(FindBoundActor(Participant.Binding.Character.EntityId));
        if ((!Binding->ExpressionTracks.IsEmpty() || !Binding->SharedGameplayAction.IsNone() || ActiveScene) && !Motion)
        { Error=TEXT("The declared source animation requires the actual character's shared rig adapter."); return false; }
        for (const auto& Track:Binding->ExpressionTracks)
            if (!Motion->HasSourceMorph(Track.Morph))
            { Error=TEXT("An original expression channel is not mapped to this actual native rig."); return false; }
        if (ActiveScene)
        {
            if (Binding->SharedSceneRole.IsNone() || !Node.RolePlacements.ContainsByPredicate([&](const auto& P)
                {return P.Role==Participant.Binding.Role;}))
            { Error=TEXT("An original synchronized role is missing its source track or placement."); return false; }
            if (!Participant.OriginalMotion.IsSet() || Participant.OriginalMotion.Scene.IsNone() ||
                (!Scene.IsNone() && Scene!=Participant.OriginalMotion.Scene) || SceneRoles.Contains(Binding->SharedSceneRole))
            { Error=TEXT("The selected source set lost one of its exact scene roles."); return false; }
            Scene=Participant.OriginalMotion.Scene;
            SceneRoles.Add(Binding->SharedSceneRole);
        }
        else if (Node.SharedSceneAction.IsNone() && !Binding->SharedGameplayAction.IsNone())
        {
            if (!Participant.OriginalMotion.IsSet())
            { Error=TEXT("The declared original body motion is unavailable for the staged rig policy."); return false; }
        }
    }
    if (!Node.SharedSceneAction.IsNone())
    {
        if (SceneRoles.Num()!=Node.RequiredRoles.Num())
        { Error=TEXT("The source scene lacks one or more actual participant roles."); return false; }
    }
    return UpdateNativePerformance(Node,SourceParticipants,0.,true,Error);
}
bool UOGFoundationInteractionHost::AdvanceActionPresentation(const FOGInteractionActionNode& Node,
    const TArray<FOGInteractionParticipantState>& SourceParticipants,double Time,bool Privacy,FString& Error)
{
    Error.Reset();
    if (Privacy) { ClearActionExpressions(); return true; }
    if (!FMath::IsFinite(Time) || Time<0 || Time>MAX_flt)
    { Error=TEXT("The original expression source clock is invalid."); return false; }
    if (!OnConstraintPresentation.IsBound() && Node.Constraints.ContainsByPredicate([](const auto& C){return !C.IsNative();}))
    { Error=TEXT("The source action's native constraint adapter was released."); return false; }
    for (auto& Saved:OwnedMotions)
    {
        auto* Motion=Saved.Motion.Get();
        if (!Motion) { Error=TEXT("An action's native rig was released."); return false; }
        if (Saved.bOwnsPlayback)
        {
            if (Motion->GetPlaybackGeneration()!=Saved.Generation || (!Saved.bFinished && !Motion->IsPlayingAction()))
            { Error=TEXT("A different native action interrupted this source track."); return false; }
        }
    }
    for (const auto& Participant:SourceParticipants)
    {
        const FOGInteractionAnimationBinding* Binding=nullptr;
        if (!Node.ResolveAnimationBinding(Participant,Binding,Error)) return false;
        if (!Binding) continue;
        auto* Motion=FindMotionController(FindBoundActor(Participant.Binding.Character.EntityId));
        const bool NeedsBody=(!Node.SharedSceneAction.IsNone() && Node.RequiredRoles.Contains(Participant.Binding.Role)) ||
            (Node.SharedSceneAction.IsNone() && !Binding->SharedGameplayAction.IsNone());
        if (NeedsBody && (!Motion || !Participant.OriginalMotion.IsSet() ||
            !OwnedMotions.ContainsByPredicate([&](const auto& V)
            {
                return V.Motion.Get()==Motion && V.bOwnsPlayback &&
                    (V.bFinished || (Motion->CurrentSourceClipId==Participant.OriginalMotion.Clip &&
                        Motion->CurrentMotionId==V.Source && Motion->CurrentAction==V.Action));
            })))
        { Error=TEXT("A prepared original body track did not start; action completion is withheld."); return false; }
        if (!Binding->ExpressionTracks.IsEmpty())
        {
            if (!Motion) { Error=TEXT("The source expression lost its actual rig adapter."); return false; }
        }
        for (const auto& Track:Binding->ExpressionTracks)
        {
            float Weight=Track.Keys[0].Weight;
            if (Time>=Track.Keys.Last().TimeSeconds) Weight=Track.Keys.Last().Weight;
            else for (int32 I=1;I<Track.Keys.Num();++I)
                if (Time<=Track.Keys[I].TimeSeconds)
                {
                    const double Span=Track.Keys[I].TimeSeconds-Track.Keys[I-1].TimeSeconds;
                    const double Alpha=FMath::Clamp((Time-Track.Keys[I-1].TimeSeconds)/Span,0.0,1.0);
                    Weight=FMath::Lerp(Track.Keys[I-1].Weight,Track.Keys[I].Weight,static_cast<float>(Alpha)); break;
                }
            const FName Layer(*(GetName()+TEXT("|interaction|")+Track.Layer.ToString()));
            if (!Motion->SetSourceMorphLayer(Layer,Track.Morph,Weight))
            { Error=TEXT("The original expression channel became unavailable; no substitute face is generated."); return false; }
            if (!ActionExpressionLayers.ContainsByPredicate([&](const auto& V){return V.Motion.Get()==Motion && V.Layer==Layer;}))
            { FExpressionRestore Saved; Saved.Motion=Motion; Saved.Layer=Layer; ActionExpressionLayers.Add(Saved); }
        }
    }
    return UpdateNativePerformance(Node,SourceParticipants,Time,false,Error);
}
