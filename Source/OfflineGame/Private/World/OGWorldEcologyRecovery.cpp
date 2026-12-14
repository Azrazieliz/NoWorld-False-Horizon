#include "World/OGWorldExplorationService.h"
#include "OGWorldCatchment.h"
#include "World/OGWorldSurface.h"
#include "World/OGEcologyHarvest.h"
#include "World/OGEcologySourceState.h"
#include "World/OGEcologyCycle.h"
#include "JsonObjectConverter.h"
#include "Misc/SecureHash.h"
#include "Misc/ScopeExit.h"
#include "OGMilitaryLogisticsInternal.h"

using namespace OGMilitaryLogistics;

namespace
{
FOGEntityId RecoveryId(const FOGEntityId& Source)
{ FGuid Value; FGuid::ParseExact(FMD5::HashAnsiString(*(TEXT("ecology_recovery:")+Source.ToString())),EGuidFormats::Digits,Value); return FOGEntityId(Value); }
bool RecoveryHash(const UObject& Source,FString& Hash,FString& Error)
{
    FString Text;
    if (!FJsonObjectConverter::UStructToJsonObjectString(Source.GetClass(),&Source,Text,0,0))
    { Error=TEXT("The exact ecological source definition cannot be retained."); return false; }
    Hash=FMD5::HashAnsiString(*Text); return true;
}
bool EcologyContext(IOGWorldStore& Store,const UOGEcologyHarvestDefinition& Rule,const UOGEcologyRecoveryDefinition& Recovery,
    const FOGEcologySourceState& Source,const FOGEntityId& Cause,const FOGEntityId& Owner,int64 At,
    FOGStrategicRuleContext& C,FString& DonorSource,int64& DonorRevision,FString& Error,
    FOGOptionalPackageHost* Host,const FString& PreferredDonor=FString())
{
    C={}; C.ActorId=Source.Id; C.SubjectId=Source.Id; C.LocationId=Source.Location; C.WorldTick=At; C.PackageHost=Host;
    C.Bindings.Add(TEXT("source"),Source.Id); C.Bindings.Add(TEXT("owner"),Owner); C.Bindings.Add(TEXT("cause"),Cause);
    C.Facts=MakeShared<FJsonObject>(); C.Evidence=MakeShared<FJsonObject>(); C.Facts->SetObjectField(TEXT("source_state"),Source.Payload);
    C.Facts->SetBoolField(TEXT("depleted"),Source.bRemoved); C.Facts->SetBoolField(TEXT("harvest_preserves_viability"),Rule.bHarvestPreservesViability);
    C.Facts->SetBoolField(TEXT("allows_reproduction"),Rule.bAllowReproduction);
    C.Facts->SetBoolField(TEXT("allows_migration"),Rule.bAllowMigration);
    bool Found=false; FOGLocationRecord Habitat;
    if (!Store.TryReadLocation(Source.Location,Found,Habitat,Error)) return false;
    if (!Found || Habitat.CreatedWorldTick>At || Habitat.LatestGeometryWorldTick>At)
    { Error=TEXT("Ecological recovery needs its actual current habitat."); return false; }
    C.TerritoryId=Habitat.TerritoryId; C.Facts->SetBoolField(TEXT("habitat_accessible"),Habitat.bPhysicallyAccessible);
    DonorSource.Reset(); DonorRevision=-1; C.Facts->SetBoolField(TEXT("has_living_donor"),false);
    FOGWorldSiteGround HabitatSupport;
    if (!FOGWorldSurfaceService::ReadSupportAt(Store,Source.Location,At,HabitatSupport,Error)) return false;
    C.Facts->SetBoolField(TEXT("habitat_supported"),HabitatSupport.CanRealize());
    if (HabitatSupport.SupportEpoch.IsValid()) C.Bindings.Add(TEXT("habitat_support_epoch"),HabitatSupport.SupportEpoch);
    FOGSiteEnvironment HabitatTerrain;
    if (!OGWorldCatchment::ReadSite(Store,Source.Location,At,HabitatTerrain,Error)) return false;
    C.Facts->SetBoolField(TEXT("habitat_suitable"),HabitatTerrain.Suitable);
    if (HabitatTerrain.Facts)
    {
        C.Facts->SetObjectField(TEXT("habitat_terrain"),HabitatTerrain.Facts);
        C.Bindings.Add(TEXT("habitat_environment_epoch"),HabitatTerrain.Epoch);
    }
    if (!HabitatSupport.CanRealize() || !HabitatTerrain.Suitable) return true;
    TArray<FString> Candidates=Recovery.DonorSourceIds;
    if (Recovery.bUseConstructedGroupDonors)
    {
        FOGEntityId Site,Construction;
        if (!Rule.ReadExactSite(Store,Source.Payload->GetStringField(TEXT("original_source_id")),At,Site,Error,&Construction)) return false;
        TArray<FString> Group;
        if (!Rule.ReadConstructedGroup(Store,Construction,At,Group,Error)) return false;
        for (const auto& Member:Group) Candidates.AddUnique(Member);
    }
    for (const auto& Original:Candidates)
    {
        if (!PreferredDonor.IsEmpty() && Original!=PreferredDonor) continue;
        FOGEcologySourceState Donor;
        if (!Donor.Read(Store,Original,Error) || !Donor.RequirePopulationStateAt(At,Error)) return false;
        if (!Donor.bReadFound || Donor.bRemoved || Donor.Id==Source.Id || Donor.HarvestRule!=Rule.DefinitionId ||
            !Donor.Location.IsValid()) continue;
        // A routed population cannot lose an emigrant through the older
        // one-slot recovery shortcut, even to a vacant legacy site.
        if (Recovery.Mechanism==TEXT("migration") && (Donor.NetworkRoot.IsValid() || Source.NetworkRoot.IsValid())) continue;
        FOGEntityId Bound;
        if (!Rule.ReadExactSite(Store,Original,At,Bound,Error)) return false;
        if (Bound!=Donor.Location) continue;
        FOGLocationRecord DonorHabitat; bool HasDonorHabitat=false;
        if (!Store.TryReadLocation(Donor.Location,HasDonorHabitat,DonorHabitat,Error)) return false;
        if (!HasDonorHabitat || DonorHabitat.CreatedWorldTick>At || DonorHabitat.LatestGeometryWorldTick>At) continue;
        FOGWorldSiteGround DonorSupport;
        if (!FOGWorldSurfaceService::ReadSupportAt(Store,Donor.Location,At,DonorSupport,Error)) return false;
        if (!DonorSupport.CanRealize()) continue;
        FOGSiteEnvironment DonorTerrain;
        if (!OGWorldCatchment::ReadSite(Store,Donor.Location,At,DonorTerrain,Error)) return false;
        // A living population may leave deteriorating habitat. Its presence
        // does not imply it can reproduce there or recolonize that same site.
        if (!DonorTerrain.Suitable && Recovery.Mechanism!=TEXT("migration")) continue;
        auto Candidate=C; Candidate.TargetId=Donor.Id; Candidate.Bindings.Add(TEXT("donor"),Donor.Id);
        if (DonorSupport.SupportEpoch.IsValid()) Candidate.Bindings.Add(TEXT("donor_support_epoch"),DonorSupport.SupportEpoch);
        Candidate.Evidence=MakeShared<FJsonObject>(); Candidate.Evidence->Values=C.Evidence->Values;
        Candidate.Bindings.Add(TEXT("donor_location"),Donor.Location); Candidate.Facts=MakeShared<FJsonObject>(); Candidate.Facts->Values=C.Facts->Values;
        if (DonorTerrain.Facts)
        {
            Candidate.Facts->SetObjectField(TEXT("donor_terrain"),DonorTerrain.Facts);
            Candidate.Bindings.Add(TEXT("donor_environment_epoch"),DonorTerrain.Epoch);
        }
        Candidate.Facts->SetObjectField(TEXT("donor_state"),Donor.Payload); Candidate.Facts->SetBoolField(TEXT("has_living_donor"),true);
        Candidate.Facts->SetBoolField(TEXT("donor_habitat_accessible"),DonorHabitat.bPhysicallyAccessible);
        Candidate.Facts->SetStringField(TEXT("donor_population_revision_exact"),LexToString(Donor.PopulationRevision));
        Candidate.Facts->SetStringField(TEXT("donor_location_id"),Donor.Location.ToString());
        Candidate.Facts->SetStringField(TEXT("habitat_location_id"),Source.Location.ToString());
        bool Allowed=false;
        if (!Condition(Store,Recovery.DonorRequirementsJson,Candidate,Allowed,Error)) return false;
        if (Allowed) { DonorSource=Original; DonorRevision=Donor.PopulationRevision; C=MoveTemp(Candidate); break; }
    }
    return true;
}
bool EligibleRecovery(IOGWorldStore& Store,const UOGEcologyHarvestDefinition& Rule,const UOGEcologyRecoveryDefinition& D,
    const FOGStrategicRuleContext& C,bool Completion,bool& Eligible,FString& Error)
{
    Eligible=false;
    if (!C.Facts->GetBoolField(TEXT("habitat_supported")) || !C.Facts->GetBoolField(TEXT("habitat_suitable")) ||
        (D.Mechanism==TEXT("regrowth") && !Rule.bHarvestPreservesViability) ||
        (D.Mechanism==TEXT("reproduction") && !Rule.bAllowReproduction) ||
        (D.Mechanism==TEXT("migration") && !Rule.bAllowMigration) ||
        (D.bRequiresLivingDonor && !C.Facts->GetBoolField(TEXT("has_living_donor")))) return true;
    bool Admission=false;
    if (!Condition(Store,D.AdmissionRequirementsJson,C,Admission,Error)) return false;
    if (!Admission) return true;
    if (!Completion) { Eligible=true; return true; }
    return Condition(Store,D.RecoveryRequirementsJson,C,Eligible,Error);
}
bool ReadRecovery(IOGWorldStore& Store,const FOGEntityId& Id,TSharedPtr<FJsonObject>& State,int64& Created,
    FOGEcologySourceState& Source,UOGEcologyHarvestDefinition*& Rule,UOGEcologyRecoveryDefinition*& Recovery,
    FString& Error,FOGOptionalPackageHost* Host)
{
    if ((!State && !Read(Store,Id,TEXT("ecology_recovery"),State,Created,Error)) ||
        !Source.Read(Store,State->GetStringField(TEXT("original_source_id")),Error) || RecoveryId(Source.Id)!=Id)
    { if (Error.IsEmpty()) Error=TEXT("Ecological recovery belongs to a different source."); return false; }
    auto* Library=UOGDefinitionLibrary::Get();
    Rule=Library?Cast<UOGEcologyHarvestDefinition>(Library->Resolve(UOGEcologyHarvestDefinition::SystemId(),Source.HarvestRule)):nullptr;
    Recovery=Library?Cast<UOGEcologyRecoveryDefinition>(Library->Resolve(UOGEcologyRecoveryDefinition::SystemId(),
        FOGContentId(State->GetStringField(TEXT("definition_id"))))):nullptr;
    FOGEntityId Bound;
    if (!Rule || !Recovery || !Rule->ValidateDefinition(Error) || !Recovery->ValidateDefinition(Error) ||
        Rule->NaturalRecoveryDefinitionId!=Recovery->DefinitionId ||
        !Rule->ReadExactSite(Store,State->GetStringField(TEXT("original_source_id")),Created,Bound,Error) || Bound!=Source.Location)
    { if (Error.IsEmpty()) Error=TEXT("Natural recovery requires its exact original population and installed ecological rule."); return false; }
    FString RuleHash,DefinitionHash;
    if (!RecoveryHash(*Rule,RuleHash,Error) || !RecoveryHash(*Recovery,DefinitionHash,Error)) return false;
    if (RuleHash!=State->GetStringField(TEXT("harvest_definition_fingerprint")) || DefinitionHash!=State->GetStringField(TEXT("definition_fingerprint")))
    { Error=TEXT("The retained ecological source changed; its pending population state is preserved."); return false; }
    TSharedPtr<FJsonObject> Provenance;
    return FOGStrategicRuleExecution::CaptureDefinitionProvenance(Store,*Rule,Host,Provenance,Error);
}
bool ScheduleRecovery(IOGWorldStore& Store,const FOGEntityId& Location,const TSharedPtr<FJsonObject>& State,
    int64 Start,int64 Duration,int64& Due,FString& Error)
{
    Due=-1;
    if (Duration>0 && !Deadline(Store,Location,Start,Duration,true,Due,Error)) return false;
    PutTick(State,TEXT("timer_start_tick"),Start); PutTick(State,TEXT("timer_duration_ticks"),Duration); PutTick(State,TEXT("next_due_tick"),Due);
    return true;
}

bool ObserveOccupiedSite(IOGWorldStore& Store,const FOGWorldEvent& Receipt,const TSharedPtr<FJsonObject>& P,
    const FString& Original,const TCHAR* RevisionKey,int64 At,FOGOptionalPackageHost* Host,FString& Error)
{
    FOGEcologySourceState Source;
    if (!Source.Read(Store,Original,Error)) return false;
    if (!Source.IsQuantified() || Source.bRemoved) return true;
    if (!Source.RequirePopulationStateAt(At,Error)) return false;
    if (RevisionKey)
    {
        int64 Revision=0;
        if (!P->HasField(RevisionKey)) return true;
        if (!Tick(P,RevisionKey,Revision,Error)) return false;
        if (Revision!=Source.PopulationRevision || !Source.LastPopulationMutationTick.IsSet() ||
            Source.LastPopulationMutationTick.GetValue()!=Receipt.WorldTick ||
            (Receipt.PrimaryEntity!=Source.Id && !Receipt.RelatedEntities.Contains(Source.Id))) return true;
    }
    else
    {
        if (Source.Location!=Receipt.PrimaryEntity || Id(P,TEXT("location_id"))!=Source.Location) return true;
        OGEcologyCycle::FHabitat Habitat;
        if (!OGEcologyCycle::HabitatAt(Store,Source,At,Habitat,Error)) return false;
        if (Receipt.EventId!=(Receipt.EventType==TEXT("world.site_ground_changed") ?
            Habitat.Ground.SupportEpoch:Habitat.Environment.Receipt)) return true;
    }
    return OGEcologyCycle::Observe(Store,RecoveryId(Source.Id),Source,Receipt,At,Host,Error);
}

// Reconsider only existing, vacant recovery sites belonging to the exact
// installed rule of a newly living donor. This is a dependency notification,
// not a population transition or an acceleration of any growing interval.
bool WakeDependentRecoveries(IOGWorldStore& Store,const FOGWorldEvent& Receipt,
    const TSharedPtr<FJsonObject>& Payload,int64 At,FString& Error,FOGOptionalPackageHost* Host)
{
    const bool Migration=Receipt.EventType==TEXT("ecology.source_migrated");
    const bool Environment=Receipt.EventType==TEXT("world.site_environment_changed");
    const bool Reattached=Environment || Receipt.EventType==TEXT("world.site_ground_changed");
    const bool Demography=Receipt.EventType==TEXT("ecology.population_changed");
    if (Demography)
    {
        int64 Before=0,After=0;
        if (!Tick(Payload,TEXT("population_before_exact"),Before,Error) ||
            !Tick(Payload,TEXT("population_after_exact"),After,Error)) return false;
        if (After<=Before) return true;
    }
    if (!Demography && !Migration && !Reattached && Receipt.EventType!=TEXT("ecology.source_reintroduced") && Receipt.EventType!=TEXT("ecology.source_established") &&
        Receipt.EventType!=TEXT("ecology.source_recovered")) return true;
    const TCHAR* SourceKey=Migration?TEXT("destination_source_id"):TEXT("source_id");
    const TCHAR* RevisionKey=Migration?TEXT("destination_population_revision_after"):TEXT("source_population_revision_after");
    FString Original; int64 Revision=-1;
    FOGSiteEnvironment Climate;
    if (Reattached)
    {
        if (Receipt.PrimaryEntity!=Id(Payload,TEXT("location_id"))) return true;
        if (Environment)
        {
            if (!OGWorldCatchment::ReadSite(Store,Receipt.PrimaryEntity,At,Climate,Error)) return false;
            if (Climate.Receipt!=Receipt.EventId) return true;
        }
        else
        {
            if (Id(Payload,TEXT("support_epoch_id"))!=Receipt.EventId) return true;
            FOGWorldSiteGround Ground;
            if (!FOGWorldSurfaceService::ReadSupportAt(Store,Receipt.PrimaryEntity,At,Ground,Error)) return false;
            if (Ground.SupportEpoch!=Receipt.EventId || !Ground.CanRealize()) return true;
        }
        Original=UOGEcologyHarvestDefinition::ConstructedSourceId(Receipt.PrimaryEntity);
    }
    else if (!Payload->TryGetStringField(SourceKey,Original) || !Tick(Payload,RevisionKey,Revision,Error)) return false;
    FOGEcologySourceState Donor;
    if (!Donor.Read(Store,Original,Error) || !Donor.RequirePopulationStateAt(At,Error)) return false;
    if (!Donor.bReadFound) return true;
    const bool OwnWait=Reattached && Donor.bRemoved;
    // Older and superseded transitions must never wake a different member.
    if (Reattached)
    {
        if (Donor.Location!=Receipt.PrimaryEntity) { Error=TEXT("A restored habitat has a different population site."); return false; }
    }
    else if (Donor.bRemoved || Donor.PopulationRevision!=Revision ||
        !Donor.LastPopulationMutationTick.IsSet() || Donor.LastPopulationMutationTick.GetValue()!=Receipt.WorldTick ||
        (!Receipt.RelatedEntities.Contains(Donor.Id) && Receipt.PrimaryEntity!=Donor.Id)) return true;
    auto* Library=UOGDefinitionLibrary::Get();
    auto* Rule=Library?Cast<UOGEcologyHarvestDefinition>(Library->Resolve(UOGEcologyHarvestDefinition::SystemId(),Donor.HarvestRule)):nullptr;
    FOGEntityId Bound,Construction;
    if (!Rule || !Rule->ValidateDefinition(Error) ||
        !Rule->ReadExactSite(Store,Original,At,Bound,Error,&Construction) || Bound!=Donor.Location)
    { if (Error.IsEmpty()) Error=TEXT("A living donor must retain its exact authored ecological binding."); return false; }
    if (!Rule->NaturalRecoveryDefinitionId.IsValid()) return true;
    auto* D=Cast<UOGEcologyRecoveryDefinition>(Library->Resolve(UOGEcologyRecoveryDefinition::SystemId(),Rule->NaturalRecoveryDefinitionId));
    if (!D || !D->ValidateDefinition(Error)) return false;
    if (!OwnWait && !D->bRequiresLivingDonor) return true;
    TArray<FString> Sites;
    if (OwnWait) Sites.Add(Original);
    else if (D->DonorSourceIds.Contains(Original)) Rule->SurveySites.GetKeys(Sites);
    if (!OwnWait && D->bUseConstructedGroupDonors && Construction.IsValid() && Receipt.EventType!=TEXT("ecology.source_established"))
    {
        // A newly published group is established atomically; its vacant
        // members have their own receipt and observe all initial donors.
        // Subsequent recovery/migration still wakes actual existing waits.
        TArray<FString> Group;
        if (!Rule->ReadConstructedGroup(Store,Construction,At,Group,Error)) return false;
        for (const auto& Site:Group) Sites.AddUnique(Site);
    }
    Sites.Sort();
    for (const auto& Site:Sites)
    {
        if (!OwnWait && Site==Original) continue;
        const auto Runtime=RecoveryId(FOGEcologySourceState::SourceId(Site));
        bool Found=false; FName Kind; FString Text; int64 StoreRevision=0;
        if (!Store.TryReadEntity(Runtime,Found,Kind,Text,StoreRevision,Error)) return false;
        if (!Found) continue;
        TSharedPtr<FJsonObject> State;
        if (Kind!=TEXT("ecology_recovery") || !Parse(Text,State,Error)) return false;
        const bool Growing=State->GetStringField(TEXT("status"))==TEXT("growing");
        const TCHAR* EpochKey=Environment?(OwnWait?TEXT("habitat_environment_epoch"):TEXT("donor_environment_epoch")):
            (OwnWait?TEXT("habitat_support_epoch"):TEXT("donor_support_epoch"));
        const bool Interrupted=Growing && Reattached && (OwnWait || State->GetStringField(TEXT("donor_source_id"))==Original) &&
            Id(State,EpochKey)!=(Environment?Climate.Epoch:Receipt.EventId);
        if (!Interrupted && State->GetStringField(TEXT("status"))!=TEXT("waiting_habitat")) continue;
        int64 Start=0,Due=-1,Updated=0,Sequence=0,Created=0,Epoch=0;
        if (!Tick(State,TEXT("timer_start_tick"),Start,Error) || !Tick(State,TEXT("next_due_tick"),Due,Error) ||
            !Tick(State,TEXT("updated_tick"),Updated,Error) || !Tick(State,TEXT("sequence"),Sequence,Error) ||
            !Tick(State,TEXT("created_tick"),Created,Error) || !Tick(State,TEXT("source_population_revision_exact"),Epoch,Error)) return false;
        if (Receipt.WorldTick<Start || At<Updated || (Due>=0 && Due<=At) ||
            Id(State,TEXT("dependency_wake_receipt_id"))==Receipt.EventId) continue;
        FOGEcologySourceState Target; UOGEcologyHarvestDefinition* TargetRule=nullptr;
        UOGEcologyRecoveryDefinition* TargetDefinition=nullptr;
        if (!ReadRecovery(Store,Runtime,State,Created,Target,TargetRule,TargetDefinition,Error,Host) ||
            !Target.RequirePopulationStateAt(At,Error)) return false;
        if (!Target.bRemoved || Target.PopulationRevision!=Epoch || TargetRule!=Rule || TargetDefinition!=D) continue;
        FOGStrategicRuleContext C; FString Selected; int64 SelectedRevision=-1; bool Eligible=false;
        if (!EcologyContext(Store,*Rule,*D,Target,Id(State,TEXT("cause_event_id")),Id(State,TEXT("owner_id")),
            At,C,Selected,SelectedRevision,Error,Host,OwnWait?FString():Original) ||
            !EligibleRecovery(Store,*Rule,*D,C,false,Eligible,Error)) return false;
        if (!Eligible && !Interrupted) continue;
        if (Interrupted) State->SetStringField(TEXT("status"),TEXT("waiting_habitat"));
        if (Sequence==MAX_int64) { Error=TEXT("Ecological dependency wake cannot represent another phase."); return false; }
        // Zero duration here means immediate reconsideration of a WAITING
        // record, never completion. AdvanceEcologyRecovery must start the
        // full authored local-time interval before any population change.
        PutTick(State,TEXT("timer_start_tick"),At); PutTick(State,TEXT("timer_duration_ticks"),0);
        PutTick(State,TEXT("next_due_tick"),At); PutTick(State,TEXT("sequence"),Sequence+1);
        Put(State,TEXT("dependency_wake_receipt_id"),Receipt.EventId);
        if (!Write(Store,Runtime,TEXT("ecology_recovery"),State,Created,At,Error)) return false;
    }
    return true;
}
}

bool UOGEcologyRecoveryDefinition::ValidateDefinition_Implementation(FString& Error) const
{
    if (!Super::ValidateDefinition_Implementation(Error)) return false;
    if (System!=SystemId() || (Mechanism!=TEXT("regrowth") && Mechanism!=TEXT("reproduction") && Mechanism!=TEXT("migration")) ||
        RecoveryLocalTicks<=0 || RetryLocalTicks<0 ||
        ((Mechanism==TEXT("reproduction") || Mechanism==TEXT("migration")) && !bRequiresLivingDonor) ||
        (bRequiresLivingDonor && DonorSourceIds.IsEmpty() && !bUseConstructedGroupDonors) ||
        (bUseConstructedGroupDonors && !bRequiresLivingDonor))
    { Error=TEXT("Natural recovery requires an authored viable mechanism, actual ecological time and surviving donors where applicable."); return false; }
    TSet<FString> Sources;
    for (const auto& Source:DonorSourceIds)
    {
        if (!FOGEcologySourceState::SourceId(Source).IsValid() || Sources.Contains(Source))
        { Error=TEXT("Ecological donor bindings must identify distinct original population members."); return false; }
        Sources.Add(Source);
    }
    for (const auto* Predicate:{&AdmissionRequirementsJson,&RecoveryRequirementsJson,&DonorRequirementsJson})
        if (!FOGStrategicRuleExecution::ValidatePredicate(*Predicate,Error)) return false;
    return true;
}

bool FOGWorldExplorationService::ApplyPopulationEffect(const TSharedPtr<FJsonObject>& Payload,
    const FOGStrategicRuleContext& Context,const FOGEntityId& Cause,TArray<FOGEntityId>& Results,
    FString& Error,FOGOptionalPackageHost* Host)
{
    FString Definition,Original,Operation;
    if (!Store.IsWriteTransactionActive() || !Payload ||
        !Payload->TryGetStringField(TEXT("definition_id"),Definition) ||
        !Payload->TryGetStringField(TEXT("source_id"),Original) ||
        !Payload->TryGetStringField(TEXT("operation"),Operation) ||
        !FOGEcologySourceState::IsQualifiedSource(Original))
    { Error=TEXT("Population effects require an installed exact source and its canonical phase."); return false; }
    auto* Library=UOGDefinitionLibrary::Get();
    auto* Rule=Library?Cast<UOGEcologyHarvestDefinition>(Library->Resolve(UOGEcologyHarvestDefinition::SystemId(),FOGContentId(Definition))):nullptr;
    if (!Rule || !Rule->ValidateDefinition(Error))
    { if (Error.IsEmpty()) Error=TEXT("The installed population rule is unavailable."); return false; }
    FOGEntityId Location;
    if (!Rule->ReadExactSite(Store,Original,Context.WorldTick,Location,Error)) return false;
    bool Found=false; FOGLocationRecord Habitat;
    if (!Location.IsValid() || !Store.TryReadLocation(Location,Found,Habitat,Error) || !Found ||
        Habitat.CreatedWorldTick>Context.WorldTick || Habitat.LatestGeometryWorldTick>Context.WorldTick)
    { if (Error.IsEmpty()) Error=TEXT("Population effects require their exact existing habitat."); return false; }
    FOGWorldSiteGround Support;
    if (!FOGWorldSurfaceService::ReadSupportAt(Store,Location,Context.WorldTick,Support,Error)) return false;
    if (!Support.CanRealize()) return true;
    TSharedPtr<FJsonObject> Provenance;
    if (!FOGStrategicRuleExecution::CaptureDefinitionProvenance(Store,*Rule,Host,Provenance,Error)) return false;
    FOGEcologySourceState Source; FName Type;
    auto EventPayload=MakeShared<FJsonObject>();
    TArray<FOGEntityId> Related={Location,Cause};
    if (Operation==TEXT("establish"))
    {
        bool Occupied=true,Created=false;
        FOGSiteEnvironment Environment;
        if (!Payload->TryGetBoolField(TEXT("initial_occupied"),Occupied) ||
            !OGWorldCatchment::ReadSite(Store,Location,Context.WorldTick,Environment,Error)) return false;
        if (Occupied && !Environment.Suitable) return true;
        if (!FOGEcologySourceState::WriteInitialPopulation(Store,Original,Location,Rule->DefinitionId,Occupied,
                Cause,Context.WorldTick,Source,Created,Error)) return false;
        Results.Add(Source.Id);
        if (!Created) return true;
        Type=Occupied?FName(TEXT("ecology.source_established")):FName(TEXT("ecology.source_vacancy_created"));
        EventPayload->SetBoolField(TEXT("initial_occupied"),Occupied);
    }
    else if (Operation==TEXT("predation"))
    {
        // This is a coarse population interaction, not a forged native hit,
        // reward or combat receipt. Both populations must actually share the
        // admitted habitat. More elaborate hunting uses its own travel/action.
        FString HabitatScope=TEXT("same_location");
        if (Payload->HasField(TEXT("habitat_scope")) &&
            (!Payload->TryGetStringField(TEXT("habitat_scope"),HabitatScope) ||
            (HabitatScope!=TEXT("same_location") && HabitatScope!=TEXT("shared_parent"))))
        { Error=TEXT("Unknown predation habitat scope."); return false; }
        FString PredatorOriginal,PredatorDefinition,Requirements;
        if (!Payload->TryGetStringField(TEXT("predator_source_id"),PredatorOriginal) ||
            !Payload->TryGetStringField(TEXT("predator_definition_id"),PredatorDefinition) ||
            !Payload->TryGetStringField(TEXT("requirements_json"),Requirements) ||
            !FOGEcologySourceState::IsQualifiedSource(PredatorOriginal) ||
            !FOGStrategicRuleExecution::ValidatePredicate(Requirements,Error)) return false;
        auto* PredatorRule=Library?Cast<UOGEcologyHarvestDefinition>(Library->Resolve(
            UOGEcologyHarvestDefinition::SystemId(),FOGContentId(PredatorDefinition))):nullptr;
        FOGEntityId PredatorLocation;
        if (!PredatorRule || !PredatorRule->ValidateDefinition(Error) ||
            !PredatorRule->ReadExactSite(Store,PredatorOriginal,Context.WorldTick,PredatorLocation,Error) ||
            !PredatorLocation.IsValid())
        { if (Error.IsEmpty()) Error=TEXT("Predation requires an actual admitted predator habitat."); return false; }
        FOGLocationRecord PredatorHabitat,SharedHabitat=Habitat;
        if (!Store.TryReadLocation(PredatorLocation,Found,PredatorHabitat,Error)) return false;
        if (!Found || PredatorHabitat.CreatedWorldTick>Context.WorldTick || PredatorHabitat.LatestGeometryWorldTick>Context.WorldTick)
        { Error=TEXT("Predation cannot use future or absent predator geography."); return false; }
        FOGEntityId SharedLocation=Location;
        if (HabitatScope==TEXT("shared_parent"))
        {
            SharedLocation=Habitat.ParentLocationId;
            if (!SharedLocation.IsValid() || PredatorHabitat.ParentLocationId!=SharedLocation) return true;
            if (!Store.TryReadLocation(SharedLocation,Found,SharedHabitat,Error)) return false;
            if (!Found || SharedHabitat.CreatedWorldTick>Context.WorldTick || SharedHabitat.LatestGeometryWorldTick>Context.WorldTick)
            { Error=TEXT("Predation cannot use future or absent shared geography."); return false; }
        }
        else if (PredatorLocation!=Location) return true;
        // Both actual sites and the shared habitat must remain physically accessible.
        if (!Habitat.bPhysicallyAccessible || !PredatorHabitat.bPhysicallyAccessible || !SharedHabitat.bPhysicallyAccessible) return true;
        FOGEcologySourceState Predator;
        if (!Source.Read(Store,Original,Error) || !Predator.Read(Store,PredatorOriginal,Error) ||
            !Source.RequirePopulationStateAt(Context.WorldTick,Error) ||
            !Predator.RequirePopulationStateAt(Context.WorldTick,Error)) return false;
        if (!Source.bReadFound || !Predator.bReadFound || Source.Id==Predator.Id ||
            Source.HarvestRule!=Rule->DefinitionId || Predator.HarvestRule!=PredatorRule->DefinitionId ||
            Source.Location!=Location || Predator.Location!=PredatorLocation)
        { Error=TEXT("Predation requires both established exact population members."); return false; }
        // Ineligible outcomes are ordinary ecological decisions. No removal or
        // receipt claiming a kill is manufactured if either member is absent.
        if (Source.bRemoved || Predator.bRemoved) return true;
        FOGStrategicRuleContext C=Context;
        C.ActorId=Predator.Id; C.SubjectId=Predator.Id; C.TargetId=Source.Id;
        C.LocationId=SharedLocation; C.TerritoryId=SharedHabitat.TerritoryId; C.PackageHost=Host;
        C.Bindings.Add(TEXT("predator"),Predator.Id); C.Bindings.Add(TEXT("prey"),Source.Id);
        C.Bindings.Add(TEXT("predator_location"),PredatorLocation); C.Bindings.Add(TEXT("prey_location"),Location);
        C.Bindings.Add(TEXT("habitat_location"),SharedLocation);
        C.Facts=MakeShared<FJsonObject>(); C.Evidence=MakeShared<FJsonObject>();
        C.Facts->SetObjectField(TEXT("predator_state"),Predator.Payload);
        C.Facts->SetObjectField(TEXT("prey_state"),Source.Payload);
        C.Facts->SetBoolField(TEXT("habitat_accessible"),SharedHabitat.bPhysicallyAccessible);
        C.Facts->SetStringField(TEXT("habitat_scope"),HabitatScope);
        C.Facts->SetStringField(TEXT("habitat_location_id"),SharedLocation.ToString());
        C.Facts->SetStringField(TEXT("predator_location_id"),PredatorLocation.ToString());
        C.Facts->SetStringField(TEXT("prey_location_id"),Location.ToString());
        bool Eligible=false;
        if (!Condition(Store,Requirements,C,Eligible,Error)) return false;
        if (!Eligible) return true;
        TSharedPtr<FJsonObject> PredatorProvenance;
        if (!FOGStrategicRuleExecution::CaptureDefinitionProvenance(Store,*PredatorRule,Host,PredatorProvenance,Error)) return false;
        EventPayload->SetObjectField(TEXT("predator_provenance"),PredatorProvenance);
        EventPayload->SetObjectField(TEXT("resolution_evidence"),C.Evidence);
        EventPayload->SetStringField(TEXT("predator_source_id"),PredatorOriginal);
        EventPayload->SetStringField(TEXT("habitat_scope"),HabitatScope);
        Put(EventPayload,TEXT("habitat_location_id"),SharedLocation); Put(EventPayload,TEXT("predator_location_id"),PredatorLocation);
        Related.AddUnique(SharedLocation); Related.AddUnique(PredatorLocation);
        Put(EventPayload,TEXT("predator_entity_id"),Predator.Id);
        PutTick(EventPayload,TEXT("predator_population_revision_exact"),Predator.PopulationRevision);
        PutTick(EventPayload,TEXT("source_population_revision_before"),Source.PopulationRevision);
        const int64 MembersBefore=Source.Count,EnergyBefore=Source.Energy;
        if (!Source.Write(Store,true,Context.WorldTick,Error)) return false;
        Source.DescribeChange(EventPayload,MembersBefore,EnergyBefore);
        Type=TEXT("ecology.source_predated"); Related.AddUnique(Predator.Id); Results.Add(Source.Id);
    }
    else { Error=TEXT("Unknown population effect operation."); return false; }
    EventPayload->SetStringField(TEXT("source_id"),Original);
    EventPayload->SetStringField(TEXT("harvest_rule_id"),Definition);
    Put(EventPayload,TEXT("source_entity_id"),Source.Id); Put(EventPayload,TEXT("location_id"),Location);
    Put(EventPayload,TEXT("cause_event_id"),Cause);
    PutTick(EventPayload,TEXT("source_population_revision_after"),Source.PopulationRevision);
    EventPayload->SetObjectField(TEXT("provenance"),Provenance);
    Related.AddUnique(Source.Id);
    FOGEntityId Receipt;
    if (!Emit(Store,Type,Source.Id,Context.WorldTick,EventPayload,Related,Receipt,Error)) return false;
    if (WatchesEcologyEventType(Type) && !ObserveEcologyReceipt(Receipt,Context.WorldTick,Error,Host)) return false;
    return true;
}

bool FOGWorldExplorationService::WatchesEcologyEventType(FName Type)
{ return Type==TEXT("ecology.source_harvested") || Type==TEXT("ecology.source_extracted") || Type==TEXT("ecology.source_migrated") ||
    Type==TEXT("ecology.source_vacancy_created") || Type==TEXT("ecology.source_predated") || Type==TEXT("ecology.population_changed") ||
    Type==TEXT("ecology.source_established") || Type==TEXT("ecology.source_recovered") || Type==TEXT("ecology.source_reintroduced") ||
    Type==TEXT("world.site_ground_changed") || Type==TEXT("world.site_environment_changed"); }

bool FOGWorldExplorationService::ObserveEcologyReceipt(const FOGEntityId& ReceiptId,int64 At,FString& Error,FOGOptionalPackageHost* Host)
{
    bool Found=false; FOGWorldEvent Receipt;
    if (!Store.TryReadWorldEvent(ReceiptId,Found,Receipt,Error)) return false;
    if (!Found || Receipt.WorldTick<0 || Receipt.WorldTick>At)
    { Error=TEXT("Ecological recovery requires the actual depletion receipt."); return false; }
    if (!WatchesEcologyEventType(Receipt.EventType)) return true;
    TSharedPtr<FJsonObject> P; FString Original;
    const bool GroundChanged=Receipt.EventType==TEXT("world.site_ground_changed") ||
        Receipt.EventType==TEXT("world.site_environment_changed");
    if (!Parse(Receipt.PayloadJson,P,Error) || (!GroundChanged && !P->TryGetStringField(TEXT("source_id"),Original))) return false;
    const bool Reintroduced=Receipt.EventType==TEXT("ecology.source_reintroduced");
    // Historical Project receipts lacking a population revision do not
    // establish the identity of today's occupant or a new donor vacancy.
    if (Reintroduced && !P->HasField(TEXT("source_population_revision_after"))) return true;
    if (!Store.BeginTransaction(Error)) return false;
    bool Committed=false; ON_SCOPE_EXIT { if (!Committed) { FString Ignored; Store.RollbackTransaction(Ignored); } };
    if (!WakeDependentRecoveries(Store,Receipt,P,At,Error,Host)) return false;
    if (GroundChanged) Original=UOGEcologyHarvestDefinition::ConstructedSourceId(Receipt.PrimaryEntity);
    if (!ObserveOccupiedSite(Store,Receipt,P,Original,GroundChanged?nullptr:TEXT("source_population_revision_after"),At,Host,Error)) return false;
    if (Receipt.EventType==TEXT("ecology.source_migrated"))
    {
        FString Destination;
        if (!P->TryGetStringField(TEXT("destination_source_id"),Destination) ||
            !ObserveOccupiedSite(Store,Receipt,P,Destination,TEXT("destination_population_revision_after"),At,Host,Error)) return false;
    }
    if (GroundChanged || Receipt.EventType==TEXT("ecology.source_established") || Receipt.EventType==TEXT("ecology.source_recovered"))
    { if (!Store.CommitTransaction(Error)) return false; Committed=true; return true; }
    if (Reintroduced && !P->HasField(TEXT("donor_population_revision_after")))
    { if (!Store.CommitTransaction(Error)) return false; Committed=true; return true; }
    if (Reintroduced && !P->TryGetStringField(TEXT("donor_source_id"),Original))
    { Error=TEXT("A transferred Project population has lost its source identity."); return false; }
    if (Reintroduced && !ObserveOccupiedSite(Store,Receipt,P,Original,TEXT("donor_population_revision_after"),At,Host,Error)) return false;
    FOGEcologySourceState Source;
    if (!Source.Read(Store,Original,Error) || !Source.RequirePopulationStateAt(At,Error)) return false;
    const TCHAR* RevisionKey=Reintroduced?TEXT("donor_population_revision_after"):TEXT("source_population_revision_after");
    int64 After=-1;
    if (P->HasField(RevisionKey) && !Tick(P,RevisionKey,After,Error)) return false;
    if (!Source.bReadFound || !Source.bRemoved || !Source.HarvestRule.IsValid() || !Source.Location.IsValid() ||
        ((Source.IsQuantified() || P->HasField(RevisionKey)) && After!=Source.PopulationRevision) ||
        !Receipt.RelatedEntities.Contains(Source.Id) || !Source.LastPopulationMutationTick.IsSet() || Source.LastPopulationMutationTick.GetValue()!=Receipt.WorldTick)
    { if (!Store.CommitTransaction(Error)) return false; Committed=true; return true; }
    if (!Source.RetainVacancy(Store,Receipt,Error)) return false;
    auto* Library=UOGDefinitionLibrary::Get();
    auto* Rule=Library?Cast<UOGEcologyHarvestDefinition>(Library->Resolve(UOGEcologyHarvestDefinition::SystemId(),Source.HarvestRule)):nullptr;
    if (!Rule || !Rule->ValidateDefinition(Error)) { if (Error.IsEmpty()) Error=TEXT("The depleted source's original ecology rule is unavailable."); return false; }
    if (!Rule->NaturalRecoveryDefinitionId.IsValid()) { if (!Store.CommitTransaction(Error)) return false; Committed=true; return true; }
    auto* D=Cast<UOGEcologyRecoveryDefinition>(Library->Resolve(UOGEcologyRecoveryDefinition::SystemId(),Rule->NaturalRecoveryDefinitionId));
    if (!D || !D->ValidateDefinition(Error)) { if (Error.IsEmpty()) Error=TEXT("This source's authored natural recovery is unavailable."); return false; }
    // Bilaterally admitted routes already search real vacancies in the
    // occupied source's local interval. Never also arm a passive teleport.
    if (D->Mechanism==TEXT("migration") && Source.NetworkRoot.IsValid())
    { if (!Store.CommitTransaction(Error)) return false; Committed=true; return true; }
    // A vacant site, a migrated-away population or a consumed animal is
    // not proof of viable regrowth material left by a nonlethal harvest.
    if (D->Mechanism==TEXT("regrowth") &&
        Receipt.EventType!=TEXT("ecology.source_harvested") && Receipt.EventType!=TEXT("ecology.source_extracted"))
    { if (!Store.CommitTransaction(Error)) return false; Committed=true; return true; }
    const auto Runtime=RecoveryId(Source.Id); TSharedPtr<FJsonObject> Previous; FName Kind; FString Text; int64 Revision=0,Created=At,Sequence=0;
    if (!Store.TryReadEntity(Runtime,Found,Kind,Text,Revision,Error)) return false;
    if (Found)
    {
        if (Kind!=TEXT("ecology_recovery") || !Parse(Text,Previous,Error) || !Tick(Previous,TEXT("created_tick"),Created,Error) ||
            !Tick(Previous,TEXT("sequence"),Sequence,Error)) return false;
        if (Id(Previous,TEXT("cause_event_id"))==ReceiptId)
        { if (!Store.CommitTransaction(Error)) return false; Committed=true; return true; }
        int64 PreviousEpoch=0;
        if (!Tick(Previous,TEXT("source_population_revision_exact"),PreviousEpoch,Error)) return false;
        if (PreviousEpoch>=Source.PopulationRevision)
        { if (!Store.CommitTransaction(Error)) return false; Committed=true; return true; }
    }
    if (Sequence==MAX_int64) { Error=TEXT("Ecological recovery history cannot represent another population cycle."); return false; }
    auto State=MakeShared<FJsonObject>(); State->SetStringField(TEXT("schema"),TEXT("ecology_recovery.v1"));
    State->SetStringField(TEXT("original_source_id"),Original); State->SetStringField(TEXT("definition_id"),D->DefinitionId.ToString());
    Put(State,TEXT("source_entity_id"),Source.Id); Put(State,TEXT("owner_id"),Receipt.PrimaryEntity); Put(State,TEXT("location_id"),Source.Location);
    Put(State,TEXT("cause_event_id"),ReceiptId); PutTick(State,TEXT("created_tick"),Created); PutTick(State,TEXT("sequence"),Sequence+1);
    PutTick(State,TEXT("source_population_revision_exact"),Source.PopulationRevision); PutTick(State,TEXT("depletion_world_tick"),Receipt.WorldTick);
    FString DefinitionHash,HarvestHash;
    if (!RecoveryHash(*D,DefinitionHash,Error) || !RecoveryHash(*Rule,HarvestHash,Error)) return false;
    State->SetStringField(TEXT("definition_fingerprint"),DefinitionHash); State->SetStringField(TEXT("harvest_definition_fingerprint"),HarvestHash);
    TSharedPtr<FJsonObject> Provenance;
    if (!FOGStrategicRuleExecution::CaptureDefinitionProvenance(Store,*Rule,Host,Provenance,Error)) return false;
    State->SetObjectField(TEXT("provenance"),Provenance);
    FOGStrategicRuleContext C; FString Donor; bool Eligible=false; int64 DonorRevision=-1;
    if (!EcologyContext(Store,*Rule,*D,Source,ReceiptId,Receipt.PrimaryEntity,At,C,Donor,DonorRevision,Error,Host) ||
        !EligibleRecovery(Store,*Rule,*D,C,false,Eligible,Error)) return false;
    State->SetStringField(TEXT("status"),Eligible?TEXT("growing"):TEXT("waiting_habitat")); State->SetStringField(TEXT("donor_source_id"),Donor);
    PutTick(State,TEXT("donor_population_revision_exact"),DonorRevision);
    Put(State,TEXT("habitat_support_epoch"),C.Bindings.FindRef(TEXT("habitat_support_epoch")));
    Put(State,TEXT("donor_support_epoch"),C.Bindings.FindRef(TEXT("donor_support_epoch")));
    Put(State,TEXT("habitat_environment_epoch"),C.Bindings.FindRef(TEXT("habitat_environment_epoch")));
    Put(State,TEXT("donor_environment_epoch"),C.Bindings.FindRef(TEXT("donor_environment_epoch")));
    int64 Due=-1;
    // Admission observes current habitat. No unseen earlier interval is invented.
    if (!ScheduleRecovery(Store,Source.Location,State,At,Eligible?D->RecoveryLocalTicks:D->RetryLocalTicks,Due,Error)) return false;
    State->SetNumberField(TEXT("requested_loss_bps"),0); State->SetNumberField(TEXT("maximum_loss_bps"),0);
    State->SetBoolField(TEXT("protected_collapse"),false); State->SetBoolField(TEXT("causally_locked"),false);
    if (!Write(Store,Runtime,TEXT("ecology_recovery"),State,Created,At,Error) || !Store.CommitTransaction(Error)) return false;
    Committed=true; return true;
}

bool FOGWorldExplorationService::AdvanceEcologyRecovery(const FOGEntityId& Runtime,int64 At,int64& OutDue,
    FString& OutcomeJson,FString& Error,FOGOptionalPackageHost* Host)
{
    OutDue=-1; OutcomeJson=TEXT("{\"effects_applied\":false}");
    if (!Store.BeginTransaction(Error)) return false;
    bool Committed=false; ON_SCOPE_EXIT { if (!Committed) { FString Ignored; Store.RollbackTransaction(Ignored); } };
    TSharedPtr<FJsonObject> State; int64 Created=0,Due=-1,Sequence=0,Epoch=0,Updated=0;
    FOGEcologySourceState Source; UOGEcologyHarvestDefinition* Rule=nullptr; UOGEcologyRecoveryDefinition* D=nullptr;
    if (!Read(Store,Runtime,TEXT("ecology_recovery"),State,Created,Error)) return false;
    if (State->HasField(TEXT("population_cycle_v1")))
    {
        if (RecoveryId(Id(State,TEXT("source_entity_id")))!=Runtime)
        { Error=TEXT("An occupied interval does not own this site's canonical timer."); return false; }
        if (!OGEcologyCycle::Advance(Store,Runtime,State,Created,At,OutDue,OutcomeJson,Host,Error) ||
            !Store.CommitTransaction(Error)) return false;
        Committed=true; return true;
    }
    if (!ReadRecovery(Store,Runtime,State,Created,Source,Rule,D,Error,Host) || !Tick(State,TEXT("next_due_tick"),Due,Error) ||
        !Tick(State,TEXT("sequence"),Sequence,Error) || !Tick(State,TEXT("updated_tick"),Updated,Error) ||
        !Tick(State,TEXT("source_population_revision_exact"),Epoch,Error) || !Source.RequirePopulationStateAt(At,Error)) return false;
    const auto Status=State->GetStringField(TEXT("status"));
    if (Status!=TEXT("growing") && Status!=TEXT("waiting_habitat")) { if (!Store.CommitTransaction(Error)) return false; Committed=true; return true; }
    if (At<Updated || Sequence==MAX_int64) { Error=TEXT("Ecological recovery cannot reverse actual population history."); return false; }
    if (Due>=0 && At<Due) { OutDue=Due; if (!Store.CommitTransaction(Error)) return false; Committed=true; return true; }
    bool Changed=false;
    if (!Source.bRemoved || Source.PopulationRevision!=Epoch)
    { State->SetStringField(TEXT("status"),TEXT("superseded")); PutTick(State,TEXT("next_due_tick"),-1); }
    else
    {
        FOGStrategicRuleContext C; FString Donor; bool Eligible=false; int64 DonorRevision=-1,PriorRevision=-1;
        FString PriorDonor=State->GetStringField(TEXT("donor_source_id"));
        if (State->HasField(TEXT("donor_population_revision_exact")) &&
            !Tick(State,TEXT("donor_population_revision_exact"),PriorRevision,Error)) return false;
        // A newly selected or newly regenerated donor cannot inherit a
        // previous individual's elapsed reproduction/migration interval.
        const bool RetainedDonor=D->bRequiresLivingDonor && Status==TEXT("growing") && !PriorDonor.IsEmpty() && PriorRevision>=0;
        if (!EcologyContext(Store,*Rule,*D,Source,Id(State,TEXT("cause_event_id")),Id(State,TEXT("owner_id")),
            At,C,Donor,DonorRevision,Error,Host,RetainedDonor?PriorDonor:FString())) return false;
        if (RetainedDonor && Donor.IsEmpty() &&
            !EcologyContext(Store,*Rule,*D,Source,Id(State,TEXT("cause_event_id")),Id(State,TEXT("owner_id")),
                At,C,Donor,DonorRevision,Error,Host)) return false;
        const bool SameDonor=!D->bRequiresLivingDonor ||
            (RetainedDonor && Donor==PriorDonor && DonorRevision==PriorRevision);
        const bool Continuous=Id(State,TEXT("habitat_support_epoch"))==C.Bindings.FindRef(TEXT("habitat_support_epoch")) &&
            Id(State,TEXT("habitat_environment_epoch"))==C.Bindings.FindRef(TEXT("habitat_environment_epoch")) &&
            (!D->bRequiresLivingDonor || (Id(State,TEXT("donor_support_epoch"))==C.Bindings.FindRef(TEXT("donor_support_epoch")) &&
                Id(State,TEXT("donor_environment_epoch"))==C.Bindings.FindRef(TEXT("donor_environment_epoch"))));
        const bool CanComplete=Status==TEXT("growing") && SameDonor && Continuous;
        if (!EligibleRecovery(Store,*Rule,*D,C,CanComplete,Eligible,Error)) return false;
        State->SetStringField(TEXT("donor_source_id"),Donor);
        PutTick(State,TEXT("donor_population_revision_exact"),DonorRevision);
        Put(State,TEXT("habitat_support_epoch"),C.Bindings.FindRef(TEXT("habitat_support_epoch")));
        Put(State,TEXT("donor_support_epoch"),C.Bindings.FindRef(TEXT("donor_support_epoch")));
        Put(State,TEXT("habitat_environment_epoch"),C.Bindings.FindRef(TEXT("habitat_environment_epoch")));
        Put(State,TEXT("donor_environment_epoch"),C.Bindings.FindRef(TEXT("donor_environment_epoch")));
        if (!Eligible)
        {
            State->SetStringField(TEXT("status"),TEXT("waiting_habitat"));
            if (!ScheduleRecovery(Store,Source.Location,State,At,D->RetryLocalTicks,OutDue,Error)) return false;
        }
        else if (!CanComplete)
        {
            State->SetStringField(TEXT("status"),TEXT("growing"));
            if (!ScheduleRecovery(Store,Source.Location,State,At,D->RecoveryLocalTicks,OutDue,Error)) return false;
        }
        else
        {
            auto Payload=MakeShared<FJsonObject>(); Payload->SetStringField(TEXT("source_id"),State->GetStringField(TEXT("original_source_id")));
            Put(Payload,TEXT("source_entity_id"),Source.Id); Put(Payload,TEXT("location_id"),Source.Location);
            Put(Payload,TEXT("cause_event_id"),Id(State,TEXT("cause_event_id"))); Payload->SetStringField(TEXT("harvest_rule_id"),Rule->DefinitionId.ToString());
            Payload->SetStringField(TEXT("recovery_definition_id"),D->DefinitionId.ToString()); Payload->SetStringField(TEXT("mechanism"),D->Mechanism.ToString());
            Payload->SetStringField(TEXT("donor_source_id"),Donor); Payload->SetObjectField(TEXT("resolution_evidence"),C.Evidence);
            Payload->SetObjectField(TEXT("facts"),C.Facts); PutTick(Payload,TEXT("source_population_revision_before"),Source.PopulationRevision);
            const bool Migration=D->Mechanism==TEXT("migration");
            FOGEcologySourceState Moving;
            const int64 MembersBefore=Source.Count,EnergyBefore=Source.Energy;
            if (Migration)
            {
                if (!Rule->bAllowMigration || Donor.IsEmpty() || !Moving.Read(Store,Donor,Error) ||
                    !Moving.RequirePopulationStateAt(At,Error) || !Moving.bReadFound || Moving.bRemoved ||
                    Moving.Id==Source.Id || Moving.HarvestRule!=Rule->DefinitionId ||
                    Moving.PopulationRevision!=DonorRevision)
                { if (Error.IsEmpty()) Error=TEXT("Migration requires the same retained living population at its exact origin."); return false; }
                FOGEntityId OriginSite;
                if (!Rule->ReadExactSite(Store,Donor,At,OriginSite,Error) || OriginSite!=Moving.Location)
                { if (Error.IsEmpty()) Error=TEXT("Migration lost the donor's admitted habitat."); return false; }
                PutTick(Payload,TEXT("origin_population_revision_before"),Moving.PopulationRevision);
                PutTick(Payload,TEXT("destination_population_revision_before"),Source.PopulationRevision);
                const int64 OriginMembers=Moving.Count,OriginEnergy=Moving.Energy;
                if (!FOGEcologySourceState::TransferOccupancy(Store,Moving,Source,At,Error)) return false;
                Moving.DescribeChange(Payload,OriginMembers,OriginEnergy);
                if (Source.IsQuantified()) PutTick(Payload,TEXT("destination_population_after_exact"),Source.Count);
                PutTick(Payload,TEXT("origin_population_revision_after"),Moving.PopulationRevision);
                // Both occupancy transitions share this one transaction.
                // No harvest, stock, owner reward or new person is produced.
            }
            if (!Migration && !Source.Write(Store,false,At,Error)) return false;
            if (!Migration) Source.DescribeChange(Payload,MembersBefore,EnergyBefore);
            PutTick(Payload,TEXT("source_population_revision_after"),Source.PopulationRevision);
            TArray<FOGEntityId> Related={Source.Location,Runtime,Id(State,TEXT("cause_event_id"))};
            if (!Donor.IsEmpty()) Related.AddUnique(FOGEcologySourceState::SourceId(Donor));
            FOGEntityId Event;
            if (Migration)
            {
                Payload->SetStringField(TEXT("destination_source_id"),State->GetStringField(TEXT("original_source_id")));
                Put(Payload,TEXT("destination_source_entity_id"),Source.Id);
                Put(Payload,TEXT("destination_location_id"),Source.Location);
                PutTick(Payload,TEXT("destination_population_revision_after"),Source.PopulationRevision);
                Payload->SetStringField(TEXT("source_id"),Donor);
                Put(Payload,TEXT("source_entity_id"),Moving.Id); Put(Payload,TEXT("location_id"),Moving.Location);
                PutTick(Payload,TEXT("source_population_revision_before"),DonorRevision);
                PutTick(Payload,TEXT("source_population_revision_after"),Moving.PopulationRevision);
                Related.AddUnique(Source.Id); Related.AddUnique(Moving.Location);
                if (!Emit(Store,TEXT("ecology.source_migrated"),Moving.Id,At,Payload,Related,Event,Error)) return false;
            }
            else if (!Emit(Store,TEXT("ecology.source_recovered"),Source.Id,At,Payload,Related,Event,Error)) return false;
            Put(State,TEXT("recovery_event_id"),Event); State->SetStringField(TEXT("status"),TEXT("completed"));
            PutTick(State,TEXT("next_due_tick"),-1); Changed=true;
        }
    }
    PutTick(State,TEXT("sequence"),Sequence+1); State->SetBoolField(TEXT("effects_applied"),Changed);
    if (!Write(Store,Runtime,TEXT("ecology_recovery"),State,Created,At,Error) || !Store.CommitTransaction(Error)) return false;
    Committed=true; OutcomeJson=Json(State); return true;
}

bool FOGWorldExplorationService::RefreshEcologyDeadline(const FOGEntityId& Runtime,int64 At,FString& Error)
{
    TSharedPtr<FJsonObject> State; int64 Created=0,Due=-1,Start=0,Duration=0,Sequence=0;
    if (!Read(Store,Runtime,TEXT("ecology_recovery"),State,Created,Error) || !Tick(State,TEXT("next_due_tick"),Due,Error)) return false;
    // A positive retained local timer may have had no projection while
    // its domain was suspended. Recompute it when the clock is observed,
    // instead of abandoning every unfinished timer with due=-1.
    const auto Status=State->GetStringField(TEXT("status"));
    if (Status!=TEXT("growing") && Status!=TEXT("waiting_habitat") && Status!=TEXT("occupied_cycle")) return true;
    if (!Tick(State,TEXT("timer_start_tick"),Start,Error) || !Tick(State,TEXT("timer_duration_ticks"),Duration,Error) ||
        !Tick(State,TEXT("sequence"),Sequence,Error)) return false;
    if (At<Start || Duration<=0) return true;
    int64 Projected=0;
    if (!Deadline(Store,Id(State,TEXT("location_id")),Start,Duration,true,Projected,Error)) return false;
    if (Projected==Due) return true;
    if (Sequence==MAX_int64) { Error=TEXT("Ecological deadline identity cannot be represented."); return false; }
    PutTick(State,TEXT("next_due_tick"),Projected); PutTick(State,TEXT("sequence"),Sequence+1);
    return Store.UpsertEntity(Runtime,TEXT("ecology_recovery"),Created,Json(State),Error);
}
