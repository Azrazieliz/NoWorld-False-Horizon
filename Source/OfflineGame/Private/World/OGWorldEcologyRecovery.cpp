#include "World/OGWorldExplorationService.h"
#include "World/OGEcologyHarvest.h"
#include "World/OGEcologySourceState.h"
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
    FOGStrategicRuleContext& C,FString& DonorSource,FString& Error,FOGOptionalPackageHost* Host)
{
    C={}; C.ActorId=Source.Id; C.SubjectId=Source.Id; C.LocationId=Source.Location; C.WorldTick=At; C.PackageHost=Host;
    C.Bindings.Add(TEXT("source"),Source.Id); C.Bindings.Add(TEXT("owner"),Owner); C.Bindings.Add(TEXT("cause"),Cause);
    C.Facts=MakeShared<FJsonObject>(); C.Evidence=MakeShared<FJsonObject>(); C.Facts->SetObjectField(TEXT("source_state"),Source.Payload);
    C.Facts->SetBoolField(TEXT("depleted"),Source.bRemoved); C.Facts->SetBoolField(TEXT("harvest_preserves_viability"),Rule.bHarvestPreservesViability);
    C.Facts->SetBoolField(TEXT("allows_reproduction"),Rule.bAllowReproduction);
    bool Found=false; FOGLocationRecord Habitat;
    if (!Store.TryReadLocation(Source.Location,Found,Habitat,Error)) return false;
    if (!Found || Habitat.CreatedWorldTick>At || Habitat.LatestGeometryWorldTick>At)
    { Error=TEXT("Ecological recovery needs its actual current habitat."); return false; }
    C.TerritoryId=Habitat.TerritoryId; C.Facts->SetBoolField(TEXT("habitat_accessible"),Habitat.bPhysicallyAccessible);
    DonorSource.Reset(); C.Facts->SetBoolField(TEXT("has_living_donor"),false);
    for (const auto& Original:Recovery.DonorSourceIds)
    {
        FOGEcologySourceState Donor;
        if (!Donor.Read(Store,Original,Error) || !Donor.RequirePopulationStateAt(At,Error)) return false;
        if (!Donor.bReadFound || Donor.bRemoved || Donor.Id==Source.Id || Donor.HarvestRule!=Rule.DefinitionId ||
            Rule.SurveySites.FindRef(Original)!=Donor.Location) continue;
        auto Candidate=C; Candidate.TargetId=Donor.Id; Candidate.Bindings.Add(TEXT("donor"),Donor.Id);
        Candidate.Bindings.Add(TEXT("donor_location"),Donor.Location); Candidate.Facts=MakeShared<FJsonObject>(); Candidate.Facts->Values=C.Facts->Values;
        Candidate.Facts->SetObjectField(TEXT("donor_state"),Donor.Payload); Candidate.Facts->SetBoolField(TEXT("has_living_donor"),true);
        bool Allowed=false;
        if (!Condition(Store,Recovery.DonorRequirementsJson,Candidate,Allowed,Error)) return false;
        if (Allowed) { DonorSource=Original; C=MoveTemp(Candidate); break; }
    }
    return true;
}
bool EligibleRecovery(IOGWorldStore& Store,const UOGEcologyHarvestDefinition& Rule,const UOGEcologyRecoveryDefinition& D,
    const FOGStrategicRuleContext& C,bool Completion,bool& Eligible,FString& Error)
{
    Eligible=false;
    if ((D.Mechanism==TEXT("regrowth") && !Rule.bHarvestPreservesViability) ||
        (D.Mechanism==TEXT("reproduction") && !Rule.bAllowReproduction) ||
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
    if (!Read(Store,Id,TEXT("ecology_recovery"),State,Created,Error) ||
        !Source.Read(Store,State->GetStringField(TEXT("original_source_id")),Error)) return false;
    auto* Library=UOGDefinitionLibrary::Get();
    Rule=Library?Cast<UOGEcologyHarvestDefinition>(Library->Resolve(UOGEcologyHarvestDefinition::SystemId(),Source.HarvestRule)):nullptr;
    Recovery=Library?Cast<UOGEcologyRecoveryDefinition>(Library->Resolve(UOGEcologyRecoveryDefinition::SystemId(),
        FOGContentId(State->GetStringField(TEXT("definition_id"))))):nullptr;
    if (!Rule || !Recovery || !Rule->ValidateDefinition(Error) || !Recovery->ValidateDefinition(Error) ||
        Rule->NaturalRecoveryDefinitionId!=Recovery->DefinitionId || Rule->SurveySites.FindRef(State->GetStringField(TEXT("original_source_id")))!=Source.Location)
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
}

bool UOGEcologyRecoveryDefinition::ValidateDefinition_Implementation(FString& Error) const
{
    if (!Super::ValidateDefinition_Implementation(Error)) return false;
    if (System!=SystemId() || (Mechanism!=TEXT("regrowth") && Mechanism!=TEXT("reproduction")) || RecoveryLocalTicks<=0 || RetryLocalTicks<0 ||
        (Mechanism==TEXT("reproduction") && !bRequiresLivingDonor) || (bRequiresLivingDonor && DonorSourceIds.IsEmpty()))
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

bool FOGWorldExplorationService::WatchesEcologyEventType(FName Type)
{ return Type==TEXT("ecology.source_harvested") || Type==TEXT("ecology.source_extracted"); }

bool FOGWorldExplorationService::ObserveEcologyReceipt(const FOGEntityId& ReceiptId,int64 At,FString& Error,FOGOptionalPackageHost* Host)
{
    bool Found=false; FOGWorldEvent Receipt;
    if (!Store.TryReadWorldEvent(ReceiptId,Found,Receipt,Error)) return false;
    if (!Found || Receipt.WorldTick<0 || Receipt.WorldTick>At)
    { Error=TEXT("Ecological recovery requires the actual depletion receipt."); return false; }
    if (!WatchesEcologyEventType(Receipt.EventType)) return true;
    TSharedPtr<FJsonObject> P; FString Original;
    if (!Parse(Receipt.PayloadJson,P,Error) || !P->TryGetStringField(TEXT("source_id"),Original)) return false;
    if (!Store.BeginTransaction(Error)) return false;
    bool Committed=false; ON_SCOPE_EXIT { if (!Committed) { FString Ignored; Store.RollbackTransaction(Ignored); } };
    FOGEcologySourceState Source;
    if (!Source.Read(Store,Original,Error) || !Source.RequirePopulationStateAt(At,Error)) return false;
    if (!Source.bReadFound || !Source.bRemoved || !Source.HarvestRule.IsValid() || !Source.Location.IsValid() ||
        !Receipt.RelatedEntities.Contains(Source.Id) || !Source.LastPopulationMutationTick.IsSet() || Source.LastPopulationMutationTick.GetValue()!=Receipt.WorldTick)
    { if (!Store.CommitTransaction(Error)) return false; Committed=true; return true; }
    auto* Library=UOGDefinitionLibrary::Get();
    auto* Rule=Library?Cast<UOGEcologyHarvestDefinition>(Library->Resolve(UOGEcologyHarvestDefinition::SystemId(),Source.HarvestRule)):nullptr;
    if (!Rule || !Rule->ValidateDefinition(Error)) { if (Error.IsEmpty()) Error=TEXT("The depleted source's original ecology rule is unavailable."); return false; }
    if (!Rule->NaturalRecoveryDefinitionId.IsValid()) { if (!Store.CommitTransaction(Error)) return false; Committed=true; return true; }
    auto* D=Cast<UOGEcologyRecoveryDefinition>(Library->Resolve(UOGEcologyRecoveryDefinition::SystemId(),Rule->NaturalRecoveryDefinitionId));
    if (!D || !D->ValidateDefinition(Error)) { if (Error.IsEmpty()) Error=TEXT("This source's authored natural recovery is unavailable."); return false; }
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
    FOGStrategicRuleContext C; FString Donor; bool Eligible=false;
    if (!EcologyContext(Store,*Rule,*D,Source,ReceiptId,Receipt.PrimaryEntity,At,C,Donor,Error,Host) || !EligibleRecovery(Store,*Rule,*D,C,false,Eligible,Error)) return false;
    State->SetStringField(TEXT("status"),Eligible?TEXT("growing"):TEXT("waiting_habitat")); State->SetStringField(TEXT("donor_source_id"),Donor);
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
        FOGStrategicRuleContext C; FString Donor; bool Eligible=false;
        if (!EcologyContext(Store,*Rule,*D,Source,Id(State,TEXT("cause_event_id")),Id(State,TEXT("owner_id")),At,C,Donor,Error,Host) ||
            !EligibleRecovery(Store,*Rule,*D,C,Status==TEXT("growing"),Eligible,Error)) return false;
        State->SetStringField(TEXT("donor_source_id"),Donor);
        if (!Eligible)
        {
            State->SetStringField(TEXT("status"),TEXT("waiting_habitat"));
            if (!ScheduleRecovery(Store,Source.Location,State,At,D->RetryLocalTicks,OutDue,Error)) return false;
        }
        else if (Status==TEXT("waiting_habitat"))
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
            if (!Source.Write(Store,false,At,Error)) return false;
            PutTick(Payload,TEXT("source_population_revision_after"),Source.PopulationRevision);
            TArray<FOGEntityId> Related={Source.Location,Runtime,Id(State,TEXT("cause_event_id"))};
            if (!Donor.IsEmpty()) Related.Add(FOGEcologySourceState::SourceId(Donor));
            FOGEntityId Event;
            if (!Emit(Store,TEXT("ecology.source_recovered"),Source.Id,At,Payload,Related,Event,Error)) return false;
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
    if (Due<0) return true;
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
