#include "Characters/OGCharacterAppearanceComponent.h"
#include "Characters/OGNativeAttachment.h"
#include "OGCharacterVersionCandidate.h"
#include "OGNativeArticulation.h"
#include "OGNativeCharacterDetail.h"
#include "OGNativeCharacterSurface.h"
#include "UI/OGGate12CharacterPreviewConfiguration.h"
#include "Characters/OGCharacterConstitution.h"
#include "World/OGSovereigntyService.h"
#include "Progression/OGCharacterProgressionService.h"
#include "Content/OGDefinitionLibrary.h"
#include "Content/OGSystemBindingComponent.h"
#include "Interaction/OGInteractionParticipantComponent.h"

#include "Animation/OGSharedMotionControllerComponent.h"
#include "Animation/OGSharedPoseAdaptation.h"
#include "Animation/Skeleton.h"
#include "Components/SceneComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Dom/JsonObject.h"
#include "Engine/GameInstance.h"
#include "Engine/AssetManager.h"
#include "Engine/StreamableManager.h"
#include "Engine/SkeletalMesh.h"
#include "Materials/MaterialInterface.h"
#include "PhysicsEngine/PhysicsAsset.h"
#include "PhysicsEngine/SkeletalBodySetup.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "Misc/ScopeExit.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Persistence/OGWorldStore.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "UObject/StrongObjectPtr.h"

namespace
{
constexpr float CanonicalAppearanceRefreshIntervalSeconds = 0.5f;

bool AppearanceError(FString& Error, const TCHAR* Message)
{
    Error = Message;
    return false;
}

bool PhysicalAppearance(const AActor& Actor)
{
    return !Actor.GetClass()->ImplementsInterface(UOGGate12CharacterPreviewConfiguration::StaticClass());
}

void DestroyAppearanceComponent(UActorComponent* Component)
{
    if (!IsValid(Component)) return;
    if (AActor* Owner = Component->GetOwner()) Owner->RemoveInstanceComponent(Component);
    Component->DestroyComponent();
}

bool MatchesRig(const FReferenceSkeleton& Rig, const FOGCharacterAppearancePart& Part)
{
    if (Rig.GetNum() != Part.BoneNames.Num() || Rig.GetRefBonePose().Num() != Rig.GetNum() ||
        Part.BoneParentIndices.Num()!=Rig.GetNum() ||
        (!Part.ReferenceLocalTransforms.IsEmpty() && Part.ReferenceLocalTransforms.Num()!=Rig.GetNum())) return false;
    for (int32 Index = 0; Index < Rig.GetNum(); ++Index)
    {
        if (Rig.GetBoneName(Index) != Part.BoneNames[Index] ||
            Rig.GetParentIndex(Index) != Part.BoneParentIndices[Index] ||
            (!Part.ReferenceLocalTransforms.IsEmpty() &&
             !Rig.GetRefBonePose()[Index].Equals(Part.ReferenceLocalTransforms[Index], 0.0001f)))
            return false;
    }
    return true;
}

bool HasAuthoredPhysicsGeometry(const UPhysicsAsset& Asset,const FReferenceSkeleton& Rig)
{
    if (Asset.SkeletalBodySetups.IsEmpty()) return false;
    TSet<FName> Bones;
    for (const auto& Setup:Asset.SkeletalBodySetups)
    {
        if (!Setup || Setup->BoneName.IsNone() || Bones.Contains(Setup->BoneName) ||
            Rig.FindBoneIndex(Setup->BoneName)==INDEX_NONE || Setup->AggGeom.GetElementCount()==0) return false;
        Bones.Add(Setup->BoneName);
    }
    return true;
}
bool IdenticalRig(const USkeletalMesh* A, const USkeletalMesh* B)
{
    const FReferenceSkeleton& Left = A->GetRefSkeleton();
    const FReferenceSkeleton& Right = B->GetRefSkeleton();
    if (Left.GetNum() != Right.GetNum()) return false;
    for (int32 Index = 0; Index < Left.GetNum(); ++Index)
    {
        if (Left.GetBoneName(Index) != Right.GetBoneName(Index) ||
            Left.GetParentIndex(Index) != Right.GetParentIndex(Index) ||
            !Left.GetRefBonePose()[Index].Equals(Right.GetRefBonePose()[Index], 0.0001f)) return false;
    }
    return true;
}
}

UOGCharacterAppearanceComponent::UOGCharacterAppearanceComponent()
{
    PrimaryComponentTick.bCanEverTick = true;
    PrimaryComponentTick.bStartWithTickEnabled = false;
    PrimaryComponentTick.TickGroup = TG_PrePhysics;
}

UOGCharacterAppearanceDefinition* UOGCharacterAppearanceComponent::FindDefinition(
    const FOGContentId& Identity, const FOGContentId& Version, FString& Error) const
{
    TArray<UOGCharacterAppearanceDefinition*> Candidates;
    if (auto* Library=UOGDefinitionLibrary::Get())
        if (auto* Published=Library->Resolve(TEXT("appearance"),Version))
        {
            auto* Shared=Cast<UOGCharacterAppearanceDefinition>(Published);
            if (!Shared || Shared->IdentityId!=Identity || Shared->VersionId!=Version)
            { Error=TEXT("Published appearance does not match the requested exact Identity/Version."); return nullptr; }
            return Shared;
        }
    auto* Game=GetWorld()?GetWorld()->GetGameInstance():nullptr;
    auto* Core=Game?Game->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
    auto* Host=Core?Core->GetOptionalPackageHost():nullptr;
    for (const auto& Reference:Definitions)
    {
        // Legacy local references cannot grant optional-package ownership.
        if (!FOGDefinitionConsumerLease::ForBase(Host,Reference.ToSoftObjectPath(),Error)) return nullptr;
        auto* Definition=Reference.LoadSynchronous();
        if (!Definition || Definition->GetPathName()!=Reference.ToSoftObjectPath().ToString())
        { Error=TEXT("An authored appearance definition is missing, redirected or has the wrong native class."); return nullptr; }
        Candidates.AddUnique(Definition);
    }
    UOGCharacterAppearanceDefinition* Match=nullptr;
    for (auto* Definition:Candidates)
    {
        if (Definition->IdentityId!=Identity || Definition->VersionId!=Version) continue;
        if (Match) { Error=TEXT("Duplicate exact Identity/Version appearance definitions."); return nullptr; }
        Match=Definition;
    }
    if (!Match)
    {
        // 5★ factory authoring emits a real UOGCharacterAppearanceDefinition
        // and a packaged exact-Identity/Version registry. Only use it when
        // no existing accepted definition was matched; never override one.
        FString Source;
        const FString Registry=FPaths::Combine(FPaths::ProjectContentDir(),
            TEXT("NoWorld/ContentFactory/Characters.json"));
        const auto Legacy=FOGDefinitionConsumerLease::ForCatalogSource(Host,FOGContentId(),Error);
        if (Legacy && Legacy->ValidateContentFile(Registry,false,Error) &&
            FFileHelper::LoadFileToString(Source,*Registry))
        {
            TSharedPtr<FJsonObject> Root;
            if (FJsonSerializer::Deserialize(
                    TJsonReaderFactory<>::Create(Source),Root) &&
                Root.IsValid())
            {
                FString Schema;
                const TArray<TSharedPtr<FJsonValue>>* Rows=nullptr;
                if (Root->TryGetStringField(TEXT("schema"),Schema) &&
                    Schema==TEXT("noworld.content_factory.index.v1") &&
                    Root->TryGetArrayField(TEXT("characters"),Rows) && Rows)
                {
                    int32 ExactCount=0;
                    FString Asset;
                    for(const auto& Value:*Rows)
                    {
                        const auto Row=Value.IsValid()?Value->AsObject():nullptr;
                        FString RowIdentity,RowVersion,RowAsset;
                        if(!Row || !Row->TryGetStringField(TEXT("identity"),RowIdentity) ||
                           !Row->TryGetStringField(TEXT("version"),RowVersion) ||
                           !Row->TryGetStringField(TEXT("appearance"),RowAsset))
                            continue;
                        if(RowIdentity==Identity.ToString() && RowVersion==Version.ToString())
                        { ++ExactCount; Asset=RowAsset; }
                    }
                    if(ExactCount>1)
                    { Error=TEXT("Duplicate exact factory native appearance registry entries.");return nullptr; }
                    if(ExactCount==1 &&
                        Asset.StartsWith(TEXT("/Game/NoWorld/ContentFactory/Appearances/")))
                    {
                        if (!FOGDefinitionConsumerLease::ForBase(Host,FSoftObjectPath(Asset),Error)) return nullptr;
                        auto* Candidate=LoadObject<UOGCharacterAppearanceDefinition>(nullptr,*Asset);
                        if(Candidate && Candidate->GetPathName()==Asset &&
                           Candidate->IdentityId==Identity && Candidate->VersionId==Version)
                            Match=Candidate;
                    }
                }
            }
        }
    }
    if (!Match) Error=TEXT("No authored native appearance for this exact Identity/Version.");
    return Match;
}

bool UOGCharacterAppearanceComponent::ReadLiveCanonicalBody(
    const FOwnedBinding& Binding, UOGGameCoreSubsystem*& Core, FString& Error,FOwnedBinding* Current) const
{
    UGameInstance* Game = GetWorld() ? GetWorld()->GetGameInstance() : nullptr;
    Core = Game ? Game->GetSubsystem<UOGGameCoreSubsystem>() : nullptr;
    return ReadCanonicalBodyAt(Core,Binding,Error,Current);
}

bool UOGCharacterAppearanceComponent::IsCurrentVisualCopy(UOGGameCoreSubsystem* Core,const FOGEntityId& Ruler,
    const FOGContentId& Identity,const FOGContentId& Version,const FOGEntityId& Manifestation,FOGEntityId* ContractOwner)
{
    if (!IsInGameThread() || !IsValid(Core)) return false;
    FOwnedBinding Requested,Current;
    Requested.Ruler=Ruler;
    if (ContractOwner) Requested.ContractOwner=*ContractOwner;
    Requested.Identity=Identity; Requested.Version=Version; Requested.Manifestation=Manifestation;
    FString Error;
    if (!ReadCanonicalBodyAt(Core,Requested,Error,&Current) || Current.Version!=Version) return false;
    if (ContractOwner) *ContractOwner=Current.ContractOwner;
    return true;
}

bool UOGCharacterAppearanceComponent::ReadCanonicalBodyAt(UOGGameCoreSubsystem* Core,
    const FOwnedBinding& Binding,FString& Error,FOwnedBinding* Current)
{
    if (Current) *Current={};
    if (!Binding.Ruler.IsValid() || !Binding.Manifestation.IsValid() ||
        !Binding.Identity.IsValid() || !Binding.Version.IsValid())
        return AppearanceError(Error, TEXT("Appearance binding requires exact valid canonical identifiers."));
    IOGWorldStore* Store = Core ? Core->GetWorldStore() : nullptr;
    if (!Core || !Core->IsCoreReady() || !Store || !Store->IsOpen() || Store->IsWriteTransactionActive())
        return AppearanceError(Error, TEXT("Appearance requires committed canonical World state."));
    const int64 WorldTick = Core->GetCanonicalWorldTick();
    if (WorldTick < 0)
        return AppearanceError(Error, TEXT("Appearance binding requires an exact canonical World tick."));

    bool bFound = false;
    FName Kind;
    FString State;
    int64 Revision = 0;
    if (!Store->TryReadEntity(Binding.Ruler, bFound, Kind, State, Revision, Error)) return false;
    if (!bFound || Kind!=TEXT("ruler") || State.Contains(TEXT("\"diagnosticFixture\"")))
        return AppearanceError(Error, TEXT("Appearance owner must be an existing canonical Ruler, not a fixture."));
    if (!Store->TryReadEntity(Binding.Manifestation, bFound, Kind, State, Revision, Error)) return false;
    if (!bFound || Kind != TEXT("character_manifestation"))
        return AppearanceError(Error, TEXT("Appearance requires the actual canonical Manifestation entity."));
    FOGCharacterManifestationRecord Record;
    if (!Store->TryReadCharacterManifestation(Binding.Manifestation, bFound, Record, Error)) return false;
    bool Commandable=false;
    if (!FOGSovereigntyService(*Store).CanCommandManifestation(Binding.Ruler,Binding.Manifestation,WorldTick,NAME_None,Commandable,Error)) return false;
    if (!bFound || Record.ManifestationId != Binding.Manifestation || !Commandable || !Record.OwningRulerId.IsValid() ||
        (Binding.ContractOwner.IsValid() && Binding.ContractOwner!=Record.OwningRulerId) ||
        Record.IdentityId != Binding.Identity || !Record.ActiveVersionId.IsValid() ||
        (!Current && Record.ActiveVersionId != Binding.Version) ||
        !Record.IsLiveLifecycle() || Record.AcquisitionWorldTick < 0 || Record.AcquisitionWorldTick > WorldTick)
        return AppearanceError(Error, TEXT("Exact owner/Identity/Version and acquired active lifecycle binding no longer exist."));
    if (!FOGCharacterProgressionService::ValidateCurrentVersionAt(*Store,Record,WorldTick,Error)) return false;
    if (Current)
    {
        *Current=Binding;
        Current->ContractOwner=Record.OwningRulerId;
        Current->Version=Record.ActiveVersionId;
    }
    return true;
}

bool UOGCharacterAppearanceComponent::ReadCanonicalWardrobe(
    const FOwnedBinding& Binding, const UOGCharacterAppearanceDefinition* Definition,
    FName& Wardrobe, UOGGameCoreSubsystem*& Core, FString& Error) const
{
    Wardrobe = NAME_None;
    Core = nullptr;
    if (!Definition || Definition->IdentityId != Binding.Identity || Definition->VersionId != Binding.Version)
        return AppearanceError(Error, TEXT("Appearance definition must match the exact canonical Identity and Version."));
    if (!ReadLiveCanonicalBody(Binding, Core, Error)) return false;
    auto* Store = Core->GetWorldStore();
    bool bFound = false;
    FOGManifestationPresentationStateRecord Presentation;
    if (!Store->TryReadManifestationPresentationState(Binding.Manifestation, bFound, Presentation, Error)) return false;
    Wardrobe = Definition->SafeDefaultWardrobe;
    if (!bFound) return true;
    if (Presentation.ManifestationId != Binding.Manifestation)
        return AppearanceError(Error, TEXT("Presentation record does not belong to the exact Manifestation."));
    if (Presentation.UpdatedWorldTick<0 || Presentation.UpdatedWorldTick>Core->GetCanonicalWorldTick())
        return AppearanceError(Error, TEXT("Current wardrobe cannot be rendered before its canonical change."));
    TSharedPtr<FJsonObject> Outfit;
    if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Presentation.OutfitStateJson), Outfit) || !Outfit.IsValid())
        return AppearanceError(Error, TEXT("Stored OutfitStateJson is malformed; appearance was not changed."));
    const FString Key = Definition->WardrobeStateJsonField.ToString();
    if (!Outfit->HasField(Key)) return true;
    FString Saved;
    if (!Outfit->TryGetStringField(Key, Saved) || Saved.IsEmpty())
        return AppearanceError(Error, TEXT("Stored authored wardrobe field must be a nonempty string."));
    const FOGCharacterAppearanceWardrobe* Row = Definition->FindWardrobe(FName(*Saved));
    if (!Row || Row->WardrobeId.ToString() != Saved)
        return AppearanceError(Error, TEXT("Stored wardrobe is not an exact authored choice for this Version."));
    Wardrobe = Row->WardrobeId;
    return true;
}

bool UOGCharacterAppearanceComponent::BindOwnedManifestation(
    const FOGEntityId& Ruler, const FOGContentId& Identity, const FOGContentId& Version,
    const FOGEntityId& Manifestation, bool bSfw, FString& Error)
{
    Error.Reset();
    if (!IsInGameThread() || bInstalling || bRefreshing || bUpdatingEquipment || bReleasing)
        return AppearanceError(Error, TEXT("Appearance binding must run without reentry on the game thread."));
    TGuardValue<bool> Resolving(bRefreshing,true);
    const uint64 Revision=PublicationSerial;
    ON_SCOPE_EXIT
    {
        if (bSfw && bOwnedBound && OwnedBinding.Manifestation==Manifestation && OwnedBinding.Ruler==Ruler &&
            !bSfwPresentation && ActiveWardrobeContract.bMatureAppearance && Revision==PublicationSerial)
            WithholdNativeAppearance(true);
    };
    FOwnedBinding Binding;
    Binding.Ruler = Ruler;
    Binding.Identity = Identity;
    Binding.Version = Version;
    Binding.Manifestation = Manifestation;
    UOGGameCoreSubsystem* Core = nullptr;
    FOwnedBinding Actual;
    if (!ReadLiveCanonicalBody(Binding,Core,Error,&Actual)) return false;
    if (Actual.Version!=Version)
        return AppearanceError(Error,TEXT("Bind the exact current Version; the selected Version is no longer active."));
    Binding=Actual;
    TStrongObjectPtr<UOGCharacterAppearanceDefinition> Definition(FindDefinition(Identity, Version, Error));
    if (Revision!=PublicationSerial || !Definition.IsValid() || !Definition->ValidateContract(Error)) return false;
    FName Wardrobe;
    if (!ReadCanonicalWardrobe(Binding, Definition.Get(), Wardrobe, Core, Error)) return false;
    return InstallAppearance(Definition.Get(), Wardrobe, bSfw, &Binding, Error);
}

bool UOGCharacterAppearanceComponent::InitializePreviewDefinition(
    UOGCharacterAppearanceDefinition* Definition, FName Wardrobe, bool bSfw, FString& Error)
{
    Error.Reset();
    if (bOwnedBound)
        return AppearanceError(Error, TEXT("A preview cannot replace an owned Manifestation binding."));
    return InstallAppearance(Definition, Wardrobe, bSfw, nullptr, Error);
}

bool UOGCharacterAppearanceComponent::ApplyWardrobe(FName Wardrobe, bool bSfw, FString& Error)
{
    Error.Reset();
    if (bRefreshing || !ActiveDefinition || (!bOwnedBound && !bPreviewInitialized))
        return AppearanceError(Error, TEXT("Bind a canonical Manifestation or explicitly initialize a real asset preview first."));
    return InstallAppearance(ActiveDefinition.Get(), Wardrobe, bSfw, bOwnedBound ? &OwnedBinding : nullptr, Error);
}

bool UOGCharacterAppearanceComponent::RefreshCanonicalAppearance(FString& Error)
{
    Error.Reset();
    return PrepareCanonicalRefresh(Error,false);
}

bool UOGCharacterAppearanceComponent::MatchesOwnedManifestation(
    const FOGEntityId& Ruler, const FOGEntityId& Manifestation) const
{
    if (!IsInGameThread() || bInstalling || !bOwnedBound || !ActiveDefinition ||
        OwnedBinding.Manifestation != Manifestation ||
        !HasCompleteNativeAppearance()) return false;
    FName Saved;
    UOGGameCoreSubsystem* Core = nullptr;
    FString Error;
    if (!ReadCanonicalWardrobe(OwnedBinding,ActiveDefinition.Get(),Saved,Core,Error) ||
        Core!=BoundCore.Get() || Saved!=RequestedWardrobe) return false;
    if (OwnedBinding.Ruler==Ruler) return true;
    // Physical projections retain the true contract owner, while this native
    // body may be commanded by that owner's current superior.
    bool Found=false; FOGCharacterManifestationRecord Copy;
    return Core && Core->GetWorldStore() &&
        Core->GetWorldStore()->TryReadCharacterManifestation(Manifestation,Found,Copy,Error) &&
        Found && Copy.OwningRulerId==Ruler;
}

UOGCharacterAppearanceComponent::FVersionCandidate::~FVersionCandidate()
{
    for (const auto& Row:Accessories) DestroyAppearanceComponent(Row.Component.Get());
    // On transfer, InstallAppearance owns cleanup before any publication.
    if (!bReady) return;
    DestroyAppearanceComponent(Controller.Get());
    for (const auto& Part:Parts) DestroyAppearanceComponent(Part.Get());
}

bool UOGCharacterAppearanceComponent::FVersionCandidate::IsIntact(
    const UOGCharacterAppearanceComponent& Previous,FString& Error) const
{
    if (!bReady || !Source || !Source->ValidateResidency(Error) || !IsValid(Target.Get()) ||
        !IsValid(Controller.Get()) || !IsValid(Library.Get()) || !Parent.IsValid() ||
        Library.Get()!=Target->SharedMotionLibrary.Get() ||
        Controller->GetNativeRigRevision()!=RigRevision || Controller->IsSceneTimeLocked() ||
        Parts.Num()!=Controller->GetNativeParts().Num())
        return AppearanceError(Error,TEXT("The prepared native body or its source changed before publication."));
    const auto* Visual=Target->ResolveRenderedWardrobe(Requested,bSafe,Error);
    if (!Visual || Rendered!=Visual->WardrobeId ||
        !Previous.MatchesNativeAssembly(Target.Get(),*Visual,Controller.Get(),Parent.Get(),true,true,Surface.Get()))
        return AppearanceError(Error,TEXT("The prepared assembly no longer matches its exact hidden wardrobe."));
    for (int32 I=0;I<Parts.Num();++I)
    {
        if (Parts[I].Get()!=Controller->GetNativeParts()[I].Get())
            return AppearanceError(Error,TEXT("A prepared native part was replaced."));
        for (auto* Child:Parts[I]->GetAttachChildren())
            if (IsValid(Child) && !Parts.ContainsByPredicate([&](const auto& P){return P.Get()==Child;}) &&
                !Accessories.ContainsByPredicate([&](const auto& Row){return Row.Component.Get()==Child;}))
                return AppearanceError(Error,TEXT("An external child attached to an unpublished body."));
    }
    return CheckAccessories(*Visual,Error) && CheckMotion(Previous,Error);
}

bool UOGCharacterAppearanceComponent::InstallAppearance(
    UOGCharacterAppearanceDefinition* Definition, FName Wardrobe, bool bSfw,
    const FOwnedBinding* Binding, FString& Error,FVersionCandidate* Stage)
{
    if (!IsInGameThread() || bInstalling || bReleasing || bUpdatingEquipment || !IsRegistered() || !IsValid(GetOwner()) ||
        GetOwner()->IsActorBeingDestroyed() || !GetWorld() || !IsValid(Definition))
        return AppearanceError(Error, TEXT("Appearance installation requires a live registered owner, definition and non-reentrant game thread."));
    TGuardValue<bool> Installing(bInstalling, true);
    // ApplyWardrobe can pass &OwnedBinding. A release/import during loading
    // must not change the selector under a staged publication or revive it.
    const FOwnedBinding Selection=Binding?*Binding:FOwnedBinding();
    if (Binding) Binding=&Selection;
    const bool bPreparing=Stage && !Stage->bReady;
    const bool bAdopting=Stage && Stage->bReady;
    if (Stage && (!Binding || !bOwnedBound || !OwnedBinding.ContractOwner.IsValid() ||
        OwnedBinding.Manifestation!=Binding->Manifestation || OwnedBinding.Identity!=Binding->Identity ||
        OwnedBinding.Ruler!=Binding->Ruler || OwnedBinding.ContractOwner!=Binding->ContractOwner ||
        OwnedBinding.Version==Binding->Version || Definition->IdentityId!=Binding->Identity ||
        Definition->VersionId!=Binding->Version || bSfw!=bSfwPresentation ||
        (bAdopting && (Stage->SourceSerial!=PublicationSerial || Stage->Target.Get()!=Definition ||
            Stage->Requested!=Wardrobe || Stage->bSafe!=bSfw || !Stage->IsIntact(*this,Error)))))
        return AppearanceError(Error,TEXT("Reviewed body selector changed before preparation or publication."));
    const uint64 Attempt=bPreparing?PublicationSerial:++PublicationSerial;
    const auto Current=[this,Attempt]()
    {
        return IsValid(this) && PublicationSerial==Attempt && !bReleasing && IsRegistered() &&
            IsValid(GetOwner()) && !GetOwner()->IsActorBeingDestroyed() && GetWorld();
    };
    if (!bPreparing) CancelAppearancePreload();
    if (!Current()) return AppearanceError(Error,TEXT("Appearance was released during cancellation."));
    bool bPublished=false;
    const bool bMustWithhold=bSfw && !bSfwPresentation && ActiveDefinition && ActiveWardrobeContract.bMatureAppearance;
    ON_SCOPE_EXIT
    {
        if (bMustWithhold && !bPublished && Current())
        {
            // A failed privacy escalation cannot leave the previously disallowed
            // native body visible. Keep the canonical binding for a legitimate retry.
            WithholdNativeAppearance(true);
        }
    };
    TStrongObjectPtr<UOGCharacterAppearanceDefinition> PinnedDefinition(Definition);
    const FOGCharacterAppearanceWardrobe* Resolved = Definition->ResolveRenderedWardrobe(Wardrobe, bSfw, Error);
    if (!Resolved) return false;
    const FOGCharacterAppearanceWardrobe RenderedSnapshot = *Resolved;
    const FOGCharacterAppearanceWardrobe* Rendered = &RenderedSnapshot;
    UOGGameCoreSubsystem* Core = nullptr;
    if (bPreparing)
    {
        FName CurrentWardrobe;
        if (!HasCompleteNativeAppearance() ||
            !ReadCanonicalWardrobe(OwnedBinding,ActiveDefinition.Get(),CurrentWardrobe,Core,Error) ||
            CurrentWardrobe!=RequestedWardrobe || Core!=BoundCore.Get() || !Current())
            return AppearanceError(Error,TEXT("Wait for the current body before preparing a change."));
    }
    else if (Binding)
    {
        FName Saved;
        if (!ReadCanonicalWardrobe(*Binding, Definition, Saved, Core, Error)) return false;
        if (Saved != Wardrobe)
            return AppearanceError(Error, TEXT("UI must persist the authored wardrobe before read-only appearance application."));
        if (bOwnedBound && OwnedBinding.Manifestation==Binding->Manifestation &&
            (OwnedBinding.Version!=Binding->Version || OwnedBinding.ContractOwner!=Binding->ContractOwner || bCanonicalWithheld))
        {
            if (!SuspendCanonicalAppearance(Error) || !Current()) return false;
        }
        if (bRecomposeSystems && OwnedBinding.Manifestation!=Binding->Manifestation)
            return AppearanceError(Error,TEXT("Release this actor's existing physical claim before changing its Manifestation."));
    }
    // Preview bodies also consume live content and must release it at Core shutdown.
    if (!Core)
    {
        auto* Game=GetWorld()->GetGameInstance();
        auto* PreviewCore=Game?Game->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
        if (PreviewCore && PreviewCore->IsCoreReady()) Core=PreviewCore;
    }
    auto* Host=Core?Core->GetOptionalPackageHost():nullptr;
    const TWeakObjectPtr<UOGGameCoreSubsystem> InitialCore(Core);
    const auto* InitialStore=Core?Core->GetWorldStore():nullptr;
    const auto StillOwned=[&]()
    {
        return Current() && (!Core || (InitialCore.Get()==Core && Core->IsCoreReady() &&
            Core->GetWorldStore()==InitialStore && Core->GetOptionalPackageHost()==Host));
    };
    auto* Registry=UOGDefinitionLibrary::Get();
    auto CandidateLease=Registry?
        Registry->AcquireConsumer(TEXT("appearance"),Definition->VersionId,Definition,Host,Error,true):
        FOGDefinitionConsumerLease::ForBase(Host,FSoftObjectPath(Definition),Error);
    if (!CandidateLease || !CandidateLease->ValidateAsset(Definition->SharedMotionLibrary.ToSoftObjectPath(),Error)) return false;
    TStrongObjectPtr<UOGSharedMotionLibrary> Library(Definition->SharedMotionLibrary.LoadSynchronous());
    if (!Library.IsValid() || Library->GetPathName() != Definition->SharedMotionLibrary.ToSoftObjectPath().ToString())
        return AppearanceError(Error, TEXT("The exact authored shared motion library is missing or redirected."));

    // Validate every source mesh before allocating anything or touching the previous body/controller.
    TArray<TStrongObjectPtr<USkeletalMesh>> Meshes;
    TArray<TStrongObjectPtr<UPhysicsAsset>> Physics;
    TArray<TMap<int32,TStrongObjectPtr<UMaterialInterface>>> Materials;
    TSharedPtr<FOGNativeCharacterDetail> Detail;
    if (Rendered->Parts.ContainsByPredicate([](const auto& Part)
        { return Part.bRequireNativeCloth || Part.PhoneDetail.HasBudget() || !Part.ImportedDetail.Levels.IsEmpty(); }))
        Detail=MakeShared<FOGNativeCharacterDetail>();
    for (const FOGCharacterAppearancePart& Part : Rendered->Parts)
    {
        if (!CandidateLease->ValidateAsset(Part.Mesh.ToSoftObjectPath(),Error) ||
            !CandidateLease->ValidateAsset(Part.NativeSkeleton.ToSoftObjectPath(),Error)) return false;
        TStrongObjectPtr<USkeletalMesh> Mesh(Part.Mesh.LoadSynchronous());
        TStrongObjectPtr<USkeleton> Skeleton(Part.NativeSkeleton.LoadSynchronous());
        if (!Mesh.IsValid() || !Skeleton.IsValid() || Mesh->GetSkeleton() != Skeleton.Get() ||
            Mesh->GetPathName() != Part.Mesh.ToSoftObjectPath().ToString() ||
            Skeleton->GetPathName() != Part.NativeSkeleton.ToSoftObjectPath().ToString() ||
            !MatchesRig(Mesh->GetRefSkeleton(), Part) || !MatchesRig(Skeleton->GetReferenceSkeleton(), Part) ||
            Mesh->GetMorphTargets().Num() != Part.MorphTargets.Num())
        {
            Error = FString::Printf(TEXT("Part %s failed native mesh/class/skeleton/count/hierarchy/rest-pose contract."), *Part.PartId.ToString());
            return false;
        }
        for (FName Morph : Part.MorphTargets)
            if (!Mesh->FindMorphTarget(Morph))
            {
                Error = FString::Printf(TEXT("Part %s is missing native morph %s."), *Part.PartId.ToString(), *Morph.ToString());
                return false;
            }
        if (Rendered->bUseIdenticalTopologyLeaderPose && !Meshes.IsEmpty() && !IdenticalRig(Meshes[0].Get(), Mesh.Get()))
            return AppearanceError(Error, TEXT("Leader-pose sharing requires identical actual topology and local rest poses for every part."));
        if (Part.bRequireNativeCloth && Mesh->GetMeshClothingAssets().IsEmpty())
            return AppearanceError(Error,TEXT("Native cloth requires an actual imported clothing simulation asset."));
        if (Detail && !Detail->Prepare(Part,*Mesh.Get(),Error)) return false;
        auto& Overrides=Materials.AddDefaulted_GetRef();
        for (const auto& Pair:Part.MaterialOverrides)
        {
            int32 Slot=INDEX_NONE;
            for (int32 I=0;I<Mesh->GetMaterials().Num();++I) if (Mesh->GetMaterials()[I].MaterialSlotName==Pair.Key)
            {
                if (Slot!=INDEX_NONE) return AppearanceError(Error,TEXT("Native material slot name is ambiguous."));
                Slot=I;
            }
            if (Slot==INDEX_NONE || !CandidateLease->ValidateAsset(Pair.Value.ToSoftObjectPath(),Error))
                return AppearanceError(Error,TEXT("Exact authored material slot or source is unavailable."));
            TStrongObjectPtr<UMaterialInterface> Material(Pair.Value.LoadSynchronous());
            if (!Material.IsValid() || Material->GetPathName()!=Pair.Value.ToSoftObjectPath().ToString())
                return AppearanceError(Error,TEXT("Authored material was unavailable or redirected."));
            Overrides.Add(Slot,MoveTemp(Material));
        }
        TStrongObjectPtr<UPhysicsAsset> BodyAsset;
        if (!Part.PhysicsAsset.IsNull())
        {
            if (!CandidateLease->ValidateAsset(Part.PhysicsAsset.ToSoftObjectPath(),Error)) return false;
            BodyAsset.Reset(Part.PhysicsAsset.LoadSynchronous());
            if (!BodyAsset.IsValid() || BodyAsset->GetPathName()!=Part.PhysicsAsset.ToSoftObjectPath().ToString() ||
                !HasAuthoredPhysicsGeometry(*BodyAsset.Get(),Mesh->GetRefSkeleton()))
                return AppearanceError(Error,TEXT("Native physics asset lacks actual compatible body shapes."));
            if (!FOGNativeArticulation::Validate(Part,BodyAsset.Get(),Error)) return false;
        }
        Physics.Add(MoveTemp(BodyAsset));
        Meshes.Add(MoveTemp(Mesh));
    }

    if (!StillOwned()) return AppearanceError(Error,TEXT("Appearance lifetime changed during native asset loading."));
    AActor* Owner = GetOwner();
    TArray<USceneComponent*> Scenes;
    Owner->GetComponents<USceneComponent>(Scenes);
    USceneComponent* Parent = AttachmentComponentName.IsNone() ? Owner->GetRootComponent() : nullptr;
    if (!AttachmentComponentName.IsNone())
    {
        for (USceneComponent* Scene : Scenes)
        {
            if (Scene->GetFName() != AttachmentComponentName) continue;
            if (Parent) return AppearanceError(Error, TEXT("Authored attachment component name is ambiguous."));
            Parent = Scene;
        }
    }
    if (!IsValid(Parent) || !Parent->IsRegistered() || Parent->GetOwner() != Owner)
        return AppearanceError(Error, TEXT("Authored attachment root is unavailable."));
    TArray<USkeletalMeshComponent*> Bodies;
    TSet<FName> BodyNames;
    for (FName Name : BodyComponentNamesToReplace)
    {
        USkeletalMeshComponent* Match = nullptr;
        if (Name.IsNone() || BodyNames.Contains(Name))
            return AppearanceError(Error, TEXT("Authored replaced body component names must be unique and nonempty."));
        BodyNames.Add(Name);
        for (USceneComponent* Scene : Scenes)
        {
            if (Scene->GetFName() != Name) continue;
            if (Match || !Cast<USkeletalMeshComponent>(Scene))
                return AppearanceError(Error, TEXT("Authored replaced body component is ambiguous or not a skeletal mesh component."));
            Match = Cast<USkeletalMeshComponent>(Scene);
        }
        if (!IsValid(Match) || !Match->IsRegistered() || Match == Parent || ActiveParts.Contains(Match) ||
            Match->IsSimulatingPhysics() || Match->GetGenerateOverlapEvents() ||
            (Match->GetCollisionEnabled()!=ECollisionEnabled::NoCollision && Match->GetCollisionEnabled()!=ECollisionEnabled::QueryOnly))
            return AppearanceError(Error, TEXT("Authored body replacement must name an existing independent skeletal component."));
        Bodies.Add(Match);
    }

    TArray<USkeletalMeshComponent*> Candidates;
    UOGSharedMotionControllerComponent* CandidateController = nullptr;
    const bool bPhysical=Binding && PhysicalAppearance(*Owner);
    const bool bIndependent=FOGNativeArticulation::Independent(*Rendered) || !Rendered->GazeJoints.IsEmpty() ||
        Rendered->Expressions.ContainsByPredicate([](const auto& Row){return !Row.Joints.IsEmpty();});
    TSharedPtr<FOGNativeArticulation> Dynamics;
    TSharedPtr<FOGNativeCharacterSurface> Surface;
    ON_SCOPE_EXIT
    {
        if (!bPublished)
        {
            DestroyAppearanceComponent(CandidateController);
            for (USkeletalMeshComponent* Candidate : Candidates) DestroyAppearanceComponent(Candidate);
        }
    };
    if (bAdopting)
    {
        if (Stage->Parent.Get()!=Parent || Stage->Library.Get()!=Library.Get() ||
            Stage->Rendered!=Rendered->WardrobeId || !Stage->IsIntact(*this,Error) ||
            Stage->Detail.IsValid()!=Detail.IsValid() || (Detail && !Detail->SamePreparation(*Stage->Detail)))
            return AppearanceError(Error,TEXT("The prepared body no longer belongs to this attachment parent."));
        CandidateController=Stage->Controller.Get();
        Dynamics=Stage->Articulation;
        Surface=Stage->Surface;
        for (const auto& Candidate:Stage->Parts) Candidates.Add(Candidate.Get());
        CandidateController->SetNativeAssetAuthority(CandidateLease.Get());
        Stage->bReady=false;
    }
    else
    {
    for (int32 Index = 0; Index < Meshes.Num(); ++Index)
    {
        USkeletalMeshComponent* Candidate = NewObject<USkeletalMeshComponent>(Owner, NAME_None, RF_Transient);
        if (!Candidate) return AppearanceError(Error, TEXT("Could not allocate hidden native part."));
        Candidates.Add(Candidate);
        Candidate->SetVisibility(false, false);
        Candidate->SetHiddenInGame(true, false);
        const auto& Part=Rendered->Parts[Index];
        USceneComponent* PartParent=Parent;
        if (!Part.ParentPartId.IsNone())
        {
            const int32 ParentIndex=Rendered->Parts.IndexOfByPredicate([&](const auto& P){return P.PartId==Part.ParentPartId;});
            if (ParentIndex<0 || ParentIndex>=Index || !IsValid(Candidates[ParentIndex]) ||
                (!Part.ParentSocket.IsNone() && !OGNativeAttachment::Exists(Candidates[ParentIndex],Part.ParentSocket)))
                return AppearanceError(Error,TEXT("The native assembly parent socket is unavailable."));
            PartParent=Candidates[ParentIndex];
        }
        Candidate->SetupAttachment(PartParent,Part.ParentSocket);
        Candidate->SetRelativeTransform(Part.ComponentTransform);
        for (FName Tag:Rendered->Parts[Index].MotionTags) Candidate->ComponentTags.AddUnique(Tag);
        Candidate->SetCollisionEnabled(ECollisionEnabled::NoCollision);
        Candidate->SetGenerateOverlapEvents(false);
        Candidate->SetCanEverAffectNavigation(false);
        Candidate->SetAnimationMode(EAnimationMode::AnimationSingleNode);
        Candidate->SetSkeletalMeshAsset(Meshes[Index].Get());
        if (Part.bRequireNativeCloth) Candidate->SetDisableClothSimulation(true);
        if (Physics[Index].IsValid()) Candidate->SetPhysicsAsset(Physics[Index].Get(),true);
        for (const auto& Pair:Materials[Index]) Candidate->SetMaterial(Pair.Key,Pair.Value.Get());
        if (!Part.QueryBlockingChannels.IsEmpty())
        {
            Candidate->SetCollisionObjectType(Part.QueryObjectType.GetValue());
            Candidate->SetCollisionResponseToAllChannels(ECR_Ignore);
            for (const auto Channel:Part.QueryBlockingChannels) Candidate->SetCollisionResponseToChannel(Channel.GetValue(),ECR_Block);
        }
        // Hidden candidates cannot affect actual contacts, even when their asset has collision shapes.
        Candidate->SetCollisionEnabled(ECollisionEnabled::NoCollision);
        Owner->AddInstanceComponent(Candidate);
        Candidate->RegisterComponent();
        if (!StillOwned() || !IsValid(Candidate) || !Candidate->IsRegistered() || Candidate->GetSkeletalMeshAsset() != Meshes[Index].Get())
            return AppearanceError(Error, TEXT("Hidden candidate part registration failed."));
        if (bPhysical && !Part.ArticulatedBranches.IsEmpty())
        {
            if (!Dynamics) Dynamics=MakeShared<FOGNativeArticulation>();
            const auto* Previous=bOwnedBound && OwnedBinding.Manifestation==Binding->Manifestation &&
                OwnedBinding.ContractOwner==Binding->ContractOwner && bSfw==bSfwPresentation &&
                !bPrivacyWithheld && !bCanonicalWithheld?ActiveArticulation.Get():nullptr;
            if (!Dynamics->Stage(*Candidate,Part,Previous,Error) || !StillOwned()) return false;
        }
    }
    CandidateController = NewObject<UOGSharedMotionControllerComponent>(Owner, NAME_None, RF_Transient);
    if (!CandidateController) return AppearanceError(Error, TEXT("Could not allocate candidate shared motion controller."));
    CandidateController->SharedLibrary = Definition->SharedMotionLibrary;
    CandidateController->SharedSourceBoneAliases=Rendered->SourceBoneAliases;
    CandidateController->SharedSourceMorphAliases=Rendered->SourceMorphAliases;
    CandidateController->SharedSourceSegmentLengths=Rendered->SourceSegmentLengths;
    CandidateController->SetNativeAssetAuthority(CandidateLease.Get());
    // The canonical character identity is attached to the reusable controller
    // BEFORE any Version/wardrobe-specific skeletal parts are installed.
    // A privacy wardrobe or alternate Version never becomes another identity.
    if (!CandidateController->BindCanonicalCharacter(Definition->IdentityId))
        return AppearanceError(Error, TEXT("Original shared motion cannot bind this canonical character identity."));
    CandidateController->bUseIdenticalTopologyLeaderPose = !bIndependent && Rendered->bUseIdenticalTopologyLeaderPose;
    // One gameplay action drives every compatible original rest-pose cohort.
    // Mixed authentic source-part skeletons are NOT silently copied/retargeted.
    CandidateController->bGroupPartsByReferencePose = !bIndependent && !Rendered->bUseIdenticalTopologyLeaderPose;
    CandidateController->bPhaseLockIndependentParts = true;
    CandidateController->bPermitAuthoritativeRootMotion = false;
    Owner->AddInstanceComponent(CandidateController);
    CandidateController->RegisterComponent();
    if (!StillOwned() || !IsValid(CandidateController) || !CandidateController->IsRegistered())
        return AppearanceError(Error,TEXT("Appearance lifetime changed during native controller registration."));
    for (int32 I=0;I<Candidates.Num();++I)
    {
        const auto& Part=Rendered->Parts[I];
        if (Part.bUsePartSourceRig && !CandidateController->ConfigurePartSourceRig(Candidates[I],Part.PartSourceBoneAliases,
            Part.PartSourceSegmentLengths,Part.ExcludedSourceTracks,Error)) return false;
    }
    if (!CandidateController->IsRegistered() ||
        !CandidateController->BindNativeRigAndParts(
            Rendered->RigProfile, Rendered->AnatomyProfile,
            Rendered->OutfitProfile, Rendered->Capabilities, Candidates))
        return AppearanceError(Error, TEXT("Shared motion registration rejected the hidden native candidate parts."));
    }
    if (!StillOwned() || !IsValid(CandidateController) ||
        (!bAdopting && !FOGNativeCharacterSurface::Stage(*Rendered,*CandidateController,bSfw,Surface,Error))) return false;
    if (!bPreparing && Binding && Surface)
    {
        auto* Store=IsValid(Core)?Core->GetWorldStore():nullptr;
        if (!Store || !Surface->Observe(*CandidateController,*Store,Core->GetCanonicalWorldTick(),
            Binding->Manifestation,Binding->ContractOwner,Binding->Identity,Binding->Version,bSfw,false,Error) ||
            !StillOwned()) return false;
    }
    if (bPreparing)
    {
        // External components without an inventory projection require their
        // own detach transaction; never orphan one as a side effect of a form.
        for (USkeletalMeshComponent* Old:ActiveParts) if (IsValid(Old))
            for (auto* Child:Old->GetAttachChildren())
                if (IsValid(Child) && !OwnsNativeAccessory(Child) &&
                    !ActiveParts.ContainsByPredicate([&](const auto& P){return P.Get()==Child;}))
                    return AppearanceError(Error,TEXT("Resolve external attachments before changing Version."));
        if (!StillOwned() || !HasCompleteNativeAppearance() || !CandidateLease->ValidateResidency(Error) ||
            !MatchesNativeAssembly(Definition,*Rendered,CandidateController,Parent,true,true,Surface.Get()))
            return AppearanceError(Error,TEXT("Hidden Version preparation could not retain both exact bodies."));
        Stage->Source=MoveTemp(CandidateLease);
        Stage->Target=MoveTemp(PinnedDefinition);
        Stage->Library=MoveTemp(Library);
        Stage->Controller.Reset(CandidateController);
        Stage->Articulation=Dynamics;
        Stage->Detail=Detail;
        Stage->Surface=Surface;
        for (auto* Part:Candidates) Stage->Parts.Emplace(Part);
        Stage->Parent=Parent;
        Stage->Requested=Wardrobe; Stage->Rendered=Rendered->WardrobeId;
        Stage->SourceSerial=Attempt; Stage->RigRevision=CandidateController->GetNativeRigRevision();
        Stage->bSafe=bSfw; Stage->bReady=true;
        bPublished=true; // Ownership transferred to Stage, not to the actor's public presentation.
        return Stage->IsIntact(*this,Error);
    }

    UOGSharedPoseAdaptationReceiver* PoseReceiver=nullptr;
    TArray<UOGSharedPoseAdaptationReceiver*> PoseReceivers; Owner->GetComponents(PoseReceivers);
    for (auto* Receiver:PoseReceivers) if (IsValid(Receiver) && Receiver->bActive && Receiver->Controller.Get()==ActiveMotionController.Get())
    {
        if (PoseReceiver) return AppearanceError(Error,TEXT("Multiple live native pose adaptation owners."));
        PoseReceiver=Receiver;
    }
    TArray<UOGSharedPoseAdaptationReceiver::FPart> PoseHandoff;
    if (PoseReceiver)
    {
        if (!Binding || PoseReceiver->BoundContext.EntityId!=Binding->Manifestation)
            return AppearanceError(Error,TEXT("The native pose adaptation belongs to a different canonical entity."));
        if (!PoseReceiver->StageNativeHandoff(ActiveMotionController.Get(),CandidateController,PoseHandoff,Error)) return false;
        // A hidden staged controller has no published adaptation receiver yet.
        // Do not infer leader/follower compatibility from that absence.
        CandidateController->bUseIdenticalTopologyLeaderPose=false;
        CandidateController->bGroupPartsByReferencePose=false;
    }
    FString ContinuityStatus; bool bResumed=false;
    const bool SameProjection=Binding && bOwnedBound && OwnedBinding.Manifestation==Binding->Manifestation &&
        OwnedBinding.Identity==Binding->Identity && OwnedBinding.Ruler==Binding->Ruler &&
        OwnedBinding.ContractOwner==Binding->ContractOwner;
    const bool SamePreview=!Binding && bPreviewInitialized && ActiveDefinition && ActiveDefinition->IdentityId==Definition->IdentityId;
    if (bAdopting)
    {
        if (!Stage->bMotionPrepared || !Stage->CheckMotion(*this,Error)) return false;
        ContinuityStatus=Stage->Continuity;
    }
    // An isolated preview has no in-world continuity owner. Its stage must
    // select the new wardrobe's own surface cue, not inherit a prior reveal.
    else if ((SameProjection || SamePreview) && !bCanonicalWithheld && !bPrivacyWithheld &&
        PhysicalAppearance(*Owner) &&
        IsValid(ActiveMotionController.Get()) && bSfw==bSfwPresentation)
    {
        if (CandidateController->StagePresentationContinuity(*ActiveMotionController,bResumed,ContinuityStatus))
            ContinuityStatus=bResumed?TEXT("Original motion and source phase retained."):TEXT("No active presentation to transfer.");
        // Ineligible or incompatible source is an explicit interruption, not
        // a substitute clip. Gameplay/scene owners retain their recovery path.
    }
    else ContinuityStatus=TEXT("New identity projection or privacy presentation; prior playback not transferred.");

    // Loading/registering can invoke engine callbacks. Recheck canonical truth before publishing.
    if (!StillOwned() || !IsValid(Owner) || Owner->IsActorBeingDestroyed() || !IsValid(Parent) || !Parent->IsRegistered() ||
        !IsValid(CandidateController) || !CandidateController->IsRegistered())
        return AppearanceError(Error, TEXT("Appearance owner/attachment disappeared during preparation."));
    for (int32 Index = 0; Index < Candidates.Num(); ++Index)
        if (!IsValid(Candidates[Index]) || !Candidates[Index]->IsRegistered() ||
            Candidates[Index]->GetSkeletalMeshAsset() != Meshes[Index].Get())
            return AppearanceError(Error, TEXT("A prepared native part disappeared before publication."));
    for (USkeletalMeshComponent* Body : Bodies)
        if (!IsValid(Body) || !Body->IsRegistered())
            return AppearanceError(Error, TEXT("An authored replaced body disappeared before publication."));
    if (Binding)
    {
        FName Saved;
        if (!ReadCanonicalWardrobe(*Binding, Definition, Saved, Core, Error)) return false;
        if (Saved != Wardrobe)
            return AppearanceError(Error, TEXT("Canonical wardrobe changed during native candidate preparation."));
    }

    if (!StillOwned())
        return AppearanceError(Error,TEXT("Canonical content authority changed during appearance preparation."));
    if (!CandidateLease->ValidateResidency(Error)) return false;

    // Preserve only existing real native attachments with an exact stable part
    // and socket on the same projection. An unsupported body-dependent slot
    // must be resolved by its canonical owner; we do not move or create items.
    struct FAttachmentHandoff
    {
        TWeakObjectPtr<USceneComponent> Child;
        TWeakObjectPtr<USkeletalMeshComponent> From,To;
        FName Socket; FTransform Relative;
    };
    TArray<FAttachmentHandoff> Transfers;
    for (int32 I=0;I<ActiveParts.Num();++I)
    {
        auto* Old=ActiveParts[I].Get(); if (!IsValid(Old)) continue;
        for (USceneComponent* Child:Old->GetAttachChildren())
        {
            if (!IsValid(Child) || ActiveParts.ContainsByPredicate([&](const auto& Managed){return Managed.Get()==Child;})) continue;
            // These are derived from item claims, never borrowed across bodies.
            if (OwnsNativeAccessory(Child)) continue;
            if ((!SameProjection && !SamePreview) || bSfw!=bSfwPresentation || bPrivacyWithheld || bCanonicalWithheld ||
                !ActiveWardrobeContract.Parts.IsValidIndex(I) ||
                !Child->IsRegistered() || Child->GetWorld()!=GetWorld())
                return AppearanceError(Error,TEXT("An existing native attachment belongs to an unresolved physical projection."));
            const FName Id=ActiveWardrobeContract.Parts[I].PartId,Socket=Child->GetAttachSocketName();
            const int32 Target=Rendered->Parts.IndexOfByPredicate([&](const auto& Part){return Part.PartId==Id;});
            auto* Next=Candidates.IsValidIndex(Target)?Candidates[Target]:nullptr;
            if (!IsValid(Next) || (!Socket.IsNone() && !OGNativeAttachment::Live(Next,Socket)))
                return AppearanceError(Error,TEXT("The replacement body has no exact supported native attachment; resolve the canonical slot first."));
            if (auto* Primitive=Cast<UPrimitiveComponent>(Child); Primitive && Primitive->IsSimulatingPhysics())
                return AppearanceError(Error,TEXT("A simulated attachment requires an explicit physical transition boundary."));
            Transfers.Add({Child,Old,Next,Socket,Child->GetRelativeTransform()});
        }
    }
    int32 Transferred=0;
    bool bAttachmentPublication=false;
    ON_SCOPE_EXIT
    {
        if (!bAttachmentPublication)
            for (int32 I=Transferred-1;I>=0;--I)
            {
                const auto& T=Transfers[I];
                // Never seize a child deliberately reparented by a nested owner.
                if (auto* Child=T.Child.Get(); Child && T.From.IsValid() &&
                    (!Child->GetAttachParent() || Child->GetAttachParent()==T.To.Get() || Child->GetAttachParent()==T.From.Get()))
                {
                    if (!Child->AttachToComponent(T.From.Get(),FAttachmentTransformRules::KeepRelativeTransform,T.Socket) ||
                        !T.Child.IsValid() || !T.From.IsValid() || Child->GetAttachParent()!=T.From.Get())
                        Error+=TEXT(" Native attachment rollback could not restore its original parent.");
                    else Child->SetRelativeTransform(T.Relative);
                }
            }
    };
    for (const auto& T:Transfers)
    {
        auto* Child=T.Child.Get(); auto* From=T.From.Get(); auto* To=T.To.Get();
        if (!StillOwned() || !Child || !From || !To || Child->GetAttachParent()!=From || Child->GetAttachSocketName()!=T.Socket ||
            !Child->GetRelativeTransform().Equals(T.Relative))
            return AppearanceError(Error,TEXT("Native attachment changed before physical publication."));
        ++Transferred;
        if (!Child->AttachToComponent(To,FAttachmentTransformRules::KeepRelativeTransform,T.Socket) ||
            !T.Child.IsValid() || !T.To.IsValid() || Child->GetAttachParent()!=To)
            return AppearanceError(Error,TEXT("Native attachment reconstruction failed; restoring the prior parent."));
        Child->SetRelativeTransform(T.Relative);
    }
    if (Binding)
    {
        FName Saved;
        if (!ReadCanonicalWardrobe(*Binding,Definition,Saved,Core,Error) || Saved!=Wardrobe)
            return AppearanceError(Error,TEXT("Canonical physical presentation changed during attachment reconstruction."));
    }
    if (!StillOwned() || !CandidateLease->ValidateResidency(Error) ||
        !MatchesNativeAssembly(Definition,*Rendered,CandidateController,Parent,Binding!=nullptr,true,Surface.Get()))
        return AppearanceError(Error,TEXT("The staged appearance lost its exact source, assembly or lifetime."));
    for (int32 I=0;I<Candidates.Num();++I)
        if (CandidateController->GetNativeParts()[I].Get()!=Candidates[I] || Candidates[I]->GetSkeletalMeshAsset()!=Meshes[I].Get())
            return AppearanceError(Error,TEXT("A callback replaced the staged physical body."));
    for (const auto& Transfer:Transfers)
    {
        auto* Child=Transfer.Child.Get(); auto* To=Transfer.To.Get();
        if (!To || !Child || !Child->IsRegistered() || !Transfer.From.IsValid() || Child->GetAttachParent()!=To ||
            Child->GetAttachSocketName()!=Transfer.Socket || !Child->GetRelativeTransform().Equals(Transfer.Relative) ||
            (!Transfer.Socket.IsNone() && !OGNativeAttachment::Live(To,Transfer.Socket)))
            return AppearanceError(Error,TEXT("The staged native attachment changed before publication."));
    }
    for (const auto& Old:ActiveParts) if (IsValid(Old.Get()))
        for (USceneComponent* Child:Old->GetAttachChildren())
            if (IsValid(Child) && !OwnsNativeAccessory(Child) &&
                !ActiveParts.ContainsByPredicate([&](const auto& Part){return Part.Get()==Child;}))
                return AppearanceError(Error,TEXT("An external attachment arrived during body handoff."));
    // Use the existing constitution receiver as the single native part-presence
    // authority. The old and new assemblies coexist only while the latter is hidden.
    UOGCharacterConstitutionReceiver* Constitution=nullptr;
    TArray<UOGCharacterConstitutionReceiver*> Receivers; Owner->GetComponents(Receivers);
    for (auto* Receiver:Receivers) if (IsValid(Receiver) && Receiver->IsConstitutionActive() && Receiver->HasNativeParts())
    {
        if (Constitution) return AppearanceError(Error,TEXT("Multiple active native constitution owners."));
        Constitution=Receiver;
    }
    UOGCharacterConstitutionReceiver::FNativePartHandoff ConstitutionHandoff;
    if (Constitution)
    {
        if (!Binding) return AppearanceError(Error,TEXT("A preview cannot replace a live canonical anatomy binding."));
        TSet<UPrimitiveComponent*> Retiring;
        for (USkeletalMeshComponent* Previous:ActiveParts) if (IsValid(Previous)) Retiring.Add(Previous);
        for (auto* Body:Bodies) Retiring.Add(Body);
        TMap<UPrimitiveComponent*,ECollisionEnabled::Type> CandidateCollision;
        for (int32 I=0;I<Candidates.Num();++I) CandidateCollision.Add(Candidates[I],
            bPhysical?FOGNativeArticulation::Collision(Rendered->Parts[I]):ECollisionEnabled::NoCollision);
        if (!Constitution->StageNativePartHandoff(Binding->Manifestation,Retiring,CandidateCollision,ConstitutionHandoff,Error) ||
            !Constitution->ValidateNativePartHandoff(ConstitutionHandoff,Error)) return false;
        for (const auto& Transfer:Transfers)
            for (const auto& Target:ConstitutionHandoff.Parts)
                if (Target.Component.Get()==Transfer.To.Get() && (Target.bWithheld || !Target.bVisible ||
                    !ConstitutionHandoff.Projection.PresentParts.Contains(Target.Id)))
                    return AppearanceError(Error,TEXT("The committed body has no present part for the retained attachment."));
    }
    if (PoseReceiver && (!IsValid(PoseReceiver) || !PoseReceiver->ValidateNativeHandoff(ActiveMotionController.Get(),CandidateController,PoseHandoff,Error))) return false;
    TWeakObjectPtr<UOGInteractionParticipantComponent> Participant;
    TArray<UOGInteractionParticipantComponent*> Participants;
    Owner->GetComponents(Participants);
    for (auto* Existing:Participants)
    {
        if (!IsValid(Existing) || !Existing->GetBoundCanonicalEntityId().IsValid()) continue;
        if (!Binding || Existing->GetBoundCanonicalEntityId()!=Binding->Manifestation || Participant.IsValid())
            return AppearanceError(Error,TEXT("Another participant owns this Actor's native body."));
        Participant=Existing;
    }
    if (!StillOwned()) return AppearanceError(Error,TEXT("The staged appearance lost its publication boundary."));
    // The replacement is structurally ready. A changed canonical profile
    // will reacquire its ordinary receivers only after old parts retire.
    if (bAdopting) Stage->CaptureAccessoryContinuity(*this,*Rendered);
    if (ActiveDetail) ActiveDetail->Release();
    if (ActiveArticulation) ActiveArticulation->Stop();
    ClearNativeEquipment();
    if (!StillOwned()) return AppearanceError(Error,TEXT("The retiring body was released during accessory shutdown."));
    if (IsValid(ActiveMotionController.Get()))
    {
        RemoveTickPrerequisiteComponent(ActiveMotionController.Get());
        ActiveMotionController->RetireAppearance();
    }
    if (!StillOwned()) return AppearanceError(Error,TEXT("The retiring body was released during motion shutdown."));
    StopCanonicalObservation();
    TArray<TObjectPtr<USkeletalMeshComponent>> PreviousParts = MoveTemp(ActiveParts);
    UOGSharedMotionControllerComponent* PreviousController = ActiveMotionController.Get();
    for (USkeletalMeshComponent* Previous : PreviousParts)
    {
        if (!IsValid(Previous)) continue;
        Previous->SetCollisionEnabled(ECollisionEnabled::NoCollision);
        Previous->SetVisibility(false, false);
        Previous->SetHiddenInGame(true, false);
    }
    for (USkeletalMeshComponent* Body : Bodies)
    {
        if (!ReplacedBodyVisibility.ContainsByPredicate(
            [Body](const FBodyVisibility& Entry) { return Entry.Component.Get() == Body; }))
        {
            FBodyVisibility Saved;
            Saved.Component = Body;
            Saved.bVisible = Body->GetVisibleFlag();
            Saved.bHiddenInGame = Body->bHiddenInGame;
            Saved.Collision = Body->GetCollisionEnabled();
            ReplacedBodyVisibility.Add(Saved);
        }
        Body->SetCollisionEnabled(ECollisionEnabled::NoCollision);
        Body->SetVisibility(false, false);
        Body->SetHiddenInGame(true, false);
    }
    auto PreviousLease=MoveTemp(ActiveDefinitionLease);
    ActiveDefinitionLease=MoveTemp(CandidateLease);
    ActiveDefinition = Definition;
    ActiveAttachmentParent=Parent;
    ActiveWardrobeContract = *Rendered;
    ActiveClothEnabled.Init(false,Rendered->Parts.Num());
    ActiveClothLevel.Init(INDEX_NONE,Rendered->Parts.Num());
    ActiveDetail=MoveTemp(Detail);
    ActiveArticulation=MoveTemp(Dynamics);
    ActiveSurface=MoveTemp(Surface);
    for (USkeletalMeshComponent* Candidate : Candidates) ActiveParts.Add(Candidate);
    ActiveMotionController = CandidateController;
    MotionContinuityStatus=MoveTemp(ContinuityStatus);
    RequestedWardrobe = Wardrobe;
    RenderedWardrobe = Rendered->WardrobeId;
    bSfwPresentation = bSfw;
    bPrivacyWithheld=false; bCanonicalWithheld=false;
    OwnedBinding = Binding ? *Binding : FOwnedBinding();
    bOwnedBound = Binding != nullptr;
    bPreviewInitialized = !bOwnedBound;
    CanonicalRefreshElapsedSeconds = 0.f;
    BoundCore = Core;
    if (Core) Core->OnCanonicalRuntimeReleasing.AddUObject(this, &UOGCharacterAppearanceComponent::HandleCanonicalRuntimeReleasing);
    if (Binding && Core)
    {
        CanonicalEntityFeed=Core->GetEntityEventFeed(Binding->Manifestation);
        if (CanonicalEntityFeed)
            EntityFeedHandle=CanonicalEntityFeed->AddUObject(this,&ThisClass::HandleManifestationCommitted);
    }
    // Transport owners rebind their transient performance at the current
    // sample after publication. No prior rig target survives by pointer.
    InvalidateExpressionFrames(true);
    // Preserve only semantics actually authored on the new exact rendered wardrobe.
    for (auto It = SemanticWeights.CreateIterator(); It; ++It)
        if (!Rendered->Expressions.ContainsByPredicate(
            [&It](const FOGCharacterSemanticExpression& Entry) { return Entry.Semantic == It.Key(); })) It.RemoveCurrent();
    AddTickPrerequisiteComponent(CandidateController);
    for (USkeletalMeshComponent* Candidate : Candidates) Candidate->AddTickPrerequisiteComponent(this);
    ApplyExpressionWeights();
    SetComponentTickEnabled(bOwnedBound || bPreviewInitialized || !SemanticWeights.IsEmpty());
    if (Constitution) Constitution->CommitNativePartHandoff(MoveTemp(ConstitutionHandoff));
    if (PoseReceiver)
    {
        TSet<USceneComponent*> Retiring;
        for (USkeletalMeshComponent* Previous:PreviousParts) if (IsValid(Previous)) Retiring.Add(Previous);
        for (auto* Body:Bodies) Retiring.Add(Body);
        PoseReceiver->CommitNativeHandoff(CandidateController,MoveTemp(PoseHandoff),Retiring);
    }
    for (int32 I=0;I<Candidates.Num();++I)
    {
        auto* Candidate=Candidates[I]; bool bVisible=true;
        ECollisionEnabled::Type Collision=bPhysical?FOGNativeArticulation::Collision(Rendered->Parts[I]):ECollisionEnabled::NoCollision;
        if (Constitution) Constitution->GetNativePartPublication(Candidate,bVisible,Collision);
        Candidate->SetCollisionEnabled(Collision);
        Candidate->SetHiddenInGame(false, false);
        Candidate->SetVisibility(bVisible, false);
    }
    bAttachmentPublication=true;
    bPublished = true;
    if (ActiveDetail)
        ActiveDetail->Update(ActiveParts,Core?Core->GetPerformanceTelemetry():FOGPerformanceTelemetrySnapshot(),0.f,false);
    UpdateNativeCloth();
    DestroyAppearanceComponent(PreviousController);
    for (USkeletalMeshComponent* Previous : PreviousParts) DestroyAppearanceComponent(Previous);
    PreviousLease.Reset();
    if (!StillOwned() || ActiveMotionController.Get()!=CandidateController || !IsValid(CandidateController))
        return AppearanceError(Error,TEXT("The replacement appearance was released before the handoff completed."));
    // At a committed Version boundary the old systems cannot be re-used or
    // rolled back. Compose against the real new parts, not the previous body
    // or two same-tag assemblies. A failed acquisition stays non-playable and
    // non-colliding until the same canonical selector succeeds on a later tick.
    if (Binding && (bRecomposeSystems || Participant.IsValid()))
    {
        auto* Systems=SuspendedSystems.Get();
        FName Saved;
        const bool bRigCurrent=!Participant.IsValid() || Participant->AcceptOwnedRig(*this,Binding->Manifestation,Error);
        const bool bComposed=bRigCurrent && (!bRecomposeSystems || (Systems && Systems->GetOwner()==Owner &&
            Systems->CanonicalEntityId==Binding->Manifestation && Systems->bAutoRefreshEnabled &&
            Systems->BindCanonicalEntity(Binding->Manifestation,Error)));
        if (!bComposed || !StillOwned() || !ReadCanonicalWardrobe(*Binding,Definition,Saved,Core,Error) ||
            Saved!=Wardrobe || !StillOwned() || !HasCompleteNativeAppearance())
        {
            if (Error.IsEmpty()) Error=TEXT("The replacement body has not acquired its matching native composition.");
            FString Withdrawal;
            if (Current() && !SuspendCanonicalAppearance(Withdrawal) && !Withdrawal.IsEmpty()) Error+=TEXT(" ")+Withdrawal;
            return false;
        }
        SuspendedSystems.Reset(); bRecomposeSystems=false;
    }
    if (Binding && !UpdateNativeArticulation(0.f,Error))
    {
        FString Withdrawal;
        if (Current()) SuspendCanonicalAppearance(Withdrawal);
        return false;
    }
    if (bAdopting && (!Stage->PublishMotion(*this,Error) || !AdoptPreparedAccessories(*Stage,Error)))
    {
        FString Withdrawal;
        if (Current()) SuspendCanonicalAppearance(Withdrawal);
        return false;
    }
    if (Binding) RefreshNativeEquipment();
    if (!StillOwned()) return AppearanceError(Error,TEXT("The published body was released during accessory preparation."));
    return true;
}

bool UOGCharacterAppearanceComponent::ReadPublishedCameraBounds(FBox& Out) const
{
    Out=FBox(ForceInit);
    if (!IsInGameThread() || !IsValid(this) || !IsRegistered() || bInstalling || bRefreshing || bReleasing ||
        bPrivacyWithheld || bCanonicalWithheld || bRefreshRequested || (!bOwnedBound && !bPreviewInitialized) ||
        !ActiveDefinitionLease) return false;
    // The physical mount witness is a callback. Retain neither an actor nor
    // a pointer into the part array across a possible withdrawal.
    const uint64 Before=PublicationSerial;
    FString Error;
    if (!ActiveDefinitionLease->ValidateResidency(Error) || Before!=PublicationSerial || bReleasing ||
        bCanonicalWithheld || bPrivacyWithheld || bRefreshRequested) return false;
    const auto* Owner=GetOwner();
    const auto* Parent=ActiveAttachmentParent.Get();
    const auto* Motion=ActiveMotionController.Get();
    if (!IsValid(Owner) || Owner->IsActorBeingDestroyed() || Owner->IsHidden() || !Parent ||
        !Parent->IsRegistered() || Parent->GetOwner()!=Owner ||
        !IsValid(ActiveDefinition.Get()) || !IsValid(Motion) || !Motion->IsRegistered() ||
        Motion->GetOwner()!=Owner || Motion->bAppearanceRetired || Motion->GetNativeParts()!=ActiveParts ||
        ActiveParts.IsEmpty() || ActiveParts.Num()!=ActiveWardrobeContract.ExpectedPartCount ||
        ActiveParts.Num()!=ActiveWardrobeContract.Parts.Num() || ActiveWardrobeContract.WardrobeId!=RenderedWardrobe ||
        (bOwnedBound && (!BoundCore.IsValid() || ActiveDefinition->IdentityId!=OwnedBinding.Identity ||
            ActiveDefinition->VersionId!=OwnedBinding.Version))) return false;
    FBox Visible(ForceInit);
    for (int32 I=0;I<ActiveParts.Num();++I)
    {
        const auto* Part=ActiveParts[I].Get();
        const auto& Source=ActiveWardrobeContract.Parts[I];
        if (!IsValid(Part) || Part->GetOwner()!=Owner || !Part->IsRegistered() ||
            Part->GetWorld()!=Owner->GetWorld() || !Part->IsAttachedTo(Parent) ||
            !Part->GetComponentTransform().IsValid() || !IsValid(Part->GetSkeletalMeshAsset()) ||
            Part->GetSkeletalMeshAsset()!=Source.Mesh.Get()) return false;
        if (!Part->IsVisible() || Part->bHiddenInGame) continue;
        const auto& Bounds=Part->Bounds;
        if (!Bounds.Origin.IsFinite() || !Bounds.BoxExtent.IsFinite() || Bounds.BoxExtent.GetMin()<0. ||
            Bounds.BoxExtent.GetMax()<=0. || !FMath::IsFinite(Bounds.SphereRadius) || Bounds.SphereRadius<=0.) return false;
        Visible+=Bounds.GetBox();
    }
    if (!Visible.IsValid || !Visible.Min.IsFinite() || !Visible.Max.IsFinite() || Before!=PublicationSerial) return false;
    Out=Visible;
    return true;
}

bool UOGCharacterAppearanceComponent::HasCompleteNativeAppearance() const
{
    if (bPrivacyWithheld || bCanonicalWithheld || bReleasing) return false;
    FString ResidencyError;
    if (!ActiveDefinitionLease || !ActiveDefinitionLease->ValidateResidency(ResidencyError)) return false;
    if (!IsValid(ActiveMotionController.Get()) || ActiveMotionController->bAppearanceRetired ||
        ActiveMotionController->GetNativeParts()!=ActiveParts) return false;
    return MatchesNativeAssembly(ActiveDefinition.Get(),ActiveWardrobeContract,ActiveMotionController.Get(),
        ActiveAttachmentParent.Get(),bOwnedBound,false,ActiveSurface.Get());
}

bool UOGCharacterAppearanceComponent::MatchesNativeAssembly(const UOGCharacterAppearanceDefinition* Definition,
    const FOGCharacterAppearanceWardrobe& Wardrobe,const UOGSharedMotionControllerComponent* Motion,
    const USceneComponent* Parent,bool bOwned,bool bHidden,const FOGNativeCharacterSurface* Surface) const
{
    const auto* Owner=GetOwner();
    if (!IsValid(Owner) || Owner->IsActorBeingDestroyed() || !IsValid(Parent) ||
        !Parent->IsRegistered() || Parent->GetOwner()!=Owner ||
        (AttachmentComponentName.IsNone()?Parent!=Owner->GetRootComponent():Parent->GetFName()!=AttachmentComponentName) ||
        !IsValid(Definition) || !IsValid(Motion) || !Motion->IsRegistered() || Motion->GetOwner()!=Owner ||
        !FOGNativeCharacterSurface::Matches(Surface,Wardrobe,*Motion) ||
        Motion->BoundCharacterIdentity!=Definition->IdentityId || Motion->RigProfile!=Wardrobe.RigProfile ||
        Motion->AnatomyProfile!=Wardrobe.AnatomyProfile || Motion->OutfitProfile!=Wardrobe.OutfitProfile ||
        Motion->Capabilities!=Wardrobe.Capabilities || Motion->bPermitAuthoritativeRootMotion ||
        Motion->SharedLibrary.ToSoftObjectPath()!=Definition->SharedMotionLibrary.ToSoftObjectPath() ||
        Motion->SharedSourceBoneAliases.Num()!=Wardrobe.SourceBoneAliases.Num() ||
        Motion->SharedSourceMorphAliases.Num()!=Wardrobe.SourceMorphAliases.Num() ||
        Motion->SharedSourceSegmentLengths.Num()!=Wardrobe.SourceSegmentLengths.Num()) return false;
    const auto& Parts=Motion->GetNativeParts();
    if (Wardrobe.ExpectedPartCount<=0 || Parts.Num()!=Wardrobe.ExpectedPartCount || Parts.Num()!=Wardrobe.Parts.Num()) return false;
    TArray<UOGCharacterConstitutionReceiver*> Receivers;
    if (!bHidden) Owner->GetComponents(Receivers);
    for (const auto& Pair:Wardrobe.SourceBoneAliases)
    {
        const auto* Native=Motion->SharedSourceBoneAliases.Find(Pair.Key);
        if (!Native || *Native!=Pair.Value) return false;
    }
    for (const auto& Pair:Wardrobe.SourceMorphAliases)
        if (Motion->ResolveSourceMorph(Pair.Key)!=Pair.Value) return false;
    for (const auto& Pair:Wardrobe.SourceSegmentLengths)
    {
        const auto* Length=Motion->SharedSourceSegmentLengths.Find(Pair.Key);
        if (!Length || *Length!=Pair.Value) return false;
    }
    for (int32 Index = 0; Index < Parts.Num(); ++Index)
    {
        const USkeletalMeshComponent* Component = Parts[Index].Get();
        const USkeletalMesh* Mesh = IsValid(Component) ? Component->GetSkeletalMeshAsset() : nullptr;
        const FOGCharacterAppearancePart& Part = Wardrobe.Parts[Index];
        if (!Mesh || !Component->IsRegistered() || Component->GetOwner()!=Owner ||
            Component->GetGenerateOverlapEvents() ||
            (Component->IsSimulatingPhysics() && (bHidden || !OwnsArticulatedPart(Component))) ||
            !Component->GetRelativeTransform().Equals(Part.ComponentTransform) ||
            Component->GetAttachSocketName()!=Part.ParentSocket ||
            (Part.ParentPartId.IsNone() && Component->GetAttachParent()!=Parent) ||
            (Part.bRequireNativeCloth && Mesh->GetMeshClothingAssets().IsEmpty()) ||
            Mesh->GetPathName() != Part.Mesh.ToSoftObjectPath().ToString() ||
            !Mesh->GetSkeleton() || Mesh->GetSkeleton()->GetPathName() != Part.NativeSkeleton.ToSoftObjectPath().ToString() ||
            !MatchesRig(Mesh->GetRefSkeleton(), Part) || !MatchesRig(Mesh->GetSkeleton()->GetReferenceSkeleton(), Part) ||
            Mesh->GetMorphTargets().Num() != Part.MorphTargets.Num()) return false;
        if (!Part.ParentPartId.IsNone())
        {
            const int32 ParentIndex=Wardrobe.Parts.IndexOfByPredicate([&](const auto& P){return P.PartId==Part.ParentPartId;});
            if (ParentIndex<0 || ParentIndex>=Index || Component->GetAttachParent()!=Parts[ParentIndex].Get() ||
                (!Part.ParentSocket.IsNone() && !OGNativeAttachment::Exists(Parts[ParentIndex].Get(),Part.ParentSocket))) return false;
        }
        for (const auto& Pair:Part.MaterialOverrides)
        {
            const int32 Slot=Component->GetMaterialIndex(Pair.Key);
            const auto* Material=Slot==INDEX_NONE?nullptr:Component->GetMaterial(Slot);
            if (!Material || (Material->GetPathName()!=Pair.Value.ToSoftObjectPath().ToString() &&
                (!Surface || !Surface->Owns(*Component,Slot,Pair.Value.ToSoftObjectPath())))) return false;
        }
        if (!Part.PhysicsAsset.IsNull() && (!Component->GetPhysicsAsset() ||
            Component->GetPhysicsAsset()->GetPathName()!=Part.PhysicsAsset.ToSoftObjectPath().ToString())) return false;
        const bool bQueries=bOwned && PhysicalAppearance(*Owner) && !Part.QueryBlockingChannels.IsEmpty();
        bool bVisible=true, bConstitutionOwned=false;
        ECollisionEnabled::Type ExpectedCollision=bQueries?FOGNativeArticulation::Collision(Part):ECollisionEnabled::NoCollision;
        if (bHidden)
        {
            if (Component->GetVisibleFlag() || !Component->bHiddenInGame) return false;
            ExpectedCollision=ECollisionEnabled::NoCollision;
        }
        for (const auto* Receiver:Receivers) if (IsValid(Receiver) && Receiver->GetNativePartPublication(Component,bVisible,ExpectedCollision))
        { if (bConstitutionOwned) return false; bConstitutionOwned=true; }
        if (Component->GetCollisionEnabled()!=ExpectedCollision || (bConstitutionOwned && Component->GetVisibleFlag()!=bVisible)) return false;
        if (bQueries)
        {
            if (Component->GetCollisionObjectType()!=Part.QueryObjectType.GetValue()) return false;
            for (int32 C=0;C<ECC_MAX;++C)
            {
                const auto Channel=static_cast<ECollisionChannel>(C);
                if (Component->GetCollisionResponseToChannel(Channel)!=(Part.QueryBlockingChannels.Contains(Channel)?ECR_Block:ECR_Ignore)) return false;
            }
        }
        if (Motion->HasPartSourceRig(Component)!=Part.bUsePartSourceRig) return false;
        if (Part.bUsePartSourceRig)
        {
            const auto& Aliases=Motion->PartSourceAliases(Component);
            const auto& Lengths=Motion->PartSourceLengths(Component);
            const auto* Excluded=Motion->PartExcludedTracks(Component);
            if (!Excluded || *Excluded!=Part.ExcludedSourceTracks || Aliases.Num()!=Part.PartSourceBoneAliases.Num() ||
                Lengths.Num()!=Part.PartSourceSegmentLengths.Num()) return false;
            for (const auto& Pair:Part.PartSourceBoneAliases) if (!Aliases.Contains(Pair.Key) || Aliases.FindChecked(Pair.Key)!=Pair.Value) return false;
            for (const auto& Pair:Part.PartSourceSegmentLengths) if (!Lengths.Contains(Pair.Key) || Lengths.FindChecked(Pair.Key)!=Pair.Value) return false;
        }
        for (FName Tag:Part.MotionTags) if (!Component->ComponentHasTag(Tag)) return false;
        for (FName Morph : Part.MorphTargets)
            if (!Mesh->FindMorphTarget(Morph)) return false;
    }
    return true;
}

bool UOGCharacterAppearanceComponent::ValidateCurrentBinding(FString& Error) const
{
    if (!HasCompleteNativeAppearance())
        return AppearanceError(Error, TEXT("No complete active native appearance."));
    if (!bOwnedBound) return bPreviewInitialized;
    FName Saved;
    UOGGameCoreSubsystem* Core = nullptr;
    if (!ReadCanonicalWardrobe(OwnedBinding, ActiveDefinition.Get(), Saved, Core, Error)) return false;
    if (Saved != RequestedWardrobe || Core != BoundCore.Get())
        return AppearanceError(Error, TEXT("Canonical presentation changed; rebind/apply its saved wardrobe first."));
    return true;
}

bool UOGCharacterAppearanceComponent::SetSemanticExpression(FName Semantic, float Weight, FString& Error)
{
    Error.Reset();
    if (!IsInGameThread() || bInstalling || !FMath::IsFinite(Weight) || Weight < 0.f || Weight > 1.f)
        return AppearanceError(Error, TEXT("Expression requires a finite normalized weight and non-reentrant game thread."));
    if (!ValidateCurrentBinding(Error)) return false;
    const FOGCharacterSemanticExpression* Expression = ActiveWardrobeContract.Expressions.FindByPredicate(
        [Semantic](const FOGCharacterSemanticExpression& Entry) { return Entry.Semantic == Semantic; });
    if (!Expression) return AppearanceError(Error, TEXT("Semantic expression was not authored for the rendered wardrobe."));
    for (const FOGCharacterExpressionMorph& Morph : Expression->Morphs)
    {
        const int32 Index = ActiveWardrobeContract.Parts.IndexOfByPredicate(
            [&Morph](const FOGCharacterAppearancePart& Part) { return Part.PartId == Morph.PartId; });
        if (!ActiveParts.IsValidIndex(Index) || !IsValid(ActiveParts[Index].Get()) ||
            !ActiveParts[Index]->GetSkeletalMeshAsset() || !ActiveParts[Index]->GetSkeletalMeshAsset()->FindMorphTarget(Morph.Morph))
            return AppearanceError(Error, TEXT("An exact rendered part/morph binding disappeared; expression was not changed."));
    }
    if (Weight>0) SemanticWeights.Add(Semantic, Weight);
    else { SemanticWeights.Remove(Semantic); InvalidateExpressionFrames(false); }
    ApplyExpressionWeights();
    SetComponentTickEnabled(true);
    return true;
}

void UOGCharacterAppearanceComponent::ApplyExpressionWeights()
{
    bExpressionRefreshPending=true;
    if (!ActiveMotionController || ActiveMotionController->GetNativeParts()!=ActiveParts) return;
    TArray<TMap<FName,float>> Weights; Weights.SetNum(ActiveParts.Num());
    for (int32 Index = 0; Index < ActiveParts.Num(); ++Index)
    {
        if (!IsValid(ActiveParts[Index].Get()) || !ActiveWardrobeContract.Parts.IsValidIndex(Index)) continue;
        auto& Mapped=Weights[Index];
        for (const FOGCharacterSemanticExpression& Expression : ActiveWardrobeContract.Expressions)
        {
            const float Weight=ExpressionWeight(Expression.Semantic);
            if (Weight<=0) continue;
            for (const FOGCharacterExpressionMorph& Morph : Expression.Morphs)
                if (Morph.PartId == ActiveWardrobeContract.Parts[Index].PartId)
                    Mapped.FindOrAdd(Morph.Morph) += Weight * Morph.Scale;
        }
    }
    // Merge once with action and dialogue curves before native saturation.
    bExpressionRefreshPending=!ActiveMotionController->ReplacePartMorphLayer(TEXT("appearance.semantic"),MoveTemp(Weights));
}

bool UOGCharacterAppearanceComponent::PlaySemanticAction(FName Action, FName Context,
    bool bAdultContextAuthorized, int32 ParticipantCount, FName ParticipantRole, FString& Error)
{
    Error.Reset();
    if (!IsInGameThread() || bInstalling)
        return AppearanceError(Error, TEXT("Motion playback requires a non-reentrant game thread."));
    if (!ValidateCurrentBinding(Error)) return false;
    if (!ActiveMotionController->PlayAction(Action, Context, bAdultContextAuthorized, ParticipantCount, ParticipantRole))
        return AppearanceError(Error, TEXT("Shared motion rejected the semantic action for the exact parts/rig/anatomy/capabilities/context."));
    return true;
}

USkeletalMeshComponent* UOGCharacterAppearanceComponent::ResolveNativeAttachment(FName PartId,FName Socket,FString& Error) const
{
    if (!ValidateCurrentBinding(Error) || PartId.IsNone()) return nullptr;
    const int32 Index=ActiveWardrobeContract.Parts.IndexOfByPredicate([&](const auto& Part){return Part.PartId==PartId;});
    auto* Part=ActiveParts.IsValidIndex(Index)?ActiveParts[Index].Get():nullptr;
    if (!IsValid(Part) || !Part->GetVisibleFlag() || (!Socket.IsNone() && !OGNativeAttachment::Live(Part,Socket)))
    { Error=TEXT("The actual published body does not support this exact attachment."); return nullptr; }
    return Part;
}
bool UOGCharacterAppearanceComponent::OwnsArticulatedPart(const UPrimitiveComponent* Candidate) const
{
    if (!bOwnedBound || !IsValid(Candidate) || Candidate->GetOwner()!=GetOwner() ||
        !ActiveArticulation || !ActiveArticulation->Owns(Candidate)) return false;
    const int32 Index=ActiveParts.IndexOfByPredicate([&](const auto& P){return P.Get()==Candidate;});
    if (!ActiveWardrobeContract.Parts.IsValidIndex(Index)) return false;
    const auto& Part=ActiveWardrobeContract.Parts[Index];
    auto* Native=ActiveParts[Index].Get();
    return !Part.ArticulatedBranches.IsEmpty() && Native->GetPhysicsAsset() &&
        Native->GetPhysicsAsset()==Part.PhysicsAsset.Get() && Native->GetSkeletalMeshAsset()==Part.Mesh.Get();
}

bool UOGCharacterAppearanceComponent::UpdateNativeArticulation(float DeltaSeconds,FString& Error)
{
    if (!ActiveArticulation) return true;
    if (!bOwnedBound || bPrivacyWithheld || bCanonicalWithheld || bReleasing)
    { ActiveArticulation->Stop(); return true; }
    const bool Thermal=BoundCore.IsValid() && BoundCore->GetPerformanceTelemetry().Profile==EOGPerformanceProfile::Thermal30;
    return ActiveArticulation->Update(DeltaSeconds,Thermal,Error);
}

void UOGCharacterAppearanceComponent::UpdateNativeCloth()
{
    if (!ActiveDetail || ActiveClothEnabled.Num()!=ActiveParts.Num() ||
        ActiveClothLevel.Num()!=ActiveParts.Num() || ActiveWardrobeContract.Parts.Num()!=ActiveParts.Num()) return;
    const bool Thermal=BoundCore.IsValid() && BoundCore->GetPerformanceTelemetry().Profile==EOGPerformanceProfile::Thermal30;
    for (int32 I=0;I<ActiveParts.Num();++I)
    {
        const auto& Contract=ActiveWardrobeContract.Parts[I]; auto* Part=ActiveParts[I].Get();
        if (!Contract.bRequireNativeCloth || !IsValid(Part)) continue;
        const int32 Predicted=Part->GetPredictedLODLevel();
        const bool bWithinLOD=(Contract.NativeClothMaxLOD==INDEX_NONE || Predicted<=Contract.NativeClothMaxLOD) &&
            ActiveDetail->SupportsCloth(I,Predicted);
        const bool bVisible=Part->IsVisible() && (!Contract.bSuspendClothOffscreen || Part->WasRecentlyRendered(0.5f));
        const bool bEnable=!bPrivacyWithheld && !bCanonicalWithheld && bWithinLOD && bVisible &&
            (!Thermal || !Contract.bSuspendClothInThermalProfile);
        if (ActiveClothEnabled[I]!=bEnable) Part->SetDisableClothSimulation(!bEnable);
        if (bEnable && (!ActiveClothEnabled[I] || ActiveClothLevel[I]!=Predicted))
            Part->ForceClothNextUpdateTeleportAndReset();
        ActiveClothEnabled[I]=bEnable;
        ActiveClothLevel[I]=bEnable?Predicted:INDEX_NONE;
    }
}
void UOGCharacterAppearanceComponent::HandleManifestationCommitted(const TArray<FOGWorldEvent>& Events)
{
    // Do not tear down receivers or touch assets inside WorldStore dispatch.
    // Coalesce all events on this one Manifestation at the next game tick.
    if (!Events.IsEmpty() && bOwnedBound) bRefreshRequested=true;
}

void UOGCharacterAppearanceComponent::StopCanonicalObservation()
{
    if (CanonicalEntityFeed) CanonicalEntityFeed->Remove(EntityFeedHandle);
    CanonicalEntityFeed.Reset(); EntityFeedHandle.Reset();
    if (auto* Core=BoundCore.Get()) Core->OnCanonicalRuntimeReleasing.RemoveAll(this);
    bRefreshRequested=false;
}

bool UOGCharacterAppearanceComponent::CanComposeAppearance(const FOGEntityId& Entity,FString& Error) const
{
    UOGGameCoreSubsystem* Core=nullptr;
    if (bReleasing || bCanonicalWithheld || bPrivacyWithheld || Entity!=OwnedBinding.Manifestation ||
        !IsValid(ActiveDefinition.Get()) || ActiveDefinition->IdentityId!=OwnedBinding.Identity ||
        ActiveDefinition->VersionId!=OwnedBinding.Version || !ReadLiveCanonicalBody(OwnedBinding,Core,Error) ||
        Core!=BoundCore.Get())
        return AppearanceError(Error,TEXT("Wait for this entity's committed native body before composing its systems."));
    return true;
}

void UOGCharacterAppearanceComponent::WithholdNativeAppearance(bool bPrivacy)
{
    InvalidateExpressionFrames(true);
    if (bPrivacy) { bSfwPresentation=true; bPrivacyWithheld=true; }
    else bCanonicalWithheld=true;
    if (ActiveArticulation) ActiveArticulation->Stop();
    ClearNativeEquipment();
    if (IsValid(ActiveMotionController.Get())) ActiveMotionController->RetireAppearance();
    TArray<UOGCharacterConstitutionReceiver*> Receivers;
    if (IsValid(GetOwner())) GetOwner()->GetComponents(Receivers);
    const auto Parts=ActiveParts;
    for (USkeletalMeshComponent* Part:Parts) if (IsValid(Part))
    {
        for (auto* Receiver:Receivers) if (IsValid(Receiver)) Receiver->WithholdNativePart(Part);
        Part->SetCollisionEnabled(ECollisionEnabled::NoCollision);
        Part->SetVisibility(false,true);
        Part->SetHiddenInGame(true,true);
    }
    UpdateNativeCloth();
}

bool UOGCharacterAppearanceComponent::SuspendCanonicalAppearance(FString& Error)
{
    if (!bOwnedBound || !IsValid(GetOwner())) return false;
    const uint64 Before=PublicationSerial;
    if (!bCanonicalWithheld) WithholdNativeAppearance(false);
    if (Before!=PublicationSerial || !bOwnedBound || !IsValid(GetOwner())) return false;
    UOGSystemBindingComponent* Systems=nullptr;
    TArray<UOGSystemBindingComponent*> Bindings;
    GetOwner()->GetComponents(Bindings);
    for (auto* Bound:Bindings)
        if (IsValid(Bound) && Bound->bAutoRefreshEnabled && Bound->CanonicalEntityId==OwnedBinding.Manifestation)
        {
            if (Systems) return AppearanceError(Error,TEXT("Multiple active compositions claim the same native body."));
            Systems=Bound;
        }
    if (bRecomposeSystems && (!Systems || SuspendedSystems.Get()!=Systems))
        return AppearanceError(Error,TEXT("The previous system owner was released; bind the character explicitly."));
    if (!Systems) return true;
    if (bRecomposeSystems && !Systems->bBinding && Systems->ActiveReceivers.IsEmpty()) return true;
    bRecomposeSystems=true;
    SuspendedSystems=Systems;
    return Systems->SuspendForOwnedAppearance(OwnedBinding.Manifestation,Error) && Before==PublicationSerial;
}

void UOGCharacterAppearanceComponent::CancelAppearancePreload()
{
    // Detach state before CancelHandle: a completion/cancellation callback may
    // release the entire appearance. Keep its content lease through cancellation.
    auto Handle=MoveTemp(PendingAppearanceLoad);
    auto Lease=MoveTemp(PendingDefinitionLease);
    PendingDefinition=nullptr; PendingWardrobe=NAME_None; PendingAssets.Reset();
    if (Handle) Handle->CancelHandle();
    Handle.Reset(); Lease.Reset();
}

bool UOGCharacterAppearanceComponent::PrepareCanonicalRefresh(FString& Error,bool bStream)
{
    if (!IsInGameThread() || bInstalling || bRefreshing || bUpdatingEquipment || bReleasing || !bOwnedBound ||
        !IsValid(ActiveDefinition.Get()) || !ActiveDefinitionLease)
        return AppearanceError(Error,TEXT("Refresh requires a live owned appearance binding on the game thread."));
    TGuardValue<bool> Refreshing(bRefreshing,true);
    const uint64 Before=PublicationSerial;
    auto* PreviousCore=BoundCore.Get();
    auto* Store=PreviousCore?PreviousCore->GetWorldStore():nullptr;
    if (Store && Store->IsWriteTransactionActive())
    {
        // A tentative change is NOT a reason to withdraw a still valid body.
        bRefreshRequested=true;
        return AppearanceError(Error,TEXT("Appearance refresh waits for the current canonical transaction."));
    }
    FOwnedBinding Next; UOGGameCoreSubsystem* Core=nullptr;
    if (!ReadLiveCanonicalBody(OwnedBinding,Core,Error,&Next) || Core!=PreviousCore)
    {
        CancelAppearancePreload();
        FString Withdrawal;
        if (Before==PublicationSerial && !SuspendCanonicalAppearance(Withdrawal) && !Withdrawal.IsEmpty())
            Error+=TEXT(" ")+Withdrawal;
        return false;
    }
    const bool Changing=Next.Version!=OwnedBinding.Version;
    if ((Changing || bCanonicalWithheld) && !SuspendCanonicalAppearance(Error)) return false;
    if (Before!=PublicationSerial || !bOwnedBound) return false;
    // The content pointer and its actual package lease travel with the async
    // request. Identical wardrobe IDs in unrelated Versions do not identify it.
    if (PendingAppearanceLoad && (!IsValid(PendingDefinition.Get()) || PendingDefinition->VersionId!=Next.Version ||
        PendingDefinition->IdentityId!=Next.Identity || bPendingPrivacy!=bSfwPresentation ||
        PendingAppearanceLoad->WasCanceled() || !PendingDefinitionLease || !PendingDefinitionLease->ValidateResidency(Error)))
        CancelAppearancePreload();
    if (Before!=PublicationSerial) return false;
    auto* Target=Changing?(PendingAppearanceLoad?PendingDefinition.Get():FindDefinition(Next.Identity,Next.Version,Error)):
        ActiveDefinition.Get();
    TStrongObjectPtr<UOGCharacterAppearanceDefinition> Pin(Target);
    if (Before!=PublicationSerial || !Pin.IsValid() || !Target->ValidateContract(Error)) return false;
    FName Saved;
    if (!ReadCanonicalWardrobe(Next,Target,Saved,Core,Error) || Core!=PreviousCore)
    { CancelAppearancePreload(); ClearNativeEquipment(); return false; }
    if (!Changing && Saved==RequestedWardrobe && HasCompleteNativeAppearance())
    {
        CancelAppearancePreload();
        if (Before!=PublicationSerial) return false;
        if (const auto Surface=ActiveSurface)
        {
            if (!Store || Core->GetWorldStore()!=Store || !Surface->Observe(*ActiveMotionController,*Store,Core->GetCanonicalWorldTick(),
                Next.Manifestation,Next.ContractOwner,Next.Identity,Next.Version,bSfwPresentation,false,Error))
            {
                FString Withdrawal;
                if (Before==PublicationSerial) SuspendCanonicalAppearance(Withdrawal);
                return false;
            }
            if (Before!=PublicationSerial) return false;
        }
        RefreshNativeEquipment();
        return Before==PublicationSerial && bOwnedBound;
    }
    ClearNativeEquipment();
    if (PendingAppearanceLoad && (PendingDefinition.Get()!=Target || PendingWardrobe!=Saved)) CancelAppearancePreload();
    if (Before!=PublicationSerial) return false;
    if (!bStream || PendingAppearanceLoad)
    {
        if (bStream && !PendingAppearanceLoad->HasLoadCompleted()) return true;
        // Move the handle out so InstallAppearance cannot cancel the objects it
        // is about to inspect. The old and candidate leases overlap only here.
        auto Source=MoveTemp(PendingDefinitionLease);
        auto Loaded=MoveTemp(PendingAppearanceLoad);
        const auto Paths=MoveTemp(PendingAssets);
        PendingDefinition=nullptr; PendingWardrobe=NAME_None;
        if (bStream && (!Loaded || Loaded->WasCanceled() || !Source || !Source->ValidateResidency(Error))) return false;
        if (bStream) for (const auto& Path:Paths)
        {
            const auto* Asset=Path.ResolveObject();
            if (!IsValid(Asset) || Asset->GetPathName()!=Path.ToString())
                return AppearanceError(Error,TEXT("An exact streamed appearance dependency is missing or redirected."));
        }
        return InstallAppearance(Target,Saved,bSfwPresentation,&Next,Error);
    }
    const auto* Wardrobe=Target->ResolveRenderedWardrobe(Saved,bSfwPresentation,Error);
    if (!Wardrobe) return false;
    auto* Host=Core->GetOptionalPackageHost();
    auto* Registry=UOGDefinitionLibrary::Get();
    auto Lease=Changing?(Registry?Registry->AcquireConsumer(TEXT("appearance"),Next.Version,Target,Host,Error,true):
        FOGDefinitionConsumerLease::ForBase(Host,FSoftObjectPath(Target),Error)):ActiveDefinitionLease->Duplicate(Error);
    if (!Lease || !Lease->ValidateResidency(Error)) return false;
    TArray<FSoftObjectPath> Paths;
    Paths.AddUnique(Target->SharedMotionLibrary.ToSoftObjectPath());
    for (const auto& Part:Wardrobe->Parts)
    {
        Paths.AddUnique(Part.Mesh.ToSoftObjectPath()); Paths.AddUnique(Part.NativeSkeleton.ToSoftObjectPath());
        if (!Part.PhysicsAsset.IsNull()) Paths.AddUnique(Part.PhysicsAsset.ToSoftObjectPath());
        for (const auto& Pair:Part.MaterialOverrides) Paths.AddUnique(Pair.Value.ToSoftObjectPath());
    }
    for (const auto& Path:Paths) if (!Lease->ValidateAsset(Path,Error)) return false;
    auto Handle=UAssetManager::GetStreamableManager().RequestAsyncLoad(Paths);
    if (!Handle || Handle->WasCanceled() || Before!=PublicationSerial || !bOwnedBound || BoundCore.Get()!=Core)
    {
        if (Handle) Handle->CancelHandle();
        return AppearanceError(Error,TEXT("Native asynchronous appearance preparation was interrupted."));
    }
    PendingDefinition=Target; PendingDefinitionLease=MoveTemp(Lease); PendingWardrobe=Saved;
    PendingAssets=MoveTemp(Paths); bPendingPrivacy=bSfwPresentation; PendingAppearanceLoad=MoveTemp(Handle);
    return true;
}

void UOGCharacterAppearanceComponent::TickComponent(float DeltaTime, ELevelTick TickType,
    FActorComponentTickFunction* ThisTickFunction)
{
    Super::TickComponent(DeltaTime, TickType, ThisTickFunction);
    if (bInstalling) return;
    if ((bOwnedBound || bPreviewInitialized) && FMath::IsFinite(DeltaTime) && DeltaTime > 0.f)
    {
        CanonicalRefreshElapsedSeconds += FMath::Min(DeltaTime, CanonicalAppearanceRefreshIntervalSeconds);
        if (bRefreshRequested || CanonicalRefreshElapsedSeconds >= CanonicalAppearanceRefreshIntervalSeconds)
        {
            // One read-only refresh per interval, including on failure; never catch up in a loop.
            CanonicalRefreshElapsedSeconds = 0.f;
            bRefreshRequested=false;
            FString Error;
            if (!ActiveDefinitionLease || !ActiveDefinitionLease->ValidateResidency(Error))
            {
                // Invalidated native geometry is not the previous valid body.
                // Keep persistent Identity/Version/outfit untouched; never
                // reveal the replaced authored body as a substitute.
                ReleaseAppearance(false);
                return;
            }
            if (bOwnedBound) PrepareCanonicalRefresh(Error);
        }
        if (ActiveDetail)
        {
            ActiveDetail->Update(ActiveParts,BoundCore.IsValid()?BoundCore->GetPerformanceTelemetry():
                FOGPerformanceTelemetrySnapshot(),DeltaTime,bCanonicalWithheld || bPrivacyWithheld);
            UpdateNativeCloth();
        }
        if (NativeEquipment && bOwnedBound && !bCanonicalWithheld && !bPrivacyWithheld)
            UpdateNativeEquipmentDynamics();
        if (ActiveArticulation && bOwnedBound && !bCanonicalWithheld && !bPrivacyWithheld)
        {
            FString Failure;
            if (!UpdateNativeArticulation(DeltaTime,Failure))
            {
                MotionContinuityStatus=MoveTemp(Failure);
                FString Withdrawal;
                SuspendCanonicalAppearance(Withdrawal);
            }
        }
    }
    // The controller now owns the composed layers. Rebuild only after
    // an interrupted binding instead of rewriting every channel each frame.
    if (Performances.RemoveAll([](const auto& Row){return !Row.Owner.IsValid();})>0)
    { InvalidateExpressionFrames(false); bExpressionRefreshPending=true; }
    if (bExpressionRefreshPending && !bPrivacyWithheld && !bCanonicalWithheld) ApplyExpressionWeights();
}

void UOGCharacterAppearanceComponent::ReleaseOwnedManifestation()
{
    if (bOwnedBound) ReleaseAppearance(false);
}

void UOGCharacterAppearanceComponent::HandleCanonicalRuntimeReleasing()
{
    // Never retain a stale owned projection after clear/import/recovery. No Store pointers are cached.
    ReleaseAppearance(false);
}

void UOGCharacterAppearanceComponent::ReleaseAppearance(bool bRestoreAuthoredBody)
{
    if (bReleasing) return;
    TGuardValue<bool> Releasing(bReleasing,true);
    ++PublicationSerial;
    StopCanonicalObservation();
    BoundCore.Reset();
    if (ActiveDetail) ActiveDetail->Release();
    ActiveDetail.Reset(); ActiveClothLevel.Reset();
    if (ActiveArticulation) ActiveArticulation->Stop();
    ActiveArticulation.Reset();
    ActiveSurface.Reset();
    InvalidateExpressionFrames(true);
    ClearNativeEquipment();
    CancelAppearancePreload(); ActiveClothEnabled.Reset();
    SetComponentTickEnabled(false);
    CanonicalRefreshElapsedSeconds = 0.f;
    if (IsValid(ActiveMotionController.Get()))
    {
        RemoveTickPrerequisiteComponent(ActiveMotionController.Get());
        ActiveMotionController->RetireAppearance();
        DestroyAppearanceComponent(ActiveMotionController.Get());
    }
    ActiveMotionController = nullptr;
    for (USkeletalMeshComponent* Part : ActiveParts) DestroyAppearanceComponent(Part);
    ActiveParts.Reset();
    ActiveAttachmentParent.Reset();
    ActiveDefinition = nullptr;
    ActiveWardrobeContract = FOGCharacterAppearanceWardrobe();
    ActiveDefinitionLease.Reset();
    SemanticWeights.Reset(); bExpressionRefreshPending=false; MotionContinuityStatus.Reset();
    RequestedWardrobe = RenderedWardrobe = NAME_None;
    bSfwPresentation = true;
    bPrivacyWithheld=false; bCanonicalWithheld=false;
    bRecomposeSystems=false; SuspendedSystems.Reset();
    bOwnedBound = bPreviewInitialized = false;
    OwnedBinding = FOwnedBinding();
    if (bRestoreAuthoredBody)
    {
        for (const FBodyVisibility& Saved : ReplacedBodyVisibility)
            if (USceneComponent* Body = Saved.Component.Get())
            {
                Body->SetVisibility(Saved.bVisible, false);
                Body->SetHiddenInGame(Saved.bHiddenInGame, false);
                if (auto* Primitive=Cast<UPrimitiveComponent>(Body)) Primitive->SetCollisionEnabled(Saved.Collision);
            }
        ReplacedBodyVisibility.Reset();
    }
}

void UOGCharacterAppearanceComponent::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
    ReleaseAppearance(true);
    Super::EndPlay(EndPlayReason);
}

void UOGCharacterAppearanceComponent::OnComponentDestroyed(bool bDestroyingHierarchy)
{
    ReleaseAppearance(true);
    Super::OnComponentDestroyed(bDestroyingHierarchy);
}
