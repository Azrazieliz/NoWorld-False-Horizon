#include "Characters/OGCharacterAppearanceComponent.h"

#include "Characters/OGCharacterConstitution.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/AssetManager.h"
#include "Engine/StaticMesh.h"
#include "Engine/StreamableManager.h"
#include "GameFramework/Actor.h"
#include "Misc/ScopeExit.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "World/OGEquipmentGameplayService.h"
#include "World/OGOwnedEquipmentService.h"
#include "World/OGPhysicalItemStack.h"

namespace
{
void RemoveAccessory(UStaticMeshComponent* Component)
{
    if (!IsValid(Component)) return;
    if (auto* Owner=Component->GetOwner()) Owner->RemoveInstanceComponent(Component);
    Component->DestroyComponent();
}
}

// A projection of real retained slot claims, never another inventory. No
// component, package pointer or socket pose belongs in a save or game receipt.
struct UOGCharacterAppearanceComponent::FNativeEquipment
{
    struct FSelection
    {
        int32 Index=INDEX_NONE;
        FOGEntityId Item;
        bool operator==(const FSelection& Other) const
        { return Index==Other.Index && Item==Other.Item; }
    };
    struct FVisible
    {
        FSelection Selection;
        TWeakObjectPtr<UStaticMeshComponent> Component;
    };
    TArray<FVisible> Visible;
    TArray<FSelection> Loading;
    TSharedPtr<FStreamableHandle> Handle;
    // Keep only rules that could affect this exact published wardrobe.
    FOGEquipmentCatalog Catalog;
    TWeakObjectPtr<UOGDefinitionLibrary> CatalogLibrary;
    int64 CatalogRevision=-1;
    void Cancel()
    {
        auto Request=MoveTemp(Handle);
        Loading.Reset();
        if (Request) Request->CancelHandle();
    }
};

bool UOGCharacterAppearanceComponent::OwnsNativeAccessory(const USceneComponent* Component) const
{
    return NativeEquipment && Component && NativeEquipment->Visible.ContainsByPredicate(
        [Component](const auto& Row){return Row.Component.Get()==Component;});
}

void UOGCharacterAppearanceComponent::ClearNativeEquipment()
{
    auto Previous=MoveTemp(NativeEquipment);
    NativeEquipmentStatus.Reset();
    if (!Previous) return;
    Previous->Cancel();
    auto Visible=MoveTemp(Previous->Visible);
    for (const auto& Row:Visible) RemoveAccessory(Row.Component.Get());
}

void UOGCharacterAppearanceComponent::RefreshNativeEquipment()
{
    if (!IsInGameThread() || bUpdatingEquipment || bReleasing) return;
    if (!bOwnedBound || bCanonicalWithheld || bPrivacyWithheld || ActiveWardrobeContract.Equipment.IsEmpty())
    { ClearNativeEquipment(); return; }
    TGuardValue<bool> Update(bUpdatingEquipment,true);
    auto* Core=BoundCore.Get();
    auto* Store=Core?Core->GetWorldStore():nullptr;
    if (Store && Store->IsWriteTransactionActive()) return; // do not observe a provisional unequip
    const uint64 Body=PublicationSerial;
    auto* Owner=GetOwner();
    FString Error;
    FName Saved;
    UOGGameCoreSubsystem* CurrentCore=nullptr;
    auto* Registry=UOGDefinitionLibrary::Get();
    FOGCanonicalReadStamp Stamp;
    if (!IsValid(Owner) || Owner->IsActorBeingDestroyed() || !Core || !Core->IsCoreReady() ||
        !Store || !Store->IsOpen() || !Store->TryGetCanonicalReadStamp(Stamp) || !Registry ||
        !ReadCanonicalWardrobe(OwnedBinding,ActiveDefinition.Get(),Saved,CurrentCore,Error) ||
        CurrentCore!=Core || Saved!=RequestedWardrobe || !ActiveDefinitionLease ||
        !ActiveDefinitionLease->ValidateResidency(Error) || Body!=PublicationSerial)
    {
        if (Body==PublicationSerial) { ClearNativeEquipment(); NativeEquipmentStatus=MoveTemp(Error); }
        return;
    }
    const int64 Revision=Registry->GetRevision(), Tick=Core->GetCanonicalWorldTick();
    if (!NativeEquipment) NativeEquipment=MakeShared<FNativeEquipment>();
    const auto State=NativeEquipment;
    const auto Current=[&]()
    {
        FOGCanonicalReadStamp End;
        return IsValid(this) && Body==PublicationSerial && NativeEquipment==State && !bReleasing &&
            bOwnedBound && !bPrivacyWithheld && !bCanonicalWithheld && IsValid(Owner) && !Owner->IsActorBeingDestroyed() &&
            BoundCore.Get()==Core && Core->IsCoreReady() && Core->GetWorldStore()==Store && Core->GetCanonicalWorldTick()==Tick &&
            Store->IsOpen() && !Store->IsWriteTransactionActive() && Store->TryGetCanonicalReadStamp(End) && End==Stamp &&
            UOGDefinitionLibrary::Get()==Registry && Registry->GetRevision()==Revision;
    };
    // A changed claim withdraws its old visual even if the successor asset
    // fails to stream. A callback that revoked the body owns its own cleanup.
    bool Trusted=false;
    ON_SCOPE_EXIT
    {
        if (NativeEquipment==State && (!Trusted || !Current()))
        {
            ClearNativeEquipment();
            if (Body==PublicationSerial) NativeEquipmentStatus=Error.IsEmpty()?
                TEXT("Worn accessories await a stable committed body and item source."):Error;
        }
    };
    const auto& Rules=ActiveWardrobeContract.Equipment;
    FOGCharacterManifestationRecord Copy; bool Found=false;
    if (!Store->TryReadCharacterManifestation(OwnedBinding.Manifestation,Found,Copy,Error) || !Found ||
        Copy.ManifestationId!=OwnedBinding.Manifestation || Copy.OwningRulerId!=OwnedBinding.ContractOwner ||
        Copy.IdentityId!=OwnedBinding.Identity || Copy.ActiveVersionId!=OwnedBinding.Version) return;
    TArray<FOGEquipmentBindingRecord> Worn;
    if (!Store->ListEquipmentBindings(Copy.ManifestationId,Worn,Error)) return;
    if (Worn.IsEmpty()) { ClearNativeEquipment(); return; }
    if (State->CatalogLibrary.Get()!=Registry || State->CatalogRevision!=Revision)
    {
        FOGEquipmentCatalog Installed;
        if (!FOGEquipmentCatalog::LoadInstalled(Installed,Error,false) || !Current()) return;
        State->Catalog.Rules.Reset();
        for (auto& Rule:Installed.Rules)
            if (Rule.IdentityId==Copy.IdentityId && Rule.VersionId==Copy.ActiveVersionId &&
                Rules.ContainsByPredicate([&](const auto& R){return R.SlotId==Rule.SlotId && R.ItemDefinitionId==Rule.DefinitionId &&
                    R.RankId==Rule.RankId && R.QualityId==Rule.QualityId;}))
                State->Catalog.Rules.Add(MoveTemp(Rule));
        State->CatalogLibrary=Registry; State->CatalogRevision=Revision;
    }

    // Consume the same part presence as traversal; never choose a nearby
    // visible limb if the exact supporting part or physical slot is absent.
    TArray<UOGCharacterConstitutionReceiver*> Receivers;
    Owner->GetComponents(Receivers);
    bool HasBody=false; FOGCharacterConstitutionProjection BodyView;
    for (auto* Receiver:Receivers) if (IsValid(Receiver) && Receiver->IsConstitutionActive())
    {
        if (HasBody || Receiver->BoundContext.EntityId!=Copy.ManifestationId ||
            !Receiver->ReadProjection(BodyView,Error) || !Current()) return;
        HasBody=true;
    }
    const auto Target=[&](const FOGCharacterEquipmentAppearance& Rule) -> USkeletalMeshComponent*
    {
        const int32 Index=ActiveWardrobeContract.Parts.IndexOfByPredicate(
            [&](const auto& Part){return Part.PartId==Rule.PartId;});
        auto* Part=ActiveParts.IsValidIndex(Index)?ActiveParts[Index].Get():nullptr;
        if (!IsValid(Part) || Part->GetOwner()!=Owner || !Part->IsRegistered() || !Part->GetVisibleFlag() ||
            Part->bHiddenInGame || !Part->DoesSocketExist(Rule.Socket)) return nullptr;
        for (auto* Parent=Part->GetAttachParent();Parent && Parent!=ActiveAttachmentParent.Get();Parent=Parent->GetAttachParent())
            if (!IsValid(Parent) || !Parent->GetVisibleFlag() || Parent->bHiddenInGame) return nullptr;
        return Part;
    };
    TSet<FOGContentId> Slots;
    TSet<FOGEntityId> Items;
    TArray<FNativeEquipment::FSelection> Selected;
    FOGEquipmentGameplayService Authority(*Store,Core->GetOptionalPackageHost());
    FString Unavailable;
    for (const auto& W:Worn)
    {
        if (W.WearerEntityId!=Copy.ManifestationId || !W.SlotId.IsValid() || !W.ItemId.IsValid() ||
            Slots.Contains(W.SlotId) || Items.Contains(W.ItemId)) return;
        Slots.Add(W.SlotId); Items.Add(W.ItemId);
        if (!Rules.ContainsByPredicate([&](const auto& Rule){return W.SlotId==Rule.SlotId;})) continue;
        FOGItemInstanceRecord Item;
        bool Available=false,CanAttach=false;
        if (!Store->TryReadItemInstance(W.ItemId,Found,Item,Error) || !Found || Item.ItemId!=W.ItemId ||
            (Item.OwnerEntityId!=Copy.ManifestationId && Item.OwnerEntityId!=Copy.OwningRulerId) ||
            !FOGPhysicalItemStack::RequireExclusiveEquipmentClaim(*Store,W,Error) ||
            !FOGPhysicalItemStack::ReadAvailableAt(Item,Tick,Available,Error)) return;
        if (!Available || !State->Catalog.FindRule(Copy,W.SlotId,Item) ||
            BodyView.UnavailableEquipmentSlots.Contains(W.SlotId)) continue;
        if (!Authority.CanAttach(Copy.ManifestationId,Item,W.SlotId,Tick,CanAttach,Error) || !Current()) return;
        if (!CanAttach) continue;
        for (int32 I=0;I<Rules.Num();++I)
        {
            const auto& Rule=Rules[I];
            if (Rule.SlotId!=W.SlotId || Rule.ItemDefinitionId!=Item.DefinitionId ||
                Rule.RankId!=Item.CurrentRankId || Rule.QualityId!=Item.QualityId) continue;
            if (!Target(Rule)) { Unavailable=TEXT("A worn accessory has no present native support."); continue; }
            if (!ActiveDefinitionLease->ValidateAsset(Rule.Mesh.ToSoftObjectPath(),Error)) return;
            Selected.Add({I,Item.ItemId});
        }
    }
    if (!Current()) return;
    const auto Exact=[&](const FNativeEquipment::FVisible& Row)
    {
        const auto* Component=Row.Component.Get();
        if (!Component || !Component->IsRegistered() || Component->GetOwner()!=Owner ||
            !Rules.IsValidIndex(Row.Selection.Index) || !Component->GetStaticMesh() ||
            Component->GetCollisionEnabled()!=ECollisionEnabled::NoCollision || Component->GetGenerateOverlapEvents() ||
            Component->IsSimulatingPhysics()) return false;
        const auto& Rule=Rules[Row.Selection.Index];
        const auto* Parent=Target(Rule);
        return Parent && Component->GetAttachParent()==Parent && Component->GetAttachSocketName()==Rule.Socket &&
            Component->GetRelativeTransform().Equals(Rule.SocketTransform) &&
            Component->GetStaticMesh()->GetPathName()==Rule.Mesh.ToSoftObjectPath().ToString();
    };
    Selected.Sort([](const auto& A,const auto& B){return A.Index<B.Index;});
    for (int32 I=State->Visible.Num()-1;I>=0;--I)
    {
        auto& Row=State->Visible[I];
        if (Selected.Contains(Row.Selection) && Exact(Row))
        { Selected.RemoveSingle(Row.Selection); continue; }
        auto Old=Row.Component;
        State->Visible.RemoveAt(I);
        RemoveAccessory(Old.Get());
        if (!Current()) return;
    }
    Trusted=true;
    NativeEquipmentStatus=MoveTemp(Unavailable);
    if (State->Loading!=Selected || (State->Handle && State->Handle->WasCanceled())) State->Cancel();
    if (Selected.IsEmpty() || !Current()) return;
    if (!State->Handle)
    {
        TArray<FSoftObjectPath> Paths;
        for (const auto& Row:Selected) Paths.AddUnique(Rules[Row.Index].Mesh.ToSoftObjectPath());
        auto Request=UAssetManager::GetStreamableManager().RequestAsyncLoad(Paths);
        if (!Current()) { if (Request) Request->CancelHandle(); return; }
        if (!Request || Request->WasCanceled())
        { NativeEquipmentStatus=TEXT("Could not stream the exact worn accessory source."); return; }
        State->Loading=Selected; State->Handle=MoveTemp(Request);
    }
    if (!State->Handle->HasLoadCompleted()) return;
    auto Loaded=MoveTemp(State->Handle);
    State->Loading.Reset();
    if (Loaded->WasCanceled() || !ActiveDefinitionLease->ValidateResidency(Error)) { Trusted=false; return; }
    TArray<FNativeEquipment::FVisible> Prepared;
    ON_SCOPE_EXIT { for (const auto& Row:Prepared) RemoveAccessory(Row.Component.Get()); };
    for (const auto& Selection:Selected)
    {
        const auto& Rule=Rules[Selection.Index];
        auto* Parent=Target(Rule); auto* Mesh=Rule.Mesh.Get();
        if (!Parent || !IsValid(Mesh) || Mesh->GetPathName()!=Rule.Mesh.ToSoftObjectPath().ToString())
        { NativeEquipmentStatus=TEXT("A worn accessory source or its exact socket is unavailable."); return; }
        auto* Component=NewObject<UStaticMeshComponent>(Owner,NAME_None,RF_Transient);
        if (!Component) { NativeEquipmentStatus=TEXT("Could not allocate the native accessory."); return; }
        Prepared.Add({Selection,Component});
        Component->SetVisibility(false); Component->SetHiddenInGame(true);
        Component->SetMobility(EComponentMobility::Movable);
        Component->SetupAttachment(Parent,Rule.Socket);
        Component->SetRelativeTransform(Rule.SocketTransform);
        Component->SetStaticMesh(Mesh);
        Component->SetCanEverAffectNavigation(false); Component->SetGenerateOverlapEvents(false);
        Component->SetCollisionEnabled(ECollisionEnabled::NoCollision);
        Owner->AddInstanceComponent(Component);
        Component->RegisterComponent();
        if (!Current()) return;
    }
    for (const auto& Row:Prepared) if (!Exact(Row))
    { NativeEquipmentStatus=TEXT("The registered accessory no longer matches its authored physical socket."); return; }
    if (!Current() || !ActiveDefinitionLease->ValidateResidency(Error)) { Trusted=false; return; }
    for (const auto& Row:Prepared)
    {
        auto* Component=Row.Component.Get();
        Component->SetHiddenInGame(false); Component->SetVisibility(true);
    }
    State->Visible.Append(MoveTemp(Prepared));
    Prepared.Reset();
}
