#include "World/OGEcologyHarvest.h"
#include "World/OGEcologyResponse.h"
#include "OGWorldCatchment.h"
#include "World/OGWorldSurface.h"
#include "OGSovereigntyJson.h"
#include "World/OGItemDurabilityState.h"
#include "World/OGPhysicalItemStack.h"
#include "World/OGSovereigntyService.h"
#include "World/OGCharacterWorldStateService.h"
#include "World/OGWorldExplorationService.h"
#include "World/OGStrategicRuleExecution.h"

#include "Animation/OGSharedMotionControllerComponent.h"
#include "Characters/OGCharacterAppearanceComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Combat/OGWorldActionRuntime.h"
#include "Engine/GameInstance.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "Persistence/OGWorldStore.h"
#include "Progression/OGCharacterProgressionService.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "Runtime/OGGate12RulerSessionSubsystem.h"
#include "World/OGStartingRegionPresentation.h"
#include "World/OGEcologySourceState.h"
#include "World/OGEcologySourceProvider.h"
#include "Components/StaticMeshComponent.h"

namespace
{
constexpr float MaximumReachCm = 450.f;

UOGSharedMotionControllerComponent* FindMotionController(AActor& Actor)
{
    if (const auto* Appearance = Actor.FindComponentByClass<UOGCharacterAppearanceComponent>())
        if (auto* Motion = Appearance->GetMotionController()) return Motion;
    return Actor.FindComponentByClass<UOGSharedMotionControllerComponent>();
}

void ReadSockets(AActor& Actor, FName Socket, TMap<TWeakObjectPtr<USkeletalMeshComponent>, FVector>& Out)
{
    Out.Reset();
    TInlineComponentArray<USkeletalMeshComponent*> Parts(&Actor);
    for (USkeletalMeshComponent* Part : Parts)
        if (IsValid(Part) && Part->IsRegistered() && Part->DoesSocketExist(Socket))
        {
            const FVector Pose = Part->GetSocketLocation(Socket);
            if (Pose.IsFinite()) Out.Add(Part, Pose);
        }
}
}

bool UOGEcologyHarvestDefinition::ValidateDefinition_Implementation(FString& Error) const
{
    if (!Super::ValidateDefinition_Implementation(Error)) return false;
    for (const auto* Predicate:{&AvailabilityRequirementsJson,&DiscoveryRequirementsJson,&HarvestRequirementsJson})
        if (!FOGStrategicRuleExecution::ValidatePredicate(*Predicate,Error)) return false;
    const bool bResource = RewardResource.IsValid() && RewardItem.IsEmpty() && RewardContainerType.IsEmpty();
    const bool bItem = RewardResource.IsEmpty() && RewardItem.IsValid() && RewardContainerType.IsValid() && RewardAmount <= MAX_int32;
    if (System != SystemId() || SourceMesh.IsNull() || DisplayName.IsEmpty() || (!bResource && !bItem) ||
        RewardAmount <= 0 || !FMath::IsFinite(ReachCm) || ReachCm <= 0.f || ReachCm > MaximumReachCm ||
        (!RequiredTool.IsEmpty() && !RequiredTool.IsValid()) || (!RequiredSkill.IsEmpty() && !RequiredSkill.IsValid()) ||
        (RequiredSkill.IsEmpty() != RequiredSkillState.IsNone()))
    {
        Error = TEXT("Ecology collection requires an exact physical mesh, resource reward and reachable contact.");
        return false;
    }
    for (const auto& Site : SurveySites)
        if (Site.Key.IsEmpty() || Site.Key.StartsWith(TEXT("ecology:constructed/"),ESearchCase::IgnoreCase) || !Site.Value.IsValid())
        {
            Error = TEXT("A survey requires an original source identity and a canonical location.");
            return false;
        }
    if ((!ReintroductionStock.IsEmpty() && (!ReintroductionStock.IsValid() || ReintroductionStockAmount <= 0)) ||
        (ReintroductionStock.IsEmpty() && ReintroductionStockAmount != 0) ||
        (SurveySites.IsEmpty() && !bAllowConstructedSites && (bAllowMigration || bAllowReproduction || ReintroductionStock.IsValid())))
    {
        Error = TEXT("Ecology restoration requires a binding to the original surveyed population and viable stock when used.");
        return false;
    }
    if (!bDirectCollection && (MotionSemantic.IsNone() || MotionContext.IsNone() || ToolSocket.IsNone() ||
        !FMath::IsFinite(ContactRadiusCm) || ContactRadiusCm <= 0.f || ContactRadiusCm > ReachCm))
    {
        Error = TEXT("A motion-based harvest requires an authored action, socket and contact radius.");
        return false;
    }
    return true;
}

void UOGEcologyHarvestDefinition::CollectRequiredDefinitions(TArray<FOGDefinitionReference>& Out) const
{
    Super::CollectRequiredDefinitions(Out);
    if (NaturalRecoveryDefinitionId.IsValid())
    { FOGDefinitionReference Ref; Ref.System=UOGEcologyRecoveryDefinition::SystemId(); Ref.Id=NaturalRecoveryDefinitionId; Out.Add(Ref); }
}

FString UOGEcologyHarvestDefinition::ConstructedSourceId(const FOGEntityId& Location)
{ return Location.IsValid()?TEXT("ecology:constructed/")+Location.ToString():FString(); }

bool UOGEcologyHarvestDefinition::ReadExactSite(IOGWorldStore& Store,const FString& Original,int64 Tick,
    FOGEntityId& Out,FString& Error,FOGEntityId* Construction) const
{
    Out={}; if (Construction) *Construction={};
    if (Tick<0) { Error=TEXT("Ecological binding requires canonical time."); return false; }
    Out=SurveySites.FindRef(Original);
    if (Out.IsValid() || !bAllowConstructedSites || !Original.StartsWith(TEXT("ecology:constructed/"),ESearchCase::CaseSensitive)) return true;
    FGuid Guid;
    if (!FGuid::Parse(Original.RightChop(FCString::Strlen(TEXT("ecology:constructed/"))),Guid) ||
        !Guid.IsValid() || Original!=ConstructedSourceId(FOGEntityId(Guid))) return true;
    const FOGEntityId Location(Guid);
    bool Found=false; FName Kind; FString Text; int64 Revision=0;
    if (!Store.TryReadEntity(OGSovereigntyJson::StableId(TEXT("constructed_site"),Location.ToString()),Found,Kind,Text,Revision,Error)) return false;
    if (!Found) return true;
    TSharedPtr<FJsonObject> Site; FOGEntityId Bound,Build,ReceiptId; FString Rule,Source;
    if (Kind!=TEXT("constructed_site") || !OGSovereigntyJson::Read(Text,Site,Error) ||
        !OGSovereigntyJson::Id(Site,TEXT("location_id"),Bound) || Bound!=Location ||
        !OGSovereigntyJson::Id(Site,TEXT("construction_id"),Build) ||
        !OGSovereigntyJson::Id(Site,TEXT("receipt_id"),ReceiptId))
    { Error=TEXT("Generated ecology lost its exact geographic publication."); return false; }
    if (!Site->TryGetStringField(TEXT("ecology_definition_id"),Rule) || Rule!=DefinitionId.ToString()) return true;
    if (!Site->TryGetStringField(TEXT("ecology_source_id"),Source) || Source!=Original)
    { Error=TEXT("Generated ecology source is not the admitted constituent identity."); return false; }
    FName Type; FOGEntityId Primary; int64 Published=-1; FOGLocationRecord Place;
    if (!Store.TryReadWorldEventIdentity(ReceiptId,Found,Type,Primary,Published,Error) || !Found ||
        Type!=TEXT("world.construction_completed") || Primary!=Build ||
        !Store.TryReadLocation(Location,Found,Place,Error) || !Found || Place.CreatedWorldTick!=Published)
    { if (Error.IsEmpty()) Error=TEXT("Generated ecology requires its actual completed construction and Location."); return false; }
    if (Published>Tick) return true;
    Out=Location; if (Construction) *Construction=Build; return true;
}
bool UOGEcologyHarvestDefinition::ReadConstructedGroup(IOGWorldStore& Store,const FOGEntityId& Construction,
    int64 Tick,TArray<FString>& Out,FString& Error) const
{
    Out.Reset();
    if (!bAllowConstructedSites || !Construction.IsValid()) return true;
    bool Found=false; FName Kind; FString Text; int64 Revision=0;
    if (!Store.TryReadEntity(OGSovereigntyJson::StableId(TEXT("constructed_ecology_group"),
        Construction.ToString()+TEXT(":")+DefinitionId.ToString()),Found,Kind,Text,Revision,Error)) return false;
    if (!Found) return true;
    TSharedPtr<FJsonObject> Group; FOGEntityId Build,ReceiptId; FString Rule;
    const TArray<TSharedPtr<FJsonValue>>* Rows=nullptr;
    if (Kind!=TEXT("constructed_ecology_group") || !OGSovereigntyJson::Read(Text,Group,Error) ||
        !OGSovereigntyJson::Id(Group,TEXT("construction_id"),Build) || Build!=Construction ||
        !OGSovereigntyJson::Id(Group,TEXT("receipt_id"),ReceiptId) ||
        !Group->TryGetStringField(TEXT("definition_id"),Rule) || Rule!=DefinitionId.ToString() ||
        !Group->TryGetArrayField(TEXT("source_ids"),Rows) || !Rows)
    { Error=TEXT("Generated ecology group lost its exact construction membership."); return false; }
    FName Type; FOGEntityId Primary; int64 Published=-1;
    if (!Store.TryReadWorldEventIdentity(ReceiptId,Found,Type,Primary,Published,Error) || !Found ||
        Primary!=Build || Type!=TEXT("world.construction_completed")) return false;
    if (Published>Tick) return true;
    TSet<FString> Unique;
    for (const auto& Row:*Rows)
    {
        FString Source;
        if (!Row || !Row->TryGetString(Source) || !FOGEcologySourceState::IsQualifiedSource(Source) ||
            !Source.StartsWith(TEXT("ecology:constructed/"),ESearchCase::CaseSensitive) || Unique.Contains(Source))
        { Error=TEXT("Generated ecology group contains an invalid or duplicate member."); return false; }
        FOGEntityId Site, MemberConstruction;
        if (!ReadExactSite(Store,Source,Tick,Site,Error,&MemberConstruction)) return false;
        if (!Site.IsValid() || MemberConstruction!=Construction)
        { Error=TEXT("Generated ecology group includes a member outside its admitted construction."); return false; }
        Unique.Add(Source); Out.Add(Source);
    }
    return true;
}

bool UOGEcologyHarvestDefinition::ReadSourceQualification(IOGWorldStore& Store,const FString& OriginalSource,
    const FOGEntityId& Ruler,const FOGEntityId& Unit,int64 Tick,bool Survey,FString& Unmet,FString& Error,FOGOptionalPackageHost* Host) const
{
    Unmet.Reset(); FOGEntityId Location;
    if (!ReadExactSite(Store,OriginalSource,Tick,Location,Error)) return false;
    if (!Location.IsValid())
    {
        if (FOGEcologySourceState::IsQualifiedSource(OriginalSource)) Unmet=TEXT("This population has no exact admitted habitat.");
        return true; // Preserved unsurveyed legacy sources keep their existing physical contract.
    }
    FOGEcologySourceState Source;
    if (!Source.Read(Store,OriginalSource,Error) || !Source.RequirePopulationStateAt(Tick,Error)) return false;
    FOGStrategicRuleContext C; C.ActorId=Unit; C.SubjectId=Source.Id; C.TargetId=Source.Id; C.LocationId=Location; C.WorldTick=Tick; C.PackageHost=Host;
    C.Bindings.Add(TEXT("owner"),Ruler); C.Bindings.Add(TEXT("source"),Source.Id); C.Facts=MakeShared<FJsonObject>(); C.Evidence=MakeShared<FJsonObject>();
    C.Facts->SetBoolField(TEXT("depleted"),Source.bRemoved); C.Facts->SetBoolField(TEXT("survey"),Survey);
    C.Facts->SetBoolField(TEXT("harvest_preserves_viability"),bHarvestPreservesViability);
    C.Facts->SetStringField(TEXT("original_source_id"),OriginalSource);
    if (Source.Payload) C.Facts->SetObjectField(TEXT("source_state"),Source.Payload);
    bool Found=false; FOGLocationRecord Place;
    if (!Store.TryReadLocation(Location,Found,Place,Error)) return false;
    if (!Found || Place.LatestGeometryWorldTick>Tick) { Unmet=TEXT("The source's current habitat is unavailable."); return true; }
    FOGWorldSiteGround Support;
    if (!FOGWorldSurfaceService::ReadSupportAt(Store,Location,Tick,Support,Error)) return false;
    if (!Support.CanRealize()) { Unmet=TEXT("The habitat no longer has physical support."); return true; }
    if (!OGWorldCatchment::Attach(Store,Location,Tick,C.Facts,TEXT("habitat_terrain"),Error)) return false;
    const TSharedPtr<FJsonObject>* Population=nullptr;
    if (Source.IsQuantified() && Source.Payload->TryGetObjectField(TEXT("population_v1"),Population) &&
        Population && *Population && (*Population)->HasField(TEXT("habitat_responses_v1")))
    {
        FOGEcologyPopulation Terms; UOGEcologyHarvestDefinition* Actual=nullptr;
        OGEcologyCycle::FHabitat Habitat; FOGEcologyResponse Response;
        if (!OGEcologyCycle::ReadTerms(Store,Source,Tick,Terms,Actual,Error) || Actual!=this ||
            !OGEcologyCycle::HabitatAt(Store,Source,Tick,Habitat,Error) ||
            !FOGEcologyResponse::Read(Store,Source,Terms,Habitat,Tick,Host,Response,Error)) return false;
        // Conditions can restrict collection under pressure. No stage
        // grants a survey, an extraction, a different yield or a hit.
        C.Facts->SetStringField(TEXT("habitat_response_id"),Response.Stage.ToString());
        C.Facts->SetStringField(TEXT("effective_capacity_exact"),LexToString(Response.Capacity));
        C.Facts->SetBoolField(TEXT("source_over_capacity"),Source.Count>Response.Capacity);
    }
    C.TerritoryId=Place.TerritoryId; C.Facts->SetBoolField(TEXT("habitat_accessible"),Place.bPhysicallyAccessible);
    bool Available=false,Qualified=false;
    if (!FOGStrategicRuleExecution::Evaluate(Store,AvailabilityRequirementsJson,C,Available,Error) ||
        !FOGStrategicRuleExecution::Evaluate(Store,Survey?DiscoveryRequirementsJson:HarvestRequirementsJson,C,Qualified,Error)) return false;
    if (!Available) Unmet=TEXT("The source is unavailable under its actual ecological conditions.");
    else if (!Qualified) Unmet=Survey?TEXT("The source is not recognizable through the observer's actual capabilities."):TEXT("The source's actual extraction requirements are not satisfied.");
    return true;
}

UOGEcologyHarvestComponent::UOGEcologyHarvestComponent()
{
    PrimaryComponentTick.bCanEverTick = true;
    PrimaryComponentTick.bStartWithTickEnabled = false;
    PrimaryComponentTick.TickGroup = TG_PostPhysics;
}

bool UOGEcologyHarvestComponent::TraceAim(FHitResult& Out) const
{
    const auto* Pawn = Cast<AOGWorldPrototypeCharacter>(GetOwner());
    const auto* Controller = Pawn ? Cast<APlayerController>(Pawn->GetController()) : nullptr;
    if (!Controller || !Controller->IsLocalController() || !Pawn->IsFoundationWorldInputAllowed() || !GetWorld()) return false;
    FVector Origin;
    FRotator Direction;
    Pawn->GetActorEyesViewPoint(Origin, Direction);
    const FRotator Aim = Controller->GetControlRotation();
    if (!Origin.IsFinite() || Aim.ContainsNaN()) return false;
    FCollisionQueryParams Params(SCENE_QUERY_STAT(OGHarvestAim), true, Pawn);
    return GetWorld()->LineTraceSingleByChannel(Out, Origin, Origin + Aim.Vector() * MaximumReachCm, ECC_Visibility, Params);
}

UOGEcologyHarvestDefinition* UOGEcologyHarvestComponent::FindDefinition(const FHitResult& Hit) const
{
    const auto* Provider=Cast<IOGEcologySourceProvider>(Hit.GetActor());
    if (!Hit.bBlockingHit || !Provider) return nullptr;
    FString Source,Error;
    if (!Provider->ResolveEcologyHit(Hit,Source,Error)) return nullptr;
    const auto* Instances = Cast<UStaticMeshComponent>(Hit.GetComponent());
    if (!Instances || !Instances->GetStaticMesh()) return nullptr;
    auto* Library = UOGDefinitionLibrary::Get();
    if (!Library) return nullptr;
    TArray<UDataAsset*> Definitions;
    Library->List(UOGEcologyHarvestDefinition::SystemId(), UOGEcologyHarvestDefinition::StaticClass(), Definitions);
    const FSoftObjectPath Mesh(Instances->GetStaticMesh());
    const FString ExactRule=Provider->GetEcologyRuleId();
    UOGEcologyHarvestDefinition* Match = nullptr;
    for (auto* Asset : Definitions)
    {
        auto* Definition = Cast<UOGEcologyHarvestDefinition>(Asset);
        if (!Definition || Definition->SourceMesh.ToSoftObjectPath() != Mesh ||
            (!ExactRule.IsEmpty() && Definition->DefinitionId.ToString()!=ExactRule)) continue;
        if (Match) return nullptr; // Competing recipes for one mesh require an explicit authored selector.
        Match = Definition;
    }
    return Match;
}

UOGGameCoreSubsystem* UOGEcologyHarvestComponent::ResolveWorldAuthority(
    FOGEntityId& Ruler, FOGEntityId& ControlledUnit, FString& Error) const
{
    auto* Pawn = Cast<AOGWorldPrototypeCharacter>(GetOwner());
    auto* Game = Pawn ? Pawn->GetGameInstance() : nullptr;
    auto* Core = Game ? Game->GetSubsystem<UOGGameCoreSubsystem>() : nullptr;
    auto* Store = Core ? Core->GetWorldStore() : nullptr;
    auto* Session = Game ? Game->GetSubsystem<UOGGate12RulerSessionSubsystem>() : nullptr;
    if (!Pawn || !Core || !Core->IsCoreReady() || !Store || !Store->IsOpen() || Store->IsWriteTransactionActive() ||
        !Session || !Session->IsBoundToStoredRuler() || !Pawn->IsLocallyControlled() || !Pawn->IsFoundationWorldInputAllowed())
    {
        Error = TEXT("Harvest requires the local Ruler and an available World action.");
        return nullptr;
    }
    Ruler = Session->BoundRulerId;
    ControlledUnit = Ruler;
    if (const auto* Party = Pawn->FindComponentByClass<UOGWorldPartyRuntimeComponent>())
    {
        const auto& Slots = Party->GetSlots();
        const int32 Index = Party->GetControlledSlot();
        if (Slots.IsValidIndex(Index) && Slots[Index].Unit.UnitEntityId.IsValid())
        {
            if (Slots[Index].bDefeated || !Slots[Index].bAvailable)
            {
                Error = TEXT("The controlled character is unavailable.");
                return nullptr;
            }
            ControlledUnit = Slots[Index].Unit.UnitEntityId;
        }
    }

    if (ControlledUnit != Ruler)
    {
        bool Commandable=false;
        if (!FOGCharacterWorldStateService(*Store).CanCommandIndividual(Ruler,ControlledUnit,Core->GetCanonicalWorldTick(),NAME_None,Commandable,Error)) return nullptr;
        if (!Commandable)
        {
            Error = TEXT("The controlled Manifestation is no longer owned and active.");
            return nullptr;
        }
    }
    return Core;
}

bool UOGEcologyHarvestComponent::CanHarvest(const UOGEcologyHarvestDefinition& Definition,
    FOGEntityId& Ruler, FOGEntityId& ControlledUnit, FString& Error) const
{
    auto* Core = ResolveWorldAuthority(Ruler, ControlledUnit, Error);
    if (!Core) return false;
    FString Unmet;
    if (!Definition.ReadQualification(*Core->GetWorldStore(), Ruler, ControlledUnit, Core->GetCanonicalWorldTick(), Unmet, Error)) return false;
    if (Unmet.IsEmpty()) return true;
    Error = MoveTemp(Unmet);
    return false;
}

bool UOGEcologyHarvestDefinition::ReadQualification(IOGWorldStore& Store,
    const FOGEntityId& Ruler, const FOGEntityId& Unit, int64 AsOfWorldTick, FString& Unmet, FString& Error) const
{
    Unmet.Reset();
    if (RequiredTool.IsValid())
    {
        TArray<FOGEquipmentBindingRecord> Gear;
        if (!Store.ListEquipmentBindings(Unit, Gear, Error)) return false;
        bool bEquipped = false;
        for (const auto& Binding : Gear)
        {
            FOGItemInstanceRecord Tool;
            bool bFound = false;
            if (!Store.TryReadItemInstance(Binding.ItemId, bFound, Tool, Error)) return false;
            if (!bFound || Tool.DefinitionId!=RequiredTool) continue;
            bool LawfulOwner=Tool.OwnerEntityId==Ruler || Tool.OwnerEntityId==Unit;
            if (!LawfulOwner && !FOGCharacterWorldStateService(Store).CanManageIndividual(
                Tool.OwnerEntityId,Unit,AsOfWorldTick,NAME_None,LawfulOwner,Error)) return false;
            if (!LawfulOwner) continue;
            bool bExact=false; FOGEquipmentBindingRecord Exact;
            if (!Store.TryReadEquipmentBindingByItem(Tool.ItemId,bExact,Exact,Error)) return false;
            if (!bExact || Exact.WearerEntityId!=Unit || Exact.SlotId!=Binding.SlotId || Exact.StateJson!=Binding.StateJson)
                continue;
            bool bAvailable=false;
            FString CustodyReason;
            if (!FOGPhysicalItemStack::ReadCustodyAvailability(Store,Tool,bAvailable,CustodyReason,Error)) return false;
            if (!bAvailable) continue;
            if (!FOGPhysicalItemStack::ReadAvailableAt(Tool,AsOfWorldTick,bAvailable,Error)) return false;
            if (!bAvailable) continue;
            FOGItemDurabilityState Condition;
            if (!FOGItemDurabilityState::Read(Tool.DurabilityStateJson,Condition,Error)) return false;
            if (Condition.IsUsable()) { bEquipped=true; break; }
        }
        if (!bEquipped)
        {
            Unmet = TEXT("The character needs the equipped harvesting tool.");
            return true;
        }
    }
    if (RequiredSkill.IsValid())
    {
        TArray<FOGEntitySkillRecord> Skills;
        if (!Store.ListEntitySkills(Unit, Skills, Error)) return false;
        const auto* Skill = Skills.FindByPredicate([&](const auto& Row)
            { return Row.OwnerEntityId == Unit && Row.SkillId == RequiredSkill; });
        bool bQualified = false;
        if (Skill && !FOGCharacterProgressionService(Store).ReadSkillStateAt(
                *Skill, RequiredSkillState, AsOfWorldTick, bQualified, Error)) return false;
        if (!bQualified)
        {
            Unmet = TEXT("The character needs the matching harvesting skill.");
            return true;
        }
    }
    return true;
}

bool UOGEcologyHarvestComponent::TryHarvestFromView()
{
    FHitResult Hit;
    return TraceAim(Hit) && TryHarvest(Hit);
}

FString UOGEcologyHarvestComponent::ReadPrompt()
{
    if (!GetWorld()) return FString();
    const double Now = GetWorld()->GetRealTimeSeconds();
    if (Now < PromptCheck) return Prompt;
    PromptCheck = Now + .15;
    Prompt.Reset();
    if (Request.IsValid()) return Prompt;
    FHitResult Hit;
    if (!TraceAim(Hit)) return Prompt;
    const auto* Definition = FindDefinition(Hit);
    if (!Definition || FVector::DistSquared(GetOwner()->GetActorLocation(), Hit.ImpactPoint) > FMath::Square(Definition->ReachCm))
        return Prompt;
    FString Source, Error;
    const auto* Generator = Cast<IOGEcologySourceProvider>(Hit.GetActor());
    if (!Generator || !Generator->ResolveEcologyHit(Hit, Source, Error)) return Prompt;
    bool bSurvey = Definition->SurveySites.Contains(Source) || Source.StartsWith(TEXT("ecology:constructed/"),ESearchCase::CaseSensitive);
    if (bSurvey)
    {
        FOGEntityId Owner, Unit;
        auto* Core = ResolveWorldAuthority(Owner, Unit, Error);
        FOGEcologySourceState State;
        bool bKnown = false;
        if (!Core || !State.Read(*Core->GetWorldStore(), Source, Error) ||
            !State.IsKnownTo(*Core->GetWorldStore(), Owner, Core->GetCanonicalWorldTick(), bKnown, Error)) return Prompt;
        bSurvey = !bKnown;
        FString Unmet;
        if (!Definition->ReadSourceQualification(*Core->GetWorldStore(),Source,Owner,Unit,Core->GetCanonicalWorldTick(),bSurvey,
            Unmet,Error,Core->GetOptionalPackageHost()) || !Unmet.IsEmpty()) return Prompt;
    }
    Prompt = FString(bSurvey ? TEXT("Survey ") : TEXT("Harvest ")) + Definition->DisplayName.ToString();
    return Prompt;
}

FString UOGEcologyHarvestComponent::ReadFeedback() const
{
    return GetWorld() && GetWorld()->GetRealTimeSeconds() <= FeedbackUntil ? Feedback : FString();
}

bool UOGEcologyHarvestComponent::TryHarvest(const FHitResult& Hit)
{
    auto* Definition = FindDefinition(Hit);
    auto* Generator = Cast<IOGEcologySourceProvider>(Hit.GetActor());
    if (!Definition || !Generator || !GetOwner()) return false;
    Feedback.Reset();
    FeedbackUntil = GetWorld() ? GetWorld()->GetRealTimeSeconds() + 3. : 0.;
    if (Request.IsValid()) { Feedback = TEXT("Harvesting is already in progress."); return true; }
    if (!Definition->ValidateDefinition(Feedback)) return true;
    if (!Hit.ImpactPoint.IsFinite() ||
        FVector::DistSquared(GetOwner()->GetActorLocation(), Hit.ImpactPoint) > FMath::Square(Definition->ReachCm))
    {
        Feedback = TEXT("The source is outside harvesting reach.");
        return true;
    }

    FOGEntityId Ruler, Unit;
    FString Source;
    int64 SelectedOccupation=-1;
    if (!Generator->ResolveEcologyHit(Hit, Source, Feedback)) return true;
    if (Definition->SurveySites.Contains(Source) || Source.StartsWith(TEXT("ecology:constructed/"),ESearchCase::CaseSensitive))
    {
        auto* Core = ResolveWorldAuthority(Ruler, Unit, Feedback);
        if (!Core) return true;
        auto& Store = *Core->GetWorldStore();
        FOGEcologySourceState State;
        bool bKnown = false;
        if (!State.Read(Store, Source, Feedback) || !State.IsKnownTo(Store, Ruler, Core->GetCanonicalWorldTick(), bKnown, Feedback)) return true;
        if (State.IsQuantified()) SelectedOccupation=State.OccupationEpoch;
        FString Unmet;
        if (!Definition->ReadSourceQualification(Store,Source,Ruler,Unit,Core->GetCanonicalWorldTick(),!bKnown,Unmet,Feedback,Core->GetOptionalPackageHost())) return true;
        if (!Unmet.IsEmpty()) { Feedback=Unmet; return true; }
        if (!bKnown)
        {
            if (FOGEcologySourceState::Survey(Store, Source, *Definition,
                Ruler, Unit, Core->GetCanonicalWorldTick(), Feedback))
            {
                Feedback = TEXT("Surveyed ") + Definition->DisplayName.ToString();
                PromptCheck = -1.;
            }
            return true;
        }
    }
    if (!CanHarvest(*Definition, Ruler, Unit, Feedback)) return true;
    const auto RequestId = FOGEntityId::NewId();
    if (Definition->bDirectCollection)
    {
        const FString DisplayName = Definition->DisplayName.ToString();
        const FOGEcologyPhysicalContactAuthority Contact(Hit,SelectedOccupation);
        if (Generator->CommitEcologyHarvest(Source, *Definition, Ruler, Unit, RequestId, Contact, Feedback))
            Feedback = TEXT("Harvested ") + DisplayName;
        return true;
    }

    auto* Motion = FindMotionController(*GetOwner());
    const auto* ActionState = GetOwner()->FindComponentByClass<UOGWorldActionRuntimeComponent>();
    ReadSockets(*GetOwner(), Definition->ToolSocket, PriorSockets);
    if (!Motion || (ActionState && ActionState->HasActiveAction()) || PriorSockets.IsEmpty() ||
        !Motion->PlayAction(Definition->MotionSemantic, Definition->MotionContext))
    {
        Feedback = TEXT("The harvesting action needs its original motion and tool socket.");
        return true;
    }
    if (!Motion->IsCurrentSourceAuthoredContact())
    {
        Motion->StopAction();
        Feedback = TEXT("The original harvesting motion has no authored contact.");
        return true;
    }

    SourceMotion = Motion;
    ActiveDefinition = Definition;
    TargetProviderActor = Hit.GetActor();
    PendingSource = MoveTemp(Source);
    PendingOccupation = SelectedOccupation;
    PendingOwner = Ruler;
    PendingUnit = Unit;
    Request = RequestId;
    PlaybackGeneration = Motion->GetPlaybackGeneration();
    Motion->OnAuthoredContact.AddUniqueDynamic(this, &ThisClass::OnSourceContact);
    Motion->OnNativeMotionFinished.AddUObject(this, &ThisClass::OnSourceFinished);
    SetComponentTickEnabled(true);
    return true;
}

void UOGEcologyHarvestComponent::OnSourceContact(FName Action, FName MotionId)
{
    const auto* Definition = ActiveDefinition.Get();
    auto* Motion = SourceMotion.Get();
    auto* Generator = Cast<IOGEcologySourceProvider>(TargetProviderActor.Get());
    if (!Request.IsValid() || !Definition || !Motion || !Generator || Action != Definition->MotionSemantic ||
        Motion->CurrentMotionId != MotionId || Motion->GetPlaybackGeneration() != PlaybackGeneration)
        return;

    FOGEntityId Owner, Unit;
    auto* Library = UOGDefinitionLibrary::Get();
    const bool bAuthorized = Library &&
        Library->Resolve(UOGEcologyHarvestDefinition::SystemId(), Definition->DefinitionId) == Definition &&
        CanHarvest(*Definition, Owner, Unit, Feedback) && Owner == PendingOwner && Unit == PendingUnit;
    bool bContact = false;
    FHitResult ContactHit;
    if (bAuthorized)
    {
        TMap<TWeakObjectPtr<USkeletalMeshComponent>, FVector> Current;
        ReadSockets(*GetOwner(), Definition->ToolSocket, Current);
        FCollisionQueryParams Query(SCENE_QUERY_STAT(OGHarvestToolContact), false, GetOwner());
        for (const auto& Socket : Current)
        {
            const FVector* Previous = PriorSockets.Find(Socket.Key);
            if (!Previous) continue;
            FHitResult Hit;
            if (!GetWorld()->SweepSingleByChannel(Hit, *Previous, Socket.Value, FQuat::Identity, ECC_Visibility,
                FCollisionShape::MakeSphere(Definition->ContactRadiusCm), Query)) continue;
            FString Source;
            if (FVector::DistSquared(GetOwner()->GetActorLocation(), Hit.ImpactPoint) <= FMath::Square(Definition->ReachCm) &&
                Generator->ResolveEcologyHit(Hit, Source, Feedback) && Source == PendingSource)
            {
                ContactHit = Hit;
                bContact = true;
                break;
            }
        }
    }
    FeedbackUntil = GetWorld()->GetRealTimeSeconds() + 3.;
    bool bSettled = false;
    if (bContact)
    {
        const FString DisplayName = Definition->DisplayName.ToString();
        const FOGEcologyPhysicalContactAuthority Contact(ContactHit,PendingOccupation);
        bSettled = Generator->CommitEcologyHarvest(PendingSource, *Definition, Owner, Unit, Request, Contact, Feedback);
        if (bSettled) Feedback = TEXT("Harvested ") + DisplayName;
    }
    if (!bSettled && Feedback.IsEmpty())
        Feedback = bAuthorized ? TEXT("The tool did not contact the selected source.") : TEXT("The harvest authorization changed.");
    ClearPending();
}

void UOGEcologyHarvestComponent::OnSourceFinished(UOGSharedMotionControllerComponent* MotionSource,
    FName Action, FName MotionId)
{
    if (MotionSource != SourceMotion.Get()) return;
    Feedback = TEXT("The harvesting motion ended before valid contact.");
    FeedbackUntil = GetWorld() ? GetWorld()->GetRealTimeSeconds() + 3. : 0.;
    ClearPending();
}

void UOGEcologyHarvestComponent::TickComponent(float DeltaTime, ELevelTick TickType,
    FActorComponentTickFunction* ThisTickFunction)
{
    Super::TickComponent(DeltaTime, TickType, ThisTickFunction);
    const auto* Definition = ActiveDefinition.Get();
    const auto* Motion = SourceMotion.Get();
    const auto* Pawn = Cast<AOGWorldPrototypeCharacter>(GetOwner());
    if (!Definition || !Motion || !Pawn || !Pawn->IsFoundationWorldInputAllowed() || !Motion->IsPlayingAction() ||
        Motion->GetPlaybackGeneration() != PlaybackGeneration)
    {
        Feedback = TEXT("The harvesting action was interrupted.");
        FeedbackUntil = GetWorld() ? GetWorld()->GetRealTimeSeconds() + 3. : 0.;
        ClearPending();
        return;
    }
    ReadSockets(*GetOwner(), Definition->ToolSocket, PriorSockets);
}

void UOGEcologyHarvestComponent::ClearPending()
{
    if (auto* Motion = SourceMotion.Get())
    {
        Motion->OnAuthoredContact.RemoveAll(this);
        Motion->OnNativeMotionFinished.RemoveAll(this);
    }
    Request = FOGEntityId();
    SourceMotion.Reset();
    TargetProviderActor.Reset();
    ActiveDefinition.Reset();
    PriorSockets.Reset();
    PendingSource.Reset();
    PendingOccupation=-1;
    SetComponentTickEnabled(false);
}

void UOGEcologyHarvestComponent::EndPlay(const EEndPlayReason::Type Reason)
{
    ClearPending();
    Super::EndPlay(Reason);
}
