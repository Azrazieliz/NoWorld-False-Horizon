#include "Characters/OGCharacterAppearanceComponent.h"
#include "Characters/OGNativeAttachment.h"
#include "OGNativeAccessoryDynamics.h"
#include "PhysicalMaterials/PhysicalMaterial.h"
#include "OGCharacterVersionCandidate.h"
#include "Progression/OGCharacterVersionMechanics.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"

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

UStaticMeshComponent* PrepareAccessory(AActor* Owner,USkeletalMeshComponent* Parent,
    const FOGCharacterEquipmentAppearance& Rule,UStaticMesh* Mesh)
{
    if (!IsValid(Owner) || Owner->IsActorBeingDestroyed() || !IsValid(Parent) ||
        !Parent->IsRegistered() || Parent->GetOwner()!=Owner || !OGNativeAttachment::Live(Parent,Rule.Socket) ||
        !IsValid(Mesh) || Mesh->GetPathName()!=Rule.Mesh.ToSoftObjectPath().ToString()) return nullptr;
    auto* Component=NewObject<UStaticMeshComponent>(Owner,NAME_None,RF_Transient);
    if (!Component) return nullptr;
    Component->SetVisibility(false); Component->SetHiddenInGame(true);
    Component->SetMobility(EComponentMobility::Movable);
    Component->SetupAttachment(Parent,Rule.Socket);
    Component->SetRelativeTransform(Rule.SocketTransform);
    Component->SetStaticMesh(Mesh);
    Component->SetCanEverAffectNavigation(false); Component->SetGenerateOverlapEvents(false);
    Component->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    Owner->AddInstanceComponent(Component);
    Component->RegisterComponent();
    if (!IsValid(Component) || !Component->IsRegistered())
    { RemoveAccessory(Component); return nullptr; }
    return Component;
}

bool EquipmentAppearanceMatches(const FOGCharacterEquipmentAppearance& Rule,const FOGContentId& Slot,
    const FOGItemInstanceRecord& Item)
{
    return Rule.SlotId==Slot && Rule.ItemDefinitionId==Item.DefinitionId &&
        Rule.RankId==Item.CurrentRankId && Rule.QualityId==Item.QualityId;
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
        TSharedPtr<FOGNativeAccessoryDynamics> Dynamics;

        void Close() const
        {
            if (Dynamics) Dynamics->Release();
            RemoveAccessory(Component.Get());
        }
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

bool UOGCharacterAppearanceComponent::AppendPublishedPreviewEquipment(TArray<TWeakObjectPtr<UPrimitiveComponent>>& Out) const
{
    if (!NativeEquipment) return true;
    if (bUpdatingEquipment || !IsValid(GetOwner()) || GetOwner()->GetActorEnableCollision()) return false;
    for (const auto& Row:NativeEquipment->Visible)
    {
        auto* Component=Row.Component.Get();
        if (!Component || !Component->IsRegistered() || Component->GetOwner()!=GetOwner() ||
            !ActiveWardrobeContract.Equipment.IsValidIndex(Row.Selection.Index)) return false;
        if (!Component->IsVisible() || Component->bHiddenInGame) continue;
        const auto& Rule=ActiveWardrobeContract.Equipment[Row.Selection.Index];
        const int32 Index=ActiveWardrobeContract.Parts.IndexOfByPredicate(
            [&](const auto& Part){return Part.PartId==Rule.PartId;});
        auto* Parent=ActiveParts.IsValidIndex(Index)?ActiveParts[Index].Get():nullptr;
        if (!IsValid(Parent) || !IsValid(Component->GetStaticMesh()) || Component->GetStaticMesh()!=Rule.Mesh.Get() ||
            Component->GetAttachParent()!=Parent || Component->GetAttachSocketName()!=Rule.Socket ||
            !Component->GetRelativeTransform().Equals(Rule.SocketTransform) || !Component->GetComponentTransform().IsValid() ||
            Component->GetCollisionEnabled()!=ECollisionEnabled::NoCollision || Component->IsSimulatingPhysics()) return false;
        if (Parent->IsVisible() && !Parent->bHiddenInGame) Out.Emplace(Component);
    }
    return true;
}

USceneComponent* UOGCharacterAppearanceComponent::FVersionCandidate::TransferAnchor(
    const UOGCharacterAppearanceComponent& Previous,USceneComponent* From,
    const FOGCharacterAppearanceWardrobe& Visual,FName Socket) const
{
    if (!IsValid(From)) return nullptr;
    const int32 P=Previous.ActiveParts.IndexOfByPredicate([&](const auto& Part){return Part.Get()==From;});
    if (Previous.ActiveWardrobeContract.Parts.IsValidIndex(P))
    {
        const auto PartId=Previous.ActiveWardrobeContract.Parts[P].PartId;
        const int32 To=Visual.Parts.IndexOfByPredicate([&](const auto& Part){return Part.PartId==PartId;});
        return Parts.IsValidIndex(To)?Parts[To].Get():nullptr;
    }
    if (Previous.NativeEquipment)
    {
        const auto* Old=Previous.NativeEquipment->Visible.FindByPredicate([&](const auto& R){return R.Component.Get()==From;});
        if (Old)
        {
            // A moving decorative joint is not a transferable contact.
            if (Old->Dynamics) return nullptr;
            USceneComponent* Match=nullptr;
            for (const auto& Row:Accessories) if (Row.Item==Old->Selection.Item && Row.Component.IsValid() &&
                (Socket.IsNone() || OGNativeAttachment::Live(Row.Component.Get(),Socket)))
            {
                if (Row.Dynamics || Match) return nullptr; // never infer a moving or ambiguous support
                Match=Row.Component.Get();
            }
            return Match;
        }
    }
    for (auto* ParentComponent=From->GetAttachParent();ParentComponent;ParentComponent=ParentComponent->GetAttachParent())
        if (Previous.OwnsNativeAccessory(ParentComponent) ||
            Previous.ActiveParts.ContainsByPredicate([&](const auto& Part){return Part.Get()==ParentComponent;}))
            return nullptr;
    return From;
}

bool UOGCharacterAppearanceComponent::FVersionCandidate::PrepareAccessories(
    const UOGCharacterAppearanceComponent& Previous,UOGGameCoreSubsystem& Core,
    const FOGVersionMechanicsReview& Review,FString& Error)
{
    if (!IsIntact(Previous,Error) || !Accessories.IsEmpty()) return false;
    const auto* Render=Target->ResolveRenderedWardrobe(Requested,bSafe,Error);
    if (!Render) return false;
    // Load only the exact prescribed equipment for the *destination* slots.
    // A synchronous mount may pump callbacks: do not borrow its data across it.
    const auto Visual=*Render;
    auto* Owner=Previous.GetOwner();
    auto* Store=Core.GetWorldStore();
    const int64 Tick=Core.GetCanonicalWorldTick();
    FOGCanonicalReadStamp Begin;
    if (!Store || !Store->TryGetCanonicalReadStamp(Begin)) return false;
    const auto Current=[&]()
    {
        FOGCanonicalReadStamp Now;
        if (IsValid(&Previous) && Previous.IsRegistered() && Previous.PublicationSerial==SourceSerial &&
            Previous.BoundCore.Get()==&Core && Previous.bOwnedBound && !Previous.bReleasing &&
            IsValid(Owner) && !Owner->IsActorBeingDestroyed() && Previous.GetOwner()==Owner &&
            IsValid(&Core) && Core.IsCoreReady() && Core.GetWorldStore()==Store && Core.GetCanonicalWorldTick()==Tick &&
            Store->IsOpen() && !Store->IsWriteTransactionActive() && Store->TryGetCanonicalReadStamp(Now) &&
            Begin==Now && Source && Source->ValidateResidency(Error)) return true;
        Error=TEXT("The source body or equipment changed while staging the replacement.");
        return false;
    };
    if (!Current()) return false;
    for (const auto& Transfer:Review.Equipment)
    {
        FOGItemInstanceRecord Item; FOGEquipmentBindingRecord Worn;
        bool Found=false,Available=false;
        if (!Store->TryReadItemInstance(Transfer.Item,Found,Item,Error) || !Found || Item.ItemId!=Transfer.Item ||
            (Item.OwnerEntityId!=Previous.OwnedBinding.ContractOwner && Item.OwnerEntityId!=Previous.OwnedBinding.Manifestation) ||
            !Store->TryReadEquipmentBindingByItem(Item.ItemId,Found,Worn,Error) || !Found ||
            Worn.WearerEntityId!=Previous.OwnedBinding.Manifestation || Worn.ItemId!=Item.ItemId ||
            Worn.SlotId!=Transfer.FromSlot || !FOGPhysicalItemStack::RequireExclusiveEquipmentClaim(*Store,Worn,Error) ||
            !FOGPhysicalItemStack::ReadAvailableAt(Item,Tick,Available,Error) || !Available)
        {
            if (Error.IsEmpty()) Error=TEXT("The exact worn item cannot be retained by this replacement.");
            return false;
        }
        for (int32 I=0;I<Visual.Equipment.Num();++I)
        {
            const auto& Rule=Visual.Equipment[I];
            if (!EquipmentAppearanceMatches(Rule,Transfer.ToSlot,Item)) continue;
            const int32 P=Visual.Parts.IndexOfByPredicate([&](const auto& Part){return Part.PartId==Rule.PartId;});
            if (!Parts.IsValidIndex(P) || !Source->ValidateAsset(Rule.Mesh.ToSoftObjectPath(),Error)) return false;
            TStrongObjectPtr<UStaticMesh> Mesh(Rule.Mesh.LoadSynchronous());
            TStrongObjectPtr<UPhysicalMaterial> Surface;
            if (Rule.Suspension.bEnabled)
            {
                const auto Path=Rule.Suspension.PhysicalMaterial.ToSoftObjectPath();
                if (!Current() || !Source->ValidateAsset(Path,Error)) return false;
                Surface.Reset(Rule.Suspension.PhysicalMaterial.LoadSynchronous());
                if (!Current() || !Surface.IsValid() || !Source->ValidateAsset(Path,Error)) return false;
            }
            if (!Current() || !Source->ValidateAsset(Rule.Mesh.ToSoftObjectPath(),Error)) return false;
            auto* Component=PrepareAccessory(Owner,Parts[P].Get(),Rule,Mesh.Get());
            if (!Component) { Error=TEXT("The replacement has no usable native mount for a worn accessory."); return false; }
            auto& Row=Accessories.AddDefaulted_GetRef();
            Row.Index=I; Row.Item=Item.ItemId; Row.Component.Reset(Component);
            if (!Current() || !FOGNativeAccessoryDynamics::Prepare(Rule,Parts[P].Get(),Component,Row.Dynamics))
            { Error=TEXT("A suspended piece could not establish its native body and joint before transition."); return false; }
            if (!Current()) return false;
        }
    }
    return IsIntact(Previous,Error);
}

bool UOGCharacterAppearanceComponent::FVersionCandidate::CheckAccessories(
    const FOGCharacterAppearanceWardrobe& Visual,FString& Error) const
{
    TSet<int32> Bound;
    for (const auto& Row:Accessories)
    {
        if (!Row.Item.IsValid() || !Visual.Equipment.IsValidIndex(Row.Index) || Bound.Contains(Row.Index))
        { Error=TEXT("The prepared equipment selector is not unique."); return false; }
        Bound.Add(Row.Index);
        const auto& Rule=Visual.Equipment[Row.Index];
        const int32 P=Visual.Parts.IndexOfByPredicate([&](const auto& Part){return Part.PartId==Rule.PartId;});
        auto* Support=Parts.IsValidIndex(P)?Parts[P].Get():nullptr;
        auto* Mesh=Row.Component.Get();
        if (!IsValid(Support) || !Support->IsRegistered() || !OGNativeAttachment::Live(Support,Rule.Socket) ||
            !IsValid(Mesh) || !Mesh->IsRegistered() || Mesh->GetOwner()!=Support->GetOwner() ||
            Mesh->GetAttachParent()!=Support || Mesh->GetAttachSocketName()!=Rule.Socket ||
            !Mesh->GetAttachChildren().IsEmpty() || !Mesh->GetRelativeTransform().Equals(Rule.SocketTransform) ||
            Mesh->GetVisibleFlag() || !Mesh->bHiddenInGame || Mesh->GetGenerateOverlapEvents() ||
            Mesh->GetCollisionEnabled()!=ECollisionEnabled::NoCollision || Mesh->IsSimulatingPhysics() ||
            !IsValid(Mesh->GetStaticMesh()) || Mesh->GetStaticMesh()!=Rule.Mesh.Get() ||
            Mesh->GetStaticMesh()->GetPathName()!=Rule.Mesh.ToSoftObjectPath().ToString() ||
            !Source || !Source->ValidateAsset(Rule.Mesh.ToSoftObjectPath(),Error) ||
            Rule.Suspension.bEnabled!=Row.Dynamics.IsValid() ||
            (Row.Dynamics && (!Source->ValidateAsset(Rule.Suspension.PhysicalMaterial.ToSoftObjectPath(),Error) ||
                !Row.Dynamics->Matches(Rule,Support,Mesh,true))))
        { Error=TEXT("A prepared accessory or its physical mount changed before handoff."); return false; }
    }
    return true;
}

bool UOGCharacterAppearanceComponent::FVersionCandidate::ProveAccessories(
    const TArray<FOGEquipmentBindingRecord>& Worn,const TSet<UPrimitiveComponent*>& Missing,
    FJsonObject& Payload,FString& Error) const
{
    const auto* Visual=IsValid(Target.Get())?Target->ResolveRenderedWardrobe(Requested,bSafe,Error):nullptr;
    if (!Visual || !CheckAccessories(*Visual,Error)) return false;
    for (const auto& Support:Anchors)
        for (auto* C=Support.Target.Get();C;C=C->GetAttachParent())
            if (Missing.Contains(Cast<UPrimitiveComponent>(C)))
            { Error=TEXT("A retained physical anchor would refer to an absent part."); return false; }
    TArray<TSharedPtr<FJsonValue>> Evidence;
    for (const auto& Row:Accessories)
    {
        const auto& Rule=Visual->Equipment[Row.Index];
        if (!Worn.ContainsByPredicate([&](const auto& W){return W.SlotId==Rule.SlotId && W.ItemId==Row.Item;}))
        { Error=TEXT("The final slot claim differs from the prepared accessory."); return false; }
        for (auto* C=Row.Component->GetAttachParent();C;C=C->GetAttachParent())
            if (Missing.Contains(Cast<UPrimitiveComponent>(C)))
            { Error=TEXT("An absent part cannot support the retained accessory."); return false; }
        auto Proof=MakeShared<FJsonObject>();
        Proof->SetStringField(TEXT("item_id"),Row.Item.ToString());
        Proof->SetStringField(TEXT("slot_id"),Rule.SlotId.ToString());
        Proof->SetStringField(TEXT("part_id"),Rule.PartId.ToString());
        Proof->SetStringField(TEXT("socket"),Rule.Socket.ToString());
        Proof->SetStringField(TEXT("mounted_asset"),Rule.Mesh.ToSoftObjectPath().ToString());
        if (Row.Dynamics)
            Proof->SetStringField(TEXT("prepared_joint_material"),Rule.Suspension.PhysicalMaterial.ToSoftObjectPath().ToString());
        Evidence.Add(MakeShared<FJsonValueObject>(Proof));
    }
    Payload.SetArrayField(TEXT("prepared_accessories"),MoveTemp(Evidence));
    return true;
}

void UOGCharacterAppearanceComponent::FVersionCandidate::CaptureAccessoryContinuity(
    const UOGCharacterAppearanceComponent& Previous,const FOGCharacterAppearanceWardrobe& Next)
{
    if (!Previous.NativeEquipment || Previous.bPrivacyWithheld || Previous.bCanonicalWithheld ||
        Previous.bSfwPresentation!=bSafe) return;
    const auto& Prior=Previous.ActiveWardrobeContract.Equipment;
    for (const auto& Row:Accessories)
    {
        if (!Row.Dynamics || !Next.Equipment.IsValidIndex(Row.Index)) continue;
        const auto& TargetPiece=Next.Equipment[Row.Index];
        const FNativeEquipment::FVisible* SourcePiece=nullptr;
        for (const auto& Old:Previous.NativeEquipment->Visible)
        {
            if (!Old.Dynamics || Old.Selection.Item!=Row.Item || !Prior.IsValidIndex(Old.Selection.Index)) continue;
            const auto& Rule=Prior[Old.Selection.Index];
            if (Rule.PartId!=TargetPiece.PartId || Rule.Socket!=TargetPiece.Socket ||
                Rule.Mesh.ToSoftObjectPath()!=TargetPiece.Mesh.ToSoftObjectPath()) continue;
            if (SourcePiece) { SourcePiece=nullptr; break; }
            SourcePiece=&Old;
        }
        if (SourcePiece) Row.Dynamics->CaptureFrom(*SourcePiece->Dynamics);
    }
}

bool UOGCharacterAppearanceComponent::AdoptPreparedAccessories(FVersionCandidate& Stage,FString& Error)
{
    if (!Stage.CheckAccessories(ActiveWardrobeContract,Error)) return false;
    if (Stage.Accessories.IsEmpty()) return true;
    if (NativeEquipment) { Error=TEXT("Another equipment projection acquired the body during handoff."); return false; }
    NativeEquipment=MakeShared<FNativeEquipment>();
    for (const auto& Row:Stage.Accessories)
        NativeEquipment->Visible.Add({{Row.Index,Row.Item},Row.Component.Get(),Row.Dynamics});
    // Actor owns the components now. Keep hidden until RefreshNativeEquipment
    // re-reads the committed claim, exact item rule and actual constitution.
    Stage.Accessories.Reset();
    return true;
}

void UOGCharacterAppearanceComponent::ClearNativeEquipment()
{
    auto Previous=MoveTemp(NativeEquipment);
    NativeEquipmentStatus.Reset();
    if (!Previous) return;
    Previous->Cancel();
    auto Visible=MoveTemp(Previous->Visible);
    for (const auto& Row:Visible) Row.Close();
}

void UOGCharacterAppearanceComponent::UpdateNativeEquipmentDynamics()
{
    if (!IsInGameThread() || bUpdatingEquipment || bReleasing || bInstalling || !NativeEquipment) return;
    TGuardValue<bool> Update(bUpdatingEquipment,true);
    const auto State=NativeEquipment;
    const uint64 Body=PublicationSerial;
    auto* Core=BoundCore.Get();
    const bool bThermal=Core && Core->GetPerformanceTelemetry().Profile==EOGPerformanceProfile::Thermal30;
    for (int32 I=State->Visible.Num()-1;I>=0;--I)
    {
        const auto Current=State->Visible[I];
        if (!Current.Dynamics) continue;
        const bool bGood=Core && Core->IsCoreReady() && ActiveAttachmentParent.IsValid() &&
            Current.Dynamics->Update(bThermal,ActiveAttachmentParent.Get());
        // A physics callback may have released the entire projection.
        if (PublicationSerial!=Body || NativeEquipment!=State) return;
        if (bGood) continue;
        State->Visible.RemoveAt(I);
        Current.Close();
        if (PublicationSerial!=Body || NativeEquipment!=State) return;
        NativeEquipmentStatus=TEXT("A suspended piece awaits a valid native body, support and joint.");
    }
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
            Part->bHiddenInGame || !OGNativeAttachment::Live(Part,Rule.Socket)) return nullptr;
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
            if (!EquipmentAppearanceMatches(Rule,W.SlotId,Item)) continue;
            if (!Target(Rule)) { Unavailable=TEXT("A worn accessory has no present native support."); continue; }
            if (!ActiveDefinitionLease->ValidateAsset(Rule.Mesh.ToSoftObjectPath(),Error) ||
                (Rule.Suspension.bEnabled &&
                    !ActiveDefinitionLease->ValidateAsset(Rule.Suspension.PhysicalMaterial.ToSoftObjectPath(),Error))) return;
            Selected.Add({I,Item.ItemId});
        }
    }
    if (!Current()) return;
    const auto Exact=[&](const FNativeEquipment::FVisible& Row)
    {
        const auto* Component=Row.Component.Get();
        if (!Component || !Component->IsRegistered() || Component->GetOwner()!=Owner ||
            !Rules.IsValidIndex(Row.Selection.Index) || !Component->GetStaticMesh() ||
            !Component->GetAttachChildren().IsEmpty() || Component->GetGenerateOverlapEvents()) return false;
        const auto& Rule=Rules[Row.Selection.Index];
        const auto* Parent=Target(Rule);
        if (!Parent || Rule.Suspension.bEnabled!=Row.Dynamics.IsValid() ||
            Component->GetStaticMesh()!=Rule.Mesh.Get() ||
            Component->GetStaticMesh()->GetPathName()!=Rule.Mesh.ToSoftObjectPath().ToString()) return false;
        if (Row.Dynamics) return Row.Dynamics->Matches(Rule,Parent,Component,false);
        return Component->GetAttachParent()==Parent && Component->GetAttachSocketName()==Rule.Socket &&
            Component->GetRelativeTransform().Equals(Rule.SocketTransform) &&
            Component->GetCollisionEnabled()==ECollisionEnabled::NoCollision && !Component->IsSimulatingPhysics();
    };
    Selected.Sort([](const auto& A,const auto& B){return A.Index<B.Index;});
    for (int32 I=State->Visible.Num()-1;I>=0;--I)
    {
        auto& Row=State->Visible[I];
        if (Selected.Contains(Row.Selection) && Exact(Row))
        {
            Selected.RemoveSingle(Row.Selection);
            const auto Component=Row.Component;
            if (Component->bHiddenInGame) Component->SetHiddenInGame(false);
            if (!Current() || !Component.IsValid()) return;
            if (!Component->GetVisibleFlag()) Component->SetVisibility(true);
            if (!Current()) return;
            continue;
        }
        const auto Old=Row;
        State->Visible.RemoveAt(I);
        Old.Close();
        if (!Current()) return;
    }
    Trusted=true;
    NativeEquipmentStatus=MoveTemp(Unavailable);
    if (State->Loading!=Selected || (State->Handle && State->Handle->WasCanceled())) State->Cancel();
    if (Selected.IsEmpty() || !Current()) return;
    if (!State->Handle)
    {
        TArray<FSoftObjectPath> Paths;
        for (const auto& Row:Selected)
        {
            const auto& Rule=Rules[Row.Index];
            Paths.AddUnique(Rule.Mesh.ToSoftObjectPath());
            if (Rule.Suspension.bEnabled) Paths.AddUnique(Rule.Suspension.PhysicalMaterial.ToSoftObjectPath());
        }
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
    ON_SCOPE_EXIT { for (const auto& Row:Prepared) Row.Close(); };
    for (const auto& Selection:Selected)
    {
        const auto Rule=Rules[Selection.Index]; // registration and Physics callbacks can replace the active body
        auto* Parent=Target(Rule); auto* Mesh=Rule.Mesh.Get();
        if (!Parent || !IsValid(Mesh) || Mesh->GetPathName()!=Rule.Mesh.ToSoftObjectPath().ToString())
        { NativeEquipmentStatus=TEXT("A worn accessory source or its exact socket is unavailable."); return; }
        auto* Component=PrepareAccessory(Owner,Parent,Rule,Mesh);
        if (!Component) { NativeEquipmentStatus=TEXT("Could not allocate the native accessory."); return; }
        auto& Row=Prepared.AddDefaulted_GetRef();
        Row.Selection=Selection; Row.Component=Component;
        if (!Current()) return;
        if (!FOGNativeAccessoryDynamics::Prepare(Rule,Parent,Component,Row.Dynamics))
        {
            if (Current()) NativeEquipmentStatus=TEXT("The wearable requires its actual physical mesh, material and native constraint.");
            return;
        }
        if (!Current()) return;
    }
    for (const auto& Row:Prepared) if (!Exact(Row))
    { NativeEquipmentStatus=TEXT("The registered accessory no longer matches its authored physical socket."); return; }
    if (!Current() || !ActiveDefinitionLease->ValidateResidency(Error)) { Trusted=false; return; }
    for (const auto& Row:Prepared)
    {
        auto* Component=Row.Component.Get();
        if (!IsValid(Component)) return;
        Component->SetHiddenInGame(false);
        if (!Current() || !Row.Component.IsValid()) return;
        Component->SetVisibility(true);
        if (!Current() || !Row.Component.IsValid()) return;
    }
    State->Visible.Append(MoveTemp(Prepared));
    Prepared.Reset();
}
