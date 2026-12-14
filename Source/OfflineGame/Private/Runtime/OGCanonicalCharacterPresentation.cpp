#include "Runtime/OGCanonicalCharacterPresentation.h"
#include "Runtime/OGCharacterVisualResolverProvider.h"
#include "Templates/UnrealTemplate.h"

#include "Animation/AnimInstance.h"
#include "Animation/AnimBlueprintGeneratedClass.h"
#include "Components/MeshComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Dom/JsonObject.h"
#include "Engine/GameInstance.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInstance.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "World/OGEquipmentDevelopmentService.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

namespace
{
TSharedPtr<FJsonObject> ObjectFromJson(const FString& Json)
{
    TSharedPtr<FJsonObject> Result;
    FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json), Result);
    return Result;
}
double BasisPointValuePrecise(const TSharedPtr<FJsonObject>& Object, const TCHAR* Key, double Default)
{
    double Value = Default * 10000.;
    if (Object.IsValid()) Object->TryGetNumberField(Key, Value);
    return FMath::IsFinite(Value) ? FMath::Clamp(Value / 10000., 0., 1.) : Default;
}
float BasisPointValue(const TSharedPtr<FJsonObject>& Object, const TCHAR* Key, float Default)
{
    return static_cast<float>(BasisPointValuePrecise(Object, Key, Default));
}
FString StringValue(const TSharedPtr<FJsonObject>& Object, const TCHAR* Key)
{
    FString Value;
    if (Object.IsValid()) Object->TryGetStringField(Key, Value);
    return Value;
}
}

UOGCanonicalCharacterPresentation::UOGCanonicalCharacterPresentation()
{
    PrimaryComponentTick.bCanEverTick = false;
}

bool UOGCanonicalCharacterPresentation::BindRig(const FOGFoundationCharacterContext& InContext,
    USkeletalMeshComponent* Mesh, FName RigFamily, FString& Error)
{
    if (bRefreshingCanonicalProjection || !IsValid(Mesh) ||
        Mesh->GetOwner() != GetOwner() || !InContext.EntityId.IsValid())
    {
        Error = TEXT("Character presentation requires its owner's actual rig and canonical entity.");
        return false;
    }
    if (BoundMesh != Mesh)
    {
        ClearBinding();
        BoundMesh = Mesh;
        BaselineMesh = Mesh->GetSkeletalMeshAsset();
        BaselineAnimationClass = Mesh->GetAnimClass();
        BaselineMaterials.Reset();
        for (int32 Index = 0; Index < Mesh->GetNumMaterials(); ++Index)
            BaselineMaterials.Add(Mesh->GetMaterial(Index));
        BoundRigFamily = RigFamily;
        CurrentRigFamily = RigFamily;
    }
    else if (!RigFamily.IsNone() && RigFamily != BoundRigFamily)
    {
        Error = TEXT("Rebinding an existing body to another rig family requires ClearBinding first.");
        return false;
    }
    InstallDefaultVisualResolver();
    return true;
}

void UOGCanonicalCharacterPresentation::InstallDefaultVisualResolver()
{
    if (bHasExplicitVisualResolver || VisualResolver) return;
    const TWeakObjectPtr<UOGCanonicalCharacterPresentation> WeakThis(this);
    VisualResolver = [WeakThis](const FOGFoundationCharacterProjection& P, bool Privacy,
        FOGCharacterVisualBinding& Binding, FString& Reason)
    {
        const auto* Presenter = WeakThis.Get();
        if (!Presenter || !Presenter->DefaultResolverStore)
        { Reason = TEXT("Canonical visual metadata store unavailable; current body retained."); return false; }
        return FOGCharacterVisualResolverProvider::Resolve(*Presenter->DefaultResolverStore, P, Privacy, Binding, Reason,
            Presenter->DefaultResolverHost);
    };
}

bool UOGCanonicalCharacterPresentation::Configure(const FOGFoundationCharacterContext& InContext,
    USkeletalMeshComponent* Mesh, FName RigFamily, FString& Error)
{
    if (!BindRig(InContext, Mesh, RigFamily, Error)) return false;
    return Refresh(InContext, Error);
}

bool UOGCanonicalCharacterPresentation::ConfigureFromCanonicalStore(const FOGFoundationCharacterContext& InContext,
    USkeletalMeshComponent* Mesh, FName RigFamily, IOGWorldStore& Store,
    FOGOptionalPackageHost* Host, FString& Error, UOGGameCoreSubsystem* LifecycleCore)
{
    if (!BindRig(InContext, Mesh, RigFamily, Error)) return false;
    if (LifecycleCore && BoundCore.Get() != LifecycleCore)
    {
        if (BoundCore.IsValid())
        {
            BoundCore->OnCanonicalRuntimeReleasing.Remove(ReleaseHandle);
            BoundCore->OnCanonicalWorldEventsCommitted.Remove(EquipmentChangeHandle);
        }
        BoundCore = LifecycleCore;
        ReleaseHandle = LifecycleCore->OnCanonicalRuntimeReleasing.AddUObject(
            this, &UOGCanonicalCharacterPresentation::HandleCanonicalRuntimeReleasing);
        EquipmentChangeHandle = LifecycleCore->OnCanonicalWorldEventsCommitted.AddUObject(
            this, &UOGCanonicalCharacterPresentation::HandleCanonicalEquipmentChanges);
    }
    return RefreshFromCanonicalStore(InContext, Store, Host, Error);
}

bool UOGCanonicalCharacterPresentation::Refresh(const FOGFoundationCharacterContext& InContext, FString& Error)
{
    if (!IsValid(BoundMesh))
    {
        Error = TEXT("Character presentation has no bound rig.");
        return false;
    }
    UWorld* World = GetWorld();
    UGameInstance* Instance = World ? World->GetGameInstance() : nullptr;
    UOGGameCoreSubsystem* Core = Instance ? Instance->GetSubsystem<UOGGameCoreSubsystem>() : nullptr;
    IOGWorldStore* Store = Core && Core->IsCoreReady() ? Core->GetWorldStore() : nullptr;
    if (!Store || !Store->IsOpen())
    {
        Error = TEXT("Canonical character store unavailable; retaining current visuals.");
        return false;
    }
    if (BoundCore.Get() != Core)
    {
        if (BoundCore.IsValid())
        {
            BoundCore->OnCanonicalRuntimeReleasing.Remove(ReleaseHandle);
            BoundCore->OnCanonicalWorldEventsCommitted.Remove(EquipmentChangeHandle);
        }
        BoundCore = Core;
        ReleaseHandle = Core->OnCanonicalRuntimeReleasing.AddUObject(
            this, &UOGCanonicalCharacterPresentation::HandleCanonicalRuntimeReleasing);
        EquipmentChangeHandle = Core->OnCanonicalWorldEventsCommitted.AddUObject(
            this, &UOGCanonicalCharacterPresentation::HandleCanonicalEquipmentChanges);
    }
    return RefreshFromCanonicalStore(InContext, *Store, Core->GetOptionalPackageHost(), Error);
}

bool UOGCanonicalCharacterPresentation::RefreshFromCanonicalStore(const FOGFoundationCharacterContext& InContext,
    IOGWorldStore& Store, FOGOptionalPackageHost* Host, FString& Error)
{
    if (bRefreshingCanonicalProjection || !IsValid(BoundMesh) || !Store.IsOpen() || Store.IsWriteTransactionActive())
    { Error = TEXT("Presentation refresh needs a live rig and non-reentrant committed character state."); return false; }
    TGuardValue<bool> Refreshing(bRefreshingCanonicalProjection, true);
    const TWeakObjectPtr<USkeletalMeshComponent> PreparedMesh = BoundMesh.Get();
    const bool PreparedPrivacy = bPrivacyPresentation;
    FOGCanonicalReadStamp Before, After;
    const bool HasStamp = Store.TryGetCanonicalReadStamp(Before);
    InstallDefaultVisualResolver();
    FOGFoundationCharacterProjection NewProjection;
    if (!FOGFoundationCharacterRuntime(Store).Project(InContext, NewProjection, Error)) return false;
    if (NewProjection.bHasManifestation && !NewProjection.Manifestation.IsLiveLifecycle())
    { Error = TEXT("Retained Manifestation history cannot publish an active World body."); return false; }
    TGuardValue<IOGWorldStore*> ResolverScope(DefaultResolverStore, &Store);
    TGuardValue<FOGOptionalPackageHost*> ResolverHostScope(DefaultResolverHost, Host);
    FOGCharacterVisualBinding Binding;
    FString ResolveError;
    const bool Resolved = VisualResolver && VisualResolver(NewProjection, PreparedPrivacy, Binding, ResolveError);
    if (!PreparedMesh.IsValid() || PreparedMesh.Get() != BoundMesh.Get() ||
        PreparedPrivacy != bPrivacyPresentation || !Store.IsOpen() || Store.IsWriteTransactionActive() ||
        (HasStamp && (!Store.TryGetCanonicalReadStamp(After) || Before != After)))
    { Error = TEXT("The canonical character, native rig or Privacy state changed during preparation."); return false; }

    Context = NewProjection.Context;
    ProjectionStore = &Store;
    Projection = MoveTemp(NewProjection);
    bHasProjection = true;
    DeriveVisualState();
    AssetStatus.Reset();
    if (Resolved) ApplyBinding(Binding, Store, Host);
    else if (VisualResolver)
        AssetStatus = ResolveError.IsEmpty() ? TEXT("No authored visual binding; retaining current rig.") : ResolveError;
    ApplyMaterialState();
    PruneUnusedVisualAssets();
    OnProjectionChanged.Broadcast(Projection, bPrivacyPresentation);
    Error.Reset();
    return true;
}

bool UOGCanonicalCharacterPresentation::Refresh(FString& Error)
{
    return Refresh(Context, Error);
}

void UOGCanonicalCharacterPresentation::HandleCanonicalEquipmentChanges(const TArray<FOGWorldEvent>& Events)
{
    auto* Core=BoundCore.Get(); auto* Store=Core && Core->IsCoreReady()?Core->GetWorldStore():nullptr;
    if (!Store || Store!=ProjectionStore || !Store->IsOpen() || Store->IsWriteTransactionActive() ||
        Core->IsNativeCombatHandoffPending() || !bHasProjection || !IsValid(BoundMesh)) return;
    bool NeedsRefresh=false; FString Error;
    for (const auto& Notice:Events)
    {
        if (Notice.EventType!=TEXT("object_action_applied")) continue;
        // Consume the immutable committed root, never a caller-supplied model
        // or a subreceipt observed before its recipe transaction completed.
        bool Found=false; FOGWorldEvent Event;
        if (!Store->TryReadWorldEvent(Notice.EventId,Found,Event,Error)) break;
        if (!Found || Event.EventType!=TEXT("object_action_applied")) continue;
        const auto Payload=ObjectFromJson(Event.PayloadJson);
        FString From,To,ItemText; FGuid ItemGuid;
        if (!Payload || !Payload->TryGetStringField(TEXT("object_before"),From) ||
            !Payload->TryGetStringField(TEXT("object_after"),To) || From==To ||
            !FOGContentId(From).IsValid() || !FOGContentId(To).IsValid() ||
            !Payload->HasField(TEXT("item_development")) ||
            !Payload->TryGetStringField(TEXT("enhanced_item_id"),ItemText) || !FGuid::Parse(ItemText,ItemGuid) || !ItemGuid.IsValid()) continue;
        const FOGEntityId ItemId(ItemGuid);
        const auto* Previous=Projection.Equipment.FindByPredicate([&](const auto& Value){return Value.Item.ItemId==ItemId;});
        bool Bound=false; FOGEquipmentBindingRecord Binding;
        if (!Store->TryReadEquipmentBindingByItem(ItemId,Bound,Binding,Error)) break;
        if (!Previous && (!Bound || Binding.WearerEntityId!=Context.EntityId)) continue;
        if (!FOGEquipmentDevelopmentService::VerifyActionReceipt(*Store,Event,Error)) break;
        FOGItemInstanceRecord Current;
        if (!Store->TryReadItemInstance(ItemId,Found,Current,Error)) break;
        if (!Found) { Error=TEXT("The equipped transformation lost its retained physical item."); break; }
        if (Previous && Bound && Binding.WearerEntityId==Context.EntityId &&
            Previous->Binding.SlotId==Binding.SlotId && Previous->Item.DefinitionId==Current.DefinitionId &&
            Previous->Item.CurrentRankId==Current.CurrentRankId && Previous->Item.QualityId==Current.QualityId &&
            Previous->Item.EvolutionStateJson==Current.EvolutionStateJson &&
            Previous->Item.DurabilityStateJson==Current.DurabilityStateJson) continue;
        NeedsRefresh=true;
    }
    if (!Error.IsEmpty())
    { AssetStatus=Error; UE_LOG(LogTemp,Warning,TEXT("Equipped model presentation remains pending: %s"),*Error); return; }
    if (!NeedsRefresh) return;
    // The established resolver reads the actual current DefinitionId. Its
    // optional asset runtime owns target source authentication and residency.
    TGuardValue<bool> CompleteAssets(bRequireCompleteEquipmentAssets,true);
    if (!Refresh(Error)) AssetStatus=Error;
    if (!AssetStatus.IsEmpty()) UE_LOG(LogTemp,Warning,TEXT("Equipped model presentation: %s"),*AssetStatus);
}

void UOGCanonicalCharacterPresentation::SetVisualResolver(FOGCharacterVisualResolver Resolver)
{
    bHasExplicitVisualResolver = true;
    VisualResolver = MoveTemp(Resolver);
    if (bHasProjection)
    {
        FString Error;
        Refresh(Error);
    }
}

void UOGCanonicalCharacterPresentation::SetPrivacyPresentation(bool bPrivacy)
{
    if (bPrivacyPresentation == bPrivacy) return;
    bPrivacyPresentation = bPrivacy;
    if (bHasProjection)
    {
        FString Error;
        if (!Refresh(Error))
        {
            // Privacy still projects material masking during a persistence outage.
            // An unsupported exact form must keep its current body/compatible material state.
            ApplyMaterialState();
            OnProjectionChanged.Broadcast(Projection, bPrivacyPresentation);
        }
    }
}

void UOGCanonicalCharacterPresentation::DeriveVisualState()
{
    VisualState=ProjectVisualState(Projection);
}

FOGCharacterVisualState UOGCanonicalCharacterPresentation::ProjectVisualState(
    const FOGFoundationCharacterProjection& Readback)
{
    FOGCharacterVisualState Result;
    const TSharedPtr<FJsonObject> Entity = ObjectFromJson(Readback.EntityStateJson);
    Result.InjuryState = FName(*StringValue(Entity, TEXT("injury_state")));
    Result.InjurySeverity = BasisPointValue(Entity, TEXT("injury_severity_bps"), 0.f);
    Result.RestorationState = FName(*StringValue(Entity, TEXT("restoration_state")));
    Result.Restoration = BasisPointValue(Entity, TEXT("restoration_progress_bps"), 0.f);
    if (Result.InjuryState == FName(TEXT("restored"))) Result.Restoration = 1.f;
    if (Readback.bHasPresentation)
    {
        Result.OutfitStateJson = Readback.Presentation.OutfitStateJson;
        Result.VariantStateJson = Readback.Presentation.PresentationVariantStateJson;
        const auto Outfit = ObjectFromJson(Result.OutfitStateJson);
        const auto Variant = ObjectFromJson(Result.VariantStateJson);
        Result.OutfitDamage = BasisPointValue(Outfit, TEXT("damage_bps"), 0.f);
        Result.HairstyleId = StringValue(Variant, TEXT("hairstyle_id"));
    }
    for (const auto& Equipped : Readback.Equipment)
    {
        const FOGItemInstanceRecord* CurrentItem = &Equipped.Item;
        for (const auto& InventoryItem : Readback.Inventory)
        {
            if (InventoryItem.ItemId == Equipped.Item.ItemId)
            {
                CurrentItem = &InventoryItem;
                break;
            }
        }
        // Derive both projections from persisted basis points before rounding to
        // material floats. Subtracting an already-rounded float condition loses precision.
        const double Condition = Equipped.bBroken ? 0. :
            BasisPointValuePrecise(ObjectFromJson(CurrentItem->DurabilityStateJson), TEXT("condition_bps"), 1.);
        Result.EquippedCondition.Add(Equipped.Binding.SlotId, static_cast<float>(Condition));
        Result.EquipmentDamage = FMath::Max(Result.EquipmentDamage,
            static_cast<float>(1. - Condition));
    }
    return Result;
}

void UOGCanonicalCharacterPresentation::ApplyBinding(const FOGCharacterVisualBinding& Binding, IOGWorldStore& Store,
    FOGOptionalPackageHost* Host)
{
    if (!IsValid(BoundMesh)) return;
    if (OptionalAssetStore != &Store || OptionalAssetHost != Host)
    {
        // Release only after actual components stop referring to the old optional visuals.
        if (OptionalAssets) RestoreBaseline();
        CachedVisualAssets.Reset();
        OptionalAssets.Reset();
        OptionalAssetStore = &Store;
        OptionalAssetHost = Host;
        OptionalAssets = MakeUnique<FOGOptionalAssetRuntime>(Store, Host);
    }
    FOGOptionalAssetRuntime& Assets = *OptionalAssets;
    auto Load = [&](const FOGOptionalAssetReference& Ref, FString& OutKey) -> UObject*
    {
        OutKey.Reset();
        if (!Ref.AssetPath.IsValid()) return nullptr;
        FOGOptionalAssetReference RootedRef = Ref;
        if (Binding.ExternalDeclarationOwner.IsValid()) RootedRef.PackageId = Binding.ExternalDeclarationOwner;
        const FString Key = RootedRef.PackageId.ToString() + TEXT("|") + RootedRef.AssetPath.ToString();
        if (const auto* Existing = CachedVisualAssets.Find(Key); Existing && Existing->Object.IsValid())
        {
            UObject* Cached=Existing->Object.Get();
            FString Reason;
            if (!Assets.ValidateResident(RootedRef,Cached,Reason))
            {
                if (!AssetStatus.IsEmpty()) AssetStatus += TEXT("; ");
                AssetStatus += Reason;
                return nullptr;
            }
            OutKey = Key;
            return Cached;
        }
        if (const auto* Expired = CachedVisualAssets.Find(Key))
        {
            Assets.Release(Expired->Reference);
            CachedVisualAssets.Remove(Key);
        }
        UObject* Object = nullptr;
        FString Reason;
        if (!Assets.IsAvailable(RootedRef.PackageId, Reason) || !Assets.ActivateAndLoad(RootedRef, Object, Reason))
        {
            if (!AssetStatus.IsEmpty()) AssetStatus += TEXT("; ");
            AssetStatus += Reason;
            return nullptr;
        }
        FCachedVisualAsset Entry;
        Entry.Reference = RootedRef;
        Entry.Object = Object;
        CachedVisualAssets.Add(Key, MoveTemp(Entry));
        OutKey = Key;
        return Object;
    };
    FString AnimationKey, BodyKey;
    UClass* AnimationClass = Cast<UClass>(Load(Binding.AnimationClass, AnimationKey));
    if (AnimationClass && !AnimationClass->IsChildOf(UAnimInstance::StaticClass()))
    {
        AnimationClass = nullptr;
        AssetStatus += TEXT(" Invalid animation class.");
    }
    const bool SubstituteBody = bPrivacyPresentation && Binding.bSubstituteBodyForPrivacy;
    const auto& BodyRef = SubstituteBody ? Binding.PrivacyBody : Binding.Body;
    USkeletalMesh* Body = Cast<USkeletalMesh>(Load(BodyRef, BodyKey));
    if (bRequireCompleteEquipmentAssets)
    {
        // A committed model change must not drop the previous actual parts or
        // their source holds while the authored replacement is unavailable.
        bool Complete=(!Binding.AnimationClass.AssetPath.IsValid() || AnimationClass) &&
            (!BodyRef.AssetPath.IsValid() || Body);
        TSet<int32> Slots;
        for (const auto& Entry:Binding.Materials) Slots.Add(Entry.Key);
        for (const auto& Entry:Binding.PrivacyMaterials) Slots.Add(Entry.Key);
        for (const int32 Slot:Slots)
        {
            const auto* Privacy=bPrivacyPresentation?Binding.PrivacyMaterials.Find(Slot):nullptr;
            const auto* Ref=Privacy?Privacy:Binding.Materials.Find(Slot); FString Key;
            if (Ref && Ref->AssetPath.IsValid() && !Cast<UMaterialInterface>(Load(*Ref,Key))) Complete=false;
        }
        TSet<FName> PartIds;
        const auto* TargetBody=Body?Body:BoundMesh->GetSkeletalMeshAsset();
        const FName TargetFamily=Binding.RigFamily.IsNone()?CurrentRigFamily:Binding.RigFamily;
        for (const auto& Part:Binding.Parts)
        {
            const auto& Ref=bPrivacyPresentation && Part.bSubstituteForPrivacy?Part.PrivacyAsset:Part.Asset;
            FString Key; UObject* Asset=Load(Ref,Key);
            if (Part.PartId.IsNone() || PartIds.Contains(Part.PartId) ||
                (!Cast<USkeletalMesh>(Asset) && !Cast<UStaticMesh>(Asset))) Complete=false;
            if (!Part.RigFamily.IsNone() && Part.RigFamily!=TargetFamily) Complete=false;
            if (const auto* Mesh=Cast<USkeletalMesh>(Asset); Mesh && Part.bUseLeaderPose &&
                (!TargetBody || !Mesh->GetSkeleton() || Mesh->GetSkeleton()!=TargetBody->GetSkeleton())) Complete=false;
            PartIds.Add(Part.PartId);
        }
        if (!Complete)
        { AssetStatus+=TEXT(" Authored target equipment assets unavailable or incompatible; previous physical presentation and source holds retained."); return; }
    }
    if (SubstituteBody && !Body)
    {
        AssetStatus += TEXT(" Privacy body unavailable; current exact body retained with material masking.");
    }
    bool bBodyRejected = false;
    if (Body && Body != BoundMesh->GetSkeletalMeshAsset())
    {
        const USkeletalMesh* Current = BoundMesh->GetSkeletalMeshAsset();
        const bool SameSkeleton = Current && Current->GetSkeleton() && Current->GetSkeleton() == Body->GetSkeleton();
        const bool SameFamily = !Current || CurrentRigFamily.IsNone() || CurrentRigFamily == Binding.RigFamily;
        const UAnimBlueprintGeneratedClass* AnimBlueprint = Cast<UAnimBlueprintGeneratedClass>(AnimationClass);
        const bool AnimationCompatible = AnimBlueprint && Body->GetSkeleton() &&
            AnimBlueprint->GetTargetSkeleton() == Body->GetSkeleton();
        // A neutral unmaterialized component may accept its first exact authored
        // rig without manufacturing a preexisting humanoid or animation blueprint.
        // An explicitly authored animation must still match that new skeleton.
        const bool bInitialAuthoredBody=!Current && Body->GetSkeleton() &&
            (!Binding.AnimationClass.AssetPath.IsValid() || AnimationCompatible);
        if (Binding.RigFamily.IsNone() || (!(SameSkeleton && SameFamily) && !AnimationCompatible && !bInitialAuthoredBody))
        {
            AssetStatus += TEXT(" Body rig requires declared family and compatible animation; current body retained.");
            AnimationClass = nullptr;
            bBodyRejected = true;
        }
        else
        {
            // Do not carry override slots from a different authored body.
            // Its default materials and explicitly supplied overrides own the
            // new surface. Clear the component references before their leases.
            BoundMesh->EmptyOverrideMaterials();
            DynamicMaterials.Reset();
            RemoveVisualRoles(TEXT("material|"));
            BoundMesh->SetSkeletalMeshAsset(Body);
            CurrentRigFamily = Binding.RigFamily;
            const auto* PreviousAnimation = Cast<UAnimBlueprintGeneratedClass>(BoundMesh->GetAnimClass());
            if (PreviousAnimation && PreviousAnimation->GetTargetSkeleton() != Body->GetSkeleton())
            {
                BoundMesh->SetAnimInstanceClass(nullptr);
                ActiveVisualRoles.Remove(TEXT("animation"));
            }
        }
    }
    if (Body && !bBodyRejected && Body == BoundMesh->GetSkeletalMeshAsset() &&
        !BodyKey.IsEmpty() && (Binding.RigFamily.IsNone() || Binding.RigFamily == CurrentRigFamily))
        ActiveVisualRoles.Add(TEXT("body"), BodyKey);
    if (bBodyRejected || (!Binding.RigFamily.IsNone() && Binding.RigFamily != CurrentRigFamily)) return;
    if (AnimationClass)
    {
        const auto* AnimBlueprint = Cast<UAnimBlueprintGeneratedClass>(AnimationClass);
        if (!AnimBlueprint || !BoundMesh->GetSkeletalMeshAsset() ||
            AnimBlueprint->GetTargetSkeleton() == BoundMesh->GetSkeletalMeshAsset()->GetSkeleton())
        {
            BoundMesh->SetAnimInstanceClass(AnimationClass);
            if (BoundMesh->GetAnimClass() == AnimationClass && !AnimationKey.IsEmpty())
                ActiveVisualRoles.Add(TEXT("animation"), AnimationKey);
        }
        else AssetStatus += TEXT(" Animation skeleton differs from the retained body.");
    }
    // Material/part overrides now apply only to the compatible retained or replacement rig.
    TSet<int32> MaterialSlots;
    for (const auto& Entry : Binding.Materials) MaterialSlots.Add(Entry.Key);
    for (const auto& Entry : Binding.PrivacyMaterials) MaterialSlots.Add(Entry.Key);
    for (int32 Slot : MaterialSlots)
    {
        const auto* Privacy = bPrivacyPresentation ? Binding.PrivacyMaterials.Find(Slot) : nullptr;
        const auto* Normal = Binding.Materials.Find(Slot);
        const auto* Reference = Privacy ? Privacy : Normal;
        FString MaterialKey;
        UMaterialInterface* Material = Reference ? Cast<UMaterialInterface>(Load(*Reference, MaterialKey)) : nullptr;
        if (Material && Slot >= 0 && Slot < BoundMesh->GetNumMaterials())
        {
            BoundMesh->SetMaterial(Slot, Material);
            if (BoundMesh->GetMaterial(Slot) == Material && !MaterialKey.IsEmpty())
                ActiveVisualRoles.Add(FString::Printf(TEXT("material|%d"), Slot), MaterialKey);
        }
        // Missing optional references preserve the valid current material rather than
        // applying a baseline slot authored for a different body/form.
    }
    DynamicMaterials.Reset();
    RemoveParts();
    TSet<FName> Seen;
    for (const auto& Part : Binding.Parts)
    {
        if (Part.PartId.IsNone() || Seen.Contains(Part.PartId))
        {
            AssetStatus += TEXT(" Duplicate or unnamed modular visual part ignored.");
            continue;
        }
        Seen.Add(Part.PartId);
        if (!Part.RigFamily.IsNone() && Part.RigFamily != CurrentRigFamily)
        { AssetStatus += TEXT(" Modular rig incompatible; part omitted."); continue; }
        FString PartKey;
        UObject* Asset = Load(bPrivacyPresentation && Part.bSubstituteForPrivacy ? Part.PrivacyAsset : Part.Asset, PartKey);
        UMeshComponent* Component = nullptr;
        if (USkeletalMesh* PartMesh = Cast<USkeletalMesh>(Asset))
        {
            const bool SkeletonCompatible = BoundMesh->GetSkeletalMeshAsset() && PartMesh->GetSkeleton() &&
                PartMesh->GetSkeleton() == BoundMesh->GetSkeletalMeshAsset()->GetSkeleton();
            if (Part.bUseLeaderPose && !SkeletonCompatible)
            {
                AssetStatus += TEXT(" Modular rig incompatible; part omitted.");
                continue;
            }
            auto* SkeletalPart = NewObject<USkeletalMeshComponent>(GetOwner());
            SkeletalPart->SetSkeletalMeshAsset(PartMesh);
            if (Part.bUseLeaderPose) SkeletalPart->SetLeaderPoseComponent(BoundMesh);
            Component = SkeletalPart;
        }
        else if (UStaticMesh* StaticMesh = Cast<UStaticMesh>(Asset))
        {
            auto* StaticPart = NewObject<UStaticMeshComponent>(GetOwner());
            StaticPart->SetStaticMesh(StaticMesh);
            Component = StaticPart;
        }
        if (!Component) continue;
        Component->SetCollisionEnabled(ECollisionEnabled::NoCollision);
        Component->SetGenerateOverlapEvents(false);
        Component->SetCanEverAffectNavigation(false);
        Component->SetupAttachment(BoundMesh, Part.SocketName);
        Component->SetRelativeTransform(Part.RelativeTransform);
        GetOwner()->AddInstanceComponent(Component);
        Component->RegisterComponent();
        if (!Component->IsRegistered())
        {
            GetOwner()->RemoveInstanceComponent(Component);
            Component->DestroyComponent();
            AssetStatus += TEXT(" Modular native component registration failed.");
            continue;
        }
        VisualParts.Add(Component);
        if (!PartKey.IsEmpty()) ActiveVisualRoles.Add(TEXT("part|") + Part.PartId.ToString(), PartKey);
    }
}

void UOGCanonicalCharacterPresentation::ApplyMaterialState()
{
    if (!IsValid(BoundMesh) || !bHasProjection) return;
    DynamicMaterials.SetNum(BoundMesh->GetNumMaterials());
    for (int32 Index = 0; Index < BoundMesh->GetNumMaterials(); ++Index)
    {
        UMaterialInstanceDynamic* Material = DynamicMaterials[Index];
        if (!Material || BoundMesh->GetMaterial(Index) != Material)
        {
            Material = Cast<UMaterialInstanceDynamic>(BoundMesh->GetMaterial(Index));
            if (!Material) Material = BoundMesh->CreateAndSetMaterialInstanceDynamic(Index);
            DynamicMaterials[Index] = Material;
        }
        if (!Material) continue;
        // Privacy changes the projection sent to materials, never the canonical payload.
        Material->SetScalarParameterValue(TEXT("OG_InjurySeverity"), bPrivacyPresentation ? 0.f : VisualState.InjurySeverity);
        Material->SetScalarParameterValue(TEXT("OG_EquipmentDamage"), VisualState.EquipmentDamage);
        Material->SetScalarParameterValue(TEXT("OG_OutfitDamage"), bPrivacyPresentation ? 0.f : VisualState.OutfitDamage);
        Material->SetScalarParameterValue(TEXT("OG_Restoration"), VisualState.Restoration);
        Material->SetScalarParameterValue(TEXT("OG_Privacy"), bPrivacyPresentation ? 1.f : 0.f);
        if (bUseNeutralDiagnosticTint)
        {
            const float Severity = bPrivacyPresentation ? VisualState.EquipmentDamage :
                FMath::Max(VisualState.InjurySeverity, VisualState.EquipmentDamage);
            Material->SetVectorParameterValue(DiagnosticTintParameter,
                FMath::Lerp(FLinearColor(.25f, .62f, .9f), FLinearColor(.95f, .48f, .12f), Severity));
        }
    }
}

void UOGCanonicalCharacterPresentation::RemoveVisualRoles(const FString& Prefix)
{
    for (auto It = ActiveVisualRoles.CreateIterator(); It; ++It)
        if (It.Key().StartsWith(Prefix, ESearchCase::CaseSensitive)) It.RemoveCurrent();
}

void UOGCanonicalCharacterPresentation::PruneUnusedVisualAssets()
{
    if (!OptionalAssets) return;
    // Material instances generated by ApplyMaterialState still depend on their
    // authored parents. Inspect the actual assignment, not only the latest
    // request (which may have been rejected or be temporarily unavailable).
    for (auto It = ActiveVisualRoles.CreateIterator(); It; ++It)
    {
        const auto* Entry = CachedVisualAssets.Find(It.Value());
        UObject* Object = Entry ? Entry->Object.Get() : nullptr;
        bool bUsed = false;
        if (Object && IsValid(BoundMesh))
        {
            if (It.Key() == TEXT("body")) bUsed = Object == BoundMesh->GetSkeletalMeshAsset();
            else if (It.Key() == TEXT("animation")) bUsed = Object == BoundMesh->GetAnimClass();
            else if (It.Key().StartsWith(TEXT("material|")))
            {
                int32 Slot = INDEX_NONE;
                if (LexTryParseString(Slot, *It.Key().RightChop(9)) && Slot >= 0 && Slot < BoundMesh->GetNumMaterials())
                {
                    auto* Authored = Cast<UMaterialInterface>(Object);
                    auto* Current = BoundMesh->GetMaterial(Slot);
                    bUsed = Authored && Current && (Current == Authored || Current->IsDependent(Authored));
                }
            }
            else if (It.Key().StartsWith(TEXT("part|")))
            {
                for (const auto& Part : VisualParts)
                {
                    if (const auto* Skeletal = Cast<USkeletalMeshComponent>(Part.Get()); IsValid(Skeletal) && Skeletal->GetSkeletalMeshAsset() == Object)
                    { bUsed = true; break; }
                    if (const auto* Static = Cast<UStaticMeshComponent>(Part.Get()); IsValid(Static) && Static->GetStaticMesh() == Object)
                    { bUsed = true; break; }
                }
            }
        }
        if (!bUsed) It.RemoveCurrent();
    }
    TSet<FString> UsedKeys;
    for (const auto& Role : ActiveVisualRoles) UsedKeys.Add(Role.Value);
    for (auto It = CachedVisualAssets.CreateIterator(); It; ++It)
    {
        if (UsedKeys.Contains(It.Key())) continue;
        OptionalAssets->Release(It.Value().Reference);
        It.RemoveCurrent();
    }
    FString Failure;
    if (!OptionalAssets->FlushPendingReleases(Failure))
        AssetStatus += TEXT(" Optional lease release pending: ") + Failure;
}

void UOGCanonicalCharacterPresentation::RemoveParts()
{
    for (const auto& Part : VisualParts)
        if (IsValid(Part.Get()))
        {
            if (auto* Owner = Part->GetOwner()) Owner->RemoveInstanceComponent(Part.Get());
            Part->DestroyComponent();
        }
    VisualParts.Reset();
    RemoveVisualRoles(TEXT("part|"));
}

void UOGCanonicalCharacterPresentation::RestoreBaseline()
{
    RemoveParts();
    if (IsValid(BoundMesh))
    {
        if (BoundMesh->GetSkeletalMeshAsset() != BaselineMesh) BoundMesh->SetSkeletalMeshAsset(BaselineMesh);
        if (BoundMesh->GetAnimClass() != BaselineAnimationClass.Get()) BoundMesh->SetAnimInstanceClass(BaselineAnimationClass);
        BoundMesh->EmptyOverrideMaterials();
        for (int32 Index = 0; Index < BaselineMaterials.Num(); ++Index)
            BoundMesh->SetMaterial(Index, BaselineMaterials[Index]);
    }
    DynamicMaterials.Reset();
    ActiveVisualRoles.Reset();
    CurrentRigFamily = BoundRigFamily;
}

void UOGCanonicalCharacterPresentation::ClearBinding()
{
    RestoreBaseline();
    BoundMesh = nullptr;
    BaselineMesh = nullptr;
    BaselineAnimationClass = nullptr;
    BaselineMaterials.Reset();
    CachedVisualAssets.Reset();
    ActiveVisualRoles.Reset();
    OptionalAssets.Reset();
    OptionalAssetStore = nullptr;
    OptionalAssetHost = nullptr;
    ProjectionStore = nullptr;
    DefaultResolverStore = nullptr;
    DefaultResolverHost = nullptr;
    if (BoundCore.IsValid())
    {
        BoundCore->OnCanonicalRuntimeReleasing.Remove(ReleaseHandle);
        BoundCore->OnCanonicalWorldEventsCommitted.Remove(EquipmentChangeHandle);
    }
    ReleaseHandle.Reset();
    EquipmentChangeHandle.Reset();
    BoundCore.Reset();
    Projection = FOGFoundationCharacterProjection();
    Context = FOGFoundationCharacterContext();
    VisualState = FOGCharacterVisualState();
    bHasProjection = false;
    AssetStatus.Reset();
}

void UOGCanonicalCharacterPresentation::HandleCanonicalRuntimeReleasing()
{
    ClearBinding();
}

void UOGCanonicalCharacterPresentation::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
    ClearBinding();
    OnProjectionChanged.Clear();
    VisualResolver = nullptr;
    Super::EndPlay(EndPlayReason);
}
