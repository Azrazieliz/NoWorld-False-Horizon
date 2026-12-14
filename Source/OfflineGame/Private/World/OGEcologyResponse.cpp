#include "World/OGEcologyResponse.h"
#include "World/OGEcologyHarvest.h"
#include "OGMilitaryLogisticsInternal.h"
#include "OGSovereigntyJson.h"

namespace OGEcologyResponseDetail
{
using namespace OGMilitaryLogistics;
using FObject=TSharedPtr<FJsonObject>;
using FHabitat=OGEcologyCycle::FHabitat;
constexpr const TCHAR* Pending=TEXT("habitat_response_pending_v1");
constexpr const TCHAR* Established=TEXT("habitat_response_established_v1");

bool Number(const FObject& O,const TCHAR* Key,int64& Out,FString& Error)
{
    if (O && O->HasTypedField<EJson::String>(Key) && Tick(O,Key,Out,Error) &&
        Out>=0 && O->GetStringField(Key)==LexToString(Out)) return true;
    Error=TEXT("A retained habitat response lost an exact quantity or time."); return false;
}

bool RuleFor(const FObject& Proof,const FOGEcologyPopulation& P,const FOGPopulationResponse*& R,FString& Error)
{
    FString Name;
    if (!Proof || !Proof->TryGetStringField(TEXT("response_id"),Name) ||
        !(R=P.Responses.FindByPredicate([&](const auto& Row){return Row.Id.ToString()==Name;})))
    { Error=TEXT("The habitat response no longer has its original population terms."); return false; }
    return true;
}

/** Results are sampled at actual local interval boundaries. A neighbour
 * may grow or shrink inside its allowed range, but replacement occupants,
 * loss of ground or a different climate cannot inherit prior observations. */
bool Sample(IOGWorldStore& Store,const FOGEcologySourceState& S,const FHabitat& H,
    const FOGPopulationResponse& R,const FOGEntityId& Cause,const FString& Name,const FOGEntityId& Key,
    int64 At,bool Retaining,FOGOptionalPackageHost* Host,FObject& Witness,FObject& Tests,FString& Error)
{
    Witness.Reset(); Tests.Reset();
    if (!H.Accessible || S.bRemoved || (!Retaining && S.Count<R.Participants)) return true;
    if (R.Path==TEXT("acclimation"))
    {
        if (H.Suitable() || !H.Environment.Facts || !H.Environment.Epoch.IsValid()) return true;
    }
    else if (!H.Suitable()) return true;

    FOGStrategicRuleContext C;
    C.WorldTick=At; C.ActorId=S.Id; C.SubjectId=S.Id; C.LocationId=S.Location;
    C.TerritoryId=H.Territory; C.PackageHost=Host;
    C.Bindings.Add(TEXT("source"),S.Id); C.Bindings.Add(TEXT("cause"),Cause);
    C.Bindings.Add(TEXT("habitat_location"),H.Parent); C.Bindings.Add(TEXT("reality"),H.Reality);
    C.Facts=MakeShared<FJsonObject>(); C.Evidence=MakeShared<FJsonObject>();
    C.Facts->SetObjectField(TEXT("source_state"),S.Payload);
    C.Facts->SetStringField(TEXT("pathway"),R.Path);
    C.Facts->SetBoolField(TEXT("habitat_suitable"),H.Suitable());
    C.Facts->SetBoolField(TEXT("retaining"),Retaining);
    if (H.Environment.Facts) C.Facts->SetObjectField(TEXT("habitat_terrain"),H.Environment.Facts);
    auto W=MakeShared<FJsonObject>();
    W->SetStringField(TEXT("response_id"),R.Id.ToString());
    Put(W,TEXT("source_entity_id"),S.Id); Put(W,TEXT("location_id"),S.Location);
    Put(W,TEXT("construction_receipt_id"),Id(S.Payload,TEXT("initial_population_cause_id")));
    PutTick(W,TEXT("occupation_epoch"),S.OccupationEpoch);
    Put(W,TEXT("habitat_id"),H.Parent); Put(W,TEXT("reality_id"),H.Reality);
    Put(W,TEXT("support_epoch"),H.Ground.SupportEpoch); Put(W,TEXT("environment_epoch"),H.Environment.Epoch);
    // A changed temperature or runoff can remain in the same broad
    // unsuitable band. Acclimation is to the measured conditions, not
    // to the mere fact that some property lies outside the usual band.
    if (R.Path==TEXT("acclimation")) Put(W,TEXT("exposure_id"),H.Environment.Receipt);
    if (R.Neighbour.IsValid())
    {
        FOGEcologySourceState N;
        if (!Key.IsValid() || Key==S.Id || !N.Read(Store,Name,Error) || !N.bReadFound ||
            N.Id!=Key || !N.IsQuantified() || N.Location==S.Location ||
            N.HarvestRule!=R.Neighbour || N.PopulationParent!=H.Parent || !N.RequirePopulationStateAt(At,Error))
        { if (Error.IsEmpty()) Error=TEXT("The neighbouring population lost its exact source or habitat."); return false; }
        if (N.Count<R.MinimumNeighbours || N.Count>R.MaximumNeighbours) return true;
        if (R.AfterVacancy())
        {
            bool Proven=false;
            if (!N.VerifyVacancy(Store,At,Proven,Error)) return false;
            if (!Proven) return true;
            Put(W,TEXT("vacancy_receipt_id"),N.VacancyReceipt);
            C.Bindings.Add(TEXT("vacancy_receipt"),N.VacancyReceipt);
        }
        FOGEcologyPopulation NeighbourTerms; UOGEcologyHarvestDefinition* Rule=nullptr; FHabitat Site;
        if (!OGEcologyCycle::ReadTerms(Store,N,At,NeighbourTerms,Rule,Error) ||
            !OGEcologyCycle::HabitatAt(Store,N,At,Site,Error)) return false;
        if (!Site.Accessible || Site.Reality!=H.Reality || Site.Parent!=H.Parent) return true;
        W->SetStringField(TEXT("neighbour_original_id"),Name);
        Put(W,TEXT("neighbour_id"),N.Id); Put(W,TEXT("neighbour_location"),N.Location);
        Put(W,TEXT("neighbour_receipt_id"),Id(N.Payload,TEXT("initial_population_cause_id")));
        PutTick(W,TEXT("neighbour_occupation_epoch"),N.OccupationEpoch);
        Put(W,TEXT("neighbour_support_epoch"),Site.Ground.SupportEpoch);
        Put(W,TEXT("neighbour_environment_epoch"),Site.Environment.Epoch);
        C.TargetId=N.Id; C.Bindings.Add(TEXT("neighbour"),N.Id); C.Bindings.Add(TEXT("neighbour_location"),N.Location);
        C.Facts->SetObjectField(TEXT("neighbour_state"),N.Payload);
        if (Site.Environment.Facts) C.Facts->SetObjectField(TEXT("neighbour_terrain"),Site.Environment.Facts);
        PutTick(C.Evidence,TEXT("neighbour_count_exact"),N.Count);
        PutTick(C.Evidence,TEXT("neighbour_population_revision"),N.PopulationRevision);
    }
    bool Allowed=false;
    if (!Condition(Store,Retaining?R.Retention:R.Admission,C,Allowed,Error)) return false;
    if (Allowed) { Witness=W; Tests=C.Evidence; }
    return true;
}

bool Rejoin(IOGWorldStore& Store,const FOGEcologySourceState& S,const FHabitat& H,const FOGPopulationResponse& R,
    const FOGEntityId& Cause,const FObject& Proof,int64 At,bool Retaining,FOGOptionalPackageHost* Host,
    bool& Matches,FObject& Tests,FString& Error)
{
    const FObject* Prior=nullptr; FString Name;
    if (!Proof->TryGetObjectField(TEXT("site_witness"),Prior) || !Prior || !*Prior ||
        Id(*Prior,TEXT("source_entity_id"))!=S.Id || Id(*Prior,TEXT("location_id"))!=S.Location ||
        (R.Neighbour.IsValid() && !(*Prior)->TryGetStringField(TEXT("neighbour_original_id"),Name)))
    { Error=TEXT("A habitat response no longer identifies its enrolled population."); return false; }
    FObject Actual;
    if (!Sample(Store,S,H,R,Cause,Name,Id(*Prior,TEXT("neighbour_id")),At,Retaining,Host,Actual,Tests,Error)) return false;
    Matches=Actual && Json(*Prior).Equals(Json(Actual),ESearchCase::CaseSensitive);
    return true;
}
}

bool FOGEcologyResponse::Enroll(IOGWorldStore& Store,const FOGEcologySourceState& S,const FOGEcologyPopulation& P,
    const FHabitat& H,const FOGEntityId& Cause,const TSharedPtr<FJsonObject>& Cycle,
    int64 At,FOGOptionalPackageHost* Host,FString& Error)
{
    using namespace OGEcologyResponseDetail;
    if (P.Responses.IsEmpty() || !H.Accessible || S.ResponseReceipt.IsValid() || Cycle->HasField(Pending)) return true;
    auto Cursors=OGSovereigntyJson::Child(Cycle,TEXT("habitat_response_cursors"));
    for (const auto& R:P.Responses)
    {
        if (S.Count<R.Participants) continue;
        FObject Witness,Evaluation;
        if (R.Neighbour.IsValid())
        {
            TArray<TPair<FOGEntityId,FString>> Page; FOGEntityId Next;
            const auto Key=R.Id.ToString();
            if (!Store.ListPopulationSitesPage(H.Parent,R.Neighbour,{},S.Id,Id(Cursors,*Key),R.Sites,Page,Next,Error,R.AfterVacancy()))
                return false;
            for (const auto& Row:Page)
            {
                if (!Sample(Store,S,H,R,Cause,Row.Value,Row.Key,At,false,Host,Witness,Evaluation,Error)) return false;
                if (Witness) { if (Row.Key!=Page.Last().Key) Next=Row.Key; break; }
            }
            Put(Cursors,*Key,Next);
        }
        else if (!Sample(Store,S,H,R,Cause,FString(),{},At,false,Host,Witness,Evaluation,Error)) return false;
        if (!Witness) continue;
        auto Plan=MakeShared<FJsonObject>();
        Plan->SetObjectField(TEXT("site_witness"),Witness); Plan->SetObjectField(TEXT("admission"),Evaluation);
        Plan->SetStringField(TEXT("response_id"),R.Id.ToString()); Put(Plan,TEXT("cause_id"),Cause);
        PutTick(Plan,TEXT("first_observation_tick"),At); PutTick(Plan,TEXT("last_observation_tick"),At);
        PutTick(Plan,TEXT("completed_local_cycles"),0);
        Cycle->SetObjectField(Pending,Plan);
        break;
    }
    return true;
}

bool FOGEcologyResponse::Read(IOGWorldStore& Store,const FOGEcologySourceState& S,const FOGEcologyPopulation& P,
    const FHabitat& H,int64 At,FOGOptionalPackageHost* Host,FOGEcologyResponse& Out,FString& Error)
{
    using namespace OGEcologyResponseDetail;
    Out={}; Out.Prior=S.ResponseReceipt;
    Out.Capacity=H.Ground.CanRealize()?(H.Environment.Suitable?P.Capacity:P.StressedCapacity):0;
    Out.Maintenance=P.Maintenance; Out.Supply=P.HabitatSupply; Out.Recruit=P.Recruitment>0;
    if (!S.ResponseReceipt.IsValid()) return true;
    FOGWorldEvent Event; bool Found=false;
    if (!Store.TryReadWorldEvent(S.ResponseReceipt,Found,Event,Error)) return false;
    FObject Body; const FObject* Saved=nullptr;
    const FOGPopulationResponse* R=nullptr;
    int64 Revision=0,Before=0,First=0,Last=0,Elapsed=0,Cost=0,Epoch=0,Fed=0;
    int64 Reserve=0,Spent=0,Arrival=0,Births=0,Remaining=0;
    FString Original,Rule;
    if (!Found || Event.EventType!=TEXT("ecology.population_changed") || Event.EventId!=S.ResponseReceipt ||
        Event.WorldTick<0 || Event.WorldTick>At || Event.PrimaryEntity!=S.Id ||
        !Event.RelatedEntities.Contains(S.Location) || !Event.RelatedEntities.Contains(S.Id) ||
        !S.LastPopulationMutationTick.IsSet() || S.LastPopulationMutationTick.GetValue()<Event.WorldTick ||
        !Parse(Event.PayloadJson,Body,Error) || Id(Body,TEXT("location_id"))!=S.Location ||
        !Body->TryGetStringField(TEXT("source_id"),Original) || Original!=S.Payload->GetStringField(TEXT("original_source_id")) ||
        !Body->TryGetStringField(TEXT("harvest_rule_id"),Rule) || Rule!=S.HarvestRule.ToString() ||
        Id(Body,TEXT("source_entity_id"))!=S.Id || Id(Body,TEXT("response_receipt_after"))!=Event.EventId ||
        !Number(Body,TEXT("source_population_revision_after"),Revision,Error) || Revision>S.PopulationRevision ||
        !Number(Body,TEXT("source_population_revision_before"),Before,Error) || !Revision || Before!=Revision-1 ||
        !Body->TryGetObjectField(Established,Saved) || !Saved || !*Saved || !RuleFor(*Saved,P,R,Error) ||
        !Id(*Saved,TEXT("cause_id")).IsValid() || Id(*Saved,TEXT("cause_id"))!=Id(Body,TEXT("source_event_id")) ||
        !Number(*Saved,TEXT("occupation_epoch"),Epoch,Error) || Epoch!=S.OccupationEpoch || Epoch>Before ||
        !Number(*Saved,TEXT("first_observation_tick"),First,Error) ||
        !Number(*Saved,TEXT("last_observation_tick"),Last,Error) || First>=Last || Last!=Event.WorldTick ||
        !Number(*Saved,TEXT("completed_local_cycles"),Elapsed,Error) || Elapsed<R->Consecutive || Elapsed>Last-First ||
        !Number(*Saved,TEXT("fed_residents"),Fed,Error) || Fed<R->Participants || Fed>S.Capacity ||
        !Number(*Saved,TEXT("activation_energy"),Cost,Error) || Cost!=R->ReserveCost ||
        !Number(*Saved,TEXT("resident_reserve_before"),Reserve,Error) || Reserve>S.EnergyCapacity || Reserve<Cost ||
        !Number(*Saved,TEXT("resident_reserve_after"),Spent,Error) || Spent!=Reserve-Cost ||
        !Number(Body,TEXT("birth_cost_exact"),Births,Error) || Births>Spent ||
        !Number(Body,TEXT("recent_arrival_energy_exact"),Arrival,Error) ||
        !Number(Body,TEXT("energy_after_exact"),Remaining,Error) || Remaining>S.EnergyCapacity ||
        Arrival>Remaining || Remaining-Arrival!=Spent-Births)
    { if (Error.IsEmpty()) Error=TEXT("A resident response lacks its exact completed activation, cohort or reserve payment."); return false; }
    bool Retained=false;
    if (!Rejoin(Store,S,H,*R,Id(*Saved,TEXT("cause_id")),*Saved,At,true,Host,Retained,Out.Tests,Error)) return false;
    if (!Retained) return true;
    Out.Stage=R->Id; Out.Receipt=S.ResponseReceipt;
    Out.Capacity=R->Capacity; Out.Maintenance=R->Maintenance; Out.Supply=R->Supply;
    Out.Recruit=R->Recruit; Out.ExcessOnly=R->ExcessOnly;
    return true;
}

bool FOGEcologyResponse::Close(IOGWorldStore& Store,const FOGEcologySourceState& S,const FOGEcologyPopulation& P,
    const FHabitat& H,const FOGEntityId& Cause,const TSharedPtr<FJsonObject>& Cycle,
    int64 Start,int64 At,int64 Residents,int64 Fed,int64& Energy,FOGOptionalPackageHost* Host,FString& Error)
{
    using namespace OGEcologyResponseDetail;
    if (Prior!=S.ResponseReceipt || Fed<0 || Fed>Residents || Energy<0)
    { Error=TEXT("Habitat response settlement requires this interval's actual retained adults and reserve."); return false; }
    if (Prior.IsValid())
    {
        if (Cycle->HasField(Pending))
        { Error=TEXT("An occupied habitat cannot be settling two response stages."); return false; }
        if (Receipt.IsValid() && Residents)
        {
            // Feeding could have changed the supporting community during
            // this very operation. Never carry that old witness forward.
            FOGEcologyResponse Current;
            if (!Read(Store,S,P,H,At,Host,Current,Error)) return false;
            Next=Current.Receipt;
        }
        return true;
    }
    if (!Cycle->HasField(Pending)) return true;
    const FObject* Slot=nullptr; const FOGPopulationResponse* R=nullptr;
    int64 First=0,Last=0,Done=0;
    if (!Cycle->TryGetObjectField(Pending,Slot) || !Slot || !*Slot || !RuleFor(*Slot,P,R,Error) ||
        !Cause.IsValid() || Id(*Slot,TEXT("cause_id"))!=Cause || At<=Start ||
        !Number(*Slot,TEXT("first_observation_tick"),First,Error) ||
        !Number(*Slot,TEXT("last_observation_tick"),Last,Error) || Last!=Start || First>Last ||
        !Number(*Slot,TEXT("completed_local_cycles"),Done,Error) || Done>Last-First)
    { if (Error.IsEmpty()) Error=TEXT("The habitat response did not follow its last completed local interval."); return false; }
    const auto Plan=*Slot; bool Allowed=false; FObject Evaluation;
    if (Fed>=R->Participants &&
        !Rejoin(Store,S,H,*R,Cause,Plan,At,false,Host,Allowed,Evaluation,Error)) return false;
    if (!Allowed)
    {
        Cycle->RemoveField(Pending);
        return true;
    }
    ++Done; // Done <= Last - First and Last < At.
    PutTick(Plan,TEXT("last_observation_tick"),At); PutTick(Plan,TEXT("completed_local_cycles"),Done);
    if (Done<R->Consecutive || Energy<R->ReserveCost) return true;
    PutTick(Plan,TEXT("resident_reserve_before"),Energy);
    Energy-=R->ReserveCost;
    PutTick(Plan,TEXT("resident_reserve_after"),Energy);
    PutTick(Plan,TEXT("activation_energy"),R->ReserveCost); PutTick(Plan,TEXT("fed_residents"),Fed);
    PutTick(Plan,TEXT("occupation_epoch"),S.OccupationEpoch);
    Plan->SetObjectField(TEXT("qualification"),Evaluation);
    Activation=Plan; Next=FOGEntityId::NewId(); Cycle->RemoveField(Pending);
    return true;
}

bool FOGEcologyResponse::Commit(IOGWorldStore& Store,FOGEcologySourceState& S,int64 Members,int64 Energy,
    int64 At,bool& Changed,FString& Error)
{
    Changed=Members!=S.Count || Energy!=S.Energy || Next!=S.ResponseReceipt;
    if (Prior!=S.ResponseReceipt || !S.bReadFound || !S.IsQuantified() ||
        (Next.IsValid() && (!Members || (Next!=Prior && !Activation))))
    { Error=TEXT("A habitat response no longer belongs to the occupied population."); return false; }
    return !Changed || S.Persist(Store,!Members,Members,Energy,At,Error,&Next);
}

void FOGEcologyResponse::Describe(const TSharedPtr<FJsonObject>& Payload,FOGWorldEvent& Event) const
{
    using namespace OGEcologyResponseDetail;
    if (Prior.IsValid()) Put(Payload,TEXT("response_receipt_before"),Prior);
    if (Next.IsValid()) Put(Payload,TEXT("response_receipt_after"),Next);
    if (Stage.IsValid()) Payload->SetStringField(TEXT("applied_response_id"),Stage.ToString());
    if (Tests) Payload->SetObjectField(TEXT("response_retention"),Tests);
    if (Activation)
    {
        // The same atomic demographic receipt, not a second independent
        // activity. This response can affect only subsequent intervals.
        Event.EventId=Next;
        Payload->SetObjectField(Established,Activation);
    }
}
