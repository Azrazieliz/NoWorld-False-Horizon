#include "Gacha/OGGachaService.h"
#include "Gacha/OGGachaExecutionDefinition.h"
#include "Gacha/OGAcquisitionRequest.h"
#include "Gacha/OGSharedGachaBannerDefinition.h"
#include "World/OGStrategicRuleExecution.h"
#include "Events/OGWorldEvent.h"
#include "Dom/JsonObject.h"
#include "Misc/ScopeExit.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

bool FOGGachaService::ExecuteAuthored(const FOGContentId& RuleId,const FOGEntityId& Ruler,
    const FOGEntityId& SourceEvent,const FOGEntityId& Request,int64 Tick,bool& Applied,
    TArray<FOGGachaPullResult>& Out,FString& Error)
{
    Applied=false; Out.Reset();
    if (!Store.IsWriteTransactionActive() || !RuleId.IsValid() || !Ruler.IsValid() || !SourceEvent.IsValid() || !Request.IsValid() || Tick<0)
    { Error=TEXT("Authored acquisition must belong to a real canonical gameplay action."); return false; }
    auto* Library=UOGDefinitionLibrary::Get();
    auto* Rule=Library?Cast<UOGGachaExecutionDefinition>(Library->Resolve(TEXT("gacha_execution"),RuleId)):nullptr;
    if (!Rule || !Rule->ValidateDefinition(Error)) { if (Error.IsEmpty()) Error=TEXT("The acquisition execution rule is not installed."); return false; }
    auto RuleLease=Library->AcquireConsumer(TEXT("gacha_execution"),RuleId,Rule,PackageHost,Error);
    if (!RuleLease) return false;
    bool Found=false; FOGWorldEvent Source;
    if (!Store.TryReadWorldEvent(SourceEvent,Found,Source,Error)) return false;
    if (!Found || Source.WorldTick<0 || Source.WorldTick>Tick || !Rule->AcceptedSourceEventTypes.Contains(Source.EventType) ||
        (Source.PrimaryEntity!=Ruler && !Source.RelatedEntities.Contains(Ruler)))
    { Error=TEXT("The acquisition rule has no actual accepted source involving this Ruler."); return false; }
    bool Replayed=false;
    if (!FOGAcquisitionRequest::Read(Store,Request,Ruler,Replayed,Out,Error)) return false;
    if (Replayed) { Applied=true; return true; }
    FOGStrategicRuleContext Context; Context.ActorId=Context.SubjectId=Ruler; Context.WorldTick=Tick; Context.PackageHost=PackageHost;
    if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Source.PayloadJson),Context.Facts) || !Context.Facts)
    { Error=TEXT("The acquisition source payload is malformed."); return false; }
    bool Eligible=false;
    if (!FOGStrategicRuleExecution::Evaluate(Store,Rule->RequirementsJson,Context,Eligible,Error)) return false;
    if (!Eligible) return true;
    TArray<FOGGachaBannerDefinition> Banners;
    if (!FOGInstalledGachaBannerLibrary::Collect(Tick,Banners,Error,nullptr,PackageHost)) return false;
    const FOGGachaBannerDefinition* Selected=nullptr;
    for (const auto& BannerId:Rule->BannerPriority)
    {
        const auto* Banner=Banners.FindByPredicate([&](const auto& B){return B.BannerId==BannerId;});
        if (!Banner) continue;
        FOGGachaBatchPreview Quote;
        if (!BuildBatchPreview(*Banner,Ruler,Tick,Rule->PullCount,Quote,Error,Rule->BatchTicketId,Rule->DesignatedVersionId)) return false;
        if (!Quote.bCanPull) continue;
        bool Budget=true;
        for (const auto& Reserve:Rule->MinimumBalancesAfter)
        {
            int64 Balance=0;
            if (!Store.TryReadResourceBalance(Ruler,Reserve.ResourceId,Found,Balance,Error,Tick)) return false;
            int64 Spent=0;
            for (const auto& Payment:Quote.Payments) if (Payment.ResourceId==Reserve.ResourceId)
            {
                if (Spent>MAX_int64-Payment.Spend) { Error=TEXT("Acquisition budget arithmetic overflow."); return false; }
                Spent+=Payment.Spend;
            }
            if (!Found || Balance<Spent || Balance-Spent<Reserve.Amount) Budget=false;
        }
        if (Budget) { Selected=Banner; break; }
    }
    if (!Selected) return true;
    TUniquePtr<FOGDefinitionConsumerLease> BannerLease;
    if (!FOGInstalledGachaBannerLibrary::AcquireDrawSource(*Selected,Tick,PackageHost,BannerLease,Error)) return false;
    if (!Store.BeginTransaction(Error)) return false;
    bool Committed=false; ON_SCOPE_EXIT { if (!Committed) { FString Ignored; Store.RollbackTransaction(Ignored); Out.Reset(); } };
    // Seed is derived from the durable authored request, never wall time or an
    // external model. Each Ruler's existing wallet and pity remain independent.
    const uint64 SeedBits=(static_cast<uint64>(Request.Value.A)<<32)|Request.Value.B;
    const int64 Seed=static_cast<int64>(SeedBits & static_cast<uint64>(MAX_int64));
    if (!PullBatchInternal(*Selected,Ruler,Tick,Seed,Rule->PullCount,Out,Error,false,Rule->BatchTicketId,Rule->DesignatedVersionId) ||
        !FOGAcquisitionRequest::Commit(Store,Request,Ruler,Selected->BannerId,Tick,Out,Error)) return false;
    auto Payload=MakeShared<FJsonObject>(); Payload->SetStringField(TEXT("source_event_id"),SourceEvent.ToString());
    Payload->SetStringField(TEXT("acquisition_receipt_id"),Request.ToString()); Payload->SetStringField(TEXT("definition_id"),RuleId.ToString());
    TSharedPtr<FJsonObject> Provenance;
    if (!FOGStrategicRuleExecution::CaptureDefinitionProvenance(Store,*Rule,PackageHost,Provenance,Error)) return false;
    Payload->SetObjectField(TEXT("definition_provenance"),Provenance);
    FOGWorldEvent Decision; Decision.EventId=FOGEntityId::NewId(); Decision.EventType=TEXT("gacha.authored_acquisition_applied");
    Decision.PrimaryEntity=Ruler; Decision.WorldTick=Tick; Decision.RelatedEntities={SourceEvent,Request};
    for (const auto& Result:Out) Decision.RelatedEntities.AddUnique(Result.ManifestationId);
    if (!FJsonSerializer::Serialize(Payload.ToSharedRef(),TJsonWriterFactory<>::Create(&Decision.PayloadJson)) ||
        !Store.AppendWorldEvent(Decision,Error) || !Store.CommitTransaction(Error)) return false;
    Committed=true; Applied=true; return true;
}
