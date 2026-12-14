#include "OGNativeCharacterSurface.h"

#include "Animation/OGSharedMotionControllerComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Content/OGDefinitionLibrary.h"
#include "Dom/JsonObject.h"
#include "Engine/SkeletalMesh.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "Persistence/OGWorldStore.h"
#include "Runtime/OGCanonicalCharacterPresentation.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "World/OGItemDurabilityState.h"
#include "World/OGPhysicalItemStack.h"

namespace OGSurface
{
using ESignal=EOGCharacterSurfaceSignal;

bool NeedsSlot(ESignal Signal)
{
    return Signal==ESignal::SlotOccupied || Signal==ESignal::SlotCondition;
}

bool NeedsState(ESignal Signal)
{
    return Signal==ESignal::InjuryState || Signal==ESignal::RestorationState;
}

bool Masked(ESignal Signal)
{
    return Signal==ESignal::InjuryState || Signal==ESignal::InjurySeverity || Signal==ESignal::OutfitDamage;
}

float Value(const FOGCharacterSurfaceChannel& Channel,const FOGCharacterVisualState& State,bool bPrivacy)
{
    // Do not feed even an inverted private signal into a safe body.
    if (bPrivacy && Masked(Channel.Signal)) return 0.f;
    float Level=0.f;
    switch (Channel.Signal)
    {
        case ESignal::InjurySeverity: Level=State.InjurySeverity; break;
        case ESignal::InjuryState: Level=State.InjuryState==Channel.StateId?1.f:0.f; break;
        case ESignal::Restoration: Level=State.Restoration; break;
        case ESignal::RestorationState: Level=State.RestorationState==Channel.StateId?1.f:0.f; break;
        case ESignal::OutfitDamage: Level=State.OutfitDamage; break;
        case ESignal::EquipmentDamage: Level=State.EquipmentDamage; break;
        case ESignal::SlotCondition:
            if (const float* Condition=State.EquippedCondition.Find(Channel.SlotId)) Level=*Condition;
            else return 0.f; // not a destroyed item
            break;
        case ESignal::SlotOccupied: Level=State.EquippedCondition.Contains(Channel.SlotId)?1.f:0.f; break;
        case ESignal::Privacy: Level=bPrivacy?1.f:0.f; break;
        default: return 0.f;
    }
    const double A=Channel.AtZero,B=Channel.AtFull;
    return static_cast<float>(A+(B-A)*static_cast<double>(Level));
}

bool ReadDocument(const FString& Json,TSharedPtr<FJsonObject>& Object,FString& Error)
{
    if (UOGDefinitionLibrary::ValidateUnambiguousJson(Json,Error) &&
        FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json),Object) && Object.IsValid()) return true;
    if (Error.IsEmpty()) Error=TEXT("Canonical appearance state is not an unambiguous object.");
    return false;
}

bool ValidAmount(const FJsonObject& Object,const TCHAR* Key,FString& Error)
{
    double Number=0;
    if (!Object.HasField(Key) || (Object.TryGetNumberField(Key,Number) &&
        FMath::IsFinite(Number) && Number>=0 && Number<=10000 && static_cast<int32>(Number)==Number)) return true;
    Error=TEXT("Canonical surface state contains invalid basis points.");
    return false;
}
}

bool FOGNativeCharacterSurface::Validate(const FOGCharacterAppearancePart& Part,FString& Error)
{
    TMap<FName,TSet<FName>> Parameters;
    TSet<FName> Shapes;
    for (const auto& Channel:Part.SurfaceChannels)
    {
        const bool bMorph=!Channel.Morph.IsNone();
        if (static_cast<uint8>(Channel.Signal)>static_cast<uint8>(EOGCharacterSurfaceSignal::Privacy) ||
            (OGSurface::NeedsSlot(Channel.Signal)?!Channel.SlotId.IsValid():!Channel.SlotId.IsEmpty()) ||
            OGSurface::NeedsState(Channel.Signal)==Channel.StateId.IsNone() ||
            !FMath::IsFinite(Channel.AtZero) || !FMath::IsFinite(Channel.AtFull) || Channel.AtZero==Channel.AtFull)
        { Error=TEXT("A surface channel requires one typed canonical source and a finite response."); return false; }
        if (bMorph)
        {
            if (!Channel.MaterialSlot.IsNone() || !Channel.Scalar.IsNone() || !Part.MorphTargets.Contains(Channel.Morph) ||
                Shapes.Contains(Channel.Morph) || !FMath::IsWithinInclusive(Channel.AtZero,0.f,1.f) ||
                !FMath::IsWithinInclusive(Channel.AtFull,0.f,1.f))
            { Error=TEXT("A physical morph needs a distinct native part target and normalized response."); return false; }
            Shapes.Add(Channel.Morph);
        }
        else
        {
            if (Channel.MaterialSlot.IsNone() || Channel.Scalar.IsNone() ||
                !Part.MaterialOverrides.Contains(Channel.MaterialSlot) ||
                Parameters.FindOrAdd(Channel.MaterialSlot).Contains(Channel.Scalar))
            { Error=TEXT("A physical material requires an exact authored slot and unique scalar."); return false; }
            Parameters.FindOrAdd(Channel.MaterialSlot).Add(Channel.Scalar);
        }
    }
    return true;
}

bool FOGNativeCharacterSurface::ValidateMaterial(const FOGCharacterAppearancePart& Part,FName Slot,
    const UMaterialInterface* Base,FString& Error)
{
    if (!IsValid(Base)) return false;
    TArray<FMaterialParameterInfo> Scalars; TArray<FGuid> Ids;
    bool Loaded=false;
    for (const auto& Channel:Part.SurfaceChannels) if (Channel.MaterialSlot==Slot)
    {
        if (!Loaded) { Base->GetAllScalarParameterInfo(Scalars,Ids); Loaded=true; }
        int32 Count=0;
        for (const auto& Info:Scalars) if (Info==FMaterialParameterInfo(Channel.Scalar)) ++Count;
        if (Count!=1) { Error=TEXT("The exact authored material lacks one unambiguous global scalar."); return false; }
    }
    return true;
}

bool FOGNativeCharacterSurface::Stage(const FOGCharacterAppearanceWardrobe& Visual,
    UOGSharedMotionControllerComponent& Motion,bool bPrivacy,TSharedPtr<FOGNativeCharacterSurface>& Out,FString& Error)
{
    Out.Reset();
    if (!Visual.Parts.ContainsByPredicate([](const auto& Part){return !Part.SurfaceChannels.IsEmpty();})) return true;
    const auto& Native=Motion.GetNativeParts();
    if (Native.Num()!=Visual.Parts.Num()) return false;
    auto Candidate=MakeShared<FOGNativeCharacterSurface>();
    for (int32 I=0;I<Visual.Parts.Num();++I)
    {
        auto* Component=Native[I].Get();
        const auto& Source=Visual.Parts[I];
        if (!IsValid(Component) || !Component->IsRegistered() || !Validate(Source,Error)) return false;
        auto& Row=Candidate->Parts.AddDefaulted_GetRef();
        Row.Component=Component; Row.Channels=Source.SurfaceChannels;
        for (const auto& Channel:Row.Channels)
        {
            Candidate->bUsesEquipment|=OGSurface::NeedsSlot(Channel.Signal) ||
                Channel.Signal==EOGCharacterSurfaceSignal::EquipmentDamage;
            Candidate->bUsesOutfit|=Channel.Signal==EOGCharacterSurfaceSignal::OutfitDamage;
            const auto Name=Channel.MaterialSlot;
            if (Name.IsNone() || Row.Slots.Contains(Name)) continue;
            const int32 Index=Component->GetMaterialIndex(Name);
            auto* Base=Index==INDEX_NONE?nullptr:Component->GetMaterial(Index);
            const auto* Authored=Source.MaterialOverrides.Find(Name);
            if (!Authored || !IsValid(Base) || Base!=Authored->Get() ||
                !ValidateMaterial(Source,Name,Base,Error)) return false;
            auto* Instance=UMaterialInstanceDynamic::Create(Base,Component);
            if (!IsValid(Instance) || !Instance->IsDependent(Base))
            { Error=TEXT("A surface instance could not bind its exact material parent."); return false; }
            Component->SetMaterial(Index,Instance);
            auto& Slot=Row.Slots.Add(Name);
            Slot.Component=Component; Slot.Base=Base; Slot.Instance=Instance; Slot.Index=Index; Slot.Name=Name;
        }
    }
    if (!Matches(Candidate.Get(),Visual,Motion) || !Candidate->Apply(Motion,{},bPrivacy,Error)) return false;
    Out=MoveTemp(Candidate);
    return true;
}

bool FOGNativeCharacterSurface::Matches(const FOGNativeCharacterSurface* State,
    const FOGCharacterAppearanceWardrobe& Visual,const UOGSharedMotionControllerComponent& Motion)
{
    if (!State) return !Visual.Parts.ContainsByPredicate([](const auto& Part){return !Part.SurfaceChannels.IsEmpty();});
    const auto& Native=Motion.GetNativeParts();
    if (State->Parts.Num()!=Native.Num() || Native.Num()!=Visual.Parts.Num()) return false;
    for (int32 I=0;I<Native.Num();++I)
    {
        const auto& Row=State->Parts[I];
        if (!Row.Component.IsValid() || Row.Component.Get()!=Native[I].Get() || Row.Channels!=Visual.Parts[I].SurfaceChannels) return false;
        for (const auto& Pair:Row.Slots)
        {
            const auto& Slot=Pair.Value;
            const auto* Source=Visual.Parts[I].MaterialOverrides.Find(Slot.Name);
            if (!Source || Slot.Component!=Row.Component || !Slot.Instance.IsValid() || !Slot.Base.IsValid() ||
                Slot.Base.Get()!=Source->Get() || !Slot.Instance->IsDependent(Slot.Base.Get()) ||
                Slot.Component->GetMaterialIndex(Slot.Name)!=Slot.Index ||
                Slot.Component->GetMaterial(Slot.Index)!=Slot.Instance.Get()) return false;
        }
    }
    return true;
}

bool FOGNativeCharacterSurface::Owns(const USkeletalMeshComponent& Component,int32 Index,const FSoftObjectPath& Path) const
{
    for (const auto& Row:Parts) if (Row.Component.Get()==&Component)
        for (const auto& Pair:Row.Slots)
        {
            const auto& Slot=Pair.Value;
            if (Slot.Index==Index) return Slot.Instance.IsValid() && Slot.Base.IsValid() &&
                Component.GetMaterial(Index)==Slot.Instance.Get() && Slot.Instance->IsDependent(Slot.Base.Get()) &&
                Slot.Base->GetPathName()==Path.ToString();
        }
    return false;
}

int32 FOGNativeCharacterSurface::NumChannels() const
{
    int32 Count=0;
    for (const auto& Part:Parts) Count+=Part.Channels.Num();
    return Count;
}

bool FOGNativeCharacterSurface::Apply(UOGSharedMotionControllerComponent& Motion,const FOGCharacterVisualState& State,
    bool bPrivacy,FString& Error)
{
    const auto& Native=Motion.GetNativeParts();
    if (!IsInGameThread() || Parts.Num()!=Native.Num()) return false;
    TArray<float> Values;
    Values.Reserve(NumChannels());
    TArray<TMap<FName,float>> Weights;
    Weights.SetNum(Parts.Num());
    bool HasMorph=false;
    for (int32 I=0;I<Parts.Num();++I)
    {
        const auto& Row=Parts[I];
        if (!Row.Component.IsValid() || Row.Component.Get()!=Native[I].Get()) return false;
        for (const auto& Channel:Row.Channels)
        {
            const float Value=OGSurface::Value(Channel,State,bPrivacy);
            if (!FMath::IsFinite(Value)) return false;
            Values.Add(Value);
            if (!Channel.Morph.IsNone())
            {
                HasMorph=true;
                if (Value!=0.f) Weights[I].Add(Channel.Morph,Value);
                continue;
            }
            const auto* Slot=Row.Slots.Find(Channel.MaterialSlot);
            if (!Slot || !Slot->Instance.IsValid() || Row.Component->GetMaterial(Slot->Index)!=Slot->Instance.Get())
            { Error=TEXT("The native material instance changed during projection."); return false; }
            auto* Instance=Slot->Instance.Get();
            Instance->SetScalarParameterValue(Channel.Scalar,Value);
            if (!FMath::IsNearlyEqual(Instance->K2_GetScalarParameterValue(Channel.Scalar),Value))
            { Error=TEXT("The authored material did not accept its exact canonical scalar."); return false; }
        }
    }
    if (HasMorph && !Motion.ReplacePartMorphLayer(TEXT("appearance.physical"),MoveTemp(Weights)))
    { Error=TEXT("A canonical deformation lost its native morph target."); return false; }
    // Frozen appearances need a new frame on a real material or morph
    // change, not on every unrelated world transaction.
    if (AppliedValues!=Values) { AppliedValues=MoveTemp(Values); ++AppearanceRevision; }
    return true;
}

bool FOGNativeCharacterSurface::Observe(UOGSharedMotionControllerComponent& Motion,IOGWorldStore& Store,
    int64 Tick,const FOGEntityId& Copy,const FOGEntityId& Owner,const FOGContentId& Identity,const FOGContentId& Version,
    bool bPrivacy,bool bProvisional,FString& Error)
{
    // Read exactly the visible state, not the character's memories, inventory,
    // strategic profile, negotiation context or private interaction history.
    FOGCanonicalReadStamp Begin;
    if (!IsInGameThread() || Tick<0 || !Store.IsOpen() || Store.IsWriteTransactionActive()!=bProvisional ||
        (!bProvisional && !Store.TryGetCanonicalReadStamp(Begin))) return false;
    FOGFoundationCharacterProjection View;
    bool Found=false;
    if (!Store.TryReadCharacterManifestation(Copy,Found,View.Manifestation,Error) || !Found ||
        View.Manifestation.ManifestationId!=Copy || View.Manifestation.IdentityId!=Identity ||
        View.Manifestation.ActiveVersionId!=Version || View.Manifestation.OwningRulerId!=Owner ||
        !Store.TryReadEntity(Copy,Found,View.EntityKind,View.EntityStateJson,View.EntityRevision,Error) || !Found)
    { if (Error.IsEmpty()) Error=TEXT("The actual worn surface has no matching canonical body."); return false; }
    TSharedPtr<FJsonObject> Entity;
    if (!OGSurface::ReadDocument(View.EntityStateJson,Entity,Error) ||
        !FOGFoundationCharacterRuntime::ValidateInjuryObservationTick(*Entity,Tick,Error) ||
        !OGSurface::ValidAmount(*Entity,TEXT("injury_severity_bps"),Error) ||
        !OGSurface::ValidAmount(*Entity,TEXT("restoration_progress_bps"),Error)) return false;
    if (bUsesOutfit)
    {
        if (!Store.TryReadManifestationPresentationState(Copy,View.bHasPresentation,View.Presentation,Error)) return false;
        TSharedPtr<FJsonObject> Outfit;
        if (View.bHasPresentation && (View.Presentation.ManifestationId!=Copy ||
            View.Presentation.UpdatedWorldTick<0 || View.Presentation.UpdatedWorldTick>Tick ||
            !OGSurface::ReadDocument(View.Presentation.OutfitStateJson,Outfit,Error) ||
            !OGSurface::ValidAmount(*Outfit,TEXT("damage_bps"),Error))) return false;
    }
    if (bUsesEquipment)
    {
        TArray<FOGEquipmentBindingRecord> Worn;
        if (!Store.ListEquipmentBindings(Copy,Worn,Error)) return false;
        TSet<FOGContentId> Slots;
        TSet<FOGEntityId> Items;
        for (const auto& Binding:Worn)
        {
            FOGFoundationEquippedItemProjection Item;
            FOGItemDurabilityState Durability;
            bool Available=false;
            if (Binding.WearerEntityId!=Copy || !Binding.ItemId.IsValid() || !Binding.SlotId.IsValid() ||
                Items.Contains(Binding.ItemId) || Slots.Contains(Binding.SlotId) ||
                !FOGPhysicalItemStack::RequireExclusiveEquipmentClaim(Store,Binding,Error) ||
                !Store.TryReadItemInstance(Binding.ItemId,Found,Item.Item,Error) || !Found ||
                Item.Item.ItemId!=Binding.ItemId || (Item.Item.OwnerEntityId!=Copy && Item.Item.OwnerEntityId!=Owner) ||
                !FOGPhysicalItemStack::ReadAvailableAt(Item.Item,Tick,Available,Error) || !Available ||
                !FOGItemDurabilityState::Read(Item.Item.DurabilityStateJson,Durability,Error)) return false;
            Items.Add(Binding.ItemId); Slots.Add(Binding.SlotId);
            Item.Binding=Binding; Item.bBroken=!Durability.IsUsable();
            View.Equipment.Add(MoveTemp(Item));
        }
    }
    FOGCanonicalReadStamp End;
    if (!Store.IsOpen() || Store.IsWriteTransactionActive()!=bProvisional ||
        (!bProvisional && (!Store.TryGetCanonicalReadStamp(End) || Begin!=End))) return false;
    return Apply(Motion,UOGCanonicalCharacterPresentation::ProjectVisualState(View),bPrivacy,Error);
}
