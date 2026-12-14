#include "OGStandingSupplyInternal.h"

#include "OGObjectWorkInternal.h"
#include "World/OGMilitaryLogisticsInternal.h"
#include "World/OGCharacterWorldStateService.h"
#include "World/OGTransportDefinition.h"
#include "World/OGWorldDirectorService.h"

namespace OGStandingSupply
{
using OGObjectWork::Exact;
using OGObjectWork::Id;
using OGObjectWork::Parse;
using OGObjectWork::Stable;
const FName SupplyKind(TEXT("provider_supply"));
const FName BoundKind(TEXT("economy.provider_supply_bound"));

FOGEntityId ProgramId(const FOGEntityId& Supplier,const FOGContentId& Agreement,
    const FOGEntityId& SupplierPublication,const FOGEntityId& MerchantPublication)
{
    return Stable(TEXT("provider_supply|")+Supplier.ToString()+TEXT("|")+Agreement.ToString()+
        TEXT("|")+SupplierPublication.ToString()+TEXT("|")+MerchantPublication.ToString());
}

FOGEntityId EnrollmentId(const FOGEntityId& Program)
{ return Stable(TEXT("provider_supply_bound|")+Program.ToString()); }

bool SignedTick(const TSharedPtr<FJsonObject>& Object,const TCHAR* Key,int64& Tick)
{
    FString Text;
    return Object && Object->TryGetStringField(Key,Text) && LexTryParseString(Tick,*Text) &&
        Tick>=-1 && Text==LexToString(Tick);
}

// A provider acts only on its own independent stock. A name match on an
// inventory, someone's body, a sovereign stockpile or an escrow is no grant.
bool Independent(IOGWorldStore& Store,const FOGEntityId& Actor,int64 At,bool& Allowed,FString& Error)
{
    Allowed=false;
    bool Found=false; FName Kind; FString Json; int64 Revision=0;
    if (!Store.TryReadEntity(Actor,Found,Kind,Json,Revision,Error)) return false;
    if (!Found || Kind==TEXT("ruler") || Kind==TEXT("logistics_shipment") ||
        Kind==TEXT("object_work_escrow") || Json.Contains(TEXT("\"diagnosticFixture\""))) return true;
    FOGCharacterManifestationRecord Copy; FOGDomainCoreRecord Core; FOGTerritoryRecord Territory;
    FOGArmyRecord Army; FOGProjectRecord Project; FOGRulerSovereigntyStateRecord Ruler;
    if (!Store.TryReadCharacterManifestation(Actor,Found,Copy,Error)) return false;
    if (Found) return true;
    if (!Store.TryReadDomainCore(Actor,Found,Core,Error)) return false;
    if (Found) return true;
    if (!Store.TryReadTerritory(Actor,Found,Territory,Error)) return false;
    if (Found) return true;
    if (!Store.TryReadArmy(Actor,Found,Army,Error)) return false;
    if (Found) return true;
    if (!Store.TryReadProject(Actor,Found,Project,Error)) return false;
    if (Found) return true;
    if (!Store.TryReadRulerSovereigntyState(Actor,Found,Ruler,Error)) return false;
    if (Found) return true;
    // A publication may survive a resident going away. Execution requires
    // the actual living, available, independently acting professional now.
    if (Kind==TEXT("npc") && At>=0)
    {
        FOGWorldIndividualView View;
        if (!FOGCharacterWorldStateService(Store).ReadIndividual(Actor,At,View,Error)) return false;
        if (!View.bAvailable || View.ContractRulerId.IsValid()) return true;
    }
    Allowed=true;
    return true;
}

struct FEnrollment
{
    TSharedPtr<FJsonObject> State;
    FOGEntityId Supplier,Merchant,ProviderPublication,MerchantPublication;
    FOGContentId ProfileId,AgreementId;
    FString Fingerprint;
    int64 Due=-1,Sequence=0,Interval=0,Closes=-1;

    bool Read(IOGWorldStore& Store,const FOGEntityId& Program,const FString& Payload,int64 At,FString& Error)
    {
        FOGWorldEvent Opening; bool Found=false;
        if (!Parse(Payload,State,Error) ||
            !Store.TryReadWorldEvent(EnrollmentId(Program),Found,Opening,Error)) return false;
        TSharedPtr<FJsonObject> Proof;
        if (!Found || Opening.EventType!=BoundKind || Opening.PrimaryEntity!=Program || Opening.WorldTick<0 ||
            Opening.WorldTick>At || !Parse(Opening.PayloadJson,Proof,Error))
        { Error=TEXT("Provider supply lost its own opening receipt."); return false; }
        Supplier=Id(Proof,TEXT("owner_id")); Merchant=Id(Proof,TEXT("merchant_id"));
        ProviderPublication=Id(Proof,TEXT("supplier_publication_id"));
        MerchantPublication=Id(Proof,TEXT("merchant_publication_id"));
        FString Profile,Agreement; int64 First=-1;
        if (!Supplier.IsValid() || !Merchant.IsValid() || Supplier==Merchant ||
            !ProviderPublication.IsValid() || !MerchantPublication.IsValid() || !Opening.RelatedEntities.Contains(Supplier) ||
            !Proof->TryGetStringField(TEXT("profile_id"),Profile) || !Proof->TryGetStringField(TEXT("agreement_id"),Agreement) ||
            !Proof->TryGetStringField(TEXT("terms_fingerprint"),Fingerprint) || Fingerprint.IsEmpty() ||
            !Exact(Proof,TEXT("review_interval"),Interval,Error) || Interval<=0 ||
            !SignedTick(Proof,TEXT("closes_tick"),Closes) || !SignedTick(Proof,TEXT("first_due_tick"),First) ||
            Id(State,TEXT("owner_id"))!=Supplier || !Exact(State,TEXT("sequence"),Sequence,Error) ||
            !SignedTick(State,TEXT("next_due_tick"),Due))
        { Error=TEXT("Provider supply has inconsistent opening terms or chronology."); return false; }
        ProfileId=FOGContentId(Profile); AgreementId=FOGContentId(Agreement);
        if (!ProfileId.IsValid() || !AgreementId.IsValid() ||
            Program!=ProgramId(Supplier,AgreementId,ProviderPublication,MerchantPublication) ||
            (Due>=0 && (Due<Opening.WorldTick || (Closes>=0 && Due>=Closes))))
        { Error=TEXT("Provider supply has escaped its publications or time window."); return false; }
        if (!Sequence)
        {
            if (Due==First && !State->HasField(TEXT("previous_schedule_id"))) return true;
            Error=TEXT("The first supplier decision must match its actual admission."); return false;
        }
        // The existing Director completion, not a second order ledger,
        // attests the precise boundary granted to this successor.
        FOGWorldDirectorScheduleRecord Previous; FOGWorldEvent Completion;
        if (!Store.TryReadWorldDirectorSchedule(Id(State,TEXT("previous_schedule_id")),Found,Previous,Error) || !Found ||
            !FOGWorldDirectorService(Store).ReadCanonicalCompletion(Previous,At,Completion,Error))
        { if (Error.IsEmpty()) Error=TEXT("Supplier continuation lost its completed turn."); return false; }
        TSharedPtr<FJsonObject> Prior,Authority;
        const TSharedPtr<FJsonObject>* Result=nullptr;
        FString Kind; int64 PriorSequence=-1,Next=-1;
        if (!Parse(Previous.DecisionProvenanceJson,Authority,Error) ||
            !Authority->TryGetStringField(TEXT("action_kind"),Kind) || Kind!=TEXT("provider_supply") ||
            Id(Authority,TEXT("subject_id"))!=Program || Id(Authority,TEXT("owner_id"))!=Supplier ||
            !Exact(Authority,TEXT("operation_sequence"),PriorSequence,Error) || PriorSequence!=Sequence-1 ||
            !Parse(Completion.PayloadJson,Prior,Error) || !Prior->TryGetObjectField(TEXT("outcome"),Result) ||
            !Result || !Result->IsValid() || Id(*Result,TEXT("provider_supply_id"))!=Program ||
            !SignedTick(*Result,TEXT("next_due_tick"),Next) || Due!=Next)
        { Error=TEXT("The preceding provider completion does not attest this supply decision."); return false; }
        return true;
    }
};
}

bool FOGObjectActionService::EnrollStandingSupply(const UOGObjectOfferDefinition& Profile,
    const FOGEntityId& Supplier,int64 Tick,FString& Error)
{
    using namespace OGStandingSupply;
    using OGObjectWork::Json;
    using OGObjectWork::Put;
    using OGObjectWork::PutExact;
    const auto* Source=Cast<UOGStandingSupplyProfile>(&Profile);
    if (!Source || Source->Consignments.IsEmpty()) return true;
    auto* Library=UOGDefinitionLibrary::Get(); bool Allowed=false;
    if (!Store.IsWriteTransactionActive() || !Library || Library->Resolve(TEXT("object_offers"),Profile.DefinitionId)!=Source ||
        !Independent(Store,Supplier,INDEX_NONE,Allowed,Error) || !Allowed)
    { if (Error.IsEmpty()) Error=TEXT("An independent supplier needs its own installed offer binding."); return false; }
    const FOGDefinitionResolver Resolve=[&](FName System,const FOGContentId& Key){return Library->Resolve(System,Key);};
    for (const auto& Agreement:Source->Consignments)
    {
        FTerms Terms;
        if (!Terms.Bind(*Source,Agreement,Resolve,Error)) return false;
        if (Terms.Rule->SupplierId!=Supplier) continue; // One reusable definition can serve several actual providers.
        const auto ProviderReceipt=AuthoredPublicationId(Supplier,Terms.ProviderOffer->PublicationId,Terms.ProviderOffer->ActionId);
        const auto OutletReceipt=AuthoredPublicationId(Agreement.MerchantId,Terms.MerchantOffer->PublicationId,Terms.MerchantOffer->ActionId);
        const auto Program=ProgramId(Supplier,Agreement.AgreementId,ProviderReceipt,OutletReceipt);
        bool Found=false; FName Kind; FString Payload; int64 Revision=0;
        if (!Store.TryReadEntity(Program,Found,Kind,Payload,Revision,Error)) return false;
        if (Found)
        {
            FEnrollment Prior;
            if (Kind!=SupplyKind || !Prior.Read(Store,Program,Payload,Tick,Error) || Prior.ProfileId!=Profile.DefinitionId)
            { if (Error.IsEmpty()) Error=TEXT("Provider enrollment conflicts with the original supply identity."); return false; }
            // Rebinding cannot refresh a cooldown, replace pinned terms, or
            // reopen a fulfilled allocation. Revised terms need a new grant.
            continue;
        }
        FOGWorldEvent Prior;
        if (!Store.TryReadWorldEvent(EnrollmentId(Program),Found,Prior,Error)) return false;
        if (Found) { Error=TEXT("A provider cannot reenroll a missing retained order."); return false; }
        bool Current=false;
        if (!ReadActiveAuthoredAllocation(Supplier,*Terms.ProviderOffer,Tick,Current,Error)) return false;
        if (!Current || (Terms.Closes>=0 && Terms.Closes<=Tick)) continue;
        const int64 First=FMath::Max(Tick,Terms.Opens);
        if (First==MAX_int64) continue;
        auto Proof=MakeShared<FJsonObject>(); Put(Proof,TEXT("owner_id"),Supplier);
        Put(Proof,TEXT("merchant_id"),Agreement.MerchantId); Put(Proof,TEXT("supplier_publication_id"),ProviderReceipt);
        Put(Proof,TEXT("merchant_publication_id"),OutletReceipt);
        Proof->SetStringField(TEXT("profile_id"),Source->DefinitionId.ToString());
        Proof->SetStringField(TEXT("agreement_id"),Agreement.AgreementId.ToString());
        Proof->SetStringField(TEXT("terms_fingerprint"),Terms.Fingerprint);
        PutExact(Proof,TEXT("review_interval"),Agreement.ReviewIntervalWorldTicks);
        PutExact(Proof,TEXT("closes_tick"),Terms.Closes); PutExact(Proof,TEXT("first_due_tick"),First);
        auto State=MakeShared<FJsonObject>(); Put(State,TEXT("owner_id"),Supplier);
        PutExact(State,TEXT("next_due_tick"),First); PutExact(State,TEXT("sequence"),0);
        FOGWorldEvent Opening; Opening.EventId=EnrollmentId(Program); Opening.EventType=BoundKind;
        Opening.PrimaryEntity=Program; Opening.RelatedEntities={Supplier}; Opening.WorldTick=Tick;
        Opening.PayloadJson=Json(Proof); Opening.bChronicleEligible=false;
        if (!Store.UpsertEntity(Program,SupplyKind,Tick,Json(State),Error) || !Store.AppendWorldEvent(Opening,Error)) return false;
    }
    return true;
}

bool FOGObjectActionService::ObserveStandingSupply(const FOGEntityId& Program,
    const FOGWorldDirectorScheduleRecord& Schedule,int64 Tick,bool bAssess,TSharedPtr<FJsonObject>& Result,FString& Error)
{
    using namespace OGStandingSupply;
    using OGObjectWork::Exact;
    using OGObjectWork::Id;
    using OGObjectWork::Json;
    using OGObjectWork::Parse;
    using OGObjectWork::Put;
    using OGObjectWork::PutExact;
    Result.Reset();
    FEnrollment Enrollment;
    bool Found=false; FName Kind; FString Payload; int64 Revision=0;
    if (!Store.IsWriteTransactionActive() || !Schedule.ScheduleId.IsValid() ||
        !Store.TryReadEntity(Program,Found,Kind,Payload,Revision,Error) || !Found || Kind!=SupplyKind ||
        !Enrollment.Read(Store,Program,Payload,Tick,Error))
    { if (Error.IsEmpty()) Error=TEXT("A provider turn requires its retained order and canonical transaction."); return false; }
    TSharedPtr<FJsonObject> Authority; int64 Sequence=-1;
    if (!Parse(Schedule.DecisionProvenanceJson,Authority,Error) ||
        Id(Authority,TEXT("subject_id"))!=Program || Id(Authority,TEXT("owner_id"))!=Enrollment.Supplier ||
        !Exact(Authority,TEXT("operation_sequence"),Sequence,Error) || Sequence!=Enrollment.Sequence ||
        !Schedule.bHasScheduledStartWorldTick || Schedule.ScheduledStartWorldTick!=Enrollment.Due ||
        Enrollment.Due<0 || Tick<Enrollment.Due || (!bAssess && Schedule.Status!=TEXT("active")))
    { Error=TEXT("The provider clock registration does not match the retained supply turn."); return false; }

    auto* Library=UOGDefinitionLibrary::Get();
    const auto* Source=Library?Cast<UOGStandingSupplyProfile>(Library->Resolve(TEXT("object_offers"),Enrollment.ProfileId)):nullptr;
    const auto* Agreement=Source?Source->Consignments.FindByPredicate([&](const auto& Row)
        { return Row.AgreementId==Enrollment.AgreementId; }):nullptr;
    const FOGDefinitionResolver Resolve=[&](FName System,const FOGContentId& Key){return Library->Resolve(System,Key);};
    FTerms Terms; FString Unavailable;
    const bool Open=Enrollment.Closes<0 || Tick<Enrollment.Closes;
    const bool Installed=Open && Agreement && Source->ValidateDefinition(Unavailable) &&
        Terms.Bind(*Source,*Agreement,Resolve,Unavailable) && Terms.Fingerprint==Enrollment.Fingerprint &&
        Terms.Outlet->ValidateDefinition(Unavailable) && Terms.Transport->ValidateDefinition(Unavailable) &&
        Agreement->ReviewIntervalWorldTicks==Enrollment.Interval && Terms.Closes==Enrollment.Closes &&
        Tick>=Terms.Opens && Terms.Rule->SupplierId==Enrollment.Supplier && Agreement->MerchantId==Enrollment.Merchant &&
        AuthoredPublicationId(Enrollment.Supplier,Terms.ProviderOffer->PublicationId,Terms.ProviderOffer->ActionId)==Enrollment.ProviderPublication &&
        AuthoredPublicationId(Enrollment.Merchant,Terms.MerchantOffer->PublicationId,Terms.MerchantOffer->ActionId)==Enrollment.MerchantPublication;
    bool Active=false,Proposed=false;
    FOGEntityId Shipment,Delivery;
    int32 Released=0;
    int64 Last=-1;
    if (Installed)
    {
        bool Supplier=false,Merchant=false;
        if (!Independent(Store,Enrollment.Supplier,Tick,Supplier,Error) ||
            !Independent(Store,Enrollment.Merchant,Tick,Merchant,Error)) return false;
        if (Supplier && Merchant && !ReadActiveAuthoredAllocation(Enrollment.Supplier,*Terms.ProviderOffer,Tick,Active,Error))
            return false;
        if (Active)
        {
            FOGStandingSupplyTurn Turn(*Agreement);
            Turn.Program=Program; Turn.bAssess=bAssess; Turn.SupplierPublication=Enrollment.ProviderPublication;
            Turn.MerchantPublication=Enrollment.MerchantPublication;
            if (!RestockInScope(*Terms.Outlet,Enrollment.Merchant,Tick,Error,&Turn)) return false;
            Proposed=Turn.bProposed; Shipment=Turn.Shipment; Delivery=Turn.Delivery;
            Released=Turn.Released; Last=Turn.LastDispatch;
        }
    }

    // Account only this departure. Escrow remains real property; cargo loss,
    // interruption and final delivery still belong to the shipment's own due
    // turn. Reassess and settle the same source scope, never a customer.
    TSet<FOGEntityId> Scopes;
    const FOGTransportPlan* Plan=Installed?&Terms.Transport->Plan:nullptr;
    if ((bAssess?Proposed:Shipment.IsValid()) && Plan &&
        Plan->DepartureCosts.ContainsByPredicate([](const auto& Cost){return Cost.Amount>0;}))
        Scopes.Add(Enrollment.Supplier);
    auto Assessment=OGMilitaryLogistics::ConsequenceAssessment(Scopes,Plan?Plan->RequestedIrreversibleLossBps:0,
        Plan?Plan->MaximumOfflineNewLossBps:0,Plan && Plan->bProtectedCollapse);
    if (bAssess) { Result=Assessment; return true; }
    if (Enrollment.Sequence==MAX_int64)
    { Error=TEXT("The exact provider issuance sequence is exhausted."); return false; }
    int64 Next=INDEX_NONE;
    if (Open)
    {
        const auto After=[](int64 From,int64 Interval)
        { return From<MAX_int64-Interval?From+Interval:MAX_int64; };
        Next=After(Tick,Enrollment.Interval);
        if (Last>=0 && Installed)
        {
            const int64 Release=After(Last,Terms.Rule->DeliveryIntervalTicks);
            if (Release>Tick) Next=Release;
        }
        if (Next==MAX_int64 || (Enrollment.Closes>=0 && Next>=Enrollment.Closes)) Next=INDEX_NONE;
    }
    PutExact(Enrollment.State,TEXT("sequence"),Enrollment.Sequence+1);
    PutExact(Enrollment.State,TEXT("next_due_tick"),Next);
    Put(Enrollment.State,TEXT("previous_schedule_id"),Schedule.ScheduleId);
    if (!Store.UpsertEntity(Program,SupplyKind,Tick,Json(Enrollment.State),Error)) return false;
    Result=MakeShared<FJsonObject>();
    Put(Result,TEXT("provider_supply_id"),Program); PutExact(Result,TEXT("next_due_tick"),Next);
    Result->SetBoolField(TEXT("effects_applied"),Shipment.IsValid());
    Result->SetArrayField(TEXT("applied_consequence_scopes"),Assessment->GetArrayField(TEXT("consequence_scopes")));
    Result->SetStringField(TEXT("status"),Shipment.IsValid()?TEXT("dispatched"):!Open?TEXT("closed"):
        !Installed?TEXT("awaiting_terms"):!Active?TEXT("awaiting_provider"):TEXT("not_dispatched"));
    if (Shipment.IsValid())
    {
        Put(Result,TEXT("shipment_id"),Shipment); Put(Result,TEXT("delivery_event_id"),Delivery);
        PutExact(Result,TEXT("physical_units_exact"),Released);
    }
    return true;
}
