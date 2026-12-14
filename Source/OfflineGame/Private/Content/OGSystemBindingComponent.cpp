#include "Content/OGSystemBindingComponent.h"
#include "Characters/OGCharacterConstitution.h"
#include "Characters/OGNativeMovementHull.h"
#include "Characters/OGCharacterAppearanceComponent.h"
#include "Characters/OGCharacterGameplayDefinition.h"
#include "World/OGTraversalFramework.h"
#include "World/OGWorldSimulationReceiver.h"
#include "Runtime/OGAdaptiveScoreComponent.h"
#include "Runtime/OGCanonicalCharacterPresentation.h"
#include "Interaction/OGInteractionParticipantComponent.h"
#include "Components/SceneComponent.h"
#include "Engine/GameInstance.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "Materials/MaterialInterface.h"
#include "Misc/ScopeExit.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "Persistence/OGWorldStore.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "UObject/StrongObjectPtr.h"

namespace
{
bool FailBinding(FString& Error,const TCHAR* Message) { Error=Message; return false; }
bool MatchesRepresentedSubject(const AActor* Actor,const FOGEntityId& Entity,FString& Error)
{
    if (!IsValid(Actor) || Actor->IsActorBeingDestroyed()) return FailBinding(Error,TEXT("System composition requires a live actor."));
    TArray<UOGInteractionParticipantComponent*> Participants;
    Actor->GetComponents(Participants);
    for (const auto* Participant : Participants)
    {
        const auto Bound = Participant->GetBoundCanonicalEntityId();
        if (Bound.IsValid() && Bound != Entity)
            return FailBinding(Error,TEXT("System composition cannot borrow another native participant's canonical body."));
    }
    TArray<UOGCanonicalCharacterPresentation*> Presenters;
    Actor->GetComponents(Presenters);
    for (const auto* Presenter : Presenters)
        if (Presenter->HasProjection() && Presenter->GetProjection().Context.EntityId != Entity)
            return FailBinding(Error,TEXT("System composition cannot borrow another presented character's canonical body."));
    return true;
}
void DestroyReceiver(UOGDefinitionReceiverComponent* Receiver)
{
    if (!IsValid(Receiver)) return;
    Receiver->ReleaseDefinition();
    Receiver->NativeAssetAuthority=nullptr; Receiver->BoundDefinition=nullptr;
    if (auto* Owner=Receiver->GetOwner()) Owner->RemoveInstanceComponent(Receiver);
    Receiver->DestroyComponent();
}
bool ValidateSelectedBindings(const TArray<FOGSystemBindingEntry>& Bindings,const FOGDefinitionResolver& Resolve,FString& Error)
{
    TSet<FName> ReplacedParts;
    for (const auto& Binding:Bindings)
    {
        auto* Asset=Resolve(Binding.Definition.System,Binding.Definition.Id);
        if (!Asset || !Binding.ReceiverClass)
            return FailBinding(Error,TEXT("Selected native component is unavailable."));
        if (Binding.ReceiverClass->IsChildOf(UOGStaticMeshDefinitionReceiver::StaticClass()))
        {
            const auto* Mesh=Cast<UOGStaticMeshSystemDefinition>(Asset);
            if (!Mesh) return FailBinding(Error,TEXT("Native mesh receivers require a native mesh definition."));
            for (FName Part:Mesh->ReplaceComponentNames)
            {
                if (ReplacedParts.Contains(Part)) return FailBinding(Error,TEXT("Selected components cannot replace the same actor part."));
                ReplacedParts.Add(Part);
            }
        }
        if (Binding.ReceiverClass->IsChildOf(UOGCharacterConstitutionReceiver::StaticClass()) && !Cast<UOGCharacterConstitutionDefinition>(Asset))
            return FailBinding(Error,TEXT("Native constitution receivers require the shared constitution definition."));
        if (Binding.ReceiverClass->IsChildOf(UOGWorldSimulationReceiver::StaticClass()) && !Cast<UOGWorldSimulationDefinition>(Asset))
            return FailBinding(Error,TEXT("Native World simulation receivers require a shared World simulation definition."));
        if (Binding.ReceiverClass->IsChildOf(UOGScoreDefinitionReceiver::StaticClass()) && !Cast<UOGAdaptiveScoreDefinition>(Asset))
            return FailBinding(Error,TEXT("Native score receivers require an adaptive score definition."));
    }
    return true;
}
FString SelectionKey(const TArray<FOGSystemBindingEntry>& Bindings)
{
    FString Key;
    for (const auto& Binding:Bindings)
        Key+=Binding.Slot.ToString()+TEXT(":")+Binding.Definition.System.ToString()+TEXT(":")+Binding.Definition.Id.ToString()+
            TEXT(":")+LexToString(Binding.Definition.MinimumVersion)+TEXT(";");
    return Key;
}
}
UOGDefinitionReceiverComponent::UOGDefinitionReceiverComponent()
{ PrimaryComponentTick.bCanEverTick=false; bAutoActivate=false; }
bool UOGDefinitionReceiverComponent::PrepareDefinition_Implementation(
    UDataAsset*,const FOGDefinitionBindingContext&,FString& Error)
{ return FailBinding(Error,TEXT("A subsystem receiver must implement its preparation contract.")); }
UOGSystemBindingDefinition::UOGSystemBindingDefinition() { System=TEXT("binding"); }
bool UOGSystemBindingDefinition::ValidateDefinition_Implementation(FString& Error) const
{
    if (!Super::ValidateDefinition_Implementation(Error)) return false;
    if (System!=TEXT("binding") || Bindings.IsEmpty())
        return FailBinding(Error,TEXT("A binding profile requires real subsystem bindings."));
    TSet<FName> Slots,Channels;
    for (const auto& B:Bindings)
    {
        if (B.Slot.IsNone() || Slots.Contains(B.Slot) || B.Definition.System.IsNone() ||
            !B.Definition.Id.IsValid() || B.Definition.MinimumVersion<1 || !B.ReceiverClass ||
            B.ReceiverClass->HasAnyClassFlags(CLASS_Abstract|CLASS_Deprecated|CLASS_NewerVersionExists) ||
            B.ReceiverClass->GetDefaultObject<UOGDefinitionReceiverComponent>()->AcceptedSystem!=B.Definition.System)
            return FailBinding(Error,TEXT("Binding slots require distinct names, valid definitions and a compatible concrete receiver."));
        Slots.Add(B.Slot);
        for (FName Channel:B.ReceiverClass->GetDefaultObject<UOGDefinitionReceiverComponent>()->ExclusiveChannels)
        {
            if (Channel.IsNone() || Channels.Contains(Channel))
                return FailBinding(Error,TEXT("Binding receivers cannot claim the same exclusive subsystem channel."));
            Channels.Add(Channel);
        }
    }
    TSet<FName> VariantSlots;
    for (const auto& Variant:Variants)
    {
        const auto* Binding=Bindings.FindByPredicate([&](const auto& Entry){return Entry.Slot==Variant.Slot;});
        if (!Binding || VariantSlots.Contains(Variant.Slot) || Variant.Alternatives.IsEmpty())
            return FailBinding(Error,TEXT("Binding alternatives require a distinct existing receiver slot."));
        VariantSlots.Add(Variant.Slot); TSet<FOGContentId> Choices;
        for (const auto& Alternative:Variant.Alternatives)
        {
            if (Alternative.System!=Binding->Definition.System || !Alternative.Id.IsValid() || Alternative.MinimumVersion<1 || Choices.Contains(Alternative.Id))
                return FailBinding(Error,TEXT("Binding alternatives must remain compatible with their installed native receiver."));
            Choices.Add(Alternative.Id);
        }
    }
    return true;
}
bool UOGSystemBindingDefinition::ValidateResolvedReferences(const FOGDefinitionResolver& Resolve,FString& Error) const
{
    if (!ValidateSelectedBindings(Bindings,Resolve,Error)) return false;
    for (const auto& Variant:Variants)
    {
        const auto* Original=Bindings.FindByPredicate([&](const auto& Entry){return Entry.Slot==Variant.Slot;});
        if (!Original) return false;
        for (const auto& Alternative:Variant.Alternatives)
        {
            auto Selected=*Original; Selected.Definition=Alternative;
            if (!ValidateSelectedBindings({Selected},Resolve,Error)) return false;
        }
    }
    return true;
}
void UOGSystemBindingDefinition::CollectRequiredDefinitions(TArray<FOGDefinitionReference>& Out) const
{
    Super::CollectRequiredDefinitions(Out); for (const auto& B:Bindings) Out.Add(B.Definition);
    for (const auto& Variant:Variants) Out.Append(Variant.Alternatives);
}
UOGSystemBindingComponent::UOGSystemBindingComponent()
{
    PrimaryComponentTick.bCanEverTick=true;
    PrimaryComponentTick.bStartWithTickEnabled=false;
    PrimaryComponentTick.TickInterval=1.f;
}
void UOGSystemBindingComponent::QueueRefresh()
{
    if (!bAutoRefreshEnabled || !CanonicalEntityId.IsValid()) return;
    bRefreshRequested=true; SetComponentTickInterval(0.f); SetComponentTickEnabled(true);
}
void UOGSystemBindingComponent::ObserveCanonicalEntity(UOGGameCoreSubsystem& Core,const FOGEntityId& Entity)
{
    if (BoundCore.Get()==&Core && ObservedEntity==Entity && CanonicalEntityFeed) return;
    StopCanonicalObservation(); BoundCore=&Core; ObservedEntity=Entity;
    CanonicalEntityFeed=Core.GetEntityEventFeed(Entity);
    if (CanonicalEntityFeed)
        EntityFeedHandle=CanonicalEntityFeed->AddUObject(this,&ThisClass::HandleEntityCommitted);
    Core.OnCanonicalRuntimeReleasing.AddUObject(this,&ThisClass::HandleCanonicalRuntimeReleasing);
}
void UOGSystemBindingComponent::StopCanonicalObservation()
{
    if (CanonicalEntityFeed) CanonicalEntityFeed->Remove(EntityFeedHandle);
    CanonicalEntityFeed.Reset(); EntityFeedHandle.Reset(); ObservedEntity=FOGEntityId();
    if (BoundCore.IsValid()) BoundCore->OnCanonicalRuntimeReleasing.RemoveAll(this);
    BoundCore.Reset();
}
void UOGSystemBindingComponent::HandleEntityCommitted(const TArray<FOGWorldEvent>& Events)
{
    if (Events.IsEmpty()) return;
    // Do not replace components during commit/delegate dispatch. Coalesce and re-read next frame.
    if (bBinding) ++BindingGeneration;
    QueueRefresh();
}
bool UOGSystemBindingComponent::OwnsDevelopmentReceiver(const UOGDefinitionReceiverComponent& Receiver,
    IOGWorldStore& Store,const FString& State,FString& Error) const
{
    const auto* Runtime=BoundCore.Get();
    const auto& Context=Receiver.BoundContext;
    if (!IsInGameThread() || !IsRegistered() || !Receiver.IsRegistered() || !Runtime ||
        !Runtime->IsCoreReady() || Runtime->GetWorldStore()!=&Store || !Store.IsWriteTransactionActive() ||
        !bAutoRefreshEnabled || bBinding || bAwaitingCanonicalRuntime || bHoldingWorldBody ||
        CanonicalEntityId!=Context.EntityId || ObservedEntity!=CanonicalEntityId ||
        BoundProfile!=Context.ProfileId || BoundEntityKind!=Context.EntityKind ||
        BoundLibraryRevision!=Context.DefinitionLibraryRevision ||
        !ActiveDefinitionLease || ActiveDefinitionLease.Get()!=Receiver.NativeAssetAuthority ||
        Receiver.GetOwner()!=GetOwner() || !ActiveReceivers.ContainsByPredicate([&](const auto& Active)
            {return Active.Get()==&Receiver;}) || (ActiveHull && !ActiveHull->MatchesActive())) return false;
    TArray<FOGSystemBindingEntry> Bindings;
    return ResolveCanonicalBindings(Store,CanonicalEntityId,State,Bindings,Error) &&
        SelectionKey(Bindings).Equals(BoundSelectionKey,ESearchCase::CaseSensitive);
}
void UOGSystemBindingComponent::ReleaseActiveReceivers()
{
    auto Released=MoveTemp(ActiveReceivers); ActiveReceivers.Reset();
    auto ReleasedLease=MoveTemp(ActiveDefinitionLease);
    BoundProfile=FOGContentId(); BoundLibraryRevision=-1; BoundEntityKind=NAME_None; BoundSelectionKey.Reset();
    for (int32 I=Released.Num()-1;I>=0;--I) DestroyReceiver(Released[I]);
    ReleasedLease.Reset();
}
bool UOGSystemBindingComponent::SuspendForOwnedAppearance(const FOGEntityId& Entity,FString& Error)
{
    if (!IsInGameThread() || !Entity.IsValid() || Entity!=CanonicalEntityId || !bAutoRefreshEnabled)
        return FailBinding(Error,TEXT("Only the same bound canonical entity can suspend its obsolete body composition."));
    ++BindingGeneration;
    if (bBinding)
    {
        QueueRefresh();
        return FailBinding(Error,TEXT("A composition in progress must finish withdrawal before body replacement."));
    }
    TGuardValue<bool> Guard(bBinding,true);
    RetainWorldBodyFlags();
    ReleaseActiveReceivers();
    // Keep ownership, observation and pre-projection flags. Do not prepare a
    // new profile against the previous mesh while its replacement is loading.
    if (bHoldingWorldBody && IsValid(GetOwner()))
    {
        GetOwner()->SetActorHiddenInGame(true);
        GetOwner()->SetActorEnableCollision(false);
    }
    return bAutoRefreshEnabled && CanonicalEntityId==Entity;
}
void UOGSystemBindingComponent::RetainWorldBodyFlags()
{
    for (const auto& Receiver:ActiveReceivers)
        if (auto* Body=Cast<UOGWorldSimulationReceiver>(Receiver))
        {
            if (Body->GetOriginalBodyFlags(bWorldBodyHidden,bWorldBodyCollision)) bHoldingWorldBody=true;
            Body->HoldSuppressedOnRelease();
        }
}
void UOGSystemBindingComponent::TickComponent(float Delta,ELevelTick Type,FActorComponentTickFunction* Function)
{
    Super::TickComponent(Delta,Type,Function);
    if (!bAutoRefreshEnabled || !CanonicalEntityId.IsValid() || (!bAwaitingCanonicalRuntime && !bRefreshRequested))
    { SetComponentTickEnabled(false); return; }
    auto* Game=GetWorld()?GetWorld()->GetGameInstance():nullptr;
    auto* Core=Game?Game->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
    auto* Store=Core?Core->GetWorldStore():nullptr;
    if (!Core || !Core->IsCoreReady() || Core->GetCanonicalWorldTick()<0 || !Store || !Store->IsOpen())
    { bAwaitingCanonicalRuntime=true; SetComponentTickInterval(1.f); return; }
    if (Store->IsWriteTransactionActive()) return;
    bRefreshRequested=false; bAwaitingCanonicalRuntime=false;
    FString Error; if (!RefreshBinding(Error)) Status=Error;
    SetComponentTickInterval(bRefreshRequested?0.f:1.f);
    SetComponentTickEnabled(bAwaitingCanonicalRuntime || bRefreshRequested);
}
void UOGSystemBindingComponent::RestoreWorldBodyFlags()
{
    if (!bHoldingWorldBody || !GetOwner()) return;
    GetOwner()->SetActorHiddenInGame(bWorldBodyHidden);
    GetOwner()->SetActorEnableCollision(bWorldBodyCollision);
    bHoldingWorldBody=false;
}
void UOGSystemBindingComponent::HandleCanonicalRuntimeReleasing()
{
    if (!bAutoRefreshEnabled) return;
    ++BindingGeneration; RetainWorldBodyFlags(); ReleaseActiveReceivers(); StopCanonicalObservation();
    ReleaseMovementHull();
    if (bHoldingWorldBody && GetOwner())
    { GetOwner()->SetActorHiddenInGame(true); GetOwner()->SetActorEnableCollision(false); }
    bAwaitingCanonicalRuntime=CanonicalEntityId.IsValid(); bRefreshRequested=false;
    SetComponentTickInterval(1.f); SetComponentTickEnabled(bAwaitingCanonicalRuntime);
}
void UOGSystemBindingComponent::BeginPlay()
{
    Super::BeginPlay();
    if (auto* Library=UOGDefinitionLibrary::Get())
        LibraryHandle=Library->OnDefinitionsChanged.AddUObject(this,&ThisClass::HandleLibraryChanged);
    if (CanonicalEntityId.IsValid())
    {
        bAutoRefreshEnabled=true;
        FString Error;
        if (!RefreshBinding(Error))
        { Status=Error; bAwaitingCanonicalRuntime=bAwaitingCanonicalRuntime || !BoundCore.IsValid(); SetComponentTickEnabled(bAwaitingCanonicalRuntime || bRefreshRequested); }
    }
}
void UOGSystemBindingComponent::HandleLibraryChanged(int64)
{ if (bBinding) ++BindingGeneration; QueueRefresh(); }
bool UOGSystemBindingComponent::RefreshBinding(FString& Error)
{ return BindCanonicalEntity(CanonicalEntityId,Error); }
bool UOGSystemBindingComponent::ResolveCanonicalProfile(IOGWorldStore& Store,const FOGEntityId& Entity,
    const FString& State,FOGContentId& Out,FString& Error,bool* bOutSourceAvailable)
{
    Out=FOGContentId(); Error.Reset();
    if (bOutSourceAvailable) *bOutSourceAvailable=false;
    bool Found = false;
    FName EntityKind;
    FString CurrentState;
    int64 Revision = 0;
    if (!Store.TryReadEntity(Entity, Found, EntityKind, CurrentState, Revision, Error)) return false;
    if (!Found || !CurrentState.Equals(State, ESearchCase::CaseSensitive))
        return FailBinding(Error, TEXT("Composition requires the exact current canonical entity state."));
    FOGCharacterManifestationRecord M;
    if (!Store.TryReadCharacterManifestation(Entity, Found, M, Error)) return false;
    if ((EntityKind == TEXT("character_manifestation")) != Found ||
        (Found && (M.ManifestationId != Entity || !M.IsLiveLifecycle())))
        return FailBinding(Error, TEXT("Only a live typed Manifestation can supply active body composition."));

    TSharedPtr<FJsonObject> Json;
    if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(State),Json) || !Json ||
        Json->HasField(TEXT("diagnosticFixture")))
        return FailBinding(Error,TEXT("Composition requires an actual canonical entity."));
    FString ProfileText;
    if (Json->HasField(TEXT("system_binding_id")) && !Json->TryGetStringField(TEXT("system_binding_id"),ProfileText))
        return FailBinding(Error,TEXT("Canonical system_binding_id must be an exact content ID string."));
    if (!ProfileText.IsEmpty())
    {
        Out=FOGContentId(ProfileText);
        if (!Out.IsValid()) return FailBinding(Error,TEXT("Canonical system binding identity is invalid."));
        if (bOutSourceAvailable) *bOutSourceAvailable=true;
        return true;
    }
    if (!Found)
    { if (bOutSourceAvailable) *bOutSourceAvailable=true; return true; }
    auto* Library=UOGDefinitionLibrary::Get();
    auto* Asset=Library?Library->Resolve(TEXT("character"),M.ActiveVersionId):nullptr;
    if (!Asset) return true; // Existing compiled/legacy content may have no registry kit.
    const auto* Kit=Cast<UOGCharacterGameplayDefinition>(Asset);
    if (!Kit || Kit->IdentityId!=M.IdentityId || Kit->DefinitionId!=M.ActiveVersionId || !Kit->ValidateDefinition(Error))
        return FailBinding(Error,TEXT("Canonical Version composition does not match the published character kit."));
    if (Kit->SystemBinding.Id.IsValid()) Out=Kit->SystemBinding.Id;
    if (bOutSourceAvailable) *bOutSourceAvailable=true;
    return true;
}
bool UOGSystemBindingComponent::ResolveCanonicalBindings(IOGWorldStore& Store,const FOGEntityId& Entity,
    const FString& State,TArray<FOGSystemBindingEntry>& Out,FString& Error)
{
    Out.Reset(); FOGContentId ProfileId; bool Available=false;
    if (!ResolveCanonicalProfile(Store,Entity,State,ProfileId,Error,&Available)) return false;
    if (!Available) return FailBinding(Error,TEXT("Canonical component source is unavailable."));
    return ResolveProfileBindings(ProfileId,State,Out,Error);
}
bool UOGSystemBindingComponent::ResolveProfileBindings(const FOGContentId& ProfileId,const FString& State,
    TArray<FOGSystemBindingEntry>& Out,FString& Error)
{
    Out.Reset();
    if (!ProfileId.IsValid()) return true;
    auto* Library=UOGDefinitionLibrary::Get(); const auto* Profile=Library?Cast<UOGSystemBindingDefinition>(Library->Resolve(TEXT("binding"),ProfileId)):nullptr;
    if (!Profile || !Profile->ValidateDefinition(Error)) return false;
    Out=Profile->Bindings; TSharedPtr<FJsonObject> Json;
    if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(State),Json) || !Json) return false;
    const TSharedPtr<FJsonObject>* Overrides=nullptr;
    if (Json->HasField(TEXT("system_binding_overrides")) && !Json->TryGetObjectField(TEXT("system_binding_overrides"),Overrides))
        return FailBinding(Error,TEXT("Canonical modular component selections require explicit binding slots."));
    if (Overrides) for (const auto& Pair:(*Overrides)->Values)
    {
        const auto Choice=Pair.Value->AsObject(); FString System,Id; double Version=0;
        if (!Choice || !Choice->TryGetStringField(TEXT("system"),System) || !Choice->TryGetStringField(TEXT("id"),Id) ||
            !Choice->TryGetNumberField(TEXT("minimum_version"),Version) || Version<1 || Version>MAX_int32 || FMath::FloorToDouble(Version)!=Version)
            return FailBinding(Error,TEXT("Canonical modular selection has invalid definition evidence."));
        const FName Slot(*Pair.Key); auto* Binding=Out.FindByPredicate([&](const auto& Entry){return Entry.Slot==Slot;});
        const auto* Variant=Profile->Variants.FindByPredicate([&](const auto& Entry){return Entry.Slot==Slot;});
        if (!Binding || Binding->Definition.System!=FName(*System))
            return FailBinding(Error,TEXT("Canonical modular selection cannot change a native slot's subsystem."));
        FOGDefinitionReference Selected; Selected.System=FName(*System); Selected.Id=FOGContentId(Id); Selected.MinimumVersion=static_cast<int32>(Version);
        const auto Matches=[&](const FOGDefinitionReference& Ref){return Ref.System==Selected.System && Ref.Id==Selected.Id && Ref.MinimumVersion==Selected.MinimumVersion;};
        if (!Matches(Binding->Definition) && (!Variant || !Variant->Alternatives.ContainsByPredicate(Matches)))
            return FailBinding(Error,TEXT("Canonical modular selection is not an authored alternative of its installed profile."));
        Binding->Definition=Selected;
    }
    return ValidateSelectedBindings(Out,[&](FName System,const FOGContentId& Id){return Library->Resolve(System,Id);},Error);
}
bool UOGSystemBindingComponent::BindCanonicalEntity(const FOGEntityId& Entity,FString& Error)
{
    Error.Reset();
    if (!IsInGameThread() || bBinding || !GetOwner() || !GetOwner()->GetRootComponent() || !Entity.IsValid())
        return FailBinding(Error,TEXT("Bind an existing canonical entity on a rooted actor without reentry."));
    if (!MatchesRepresentedSubject(GetOwner(), Entity, Error)) return false;
    TGuardValue<bool> Binding(bBinding,true);
    bAutoRefreshEnabled=true; const uint64 Attempt=++BindingGeneration;
    auto* Game=GetWorld()?GetWorld()->GetGameInstance():nullptr;
    auto* Core=Game?Game->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
    auto* Store=Core?Core->GetWorldStore():nullptr;
    if (!Core || !Core->IsCoreReady() || !Store || !Store->IsOpen())
        return FailBinding(Error,TEXT("Canonical World state is unavailable."));
    if (Store->IsWriteTransactionActive())
        return FailBinding(Error,TEXT("Bind only committed canonical state, outside a write transaction."));
    TArray<UOGCharacterAppearanceComponent*> Appearances;
    GetOwner()->GetComponents(Appearances);
    for (auto* Appearance:Appearances)
        if (IsValid(Appearance) && Appearance->IsOwnedManifestationBound() &&
            !Appearance->CanComposeAppearance(Entity,Error))
        {
            // Appearance refresh owns the ordering: committed Manifestation,
            // actual body and rig, then the matching reusable receivers.
            if (CanonicalEntityId==Entity)
            {
                bAwaitingCanonicalRuntime=true;
                SetComponentTickEnabled(true);
            }
            return false;
        }
    if (CanonicalEntityId==Entity) ObserveCanonicalEntity(*Core,Entity);
    bool Found=false; FString State; FOGDefinitionBindingContext Context; Context.EntityId=Entity;
    if (!Store->TryReadEntity(Entity,Found,Context.EntityKind,State,Context.EntityRevision,Error)) return false;
    TSharedPtr<FJsonObject> Json;
    if (!Found || !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(State),Json) ||
        !Json || Json->HasField(TEXT("diagnosticFixture")))
    {
        if (CanonicalEntityId==Entity) { RetainWorldBodyFlags(); ReleaseActiveReceivers(); }
        if (bHoldingWorldBody) { GetOwner()->SetActorHiddenInGame(true); GetOwner()->SetActorEnableCollision(false); }
        return FailBinding(Error,TEXT("Definition bindings require an actual non-diagnostic canonical entity."));
    }
    if (!CanonicalEntityId.IsValid() || CanonicalEntityId==Entity)
    { CanonicalEntityId=Entity; ObserveCanonicalEntity(*Core,Entity); }
    FOGContentId ProfileId; bool bSourceAvailable=false;
    if (!ResolveCanonicalProfile(*Store,Entity,State,ProfileId,Error,&bSourceAvailable))
    {
        if (CanonicalEntityId==Entity) { RetainWorldBodyFlags(); ReleaseActiveReceivers(); }
        return false;
    }
    auto* Traversal=GetOwner()->FindComponentByClass<UOGTraversalCapabilityComponent>();
    TSharedPtr<FOGNativeMovementHullChange> PendingHull;
    bool bKeepHull=false;
    ON_SCOPE_EXIT { if (!bKeepHull && PendingHull) PendingHull->Rollback(); };
    const auto StageHull=[&](const FOGCharacterMovementHull& Wanted)
    {
        if (ReviewedHull)
        {
            if (ReviewedHull->Actor.Get()!=GetOwner() || !ReviewedHull->Requested.Matches(Wanted) ||
                !ReviewedHull->ValidateBefore(Error))
                return FailBinding(Error,TEXT("The committed body no longer matches the reviewed native movement hull."));
            PendingHull=ReviewedHull;
            return true;
        }
        return FOGNativeMovementHullChange::Stage(GetOwner(),Wanted,ActiveHull,PendingHull,Error);
    };
    // An existing entity may legitimately have no optional subsystem composition.
    // Missing previously required content must not restore its legacy defaults.
    if (ProfileId.IsEmpty())
    {
        if (ActiveHull && !bSourceAvailable)
            return FailBinding(Error,TEXT("The prior body plan is unavailable; cannot infer a replacement movement hull."));
        if (!StageHull(FOGCharacterMovementHull()) || (PendingHull && !PendingHull->Apply(Error)) ||
            Attempt!=BindingGeneration || !bAutoRefreshEnabled) return false;
        ReleaseActiveReceivers(); RestoreWorldBodyFlags(); CanonicalEntityId=Entity;
        if (Traversal && bSourceAvailable) Traversal->UseLegacyCapabilitySource();
        if (Traversal && Traversal->RequiresCanonicalConstitution())
            return FailBinding(Error,TEXT("Previously required canonical body composition is unavailable."));
        if (Attempt!=BindingGeneration || !bAutoRefreshEnabled) return false;
        ActiveHull.Reset(); bKeepHull=true;
        ObserveCanonicalEntity(*Core,Entity); bAwaitingCanonicalRuntime=false; Status.Reset(); return true;
    }
    Context.ProfileId=ProfileId;
    auto* Library=UOGDefinitionLibrary::Get();
    TStrongObjectPtr<UOGSystemBindingDefinition> Profile(Library?Cast<UOGSystemBindingDefinition>(Library->Resolve(TEXT("binding"),ProfileId)):nullptr);
    if (!ProfileId.IsValid() || !Profile.IsValid() || !Profile->ValidateDefinition(Error))
    {
        if (Traversal) Traversal->RequireCanonicalConstitution();
        if (CanonicalEntityId==Entity && (BoundProfile!=ProfileId || BoundEntityKind!=Context.EntityKind))
        { RetainWorldBodyFlags(); ReleaseActiveReceivers(); }
        if (Error.IsEmpty()) Error=TEXT("Canonical binding profile is not installed."); return false;
    }
    TArray<FOGSystemBindingEntry> Bindings;
    if (!ResolveCanonicalBindings(*Store,Entity,State,Bindings,Error)) return false;
    const FString Selected=SelectionKey(Bindings);
    const bool bConstitution=Bindings.ContainsByPredicate([](const auto& Entry){
        return Entry.ReceiverClass && Entry.ReceiverClass->IsChildOf(UOGCharacterConstitutionReceiver::StaticClass()); });
    if (bConstitution && Traversal) Traversal->RequireCanonicalConstitution();
    Context.DefinitionLibraryRevision=Library->GetRevision();
    if (CanonicalEntityId==Entity && BoundCore.Get()==Core && BoundEntityKind==Context.EntityKind &&
        BoundProfile==ProfileId && BoundSelectionKey==Selected && BoundLibraryRevision==Context.DefinitionLibraryRevision)
    {
        if (ActiveHull && !ActiveHull->MatchesActive())
            return FailBinding(Error,TEXT("The active physical movement root no longer matches the body plan."));
        // Consume same-body transitions after the outer commit even on a
        // non-modular body whose traversal capabilities alone changed.
        for (const auto& Receiver:ActiveReceivers)
            if (auto* Body=Cast<UOGCharacterConstitutionReceiver>(Receiver.Get()))
            {
                FOGCharacterConstitutionProjection Current;
                if (!Body->ReadProjection(Current,Error)) return false;
            }
        return true;
    }
    auto CandidateLease=Library->AcquireConsumer(TEXT("binding"),ProfileId,Profile.Get(),Core->GetOptionalPackageHost(),Error);
    if (!CandidateLease) return false;
    FOGCharacterMovementHull Wanted;
    if (bConstitution)
    {
        const auto* Binding=Bindings.FindByPredicate([](const auto& Entry){return Entry.Definition.System==TEXT("constitution");});
        auto* Model=Binding?Cast<UOGCharacterConstitutionDefinition>(Library->Resolve(TEXT("constitution"),Binding->Definition.Id)):nullptr;
        if (!Model || !Model->ValidateDefinition(Error))
            return FailBinding(Error,TEXT("Movement requires an exact current constitution."));
        Wanted=Model->MovementHull;
    }
    if (!StageHull(Wanted))
    {
        bAwaitingCanonicalRuntime=true; SetComponentTickInterval(1.f); SetComponentTickEnabled(true);
        return false;
    }
    TArray<TStrongObjectPtr<UOGDefinitionReceiverComponent>> Staged;
    for (const auto& B:Bindings)
    {
        auto* Definition=Library->Resolve(B.Definition.System,B.Definition.Id);
        const bool bAuthorized=Definition && B.ReceiverClass &&
            CandidateLease->ValidateAsset(FSoftObjectPath(Definition),Error) &&
            CandidateLease->ValidateAsset(FSoftObjectPath(B.ReceiverClass.Get()),Error);
        TStrongObjectPtr<UOGDefinitionReceiverComponent> Receiver(bAuthorized?NewObject<UOGDefinitionReceiverComponent>(GetOwner(),B.ReceiverClass):nullptr);
        if (Receiver.IsValid()) { Receiver->BoundDefinition=Definition; Receiver->BoundContext=Context; Receiver->NativeAssetAuthority=CandidateLease.Get(); }
        if (!Receiver.IsValid() || !Definition || !Receiver->PrepareDefinition(Definition,Context,Error))
        {
            const bool WaitNative=Receiver.IsValid() && Receiver->IsWaitingForNativePrerequisites();
            if (Receiver.IsValid()) { Receiver->ReleaseDefinition(); Receiver->NativeAssetAuthority=nullptr; Receiver->BoundDefinition=nullptr; }
            for (auto& Pending:Staged) { Pending->ReleaseDefinition(); Pending->NativeAssetAuthority=nullptr; Pending->BoundDefinition=nullptr; }
            if (CanonicalEntityId==Entity && (BoundProfile!=ProfileId || BoundEntityKind!=Context.EntityKind))
            { RetainWorldBodyFlags(); ReleaseActiveReceivers(); }
            if (WaitNative && bAutoRefreshEnabled)
            { bAwaitingCanonicalRuntime=true; SetComponentTickInterval(1.f); SetComponentTickEnabled(true); }
            return false;
        }
        Staged.Add(MoveTemp(Receiver));
    }
    // Committed changes or explicit release during preparation invalidate this whole staged attempt.
    if (Attempt!=BindingGeneration || !bAutoRefreshEnabled || Core->GetWorldStore()!=Store || !Core->IsCoreReady())
    {
        for (auto& Pending:Staged) { Pending->ReleaseDefinition(); Pending->NativeAssetAuthority=nullptr; Pending->BoundDefinition=nullptr; }
        return FailBinding(Error,TEXT("Canonical binding changed during preparation; staged receivers were released."));
    }
    bool CurrentFound=false; FName CurrentKind; FString CurrentState; int64 CurrentRevision=0;
    FOGContentId CurrentProfile;
    if (!Store->TryReadEntity(Entity,CurrentFound,CurrentKind,CurrentState,CurrentRevision,Error) ||
        !CurrentFound || CurrentKind!=Context.EntityKind || CurrentState!=State || CurrentRevision!=Context.EntityRevision ||
        !ResolveCanonicalProfile(*Store,Entity,CurrentState,CurrentProfile,Error) || CurrentProfile!=ProfileId ||
        Library->GetRevision()!=Context.DefinitionLibraryRevision ||
        !MatchesRepresentedSubject(GetOwner(), Entity, Error))
    {
        for (auto& Pending:Staged) { Pending->ReleaseDefinition(); Pending->NativeAssetAuthority=nullptr; Pending->BoundDefinition=nullptr; } QueueRefresh();
        if (Error.IsEmpty()) Error=TEXT("Canonical entity changed during preparation; review the current profile.");
        return false;
    }
    // No active receiver is touched until every replacement can be installed.
    if (PendingHull && (!PendingHull->Apply(Error) || Attempt!=BindingGeneration || !bAutoRefreshEnabled ||
        Core->GetWorldStore()!=Store || !Core->IsCoreReady()))
    {
        for (auto& Pending:Staged) { Pending->ReleaseDefinition(); Pending->NativeAssetAuthority=nullptr; Pending->BoundDefinition=nullptr; }
        if (bAutoRefreshEnabled) QueueRefresh();
        return false;
    }
    RetainWorldBodyFlags(); ReleaseActiveReceivers();
    if (Attempt!=BindingGeneration || !bAutoRefreshEnabled || Core->GetWorldStore()!=Store || !Core->IsCoreReady())
    {
        for (auto& Pending:Staged) { Pending->ReleaseDefinition(); Pending->NativeAssetAuthority=nullptr; Pending->BoundDefinition=nullptr; }
        return FailBinding(Error,TEXT("Canonical binding changed during release; installation was deferred."));
    }
    UOGWorldSimulationReceiver* NextBody=nullptr;
    UOGCharacterConstitutionReceiver* NextConstitution=nullptr;
    for (const auto& Receiver:Staged)
    {
        if (auto* Body=Cast<UOGWorldSimulationReceiver>(Receiver.Get())) NextBody=Body;
        if (auto* Constitution=Cast<UOGCharacterConstitutionReceiver>(Receiver.Get())) NextConstitution=Constitution;
    }
    if (bHoldingWorldBody && NextBody)
        NextBody->AdoptOriginalBodyFlags(bWorldBodyHidden,bWorldBodyCollision);
    else RestoreWorldBodyFlags();
    CanonicalEntityId=Entity; BoundProfile=ProfileId; BoundSelectionKey=Selected; BoundEntityKind=Context.EntityKind; BoundLibraryRevision=Library->GetRevision();
    for (int32 I=0;I<Staged.Num();++I)
    {
        auto* Component=Staged[I].Get(); ActiveReceivers.Add(Component);
        GetOwner()->AddInstanceComponent(Component); Component->RegisterComponent(); Component->ActivateDefinition();
        if (Attempt!=BindingGeneration || !bAutoRefreshEnabled || Core->GetWorldStore()!=Store || !Core->IsCoreReady() ||
            !MatchesRepresentedSubject(GetOwner(), Entity, Error))
        {
            RetainWorldBodyFlags(); ReleaseActiveReceivers();
            for (int32 Pending=I+1;Pending<Staged.Num();++Pending)
            { Staged[Pending]->ReleaseDefinition(); Staged[Pending]->NativeAssetAuthority=nullptr; Staged[Pending]->BoundDefinition=nullptr; }
            return FailBinding(Error,TEXT("Canonical binding changed during activation; no obsolete receiver remains active."));
        }
    }
    if (NextBody && !NextBody->IsBodyActive())
    {
        RetainWorldBodyFlags(); ReleaseActiveReceivers(); ObserveCanonicalEntity(*Core,Entity);
        bAwaitingCanonicalRuntime=true; SetComponentTickEnabled(true);
        return FailBinding(Error,TEXT("Canonical World body activation did not acquire its physical claim."));
    }
    if ((NextConstitution && !NextConstitution->IsConstitutionActive()) || (PendingHull && !PendingHull->MatchesActive()))
    {
        RetainWorldBodyFlags(); ReleaseActiveReceivers(); ObserveCanonicalEntity(*Core,Entity);
        return FailBinding(Error,TEXT("Canonical constitution did not acquire its native capability receiver."));
    }
    if (!bConstitution && Traversal) Traversal->UseLegacyCapabilitySource();
    if (Wanted.Shape==EOGCharacterMovementShape::Inherit) ActiveHull.Reset();
    else ActiveHull=PendingHull;
    bKeepHull=true;
    ActiveDefinitionLease=MoveTemp(CandidateLease);
    if (NextBody) bHoldingWorldBody=false; // The receiver retains flags until canonical rehydration succeeds.
    ObserveCanonicalEntity(*Core,Entity); bAwaitingCanonicalRuntime=false;
    SetComponentTickEnabled(bRefreshRequested); Status.Reset(); return true;
}
void UOGSystemBindingComponent::ReleaseMovementHull()
{
    ReviewedHull.Reset();
    if (!ActiveHull) return;
    if (!IsValid(GetOwner()) || GetOwner()->IsActorBeingDestroyed() || !ActiveHull->Root.IsValid())
    { ActiveHull.Reset(); return; }
    TSharedPtr<FOGNativeMovementHullChange> Restore;
    FString Error;
    // Restore the original geometry at the current location, not the location
    // at which this actor was first bound. Never overwrite another authority.
    if (FOGNativeMovementHullChange::Stage(GetOwner(),FOGCharacterMovementHull(),ActiveHull,Restore,Error) &&
        Restore && Restore->Apply(Error))
        ActiveHull.Reset();
    else Status=MoveTemp(Error);
}
void UOGSystemBindingComponent::ReleaseBinding()
{
    ++BindingGeneration; bAutoRefreshEnabled=false; bRefreshRequested=false;
    bAwaitingCanonicalRuntime=false; SetComponentTickEnabled(false);
    StopCanonicalObservation(); ReleaseActiveReceivers(); ReleaseMovementHull();
}
void UOGSystemBindingComponent::EndPlay(const EEndPlayReason::Type Reason)
{
    if (auto* Library=UOGDefinitionLibrary::Get()) Library->OnDefinitionsChanged.Remove(LibraryHandle);
    ReleaseBinding(); RestoreWorldBodyFlags(); Super::EndPlay(Reason);
}
void UOGSystemBindingComponent::OnComponentDestroyed(bool bDestroyingHierarchy)
{
    if (auto* Library=UOGDefinitionLibrary::Get()) Library->OnDefinitionsChanged.Remove(LibraryHandle);
    ReleaseBinding(); RestoreWorldBodyFlags(); Super::OnComponentDestroyed(bDestroyingHierarchy);
}
UOGStaticMeshSystemDefinition::UOGStaticMeshSystemDefinition() { System=TEXT("mesh"); }
bool UOGStaticMeshSystemDefinition::ValidateDefinition_Implementation(FString& Error) const
{
    if (!Super::ValidateDefinition_Implementation(Error)) return false;
    if (System!=TEXT("mesh") || Mesh.IsNull() || !Mesh.ToSoftObjectPath().GetAssetPathString().StartsWith(TEXT("/Game/")) ||
        !RelativeTransform.IsValid() || (CollisionEnabled!=ECollisionEnabled::NoCollision && CollisionProfile.IsNone()))
        return FailBinding(Error,TEXT("Mesh definition requires an installed mesh, valid transform and explicit enabled collision profile."));
    TSet<FName> Names;
    for (FName Name:ReplaceComponentNames)
    { if (Name.IsNone() || Names.Contains(Name)) return FailBinding(Error,TEXT("Invalid or repeated replacement component.")); Names.Add(Name); }
    for (const auto& Material:Materials)
        if (Material.IsNull() || !Material.ToSoftObjectPath().GetAssetPathString().StartsWith(TEXT("/Game/")))
            return FailBinding(Error,TEXT("Material overrides must reference actual installed game assets."));
    return true;
}
UOGStaticMeshDefinitionReceiver::UOGStaticMeshDefinitionReceiver() { AcceptedSystem=TEXT("mesh"); }
bool UOGStaticMeshDefinitionReceiver::PrepareDefinition_Implementation(
    UDataAsset* Asset,const FOGDefinitionBindingContext&,FString& Error)
{
    if (InstalledMesh || Prepared) return FailBinding(Error,TEXT("Mesh receiver already prepared."));
    auto* Definition=Cast<UOGStaticMeshSystemDefinition>(Asset);
    if (!Definition || !Definition->ValidateDefinition(Error) || !GetOwner() || !GetOwner()->GetRootComponent()) return false;
    if (!NativeAssetAuthority || !NativeAssetAuthority->ValidateAsset(Definition->Mesh.ToSoftObjectPath(),Error))
        return FailBinding(Error,TEXT("Mesh receiver requires verified native asset authority."));
    auto* Mesh=Definition->Mesh.LoadSynchronous();
    if (!Mesh || Mesh->GetPathName()!=Definition->Mesh.ToSoftObjectPath().ToString())
        return FailBinding(Error,TEXT("Installed mesh is missing or redirected."));
    TArray<UMaterialInterface*> Materials;
    for (const auto& Ref:Definition->Materials)
    {
        if (!NativeAssetAuthority->ValidateAsset(Ref.ToSoftObjectPath(),Error)) return false;
        auto* Material=Ref.LoadSynchronous();
        if (!Material || Material->GetPathName()!=Ref.ToSoftObjectPath().ToString())
            return FailBinding(Error,TEXT("Installed mesh material is missing or redirected."));
        Materials.Add(Material);
    }
    for (FName Name:Definition->ReplaceComponentNames)
    {
        TArray<UPrimitiveComponent*> Parts; GetOwner()->GetComponents(Parts);
        if (Parts.FilterByPredicate([Name](const auto* P){return P->GetFName()==Name;}).Num()!=1)
            return FailBinding(Error,TEXT("A declared mesh replacement part does not resolve uniquely."));
    }
    Prepared=Definition;
    InstalledMesh=NewObject<UStaticMeshComponent>(GetOwner());
    InstalledMesh->SetupAttachment(GetOwner()->GetRootComponent());
    InstalledMesh->SetStaticMesh(Mesh); InstalledMesh->SetRelativeTransform(Definition->RelativeTransform);
    for (int32 I=0;I<Materials.Num();++I) InstalledMesh->SetMaterial(I,Materials[I]);
    InstalledMesh->SetVisibility(false,false); InstalledMesh->SetHiddenInGame(true,false);
    InstalledMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    // Component remains unregistered and invisible until the complete profile commits.
    return true;
}
void UOGStaticMeshDefinitionReceiver::ActivateDefinition_Implementation()
{
    if (!InstalledMesh || !Prepared || bActive) return;
    TArray<UPrimitiveComponent*> Parts; GetOwner()->GetComponents(Parts);
    for (auto* Part:Parts)
        if (Prepared->ReplaceComponentNames.Contains(Part->GetFName()))
        {
            FSavedPart Saved; Saved.Part=Part; Saved.Visible=Part->IsVisible(); Saved.Hidden=Part->bHiddenInGame;
            Saved.Collision=Part->GetCollisionEnabled(); Previous.Add(Saved);
            Part->SetVisibility(false,false); Part->SetHiddenInGame(true,false); Part->SetCollisionEnabled(ECollisionEnabled::NoCollision);
        }
    GetOwner()->AddInstanceComponent(InstalledMesh); InstalledMesh->RegisterComponent();
    if (!Prepared->CollisionProfile.IsNone()) InstalledMesh->SetCollisionProfileName(Prepared->CollisionProfile);
    InstalledMesh->SetCollisionEnabled(Prepared->CollisionEnabled);
    InstalledMesh->SetVisibility(true,false); InstalledMesh->SetHiddenInGame(false,false); bActive=true;
}
void UOGStaticMeshDefinitionReceiver::ReleaseDefinition_Implementation()
{
    for (const auto& Saved:Previous) if (auto* Part=Saved.Part.Get())
    { Part->SetVisibility(Saved.Visible,false); Part->SetHiddenInGame(Saved.Hidden,false); Part->SetCollisionEnabled(Saved.Collision); }
    Previous.Reset();
    if (InstalledMesh)
    { if (auto* Owner=InstalledMesh->GetOwner()) Owner->RemoveInstanceComponent(InstalledMesh); InstalledMesh->DestroyComponent(); }
    InstalledMesh=nullptr; Prepared=nullptr; bActive=false;
}

UOGScoreDefinitionReceiver::UOGScoreDefinitionReceiver() { AcceptedSystem=TEXT("score"); ExclusiveChannels.Add(TEXT("audio.score")); }
bool UOGScoreDefinitionReceiver::PrepareDefinition_Implementation(
    UDataAsset* Asset,const FOGDefinitionBindingContext&,FString& Error)
{
    auto* Definition=Cast<UOGAdaptiveScoreDefinition>(Asset);
    if (InstalledScore || !Definition || !Definition->Validate(Error) || !GetOwner()) return false;
    if (!GetOwner()->FindComponentByClass<UOGSemanticAudioRuntime>())
        return FailBinding(Error,TEXT("A shared score needs the actor's actual semantic audio runtime."));
    TArray<UOGAdaptiveScoreComponent*> Existing; GetOwner()->GetComponents(Existing);
    for (auto* Component:Existing)
        if (!Component->ComponentTags.Contains(TEXT("OG.Definition.Score")))
            return FailBinding(Error,TEXT("An existing independent score director already owns this actor's music."));
    InstalledScore=NewObject<UOGAdaptiveScoreComponent>(GetOwner());
    InstalledScore->Score=Definition; InstalledScore->ComponentTags.Add(TEXT("OG.Definition.Score"));
    return true;
}
void UOGScoreDefinitionReceiver::ActivateDefinition_Implementation()
{
    if (!InstalledScore || InstalledScore->IsRegistered()) return;
    GetOwner()->AddInstanceComponent(InstalledScore); InstalledScore->RegisterComponent();
}
void UOGScoreDefinitionReceiver::ReleaseDefinition_Implementation()
{
    if (!InstalledScore) return;
    if (auto* Owner=InstalledScore->GetOwner()) Owner->RemoveInstanceComponent(InstalledScore);
    InstalledScore->DestroyComponent(); InstalledScore=nullptr;
}
