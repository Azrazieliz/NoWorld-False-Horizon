#include "Characters/OGCharacterVersionPresentation.h"

#include "OGCharacterVersionCandidate.h"
#include "OGNativeMovementHull.h"
#include "OGNativeArticulation.h"
#include "OGNativeCharacterSurface.h"
#include "Animation/OGSharedPoseAdaptation.h"
#include "Characters/OGCharacterConstitution.h"
#include "Characters/OGCharacterGameplayDefinition.h"
#include "Characters/OGContentCharacterActors.h"
#include "Combat/OGCanonicalCombatActorBindingComponent.h"
#include "Content/OGDefinitionLibrary.h"
#include "Content/OGSystemBindingComponent.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "Interaction/OGInteractionParticipantComponent.h"
#include "Misc/ScopeExit.h"
#include "Progression/OGCharacterProgressionService.h"
#include "Progression/OGCharacterVersionTransitionDefinition.h"
#include "Runtime/OGFoundationCharacterRuntime.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "Runtime/OGGate12RulerSessionSubsystem.h"
#include "Runtime/OGPackageReportManagementRecords.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "UI/OGGate12CharacterVisualCatalog.h"
#include "UObject/UObjectIterator.h"
#include "World/OGEquipmentGameplayService.h"
#include "World/OGSovereigntyService.h"

namespace OGVersionPresentation
{
bool HasOwner(UOGGameCoreSubsystem& Core,const FOGEntityId& Owner)
{
    auto* Game=Core.GetGameInstance();
    auto* Session=Game?Game->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
    return Session && Session->IsBoundToStoredRuler() && Session->BoundRulerId==Owner;
}

bool ReadObject(const FString& Text,TSharedPtr<FJsonObject>& Out,FString& Error)
{
    return UOGDefinitionLibrary::ValidateUnambiguousJson(Text,Error) &&
        FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text),Out) && Out.IsValid();
}

bool ReadEquipment(IOGWorldStore& Store,const FOGEntityId& Copy,TArray<FString>& Out,FString& Error)
{
    Out.Reset();
    TArray<FOGEquipmentBindingRecord> Bindings;
    if (!Store.ListEquipmentBindings(Copy,Bindings,Error)) return false;
    Bindings.Sort([](const auto& A,const auto& B){return A.SlotId.ToString()<B.SlotId.ToString();});
    TSet<FOGContentId> Slots;
    TSet<FOGEntityId> Items;
    for (const auto& Binding:Bindings)
    {
        bool Found=false;
        FOGItemInstanceRecord Item;
        if (!Store.TryReadItemInstance(Binding.ItemId,Found,Item,Error)) return false;
        if (Binding.WearerEntityId!=Copy || !Binding.SlotId.IsValid() || !Found ||
            Item.ItemId!=Binding.ItemId || Slots.Contains(Binding.SlotId) || Items.Contains(Item.ItemId))
        { Error=TEXT("A retained item no longer has a unique physical slot."); return false; }
        Slots.Add(Binding.SlotId); Items.Add(Item.ItemId);
        // Keep separate tokens, not a joined string: both state documents can
        // legally contain punctuation and newlines.
        Out.Add(Binding.SlotId.ToString()); Out.Add(Item.ItemId.ToString());
        Out.Add(Item.DefinitionId.ToString()); Out.Add(Item.OwnerEntityId.ToString());
        Out.Add(Item.CurrentRankId.ToString()); Out.Add(Item.QualityId.ToString());
        Out.Add(Binding.StateJson); Out.Add(Item.DurabilityStateJson); Out.Add(Item.EvolutionStateJson);
    }
    return true;
}

bool SameTokens(const TArray<FString>& A,const TArray<FString>& B)
{
    if (A.Num()!=B.Num()) return false;
    for (int32 I=0;I<A.Num();++I) if (!A[I].Equals(B[I],ESearchCase::CaseSensitive)) return false;
    return true;
}
}

bool FOGCharacterVersionPresentation::Review(UOGGameCoreSubsystem& Core,const FOGEntityId& Owner,
    const FOGEntityId& Manifestation,const FOGContentId& RuleId,FOGCharacterVersionReview& Out,FString& Error)
{
    using namespace OGVersionPresentation;
    const auto OwnerId=Owner,CopyId=Manifestation;
    const auto TransitionId=RuleId;
    Out={}; Error.Reset();
    Out.Owner=OwnerId; Out.Manifestation=CopyId; Out.RuleId=TransitionId;
    const auto Blocked=[&](FName Key,const TCHAR* Message)
    {
        Out.bAvailable=false; Out.ReasonKey=Key; Out.Reason=Message;
        return true;
    };
    const auto Source=[&](){return Blocked(TEXT("Source"),TEXT("The required character data is not available."));};
    const auto Changed=[&](){return Blocked(TEXT("Changed"),TEXT("This character has changed. Open the choice again."));};
    const auto Busy=[&](){return Blocked(TEXT("Busy"),TEXT("Finish the current activity before changing form."));};
    const auto Appearance=[&](){return Blocked(TEXT("MissingAppearance"),TEXT("The new body cannot be used in the current presentation."));};
    const auto RequiresForm=[&](){return Blocked(TEXT("RequiresForm"),TEXT("Unlock the required form with this character first."));};
    if (!IsInGameThread() || !IsValid(&Core) || !Core.IsCoreReady() || !Core.GetWorld() ||
        !OwnerId.IsValid() || !CopyId.IsValid() || !TransitionId.IsValid())
    { Error=TEXT("Form review requires a current World and exact owner, copy and rule."); return false; }
    auto* Store=Core.GetWorldStore(); auto* Registry=UOGDefinitionLibrary::Get();
    auto* Host=Core.GetOptionalPackageHost();
    const int64 Tick=Core.GetCanonicalWorldTick();
    FOGCanonicalReadStamp Begin;
    if (!Store || !Store->IsOpen() || !Registry || Tick<0 || !Store->TryGetCanonicalReadStamp(Begin)) return Busy();
    if (!HasOwner(Core,OwnerId))
        return Blocked(TEXT("NotOwned"),TEXT("Only the current owner can change this character's form."));

    auto* Rule=Cast<UOGCharacterVersionTransitionDefinition>(
        Registry->Resolve(TEXT("character_version_transition"),TransitionId));
    if (!Rule || Rule->DefinitionId!=TransitionId || !Rule->ValidateDefinition(Error)) return Source();
    auto RuleLease=Registry->AcquireConsumer(TEXT("character_version_transition"),TransitionId,Rule,Host,Error);
    if (!RuleLease) return Source();
    Out.Issuer=&Core; Out.DatabaseEpoch=Begin.DatabaseEpoch; Out.DefinitionRevision=Registry->GetRevision();
    Out.IdentityId=Rule->IdentityId; Out.FromVersionId=Rule->FromVersionId;
    Out.ToVersionId=Rule->ToVersionId; Out.RequiredFormId=Rule->RequiredFormId;
    bool Found=false,Commandable=false;
    FOGCharacterManifestationRecord Copy;
    if (!Store->TryReadCharacterManifestation(CopyId,Found,Copy,Error)) return Source();
    if (!Found || Copy.ManifestationId!=CopyId || !Copy.IsLiveLifecycle() || Copy.OwningRulerId!=OwnerId ||
        !FOGSovereigntyService(*Store).CanCommandManifestation(OwnerId,CopyId,Tick,NAME_None,Commandable,Error) ||
        !Commandable)
        return Blocked(TEXT("NotOwned"),TEXT("Only the current owner can change this character's form."));
    if (Copy.ActiveVersionId!=Out.FromVersionId || Copy.IdentityId!=Out.IdentityId ||
        !FOGCharacterProgressionService::ValidateCurrentVersionAt(*Store,Copy,Tick,Error)) return Changed();
    Out.AcquiredTick=Copy.AcquisitionWorldTick;
    TArray<FOGWorldEvent> PriorVersions;
    if (!Store->ListWorldEvents(CopyId,TEXT("character.version_transition"),false,1,PriorVersions,Error)) return Source();
    if (!PriorVersions.IsEmpty()) Out.RecentChange=PriorVersions[0].EventId;
    FOGManifestationManagementMetadataRecord Management;
    if (!Store->TryReadManifestationManagementMetadata(CopyId,Found,Management,Error)) return Source();
    if (Found && (Management.ManifestationId!=CopyId || Management.UpdatedWorldTick>Tick ||
        Management.UpdatedWorldTick<0)) return Changed();
    if (Found && Management.bLocked)
        return Blocked(TEXT("Unavailable"),TEXT("Unlock this character before changing form."));
    if (!FOGCharacterVersionMechanics::Review(Core,Copy,*Rule,Tick,Out.Mechanics,Error))
    {
        const FName Reason=Out.Mechanics.ReasonKey;
        if (Reason==TEXT("InEncounter")) return Blocked(Reason,TEXT("This form cannot change at this point in the encounter."));
        if (Reason==TEXT("Equipment")) return Blocked(Reason,TEXT("Review the equipped items before changing form."));
        if (Reason==TEXT("Changed")) return Changed();
        if (Reason==TEXT("Busy")) return Busy();
        return Source();
    }

    TArray<FOGManifestationFormRecord> Forms;
    if (!Store->ListManifestationForms(CopyId,Forms,Error)) return Source();
    const auto* Acquired=Forms.FindByPredicate([&](const auto& F){return F.FormId==Out.RequiredFormId;});
    if (!Acquired || Acquired->ManifestationId!=CopyId || Acquired->State!=TEXT("unlocked") ||
        !FOGCharacterProgressionService::ValidateCurrentFormAt(*Acquired,Tick,Error)) return RequiresForm();
    Out.FormState=Acquired->StateJson; Out.FormAcquiredTick=Acquired->UnlockedWorldTick;
    TSharedPtr<FJsonObject> Form;
    FString Explicit;
    if (!OGVersionPresentation::ReadObject(Out.FormState.IsEmpty()?TEXT("{}"):Out.FormState,Form,Error)) return Source();
    if (Form->HasField(TEXT("version_id")) && (!Form->TryGetStringField(TEXT("version_id"),Explicit) ||
        FOGContentId(Explicit)!=Out.ToVersionId)) return RequiresForm();

    auto* Kit=Cast<UOGCharacterGameplayDefinition>(Registry->Resolve(TEXT("character"),Out.ToVersionId));
    FOGResolvedSkillSet Skills; FOGCombatStats Stats;
    if (!Kit || Kit->IdentityId!=Out.IdentityId || Kit->DefinitionId!=Out.ToVersionId ||
        !Kit->ValidateDefinition(Error) ||
        !UOGCharacterGameplayDefinition::ResolveInstalledKit(Out.IdentityId,Out.ToVersionId,Skills,Error) ||
        Skills.CurrentForm!=Out.ToVersionId ||
        !UOGCharacterGameplayDefinition::ResolveInstalledBaseStats(Out.IdentityId,Out.ToVersionId,Stats,Error))
        return Source();
    FName Kind;
    TSharedPtr<FJsonObject> State;
    if (!Store->TryReadEntity(CopyId,Found,Kind,Out.EntityState,Out.EntityRevision,Error) || !Found ||
        Kind!=TEXT("character_manifestation") || !OGVersionPresentation::ReadObject(Out.EntityState,State,Error) ||
        State->HasField(TEXT("diagnosticFixture"))) return Source();
    FString FixedProfile;
    if (State->HasField(TEXT("system_binding_id")) &&
        !State->TryGetStringField(TEXT("system_binding_id"),FixedProfile)) return Source();
    Out.TargetProfile=FixedProfile.IsEmpty()?Kit->SystemBinding.Id:FOGContentId(FixedProfile);
    if (!FixedProfile.IsEmpty() && !Out.TargetProfile.IsValid()) return Source();
    TArray<FOGSystemBindingEntry> Bindings;
    if (!UOGSystemBindingComponent::ResolveProfileBindings(Out.TargetProfile,Out.EntityState,Bindings,Error)) return Source();
    if (!OGVersionPresentation::ReadEquipment(*Store,CopyId,Out.SlotSources,Error))
        return Blocked(TEXT("Equipment"),TEXT("Review the equipped items before changing form."));

    // The existing body remains authoritative until the transaction commits.
    // Preview actors are not owned World bodies and may be open on this screen.
    UWorld* World=Core.GetWorld();
    UOGCharacterAppearanceComponent* Body=nullptr;
    for (TObjectIterator<UOGCharacterAppearanceComponent> It;It;++It)
    {
        auto* Candidate=*It;
        if (!IsValid(Candidate) || Candidate->GetWorld()!=World || !Candidate->bOwnedBound ||
            Candidate->OwnedBinding.Manifestation!=CopyId) continue;
        auto* Actor=Candidate->GetOwner();
        if (!IsValid(Actor) || Actor->IsActorBeingDestroyed()) return Busy();
        if (Actor->IsA<AOGContentCharacterPreviewActor>() ||
            Actor->GetClass()->ImplementsInterface(UOGGate12CharacterPreviewConfiguration::StaticClass())) continue;
        if (Body) return Busy();
        Body=Candidate;
    }
    for (TObjectIterator<UOGSystemBindingComponent> It;It;++It)
    {
        auto* Systems=*It;
        if (!IsValid(Systems) || Systems->GetWorld()!=World || !Systems->bAutoRefreshEnabled ||
            Systems->CanonicalEntityId!=CopyId) continue;
        if (!Body || Systems->GetOwner()!=Body->GetOwner() || Systems->bBinding || Out.Systems.IsValid() ||
            Systems->BoundCore.Get()!=&Core) return Busy();
        Out.Systems=Systems; Out.SystemSerial=Systems->BindingGeneration;
    }
    if (Out.Mechanics.Battle.IsValid() && (!Body ||
        UOGCanonicalCombatActorBindingComponent::FindActualWorldActor(World,Out.Mechanics.Battle,CopyId)!=Body->GetOwner()))
        return Appearance();
    if (Body)
    {
        if (Body->bInstalling || Body->bRefreshing || Body->bUpdatingEquipment || Body->bReleasing ||
            Body->bRecomposeSystems || Body->BoundCore.Get()!=&Core || Body->OwnedBinding.ContractOwner!=OwnerId ||
            Body->OwnedBinding.Identity!=Out.IdentityId || Body->OwnedBinding.Version!=Out.FromVersionId ||
            !Body->MatchesOwnedManifestation(OwnerId,CopyId) || !Body->GetMotionController() ||
            !Body->GetMotionController()->IsIndependentAppearanceBoundary()) return Busy();
        TArray<UOGInteractionParticipantComponent*> Participants;
        Body->GetOwner()->GetComponents(Participants);
        for (auto* P:Participants) if (IsValid(P) && P->IsInInteractionPresentation()) return Busy();
        if (!Bindings.IsEmpty() && !Out.Systems.IsValid()) return Appearance();
        Out.Body=Body; Out.bHasLiveBody=true; Out.BodySerial=Body->PublicationSerial;
        Out.bSafe=Body->bSfwPresentation;
    }

    FOGManifestationPresentationStateRecord Record;
    if (!Store->TryReadManifestationPresentationState(CopyId,Found,Record,Error)) return Source();
    if (Found && (Record.ManifestationId!=CopyId || Record.UpdatedWorldTick<0 || Record.UpdatedWorldTick>Tick)) return Changed();
    Out.OutfitBefore=Found?Record.OutfitStateJson:TEXT("{}");
    Out.OutfitTick=Found?Record.UpdatedWorldTick:-1;
    TSharedPtr<FJsonObject> Outfit;
    if (!OGVersionPresentation::ReadObject(Out.OutfitBefore,Outfit,Error)) return Source();
    TStrongObjectPtr<UOGCharacterAppearanceDefinition> Target(Body?
        Body->FindDefinition(Out.IdentityId,Out.ToVersionId,Error):
        Cast<UOGCharacterAppearanceDefinition>(Registry->Resolve(TEXT("appearance"),Out.ToVersionId)));
    if (Body && (!Target.IsValid() || !Out.Body.IsValid())) return Appearance();
    auto* Visuals=UOGGate12CharacterVisualCatalog::GetRuntimeCatalog(Host);
    const auto* Visual=Visuals?Visuals->FindExact(Out.IdentityId,Out.ToVersionId,Host):nullptr;
    if (!Visual && Registry->Resolve(TEXT("character_visual"),Out.ToVersionId)) return Appearance();
    if (Visual) Out.PlayableClassPath=Visual->ApprovedWorldPlayableClass.ToSoftObjectPath().ToString();
    if (Body && (!Out.Body.IsValid() || !IsValid(Body->GetOwner()) ||
        (!Out.PlayableClassPath.IsEmpty() && Body->GetOwner()->GetClass()->GetPathName()!=Out.PlayableClassPath)))
        return Appearance();
    if (Target.IsValid())
    {
        if (Target->IdentityId!=Out.IdentityId || Target->VersionId!=Out.ToVersionId ||
            !Target->ValidateContract(Error)) return Appearance();
        Out.Target=Target.Get(); Out.TargetPath=Target->GetPathName();
        Out.WardrobeField=Target->WardrobeStateJsonField;
        Out.TargetWardrobe=Target->SafeDefaultWardrobe;
        const bool TypedVisual=Visual && (!Visual->ApprovedWardrobeChoices.IsEmpty() ||
            !Visual->WardrobeStateJsonField.IsNone());
        if (TypedVisual && Visual->WardrobeStateJsonField!=Out.WardrobeField) return Appearance();
        const FString Key=Out.WardrobeField.ToString();
        if (Outfit->HasField(Key))
        {
            FString Saved;
            if (!Outfit->TryGetStringField(Key,Saved) || Saved.IsEmpty() || Saved.Len()>=NAME_SIZE) return Source();
            const auto* Choice=Target->FindWardrobe(FName(*Saved));
            if (Choice && Choice->WardrobeId.ToString().Equals(Saved,ESearchCase::CaseSensitive) &&
                (!TypedVisual || Visual->ApprovedWardrobeChoices.Contains(Choice->WardrobeId)))
                Out.TargetWardrobe=Choice->WardrobeId;
            else Out.bChangesWardrobe=true; // explicit, reviewed migration, never a renderer fallback
        }
        if ((TypedVisual && !Visual->ApprovedWardrobeChoices.Contains(Out.TargetWardrobe)) ||
            !Target->ResolveRenderedWardrobe(Out.TargetWardrobe,Out.bSafe,Error)) return Appearance();
    }
    else if (Visual && !Visual->WardrobeStateJsonField.IsNone())
    {
        // An off-screen, visual-only Version may have approved choices but
        // without an authored default it cannot replace an incompatible one.
        Out.WardrobeField=Visual->WardrobeStateJsonField;
        FString Saved; const FString Key=Out.WardrobeField.ToString();
        if (Outfit->HasField(Key))
        {
            if (!Outfit->TryGetStringField(Key,Saved) || Saved.IsEmpty() || Saved.Len()>=NAME_SIZE ||
                !Visual->ApprovedWardrobeChoices.ContainsByPredicate([&](FName Id)
                    {return Id.ToString().Equals(Saved,ESearchCase::CaseSensitive);})) return Appearance();
            Out.TargetWardrobe=FName(*Saved);
        }
    }

    FOGCanonicalReadStamp End;
    if (!Core.IsCoreReady() || Core.GetWorldStore()!=Store || Core.GetOptionalPackageHost()!=Host ||
        UOGDefinitionLibrary::Get()!=Registry || Registry->GetRevision()!=Out.DefinitionRevision ||
        !RuleLease->ValidateResidency(Error) || !HasOwner(Core,OwnerId) || Core.GetCanonicalWorldTick()!=Tick ||
        !Store->TryGetCanonicalReadStamp(End) || Begin!=End ||
        (Body && (!Out.Body.IsValid() || Body->PublicationSerial!=Out.BodySerial))) return Changed();
    Out.bAvailable=true;
    return true;
}

bool FOGCharacterVersionPresentation::Execute(UOGGameCoreSubsystem& Core,const FOGCharacterVersionReview& Reviewed,
    bool& bPresentationPending,FString& Error)
{
    using namespace OGVersionPresentation;
    bPresentationPending=false; Error.Reset();
    // Never capture the UI's mutable storage across a synchronous load or event.
    const FOGCharacterVersionReview Seen=Reviewed;
    const auto Changed=[&]()
    { Error=TEXT("The reviewed form, body, equipment or canonical source changed. Review it again."); return false; };
    if (!IsInGameThread() || !Seen.bAvailable || Seen.Issuer.Get()!=&Core) return Changed();
    const auto Matches=[&](const FOGCharacterVersionReview& Fresh)
    {
        return Fresh.bAvailable && Fresh.Issuer.Get()==&Core && Fresh.Owner==Seen.Owner &&
            Fresh.Manifestation==Seen.Manifestation && Fresh.RuleId==Seen.RuleId &&
            Fresh.IdentityId==Seen.IdentityId && Fresh.FromVersionId==Seen.FromVersionId &&
            Fresh.ToVersionId==Seen.ToVersionId && Fresh.RequiredFormId==Seen.RequiredFormId &&
            Fresh.FormAcquiredTick==Seen.FormAcquiredTick && Fresh.AcquiredTick==Seen.AcquiredTick &&
            Fresh.RecentChange==Seen.RecentChange && Fresh.FormState.Equals(Seen.FormState,ESearchCase::CaseSensitive) &&
            Fresh.OutfitBefore.Equals(Seen.OutfitBefore,ESearchCase::CaseSensitive) && Fresh.OutfitTick==Seen.OutfitTick &&
            Fresh.TargetWardrobe==Seen.TargetWardrobe && Fresh.WardrobeField==Seen.WardrobeField &&
            Fresh.bChangesWardrobe==Seen.bChangesWardrobe && Fresh.bSafe==Seen.bSafe &&
            Fresh.DefinitionRevision==Seen.DefinitionRevision && Fresh.DatabaseEpoch==Seen.DatabaseEpoch &&
            Fresh.bHasLiveBody==Seen.bHasLiveBody && Fresh.Body==Seen.Body && Fresh.BodySerial==Seen.BodySerial &&
            Fresh.Systems==Seen.Systems && Fresh.SystemSerial==Seen.SystemSerial &&
            Fresh.TargetProfile==Seen.TargetProfile && Fresh.EntityRevision==Seen.EntityRevision &&
            Fresh.EntityState.Equals(Seen.EntityState,ESearchCase::CaseSensitive) &&
            Fresh.TargetPath.Equals(Seen.TargetPath,ESearchCase::CaseSensitive) &&
            Fresh.PlayableClassPath.Equals(Seen.PlayableClassPath,ESearchCase::CaseSensitive) &&
            Fresh.Mechanics==Seen.Mechanics && SameTokens(Fresh.SlotSources,Seen.SlotSources);
    };

    FOGCharacterVersionReview Fresh;
    if (!Review(Core,Seen.Owner,Seen.Manifestation,Seen.RuleId,Fresh,Error) || !Matches(Fresh)) return Changed();
    auto* Registry=UOGDefinitionLibrary::Get(); auto* Store=Core.GetWorldStore();
    auto* Host=Core.GetOptionalPackageHost();
    const int64 Tick=Core.GetCanonicalWorldTick();
    FOGCanonicalReadStamp Source;
    if (!Registry || !Store || !Store->TryGetCanonicalReadStamp(Source) || Source.DatabaseEpoch!=Seen.DatabaseEpoch)
        return Changed();
    TStrongObjectPtr<UOGCharacterAppearanceComponent> Body(Fresh.Body.Get());
    TStrongObjectPtr<UOGCharacterAppearanceDefinition> Target(Fresh.Target.Get());
    TStrongObjectPtr<UOGCharacterVersionTransitionDefinition> Rule(Cast<UOGCharacterVersionTransitionDefinition>(
        Registry->Resolve(TEXT("character_version_transition"),Seen.RuleId)));
    if (!Rule.IsValid() || Rule->DefinitionId!=Seen.RuleId || !Rule->ValidateDefinition(Error) ||
        (Seen.bHasLiveBody && !Body.IsValid()) || (!Seen.TargetPath.IsEmpty() && !Target.IsValid())) return Changed();
    TArray<TUniquePtr<FOGDefinitionConsumerLease>> Consumers;
    const auto Retain=[&](FName System,const FOGContentId& Id,UDataAsset* Asset,bool bAllowBase=false)
    {
        if (!IsValid(Asset)) return false;
        auto Lease=Registry->AcquireConsumer(System,Id,Asset,Host,Error,bAllowBase);
        if (!Lease) return false;
        Consumers.Add(MoveTemp(Lease));
        return true;
    };
    if (!Retain(TEXT("character_version_transition"),Seen.RuleId,Rule.Get())) return false;
    if (Target.IsValid() && !Retain(TEXT("appearance"),Seen.ToVersionId,Target.Get(),true)) return false;
    if (auto* Visual=Registry->Resolve(TEXT("character_visual"),Seen.ToVersionId))
        if (!Retain(TEXT("character_visual"),Seen.ToVersionId,Visual)) return false;
    if (Seen.TargetProfile.IsValid() && !Retain(TEXT("binding"),Seen.TargetProfile,
        Registry->Resolve(TEXT("binding"),Seen.TargetProfile))) return false;

    TArray<FOGSystemBindingEntry> Projected;
    if (!UOGSystemBindingComponent::ResolveProfileBindings(Seen.TargetProfile,Seen.EntityState,Projected,Error)) return false;
    TStrongObjectPtr<UOGCharacterConstitutionDefinition> Constitution;
    TArray<TSharedPtr<const FOGReferenceMotionClip,ESPMode::ThreadSafe>> LayerSources;
    UOGCharacterAppearanceComponent::FOwnedBinding NextBinding;
    UOGCharacterAppearanceComponent::FVersionCandidate Stage;
    TSharedPtr<FOGNativeMovementHullChange> MovementHull;
    TStrongObjectPtr<UOGSharedPoseAdaptationDefinition> TargetPose;
    bool NoBody=false;
    {
        TGuardValue<bool> Preparing(Body.IsValid()?Body->bRefreshing:NoBody,true);
        if (Seen.bHasLiveBody)
        {
            NextBinding=Body->OwnedBinding;
            NextBinding.Version=Seen.ToVersionId;
            if (!Body->InstallAppearance(Target.Get(),Seen.TargetWardrobe,Seen.bSafe,&NextBinding,Error,&Stage)) return false;
            if (!Stage.PrepareAccessories(*Body.Get(),Core,Seen.Mechanics,Error)) return false;
        }
        // Resolve optional-package and source-clip consumers before the write
        // lock. Use the same chain, per-part rig and mask resolution as the
        // actual receiver. No synthetic pose and no activation on the old body.
        for (const auto& Entry:Projected)
        {
            const auto& Ref=Entry.Definition;
            auto* Definition=Registry->Resolve(Ref.System,Ref.Id);
            if (!Retain(Ref.System,Ref.Id,Definition)) return false;
            if (Ref.System==TEXT("constitution"))
            {
                if (Constitution.IsValid()) return Changed();
                Constitution.Reset(Cast<UOGCharacterConstitutionDefinition>(Definition));
                if (!Constitution.IsValid() || Constitution->DefinitionId!=Ref.Id ||
                    !Constitution->ValidateDefinition(Error)) return Changed();
            }
            if (Seen.bHasLiveBody && Ref.System==TEXT("pose_adaptation"))
            {
                auto* Pose=Cast<UOGSharedPoseAdaptationDefinition>(Definition);
                TArray<TSharedPtr<const FOGReferenceMotionClip,ESPMode::ThreadSafe>> Clips;
                TArray<TUniquePtr<FOGDefinitionConsumerLease>> Leases;
                TArray<UOGSharedPoseAdaptationReceiver::FPart> Parts;
                if (!Pose || TargetPose.IsValid() || !Entry.ReceiverClass ||
                    !Entry.ReceiverClass->IsChildOf(UOGSharedPoseAdaptationReceiver::StaticClass()) ||
                    !Pose->ValidateDefinition(Error) || !Stage.Controller.IsValid() ||
                    !UOGSharedPoseAdaptationReceiver::PrepareLayers(Pose,Stage.Controller.Get(),&Core,
                        Clips,Leases,Parts,Error)) return false;
                TargetPose.Reset(Pose);
                for (auto& Clip:Clips) LayerSources.Add(MoveTemp(Clip));
                for (auto& Lease:Leases) Consumers.Add(MoveTemp(Lease));
            }
        }
        if (Seen.bHasLiveBody && (!IsValid(Body.Get()) ||
            !Stage.PrepareMotion(*Body.Get(),TargetPose.Get(),Error))) return false;
    }

    if (Seen.bHasLiveBody)
    {
        auto* Systems=Seen.Systems.Get();
        const auto Wanted=Constitution.IsValid()?Constitution->MovementHull:FOGCharacterMovementHull();
        if (!IsValid(Body.Get()) || (Wanted.Shape!=EOGCharacterMovementShape::Inherit && !Systems))
            return Changed();
        if (Systems && !FOGNativeMovementHullChange::Stage(Body->GetOwner(),Wanted,Systems->ActiveHull,MovementHull,Error))
            return false;
    }
    // Synchronous loading and RegisterComponent may reenter the engine.
    // Revalidate the actual selection and the exact database boundary.
    FOGCharacterVersionReview Final;
    FOGCanonicalReadStamp Now;
    if (!Review(Core,Seen.Owner,Seen.Manifestation,Seen.RuleId,Final,Error) || !Matches(Final) ||
        Core.GetWorldStore()!=Store || Core.GetOptionalPackageHost()!=Host || Core.GetCanonicalWorldTick()!=Tick ||
        !Store->TryGetCanonicalReadStamp(Now) || Now!=Source || UOGDefinitionLibrary::Get()!=Registry ||
        Final.Target.Get()!=Target.Get()) return Changed();

    TGuardValue<bool> Publishing(Body.IsValid()?Body->bRefreshing:NoBody,true);
    const auto Intact=[&](FString& Failure)
    {
        if (!Core.IsCoreReady() || Core.GetWorldStore()!=Store || Core.GetOptionalPackageHost()!=Host ||
            Core.GetCanonicalWorldTick()!=Tick || !HasOwner(Core,Seen.Owner) ||
            !FOGCharacterVersionMechanics::MatchesBoundary(Core,Seen.Manifestation,Seen.Mechanics) ||
            UOGDefinitionLibrary::Get()!=Registry || Registry->GetRevision()!=Seen.DefinitionRevision ||
            Registry->Resolve(TEXT("character_version_transition"),Seen.RuleId)!=Rule.Get() ||
            Rule->IdentityId!=Seen.IdentityId || Rule->FromVersionId!=Seen.FromVersionId ||
            Rule->ToVersionId!=Seen.ToVersionId || Rule->RequiredFormId!=Seen.RequiredFormId)
        { Failure=TEXT("The owner, World or published Version rule changed."); return false; }
        for (const auto& Lease:Consumers) if (!Lease || !Lease->ValidateResidency(Failure)) return false;
        if (!Seen.bHasLiveBody) return true;
        auto* Systems=Seen.Systems.Get();
        if (!IsValid(Body.Get()) || Body->PublicationSerial!=Seen.BodySerial || !Body->bOwnedBound ||
            Body->BoundCore.Get()!=&Core || Body->bInstalling || Body->bUpdatingEquipment || Body->bReleasing ||
            Body->bSfwPresentation!=Seen.bSafe || Body->OwnedBinding.Manifestation!=Seen.Manifestation ||
            Body->OwnedBinding.Version!=Seen.FromVersionId || Body->OwnedBinding.ContractOwner!=Seen.Owner ||
            !Body->HasCompleteNativeAppearance() || !Body->GetMotionController()->IsIndependentAppearanceBoundary() ||
            Seen.Systems.IsStale() || (Systems && (!Systems->bAutoRefreshEnabled || Systems->bBinding ||
                Systems->CanonicalEntityId!=Seen.Manifestation || Systems->BindingGeneration!=Seen.SystemSerial ||
                Systems->BoundCore.Get()!=&Core || Systems->GetOwner()!=Body->GetOwner())))
        { Failure=TEXT("Live form preparation lost its previous native body or composition."); return false; }
        TArray<UOGInteractionParticipantComponent*> Participants;
        Body->GetOwner()->GetComponents(Participants);
        for (auto* P:Participants) if (IsValid(P) && P->IsInInteractionPresentation())
        { Failure=TEXT("The current participant is performing a synchronized interaction."); return false; }
        for (const auto& Part:Body->ActiveParts) if (IsValid(Part.Get()))
            for (auto* Child:Part->GetAttachChildren())
                if (IsValid(Child) && !Body->OwnsNativeAccessory(Child) &&
                    !Body->ActiveParts.ContainsByPredicate([&](const auto& Other){return Other.Get()==Child;}))
                { Failure=TEXT("The previous body acquired another attachment before commit."); return false; }
        return (!MovementHull || MovementHull->ValidateBefore(Failure)) && Stage.IsIntact(*Body.Get(),Failure);
    };
    if (!Intact(Error)) return false;

    FOGEntityId CommittedTransition;
    const auto Prepare=[&](const FOGCharacterManifestationRecord& Before,const FOGCharacterManifestationRecord& Next,
        FJsonObject& Payload,FString& Failure)
    {
        if (!Intact(Failure)) return false;
        if (Before.ManifestationId!=Seen.Manifestation || Next.ManifestationId!=Seen.Manifestation ||
            Before.ActiveVersionId!=Seen.FromVersionId || Next.ActiveVersionId!=Seen.ToVersionId ||
            Before.OwningRulerId!=Seen.Owner || Before.AcquisitionWorldTick!=Seen.AcquiredTick ||
            Next.IdentityId!=Seen.IdentityId || Next.OwningRulerId!=Seen.Owner)
        { Failure=TEXT("The exact copy changed while entering the Version transaction."); return false; }
        FOGFoundationCharacterContext Context;
        Context.EntityId=Context.ManifestationId=Seen.Manifestation; Context.OwnerEntityId=Seen.Owner;
        // This is the trusted progression transaction's *actual* target,
        // never the body the renderer or preview said the player could have.
        FOGCommittedCharacterConstitution Physical;
        if (!FOGCharacterConstitutionQuery::ResolveInActionTransaction(*Store,Context,Host,Physical,Failure,Tick)) return false;
        if (Physical.ProfileId!=Seen.TargetProfile || Physical.bHasConstitution!=Constitution.IsValid() ||
            (Physical.bHasConstitution && (Physical.DefinitionId!=Constitution->DefinitionId ||
                Physical.Projection.BodyPlanId!=Constitution->BodyPlanId)))
        { Failure=TEXT("The prepared physical profile does not match the authorized Version."); return false; }
        bool Found=false;
        FName Kind; FString State; int64 Revision=0;
        TArray<FOGSystemBindingEntry> Actual;
        if (!Store->TryReadEntity(Seen.Manifestation,Found,Kind,State,Revision,Failure) || !Found ||
            Kind!=TEXT("character_manifestation") ||
            !UOGSystemBindingComponent::ResolveCanonicalBindings(*Store,Seen.Manifestation,State,Actual,Failure)) return false;
        if (Actual.Num()!=Projected.Num())
        { Failure=TEXT("The active component selection no longer matches the prepared form."); return false; }
        for (int32 I=0;I<Actual.Num();++I)
        {
            const auto& A=Actual[I]; const auto& B=Projected[I];
            if (A.Slot!=B.Slot || A.Definition.System!=B.Definition.System || A.Definition.Id!=B.Definition.Id ||
                A.Definition.MinimumVersion!=B.Definition.MinimumVersion || A.ReceiverClass.Get()!=B.ReceiverClass.Get())
            { Failure=TEXT("A prepared form would acquire a different native component."); return false; }
        }
        TArray<FOGEquipmentBindingRecord> Worn;
        FOGEntityId Transition; FString Exact;
        if (!Payload.TryGetStringField(TEXT("transition_id"),Exact) ||
            !FGuid::ParseExact(Exact,EGuidFormats::DigitsWithHyphensLower,Transition.Value) ||
            !Transition.IsValid() || !Transition.ToString().Equals(Exact,ESearchCase::CaseSensitive))
        { Failure=TEXT("The physical preparation has no exact owning transition."); return false; }
        if (!Store->ListEquipmentBindings(Seen.Manifestation,Worn,Failure) ||
            !FOGCharacterVersionMechanics::VerifyEquipment(*Store,Seen.Manifestation,Seen.Mechanics,Tick,Failure,&Transition)) return false;
        FOGEquipmentGameplayService Equipment(*Store,Host);
        for (const auto& Binding:Worn)
        {
            bool Allowed=false; FOGItemInstanceRecord Item;
            if (!Store->TryReadItemInstance(Binding.ItemId,Found,Item,Failure) || !Found ||
                !Equipment.CanAttach(Seen.Manifestation,Item,Binding.SlotId,Tick,Allowed,Failure)) return false;
            if (!Allowed || Physical.Projection.UnavailableEquipmentSlots.Contains(Binding.SlotId))
            { Failure=TEXT("A retained item has no physical support on the resulting body."); return false; }
        }

        TArray<TSharedPtr<FJsonValue>> BoundTags;
        TSet<UPrimitiveComponent*> MissingParts;
        if (Seen.bHasLiveBody && Physical.bHasConstitution)
        {
            // Validate the exact set that remains *after* publication. Neither
            // duplicate old tags nor a hidden actor template can stand in for
            // a required new part. Independent existing primitives may remain.
            AActor* Owner=Body->GetOwner(); TArray<UPrimitiveComponent*> Primitives;
            Owner->GetComponents(Primitives);
            Primitives.RemoveAll([&](UPrimitiveComponent* P)
            {
                return !IsValid(P) || Body->OwnsNativeAccessory(P) ||
                    Body->BodyComponentNamesToReplace.Contains(P->GetFName()) ||
                    Body->ActiveParts.ContainsByPredicate([&](const auto& Retiring){return Retiring.Get()==P;});
            });
            TArray<UOGCharacterConstitutionReceiver::FBoundPart> Resolved;
            if (!UOGCharacterConstitutionReceiver::ResolveNativeParts(*Constitution.Get(),Owner,Primitives,Resolved,Failure)) return false;
            for (const auto& Part:Resolved)
            {
                auto* Component=Part.Component.Get();
                if (!IsValid(Component)) return false;
                for (auto* Parent=Component->GetAttachParent();Parent;Parent=Parent->GetAttachParent())
                    if (Body->OwnsNativeAccessory(Parent) ||
                        Body->ActiveParts.ContainsByPredicate([&](const auto& P){return P.Get()==Parent;}))
                    { Failure=TEXT("A retained body part depends on a retiring parent."); return false; }
                auto Evidence=MakeShared<FJsonObject>();
                Evidence->SetStringField(TEXT("part_id"),Part.Id.ToString());
                Evidence->SetStringField(TEXT("tag"),Part.Tag.ToString());
                Evidence->SetBoolField(TEXT("present"),Physical.Projection.PresentParts.Contains(Part.Id));
                if (!Physical.Projection.PresentParts.Contains(Part.Id)) MissingParts.Add(Component);
                BoundTags.Add(MakeShared<FJsonValueObject>(Evidence));
            }
        }
        if (Seen.bHasLiveBody && !Stage.ProveAccessories(Worn,MissingParts,Payload,Failure)) return false;
        if (Seen.bChangesWardrobe)
        {
            FOGManifestationPresentationStateRecord Saved;
            if (!Target.IsValid() || Seen.TargetWardrobe!=Target->SafeDefaultWardrobe ||
                Seen.WardrobeField!=Target->WardrobeStateJsonField || Seen.WardrobeField.IsNone() ||
                !Store->TryReadManifestationPresentationState(Seen.Manifestation,Found,Saved,Failure) || !Found ||
                Saved.ManifestationId!=Seen.Manifestation || Saved.UpdatedWorldTick!=Seen.OutfitTick ||
                !Saved.OutfitStateJson.Equals(Seen.OutfitBefore,ESearchCase::CaseSensitive))
            { Failure=TEXT("The reviewed prior outfit no longer matches this character."); return false; }
            TSharedPtr<FJsonObject> Outfit;
            FString Previous;
            if (!OGVersionPresentation::ReadObject(Saved.OutfitStateJson,Outfit,Failure) ||
                !Outfit->TryGetStringField(Seen.WardrobeField.ToString(),Previous)) return false;
            Outfit->SetStringField(Seen.WardrobeField.ToString(),Seen.TargetWardrobe.ToString());
            FString Updated;
            if (!FJsonSerializer::Serialize(Outfit.ToSharedRef(),TJsonWriterFactory<>::Create(&Updated))) return false;
            Saved.OutfitStateJson=MoveTemp(Updated);
            if (!FOGFoundationCharacterRuntime(*Store,Host).SetPresentation(Context,Saved,Tick,Failure)) return false;
            Payload.SetStringField(TEXT("previous_wardrobe"),Previous);
            Payload.SetStringField(TEXT("wardrobe_field"),Seen.WardrobeField.ToString());
        }
        if (Seen.bHasLiveBody && Stage.Surface)
        {
            if (!Stage.Controller.IsValid() || !Stage.Surface->Observe(*Stage.Controller.Get(),*Store,Tick,
                Seen.Manifestation,Seen.Owner,Seen.IdentityId,Seen.ToVersionId,Seen.bSafe,true,Failure)) return false;
            Payload.SetNumberField(TEXT("prepared_surface_channels"),Stage.Surface->NumChannels());
        }
        if (!Intact(Failure)) return false;
        Payload.SetStringField(TEXT("prepared_transition_id"),Transition.ToString());
        TSet<FName> SeenCapabilities;
        TArray<FString> Capabilities;
        for (const FName Capability:Physical.Projection.Capabilities)
        {
            if (Capability.IsNone()) { Failure=TEXT("The resulting constitution supplied an empty capability."); return false; }
            if (!SeenCapabilities.Contains(Capability))
            { SeenCapabilities.Add(Capability); Capabilities.Add(Capability.ToString()); }
        }
        Capabilities.Sort([](const FString& A,const FString& B){return A.Compare(B,ESearchCase::CaseSensitive)<0;});
        TArray<TSharedPtr<FJsonValue>> CapabilityEvidence;
        for (const auto& Value:Capabilities) CapabilityEvidence.Add(MakeShared<FJsonValueString>(Value));
        Payload.SetArrayField(TEXT("prepared_capabilities"),MoveTemp(CapabilityEvidence));
        CommittedTransition=Transition;
        Payload.SetBoolField(TEXT("prepared_live_body"),Seen.bHasLiveBody);
        if (Seen.bHasLiveBody)
        {
            Payload.SetArrayField(TEXT("prepared_native_parts"),BoundTags);
            Payload.SetNumberField(TEXT("prepared_assembly_parts"),Stage.Parts.Num());
            Payload.SetStringField(TEXT("prepared_rig"),Stage.Controller->RigProfile.ToString());
            Payload.SetNumberField(TEXT("prepared_pose_layers"),LayerSources.Num());
            Stage.DescribeMotion(Payload);
            if (MovementHull) MovementHull->Describe(Payload);
            if (Stage.Articulation) Stage.Articulation->Describe(Payload);
        }
        if (Physical.ProfileId.IsValid()) Payload.SetStringField(TEXT("body_profile"),Physical.ProfileId.ToString());
        if (Physical.bHasConstitution)
        {
            Payload.SetStringField(TEXT("constitution_id"),Physical.DefinitionId.ToString());
            Payload.SetStringField(TEXT("body_plan_id"),Physical.Projection.BodyPlanId.ToString());
        }
        if (!Seen.TargetWardrobe.IsNone()) Payload.SetStringField(TEXT("requested_wardrobe"),Seen.TargetWardrobe.ToString());
        return true;
    };

    // Called by the progression owner only AFTER durable commit and after
    // installation of any retained encounter candidate, before combat handoff.
    // Native publication may be interrupted; payment and canonical changes are
    // never repeated to recover the actor.
    bool Published=false;
    const auto Publish=[&]()
    {
        if (Published) return;
        Published=true;
        if (!Seen.bHasLiveBody) return;
        TStrongObjectPtr<UOGSystemBindingComponent> NativeSystems(Seen.Systems.Get());
        TSharedPtr<FOGNativeMovementHullChange> NoSystems;
        TGuardValue<TSharedPtr<FOGNativeMovementHullChange>> ReviewedRoot(
            NativeSystems.IsValid()?NativeSystems->ReviewedHull:NoSystems,MovementHull);
        TArray<FOGWorldEvent> Latest;
        if (!IsValid(Body.Get()) || Body->PublicationSerial!=Seen.BodySerial ||
            (MovementHull && !NativeSystems.IsValid()) ||
            Body->BoundCore.Get()!=&Core || !Core.IsCoreReady() || Core.GetWorldStore()!=Store ||
            Core.GetOptionalPackageHost()!=Host || UOGDefinitionLibrary::Get()!=Registry ||
            Registry->GetRevision()!=Seen.DefinitionRevision || !IsValid(Target.Get()) ||
            !CommittedTransition.IsValid() ||
            !Store->ListWorldEvents(Seen.Manifestation,TEXT("character.version_transition"),false,1,Latest,Error) ||
            Latest.Num()!=1 || Latest[0].EventId!=CommittedTransition || Latest[0].PrimaryEntity!=Seen.Manifestation ||
            !Body->InstallAppearance(Target.Get(),Seen.TargetWardrobe,Seen.bSafe,&NextBinding,Error,&Stage))
        {
            bPresentationPending=true;
            if (IsValid(Body.Get()) && Body->bOwnedBound && Body->OwnedBinding.Manifestation==Seen.Manifestation &&
                Body->OwnedBinding.Version==Seen.FromVersionId && Body->BoundCore.Get()==&Core)
            {
                FString Withdrawal;
                Body->SuspendCanonicalAppearance(Withdrawal);
                Body->bRefreshRequested=true;
                Body->SetComponentTickEnabled(true);
            }
        }
    };
    FOGCharacterProgressionService Progression(*Store,Host);
    if (!Progression.TransitionResolved(Seen.Owner,Seen.Manifestation,*Rule.Get(),Tick,Error,
        Prepare,&Source,&Core,&Seen.Mechanics,Publish))
    {
        if (Error.IsEmpty()) Error=TEXT("The reviewed form could not be committed.");
        return false;
    }
    if (Seen.bHasLiveBody && !Published) bPresentationPending=true;
    return true;
}
