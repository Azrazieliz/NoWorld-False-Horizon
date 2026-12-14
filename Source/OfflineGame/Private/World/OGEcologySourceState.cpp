#include "World/OGEcologySourceState.h"
#include "World/OGEcologyPopulation.h"
#include "World/OGEcologyHarvest.h"
#include "World/OGSharedWorldStateService.h"
#include "World/OGSovereigntyService.h"
#include "World/OGCharacterWorldStateService.h"

#include "Dom/JsonObject.h"
#include "Misc/SecureHash.h"
#include "Misc/ScopeExit.h"
#include "Misc/LexFromString.h"
#include "Persistence/OGWorldStore.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

namespace
{
const FName LegacyEcologyKind(TEXT("gate02_r1_ecology_v1"));
const FName QualifiedEcologyKind(TEXT("noworld_ecology_source_v1"));
const FName SurveyFact(TEXT("ecology.source_surveyed"));
const TCHAR* PopulationTickField = TEXT("population_changed_world_tick_exact");

bool Decode(const FString& Text, TSharedPtr<FJsonObject>& Object)
{
    return FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), Object) && Object.IsValid();
}

bool Encode(const TSharedRef<FJsonObject>& Object, FString& Text)
{
    return FJsonSerializer::Serialize(Object, TJsonWriterFactory<>::Create(&Text));
}

bool MatchesEcologicalLoss(const FOGEcologySourceState& S,const FOGWorldEvent& Event)
{
    const bool Project=Event.EventType==TEXT("ecology.source_reintroduced");
    if (!Project && Event.EventType!=TEXT("ecology.source_harvested") &&
        Event.EventType!=TEXT("ecology.source_extracted") && Event.EventType!=TEXT("ecology.source_predated") &&
        Event.EventType!=TEXT("ecology.source_migrated") && Event.EventType!=TEXT("ecology.population_changed")) return false;
    if (!Event.EventId.IsValid() || !Event.PrimaryEntity.IsValid() || !S.IsQuantified() || !S.bRemoved ||
        !S.LastPopulationMutationTick.IsSet() || S.LastPopulationMutationTick.GetValue()!=Event.WorldTick ||
        !Event.RelatedEntities.Contains(S.Id) || !Event.RelatedEntities.Contains(S.Location)) return false;
    TSharedPtr<FJsonObject> P;
    if (!Decode(Event.PayloadJson,P)) return false;
    auto Matches=[&](const TCHAR* Key,const FString& Expected)
    {
        FString Value;
        return P->HasTypedField<EJson::String>(Key) && P->TryGetStringField(Key,Value) &&
            Value.Equals(Expected,ESearchCase::CaseSensitive);
    };
    FString Prior; int64 Before=0;
    const auto BeforeKey=Project?TEXT("donor_population_before_exact"):TEXT("population_before_exact");
    return P->HasTypedField<EJson::String>(BeforeKey) && P->TryGetStringField(BeforeKey,Prior) &&
        LexTryParseString(Before,*Prior) && Prior==LexToString(Before) && Before>0 && Before<=S.Capacity &&
        Matches(Project?TEXT("donor_population_after_exact"):TEXT("population_after_exact"),TEXT("0")) &&
        Matches(Project?TEXT("donor_source_id"):TEXT("source_id"),S.Payload->GetStringField(TEXT("original_source_id"))) &&
        Matches(Project?TEXT("donor_source_entity_id"):TEXT("source_entity_id"),S.Id.ToString()) &&
        Matches(Project?TEXT("donor_location_id"):TEXT("location_id"),S.Location.ToString()) &&
        Matches(Project?TEXT("donor_population_revision_after"):TEXT("source_population_revision_after"),LexToString(S.PopulationRevision));
}
}

bool FOGEcologySourceState::IsQualifiedSource(const FString& OriginalId)
{
    return OriginalId.StartsWith(TEXT("ecology:"),ESearchCase::CaseSensitive) && FOGContentId(OriginalId).IsValid();
}

FOGEntityId FOGEcologySourceState::SourceId(const FString& OriginalId)
{
    if (OriginalId.IsEmpty() || (OriginalId.StartsWith(TEXT("ecology:"),ESearchCase::IgnoreCase) && !IsQualifiedSource(OriginalId))) return FOGEntityId();
    const FString Key = (IsQualifiedSource(OriginalId) ? TEXT("noworld.ecology.source:") : TEXT("gate02.r1.scatter:")) + OriginalId;
    FGuid Guid;
    if (!FGuid::ParseExact(FMD5::HashAnsiString(*Key), EGuidFormats::Digits, Guid)) return FOGEntityId();
    return FOGEntityId(Guid);
}

bool FOGEcologySourceState::Read(IOGWorldStore& Store, const FString& OriginalId, FString& Error)
{
    *this = FOGEcologySourceState();
    Id = SourceId(OriginalId);
    RecordKind = IsQualifiedSource(OriginalId) ? QualifiedEcologyKind : LegacyEcologyKind;
    if (!Id.IsValid())
    {
        Error = TEXT("An original ecology source identity is required.");
        return false;
    }
    FName Kind;
    FString Text;
    if (!Store.TryReadEntity(Id, bReadFound, Kind, Text, ReadRevision, Error)) return false;
    if (!bReadFound) return true;

    if (Kind != RecordKind || !Decode(Text, Payload) || !Payload->TryGetBoolField(TEXT("removed"), bRemoved))
    {
        Error = TEXT("The saved record does not belong to this ecology source.");
        return false;
    }
    if (Payload->HasField(TEXT("population_revision_exact")))
    {
        FString Exact;
        if (!Payload->TryGetStringField(TEXT("population_revision_exact"),Exact) || !LexTryParseString(PopulationRevision,*Exact) ||
            PopulationRevision<0 || LexToString(PopulationRevision)!=Exact)
        { Error=TEXT("The ecology source has an invalid retained population generation."); return false; }
    }
    if (Payload->HasField(PopulationTickField))
    {
        FString Exact;
        int64 Tick = 0;
        if (!Payload->TryGetStringField(PopulationTickField, Exact) || !LexTryParseString(Tick, *Exact) || Tick < 0)
        {
            Error = TEXT("The saved ecology population change tick is invalid.");
            return false;
        }
        LastPopulationMutationTick = Tick;
        if (LexToString(LastPopulationMutationTick.GetValue()) != Exact)
        {
            Error = TEXT("The saved ecology population change tick is noncanonical.");
            return false;
        }
    }
    if (RecordKind==QualifiedEcologyKind && (Payload->HasField(TEXT("population_v1")) || Payload->HasField(TEXT("population_count_exact")) ||
        Payload->HasField(TEXT("population_energy_exact")) || Payload->HasField(TEXT("population_parent_id")) ||
        Payload->HasField(TEXT("occupation_epoch_exact"))))
    {
        const TSharedPtr<FJsonObject>* Profile=nullptr;
        const auto Exact=[&](const TSharedPtr<FJsonObject>& O,const TCHAR* Key,int64& Number)
        {
            FString Digits;
            return O && O->HasTypedField<EJson::String>(Key) && O->TryGetStringField(Key,Digits) && LexTryParseString(Number,*Digits) &&
                Number>=0 && LexToString(Number)==Digits;
        };
        const auto Bound=[&](const TCHAR* Key,FOGEntityId& Target)
        {
            FString Identity;
            return Payload->TryGetStringField(Key,Identity) && FGuid::Parse(Identity,Target.Value) &&
                Target.IsValid() && Identity==Target.ToString();
        };
        if (RecordKind!=QualifiedEcologyKind || !LastPopulationMutationTick.IsSet() ||
            !Payload->TryGetObjectField(TEXT("population_v1"),Profile) || !Profile ||
            !Exact(*Profile,TEXT("capacity"),Capacity) || Capacity<=0 ||
            !Exact(*Profile,TEXT("energy_capacity"),EnergyCapacity) || EnergyCapacity<=0 ||
            !Exact(Payload,TEXT("population_count_exact"),Count) || Count>Capacity || (Count==0)!=bRemoved ||
            !Exact(Payload,TEXT("population_energy_exact"),Energy) || Energy>EnergyCapacity || (!Count && Energy) ||
            !Exact(Payload,TEXT("occupation_epoch_exact"),OccupationEpoch) || OccupationEpoch>PopulationRevision ||
            (Payload->HasField(TEXT("vacancy_receipt_id")) && (!bRemoved || !Bound(TEXT("vacancy_receipt_id"),VacancyReceipt))) ||
            (Payload->HasField(TEXT("response_receipt_id")) && (bRemoved || !(*Profile)->HasField(TEXT("habitat_responses_v1")) ||
                !Bound(TEXT("response_receipt_id"),ResponseReceipt))) ||
            !Bound(TEXT("population_parent_id"),PopulationParent) ||
            ((*Profile)->HasField(TEXT("migration")) && !Bound(TEXT("population_network_root_id"),NetworkRoot)))
        { Error=TEXT("The retained population count, occupancy epoch, energy or habitat is inconsistent."); return false; }
    }
    if (RecordKind == LegacyEcologyKind && !Payload->HasField(TEXT("survey_location_id")) &&
        !Payload->HasField(TEXT("harvest_rule_id"))) return true;
    FString SavedLocation, SavedSource;
    FGuid LocationGuid;
    if (!Payload->TryGetStringField(TEXT("survey_location_id"), SavedLocation) ||
        !FGuid::Parse(SavedLocation, LocationGuid) || !LocationGuid.IsValid() ||
        !Payload->TryGetStringField(TEXT("harvest_rule_id"), HarvestRule.Value) || !HarvestRule.IsValid() ||
        !Payload->TryGetStringField(TEXT("original_source_id"), SavedSource) || SavedSource != OriginalId)
    {
        Error = TEXT("The saved ecology source binding is incomplete.");
        return false;
    }
    Location = FOGEntityId(LocationGuid);
    return true;
}

bool FOGEcologySourceState::RequirePopulationStateAt(int64 Tick, FString& Error) const
{
    if (Tick < 0 || (LastPopulationMutationTick.IsSet() && LastPopulationMutationTick.GetValue() > Tick))
    {
        Error = TEXT("Current ecology population state cannot prove an earlier World outcome.");
        return false;
    }
    return true;
}

bool FOGEcologySourceState::RetainVacancy(IOGWorldStore& Store,const FOGWorldEvent& Receipt,FString& Error)
{
    // A movement and its demographic settlement can describe the same
    // removal. Retain the first exact proof, not another population change.
    if (VacancyReceipt.IsValid() || !MatchesEcologicalLoss(*this,Receipt)) return true;
    Payload->SetStringField(TEXT("vacancy_receipt_id"),Receipt.EventId.ToString());
    if (!Persist(Store,true,0,0,Receipt.WorldTick,Error)) return false;
    VacancyReceipt=Receipt.EventId;
    return true;
}

bool FOGEcologySourceState::VerifyVacancy(IOGWorldStore& Store,int64 At,bool& Proven,FString& Error) const
{
    Proven=false;
    if (!RequirePopulationStateAt(At,Error)) return false;
    if (!VacancyReceipt.IsValid()) return true; // Initial emptiness, or an unwitnessed legacy loss.
    FOGWorldEvent Event; bool Found=false;
    if (!Store.TryReadWorldEvent(VacancyReceipt,Found,Event,Error)) return false;
    if (!Found || Event.EventId!=VacancyReceipt || Event.WorldTick>At || !MatchesEcologicalLoss(*this,Event))
    { Error=TEXT("A vacancy no longer has its original population removal receipt."); return false; }
    Proven=true;
    return true;
}

bool FOGEcologySourceState::Write(IOGWorldStore& Store, bool bRemove, int64 Tick, FString& Error)
{
    if (!IsQuantified() || !bReadFound) return Persist(Store,bRemove,Count,Energy,Tick,Error);
    if (bRemoved != bRemove)
    {
        if (bRemove) return SetPopulation(Store,Count-1,Energy-CarriedEnergy(1),Tick,Error);
        // The authorized recovery, Project or transferred viable stock
        // establishes one unit, never an entire replacement population.
        return SetPopulation(Store,1,0,Tick,Error);
    }
    return Persist(Store,bRemove,Count,Energy,Tick,Error);
}

int64 FOGEcologySourceState::CarriedEnergy(int64 Units) const
{
    if (Units<=0 || Count<=0) return 0;
    if (Units>=Count) return Energy;
    // Partition indivisible reserves by quotient and remainder. In
    // particular, no Count*Energy intermediate can overflow int64.
    return (Energy/Count)*Units+FMath::Min(Units,Energy%Count);
}

void FOGEcologySourceState::DescribeChange(const TSharedPtr<FJsonObject>& Receipt,int64 Before,int64 PriorEnergy) const
{
    if (!Receipt || !IsQuantified()) return;
    Receipt->SetStringField(TEXT("location_id"),Location.ToString());
    Receipt->SetStringField(TEXT("source_population_revision_after"),LexToString(PopulationRevision));
    Receipt->SetStringField(TEXT("population_before_exact"),LexToString(Before));
    Receipt->SetStringField(TEXT("population_after_exact"),LexToString(Count));
    Receipt->SetStringField(TEXT("energy_before_exact"),LexToString(PriorEnergy));
    Receipt->SetStringField(TEXT("energy_after_exact"),LexToString(Energy));
}

bool FOGEcologySourceState::SetPopulation(IOGWorldStore& Store,int64 Members,int64 Reserve,int64 Tick,FString& Error)
{
    if (!bReadFound || !IsQuantified())
    { Error=TEXT("Only an established quantitative site can change its stock."); return false; }
    return Persist(Store,Members==0,Members,Reserve,Tick,Error);
}

bool FOGEcologySourceState::Persist(IOGWorldStore& Store,bool bRemove,int64 Members,int64 Reserve,int64 Tick,FString& Error,
    const FOGEntityId* NewResponse)
{
    if (!Store.IsWriteTransactionActive() || !Id.IsValid() || !Payload ||
        (RecordKind != LegacyEcologyKind && RecordKind != QualifiedEcologyKind) ||
        (RecordKind == QualifiedEcologyKind && (!Location.IsValid() || !HarvestRule.IsValid())))
    {
        Error = TEXT("Ecology changes require the exact source and its current World transaction.");
        return false;
    }
    if (!RequirePopulationStateAt(Tick, Error)) return false;
    bool bCurrentFound = false;
    FName CurrentKind;
    FString CurrentText;
    int64 CurrentRevision = 0;
    if (!Store.TryReadEntity(Id, bCurrentFound, CurrentKind, CurrentText, CurrentRevision, Error)) return false;
    if (bCurrentFound != bReadFound ||
        (bCurrentFound && (CurrentKind != RecordKind || CurrentRevision != ReadRevision || CurrentRevision == MAX_int64)))
    {
        Error = TEXT("The ecology source changed after it was read; retain the newer population state.");
        return false;
    }

    auto Updated = MakeShared<FJsonObject>();
    Updated->Values = Payload->Values;
    Updated->SetBoolField(TEXT("removed"), bRemove);
    const auto NextResponse=bRemove?FOGEntityId():(NewResponse?*NewResponse:ResponseReceipt);
    const bool Changed=bRemoved!=bRemove || Members!=Count || Reserve!=Energy || NextResponse!=ResponseReceipt;
    if (Changed && PopulationRevision==MAX_int64)
    { Error=TEXT("The source's population history identity cannot be represented."); return false; }
    const int64 NewPopulationRevision=PopulationRevision+(Changed?1:0);
    const int64 NewEpoch=bRemoved && !bRemove ? NewPopulationRevision : OccupationEpoch;
    if (IsQuantified())
    {
        if (!Payload->HasField(TEXT("population_v1")) || Members<0 || Members>Capacity ||
            Reserve<0 || Reserve>EnergyCapacity || (Members==0)!=bRemove || (bRemove && Reserve!=0))
        { Error=TEXT("Population stock or energy is outside the actual habitat contract."); return false; }
        Updated->SetStringField(TEXT("population_count_exact"),LexToString(Members));
        Updated->SetStringField(TEXT("population_energy_exact"),LexToString(Reserve));
        Updated->SetStringField(TEXT("occupation_epoch_exact"),LexToString(NewEpoch));
        if (!bRemove) Updated->RemoveField(TEXT("vacancy_receipt_id"));
        if (NextResponse.IsValid()) Updated->SetStringField(TEXT("response_receipt_id"),NextResponse.ToString());
        else Updated->RemoveField(TEXT("response_receipt_id"));
    }
    Updated->SetStringField(TEXT("population_revision_exact"),LexToString(NewPopulationRevision));
    if (Changed)
        Updated->SetStringField(PopulationTickField, LexToString(Tick));

    FString Json;
    if (!Encode(Updated, Json))
    {
        Error = TEXT("Could not save the current ecology source.");
        return false;
    }
    if (!Store.UpsertEntity(Id, RecordKind, Tick, Json, Error)) return false;
    ReadRevision = bCurrentFound ? CurrentRevision + 1 : 0;
    bReadFound = true;
    Payload = MoveTemp(Updated);
    if (Changed) LastPopulationMutationTick = Tick;
    Count=Members; Energy=Reserve; OccupationEpoch=NewEpoch;
    if (!bRemove) VacancyReceipt={};
    ResponseReceipt=NextResponse;
    bRemoved = bRemove;
    PopulationRevision=NewPopulationRevision;
    return true;
}

bool FOGEcologySourceState::WriteInitialPopulation(IOGWorldStore& Store,const FString& OriginalId,
    const FOGEntityId& Location,const FOGContentId& Rule,bool Occupied,const FOGEntityId& Cause,int64 Tick,
    FOGEcologySourceState& Out,bool& Created,FString& Error,const TSharedPtr<FJsonObject>& Profile)
{
    Created=false;
    if (!Store.IsWriteTransactionActive() || !IsQualifiedSource(OriginalId) ||
        !Location.IsValid() || !Rule.IsValid() || !Cause.IsValid() || Tick<0)
    { Error=TEXT("Population establishment requires an exact qualified source and canonical phase."); return false; }
    bool Found=false; FOGLocationRecord Place; FName CauseType; FOGEntityId Primary; int64 CauseTick=-1;
    if (!Store.TryReadLocation(Location,Found,Place,Error)) return false;
    if (!Found || Place.CreatedWorldTick>Tick || Place.LatestGeometryWorldTick>Tick)
    { Error=TEXT("Population establishment cannot precede its actual habitat."); return false; }
    if (!Store.TryReadWorldEventIdentity(Cause,Found,CauseType,Primary,CauseTick,Error)) return false;
    if (!Found || CauseTick!=Tick)
    { Error=TEXT("Population establishment requires the actual current causal event."); return false; }
    if (!Out.Read(Store,OriginalId,Error) || !Out.RequirePopulationStateAt(Tick,Error)) return false;
    if (Out.bReadFound)
    {
        if (Out.Location!=Location || Out.HarvestRule!=Rule)
        { Error=TEXT("The retained population cannot be rebound to another habitat or rule."); return false; }
        // Never replace a depleted or moved population on repeat admission.
        return true;
    }
    Out.Location=Location; Out.HarvestRule=Rule;
    Out.Payload=MakeShared<FJsonObject>();
    Out.Payload->SetStringField(TEXT("original_source_id"),OriginalId);
    Out.Payload->SetStringField(TEXT("survey_location_id"),Location.ToString());
    Out.Payload->SetStringField(TEXT("harvest_rule_id"),Rule.ToString());
    Out.Payload->SetStringField(TEXT("initial_population_cause_id"),Cause.ToString());
    Out.Payload->SetStringField(PopulationTickField,LexToString(Tick));
    Out.LastPopulationMutationTick=Tick;
    if (Profile)
    {
        FOGEcologyPopulation P;
        if (CauseType!=TEXT("world.construction_completed") || OriginalId!=UOGEcologyHarvestDefinition::ConstructedSourceId(Location) ||
            !FOGEcologyPopulation::Parse(Profile,P,Error) || (P.Initial>0)!=Occupied ||
            !P.Bind(Store,Location,Tick,Out.Payload,Error))
        { if (Error.IsEmpty()) Error=TEXT("A population profile needs its actual generating construction."); return false; }
        Out.Payload->SetObjectField(TEXT("population_v1"),Profile);
        Out.Count=P.Initial; Out.Capacity=P.Capacity;
        Out.Energy=P.InitialEnergy; Out.EnergyCapacity=P.EnergyCapacity;
    }
    if (!Out.Write(Store,!Occupied,Tick,Error)) return false;
    Created=true;
    return true;
}

bool FOGEcologySourceState::TransferOccupancy(IOGWorldStore& Store,FOGEcologySourceState& Origin,
    FOGEcologySourceState& Destination,int64 Tick,FString& Error)
{
    if (!Store.IsWriteTransactionActive() || !Origin.bReadFound || !Destination.bReadFound ||
        Origin.Id==Destination.Id || Origin.bRemoved || !Destination.bRemoved ||
        Origin.HarvestRule!=Destination.HarvestRule || !Origin.HarvestRule.IsValid() ||
        !Origin.Location.IsValid() || !Destination.Location.IsValid() ||
        !Origin.RequirePopulationStateAt(Tick,Error) || !Destination.RequirePopulationStateAt(Tick,Error))
    { if (Error.IsEmpty()) Error=TEXT("Migration requires an occupied origin and a vacant destination of the same population."); return false; }
    // A nested savepoint protects both slots even if the second write finds a
    // stale revision. The caller still owns the causal receipt transaction.
    if (!Store.BeginTransaction(Error)) return false;
    bool Committed=false; ON_SCOPE_EXIT { if (!Committed) { FString Ignored; Store.RollbackTransaction(Ignored); } };
    FOGEcologySourceState NewOrigin=Origin,NewDestination=Destination;
    const int64 Carried=NewOrigin.CarriedEnergy(1);
    if (!NewOrigin.Write(Store,true,Tick,Error)) return false;
    if (NewDestination.IsQuantified())
    {
        if (!NewDestination.SetPopulation(Store,1,FMath::Min(Carried,NewDestination.EnergyCapacity),Tick,Error)) return false;
    }
    else if (!NewDestination.Write(Store,false,Tick,Error)) return false;
    if (!Store.CommitTransaction(Error)) return false;
    Committed=true;
    Origin=MoveTemp(NewOrigin); Destination=MoveTemp(NewDestination);
    return true;
}

bool FOGEcologySourceState::IsKnownTo(IOGWorldStore& Store, const FOGEntityId& Ruler, int64 AsOfWorldTick, bool& bKnown, FString& Error) const
{
    bKnown = false;
    if (!Location.IsValid() || !HarvestRule.IsValid()) return true;
    FOGKnowledgeFactRecord Fact;
    bool bFound = false;
    if (!Store.TryReadKnowledgeFact(Ruler, SurveyFact, Id, bFound, Fact, Error)) return false;
    if (!bFound) return true;

    TSharedPtr<FJsonObject> Value;
    FString RecordedLocation, RecordedRule;
    if (Fact.OwnerEntityId != Ruler || Fact.SubjectEntityId != Id || !Fact.SourceEventId.IsValid() ||
        !Fact.SourceEntityId.IsValid() || Fact.BeliefState != TEXT("confirmed") ||
        !Decode(Fact.ValueJson, Value) ||
        !Value->TryGetStringField(TEXT("location_id"), RecordedLocation) || RecordedLocation != Location.ToString() ||
        !Value->TryGetStringField(TEXT("harvest_rule_id"), RecordedRule) || RecordedRule != HarvestRule.ToString())
        return true;

    FOGWorldEvent Receipt;
    if (!Store.TryReadWorldEvent(Fact.SourceEventId, bFound, Receipt, Error)) return false;
    TSharedPtr<FJsonObject> ReceiptValue;
    FString WitnessedLocation, WitnessedRule;
    bKnown = bFound && Receipt.EventType == SurveyFact && Receipt.PrimaryEntity == Ruler &&
        Receipt.RelatedEntities.Contains(Id) && Receipt.RelatedEntities.Contains(Location) &&
        Receipt.RelatedEntities.Contains(Fact.SourceEntityId) && Receipt.WorldTick >= 0 && Receipt.WorldTick <= AsOfWorldTick &&
        Receipt.WorldTick == Fact.UpdatedWorldTick &&
        (!Fact.bHasEvidenceWorldTick || Receipt.WorldTick == Fact.EvidenceWorldTick) &&
        Decode(Receipt.PayloadJson, ReceiptValue) &&
        ReceiptValue->TryGetStringField(TEXT("location_id"), WitnessedLocation) && WitnessedLocation == RecordedLocation &&
        ReceiptValue->TryGetStringField(TEXT("harvest_rule_id"), WitnessedRule) && WitnessedRule == RecordedRule;
    return true;
}

bool FOGEcologySourceState::Survey(IOGWorldStore& Store, const FString& OriginalId,
    const UOGEcologyHarvestDefinition& Definition, const FOGEntityId& Ruler,
    const FOGEntityId& Observer, int64 Tick, FString& Error)
{
    Error.Reset();
    auto* Library = UOGDefinitionLibrary::Get();
    if (!Library || Library->Resolve(UOGEcologyHarvestDefinition::SystemId(), Definition.DefinitionId) != &Definition ||
        !Definition.ValidateDefinition(Error))
    {
        if (Error.IsEmpty()) Error = TEXT("Survey requires the installed original ecology definition.");
        return false;
    }
    FOGEntityId Site;
    if (!Definition.ReadExactSite(Store,OriginalId,Tick,Site,Error)) return false;
    if (!Site.IsValid())
    { Error = TEXT("The observed source is not an exact site of the installed ecology definition."); return false; }
    return WriteObservedSurvey(Store, OriginalId, Site, Definition.DefinitionId, Ruler, Observer, Tick, Error);
}

bool FOGEcologySourceState::WriteObservedSurvey(IOGWorldStore& Store, const FString& OriginalId, const FOGEntityId& Location,
    const FOGContentId& Rule, const FOGEntityId& Ruler, const FOGEntityId& Observer,
    int64 Tick, FString& Error)
{
    if (!Location.IsValid() || !Rule.IsValid() || !Ruler.IsValid() || !Observer.IsValid() || Tick < 0 ||
        Store.IsWriteTransactionActive())
    {
        Error = TEXT("Surveying requires a reachable source and its current World location.");
        return false;
    }
    if (!Store.BeginTransaction(Error)) return false;
    const auto Rollback = [&]() { FString Ignored; Store.RollbackTransaction(Ignored); return false; };

    bool bOwnerFound = false;
    FName OwnerKind;
    FString OwnerState;
    int64 OwnerRevision = 0;
    if (!Store.TryReadEntity(Ruler, bOwnerFound, OwnerKind, OwnerState, OwnerRevision, Error)) return Rollback();
    if (!bOwnerFound || (OwnerKind!=TEXT("ruler") && OwnerKind!=TEXT("npc") && OwnerKind!=TEXT("character_manifestation")) ||
        OwnerState.Contains(TEXT("\"diagnosticFixture\"")))
    {
        Error = TEXT("Survey knowledge needs its actual canonical Ruler.");
        return Rollback();
    }
    if (Observer != Ruler)
    {
        bool Commandable=false;
        if (!FOGCharacterWorldStateService(Store).CanCommandIndividual(Ruler,Observer,Tick,NAME_None,Commandable,Error)) return Rollback();
        if (!Commandable)
        {
            Error = TEXT("Survey requires a live owned observer already acquired at this World tick.");
            return Rollback();
        }
    }

    bool bFound = false;
    FOGLocationRecord Place;
    FOGEcologySourceState Source;
    if (!Store.TryReadLocation(Location, bFound, Place, Error) || !Source.Read(Store, OriginalId, Error) ||
        !Source.RequirePopulationStateAt(Tick, Error))
        return Rollback();
    if (!bFound || !Place.bPhysicallyAccessible || Place.LatestGeometryWorldTick > Tick ||
        Source.bRemoved || (Source.Location.IsValid() && (Source.Location != Location || Source.HarvestRule != Rule)))
    {
        Error = TEXT("The source is depleted or its location cannot be established.");
        return Rollback();
    }
    bool bKnown = false;
    if (!Source.IsKnownTo(Store, Ruler, Tick, bKnown, Error)) return Rollback();
    if (bKnown)
    {
        if (!Store.CommitTransaction(Error)) return Rollback();
        return true;
    }

    FOGKnowledgeFactRecord Prior;
    bool bHasPrior = false;
    if (!Store.TryReadKnowledgeFact(Ruler, SurveyFact, Source.Id, bHasPrior, Prior, Error)) return Rollback();
    if (bHasPrior && Prior.UpdatedWorldTick > Tick)
    {
        Error = TEXT("Survey cannot precede this observer's retained source history.");
        return Rollback();
    }

    if (!Source.Payload) Source.Payload = MakeShared<FJsonObject>();
    Source.Location=Location;
    Source.HarvestRule=Rule;
    Source.Payload->SetStringField(TEXT("original_source_id"), OriginalId);
    Source.Payload->SetStringField(TEXT("survey_location_id"), Location.ToString());
    Source.Payload->SetStringField(TEXT("harvest_rule_id"), Rule.ToString());
    if (!Source.Write(Store, false, Tick, Error)) return Rollback();

    auto Value = MakeShared<FJsonObject>();
    Value->SetStringField(TEXT("location_id"), Location.ToString());
    Value->SetStringField(TEXT("harvest_rule_id"), Rule.ToString());
    FOGWorldEvent Event;
    Event.EventId = FOGEntityId::NewId();
    Event.EventType = SurveyFact;
    Event.PrimaryEntity = Ruler;
    Event.RelatedEntities = {Source.Id, Location};
    Event.RelatedEntities.AddUnique(Observer);
    Event.WorldTick = Tick;
    Event.bChronicleEligible = true;
    if (!Encode(Value, Event.PayloadJson))
    {
        Error = TEXT("Could not record the source observation.");
        return Rollback();
    }
    FOGKnowledgeFactRecord Fact;
    Fact.OwnerEntityId = Ruler;
    Fact.FactKey = SurveyFact;
    Fact.SubjectEntityId = Source.Id;
    Fact.ValueJson = Event.PayloadJson;
    Fact.LearnedWorldTick = Tick;
    Fact.UpdatedWorldTick = Tick;
    Fact.SourceEntityId = Observer;
    Fact.SourceEventId = Event.EventId;
    Fact.BeliefState = TEXT("confirmed");
    Fact.bHasEvidenceWorldTick = true;
    Fact.EvidenceWorldTick = Tick;
    auto Proof = MakeShared<FJsonObject>();
    Proof->SetStringField(TEXT("owner_id"), Fact.OwnerEntityId.ToString());
    Proof->SetStringField(TEXT("fact_key"), Fact.FactKey.ToString());
    Proof->SetStringField(TEXT("subject_id"), Fact.SubjectEntityId.ToString());
    Proof->SetStringField(TEXT("value_json"), Fact.ValueJson);
    Proof->SetStringField(TEXT("belief_state"), Fact.BeliefState.ToString());
    Proof->SetNumberField(TEXT("confidence_bps"), Fact.ConfidenceBps);
    Proof->SetStringField(TEXT("source_entity_id"), Fact.SourceEntityId.ToString());
    Proof->SetStringField(TEXT("learned_tick"), LexToString(Fact.LearnedWorldTick));
    Proof->SetStringField(TEXT("updated_tick"), LexToString(Fact.UpdatedWorldTick));
    Proof->SetStringField(TEXT("evidence_tick"), LexToString(Fact.EvidenceWorldTick));
    Proof->SetStringField(TEXT("language_id"), Fact.LanguageContextId.ToString());
    Proof->SetBoolField(TEXT("accessible"), true);
    Value->SetArrayField(TEXT("knowledge_facts"), {MakeShared<FJsonValueObject>(Proof)});
    if (!Encode(Value, Event.PayloadJson))
    {
        Error = TEXT("Could not retain the exact observed source knowledge.");
        return Rollback();
    }
    // Explicit, successfully witnessed inspection also observes this exact
    // authored site. Do not mark the area explored or reveal nearby sites.
    if (!Store.AppendWorldEvent(Event, Error) || !Store.UpsertKnowledgeFact(Fact, Error) ||
        !FOGSharedWorldStateService(Store).RecordLocationDiscovery(Ruler, Location,
            EOGLocationKnowledgeLevel::Observed, Tick, Error, Event.EventId) ||
        !Store.CommitTransaction(Error)) return Rollback();
    return true;
}
