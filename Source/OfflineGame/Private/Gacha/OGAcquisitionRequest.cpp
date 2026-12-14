#include "Gacha/OGAcquisitionRequest.h"
#include "Content/OGDefinitionLibrary.h"
#include "Events/OGWorldEvent.h"
#include "World/OGSovereigntyJson.h"
#include "Dom/JsonObject.h"
#include "Misc/Base64.h"
#include "Misc/SecureHash.h"
#include "Serialization/MemoryReader.h"
#include "Serialization/MemoryWriter.h"
#include "Serialization/ObjectAndNameAsStringProxyArchive.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

namespace
{
bool ExactPullNumbers(const FString& Json,const FOGGachaPullResult& Result)
{
    // Both the original and the current event carry JSON integer tokens.
    // Read their original digits instead of letting the DOM convert the seed
    // to double, or accepting a nested property of the same name.
    const auto Reader=TJsonReaderFactory<>::Create(Json);
    EJsonNotation Kind; int32 Depth=0; bool Seed=false,Draws=false;
    while (Reader->ReadNext(Kind))
    {
        if (Kind==EJsonNotation::Error) return false;
        if (Kind==EJsonNotation::ObjectEnd || Kind==EJsonNotation::ArrayEnd) { --Depth; continue; }
        if (Depth==1 && Kind==EJsonNotation::Number)
        {
            const auto& Key=Reader->GetIdentifier();
            if (Key.Equals(TEXT("seed"),ESearchCase::CaseSensitive))
                Seed=Reader->GetValueAsNumberString()==LexToString(Result.Seed);
            if (Key.Equals(TEXT("rng_draws"),ESearchCase::CaseSensitive))
                Draws=Reader->GetValueAsNumberString()==LexToString(Result.RngDrawCount);
        }
        if (Kind==EJsonNotation::ObjectStart || Kind==EJsonNotation::ArrayStart) ++Depth;
    }
    return Depth==0 && Seed && Draws;
}
bool MatchesOriginPull(IOGWorldStore& Store,const FOGWorldEvent& Pull,const FOGGachaPullResult& Result,
    const FOGCharacterManifestationRecord& Copy,bool RequireExact,bool& FromHeroic,FString& Error)
{
    FromHeroic=false;
    TSharedPtr<FJsonObject> O;
    if (Pull.EventId!=Copy.OriginPullEventId || Pull.WorldTick!=Copy.AcquisitionWorldTick ||
        !UOGDefinitionLibrary::ValidateUnambiguousJson(Pull.PayloadJson,Error) ||
        !ExactPullNumbers(Pull.PayloadJson,Result) ||
        !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Pull.PayloadJson),O) || !O) return false;
    const auto Field=[&](const TCHAR* Key,const FString& Expected)
    { FString Text; return O->TryGetStringField(Key,Text) && Text.Equals(Expected,ESearchCase::CaseSensitive); };
    const auto Flag=[&](const TCHAR* Key,bool Expected)
    { bool Value=false; return O->TryGetBoolField(Key,Value) && Value==Expected; };
    const auto Name=[&](const TCHAR* Key,FName Expected)
    { FString Text; return O->TryGetStringField(Key,Text) && Text.Len()<NAME_SIZE && FName(*Text)==Expected; };
    // Historical copies may change form, rank, possession or lifecycle. Bind
    // to the immutable pull, not the current form or a live banner lookup.
    if (!Field(TEXT("banner"),Result.BannerId.ToString()) || !Field(TEXT("version"),Result.VersionId.ToString()) ||
        !Field(TEXT("identity"),Result.IdentityId.ToString()) || !Name(TEXT("rarity"),Result.Rarity) ||
        !Flag(TEXT("featured"),Result.bFeatured) || !Flag(TEXT("duplicate"),Result.bDuplicateIdentity) ||
        !Flag(TEXT("used_ticket"),Result.bUsedTicket) || !Flag(TEXT("advances_banner_pity"),Result.bAdvancedBannerPity) ||
        !Field(TEXT("payment_resource"),Result.PaymentResourceId.ToString()) ||
        !Field(TEXT("payment_amount_exact"),LexToString(Result.PaymentAmount)) ||
        !Field(TEXT("payment_batch_id"),Result.PaymentBatchId.IsValid()?Result.PaymentBatchId.ToString():FString())) return false;
    if (O->HasField(TEXT("heroic_pattern_id")) || O->HasField(TEXT("heroic_record_id")) ||
        O->HasField(TEXT("source_world_individual_id")) || O->HasField(TEXT("source_death_event_id")))
    {
        // Historical access was decided at the pull. A later change of access
        // state or resurrection must neither erase it nor create a new draw.
        bool Found=false; FOGEntityId RecordId; FOGHeroicRecord Record; FOGWorldEvent Death;
        if (!OGSovereigntyJson::Id(O,TEXT("heroic_record_id"),RecordId) ||
            !Store.TryReadHeroicRecord(RecordId,Found,Record,Error) || !Found ||
            Record.RecordId!=RecordId || Record.IdentityId!=Copy.IdentityId || !Record.PatternId.IsValid() ||
            !Record.SourceWorldEntityId.IsValid() || Record.SourceWorldEntityId==Copy.ManifestationId ||
            !Record.DeathEventId.IsValid() || Record.CreatedWorldTick<0 || Record.CreatedWorldTick>Pull.WorldTick ||
            !Pull.RelatedEntities.Contains(RecordId) || !Pull.RelatedEntities.Contains(Record.SourceWorldEntityId) ||
            !Pull.RelatedEntities.Contains(Record.DeathEventId) || !Field(TEXT("heroic_pattern_id"),Record.PatternId.ToString()) ||
            !Field(TEXT("source_world_individual_id"),Record.SourceWorldEntityId.ToString()) ||
            !Field(TEXT("source_death_event_id"),Record.DeathEventId.ToString()) ||
            !Store.TryReadWorldEvent(Record.DeathEventId,Found,Death,Error) || !Found ||
            Death.EventId!=Record.DeathEventId || Death.EventType!=TEXT("individual.died") ||
            Death.PrimaryEntity!=Record.SourceWorldEntityId || Death.WorldTick<0 || Death.WorldTick>Record.CreatedWorldTick) return false;
        FromHeroic=true;
    }
    if (!RequireExact && !O->HasField(TEXT("manifestation_id"))) return true;
    const auto& Pity=Result.UpdatedState;
    return Field(TEXT("manifestation_id"),Copy.ManifestationId.ToString()) &&
        Field(TEXT("acquisition_ordinal_exact"),LexToString(Copy.AcquisitionOrdinal)) &&
        Field(TEXT("seed_exact"),LexToString(Result.Seed)) && Field(TEXT("rng_draws_exact"),LexToString(Result.RngDrawCount)) &&
        Flag(TEXT("top_rarity"),Result.bTopRarity) && Name(TEXT("pity_category"),Pity.PityCategory) &&
        Field(TEXT("total_pulls_after_exact"),LexToString(Pity.TotalPulls)) &&
        Field(TEXT("misses_after_exact"),LexToString(Pity.PullsSinceTopRarity)) &&
        Flag(TEXT("featured_guarantee_after"),Pity.bFeaturedGuarantee) &&
        Field(TEXT("pity_tick_after_exact"),LexToString(Pity.UpdatedWorldTick));
}
}

bool FOGAcquisitionRequest::ReadCurrentResultCopy(IOGWorldStore& Store,const FOGEntityId& Ruler,
    const FOGGachaPullResult& Result,int64 Tick,FOGCharacterManifestationRecord& Out,FString& Error)
{
    Out={}; Error.Reset();
    FOGCharacterManifestationRecord Copy;
    FOGWorldEvent Pull;
    bool Found=false,HasPull=false,FromHeroic=false;
    const auto& After=Result.UpdatedState;
    if (!Store.IsOpen() || Store.IsWriteTransactionActive() || Tick<0 || !Ruler.IsValid() ||
        !Result.ManifestationId.IsValid() || !Result.BannerId.IsValid() || !Result.IdentityId.IsValid() ||
        !Result.VersionId.IsValid() || Result.Rarity.IsNone() || Result.RngDrawCount<0 ||
        !Result.PaymentResourceId.IsValid() || Result.PaymentAmount<0 || After.RulerId!=Ruler ||
        After.PityCategory.IsNone() || After.TotalPulls<0 || After.PullsSinceTopRarity<0 || After.UpdatedWorldTick<0 ||
        !Store.TryReadCharacterManifestation(Result.ManifestationId,Found,Copy,Error) || !Found ||
        Copy.ManifestationId!=Result.ManifestationId || Copy.OwningRulerId!=Ruler || !Copy.IsLiveLifecycle() ||
        Copy.IdentityId!=Result.IdentityId || Copy.ActiveVersionId!=Result.VersionId ||
        Copy.AcquisitionWorldTick<0 || Copy.AcquisitionWorldTick>Tick || Copy.AcquisitionOrdinal<0 ||
        (Copy.AcquisitionOrdinal>0)!=Result.bDuplicateIdentity || !Copy.OriginPullEventId.IsValid() ||
        !Store.TryReadWorldEvent(Copy.OriginPullEventId,HasPull,Pull,Error) || !HasPull ||
        Pull.EventType!=TEXT("gacha_pull") || Pull.PrimaryEntity!=Ruler || !Pull.RelatedEntities.Contains(Copy.ManifestationId) ||
        After.UpdatedWorldTick>Pull.WorldTick || (Result.bAdvancedBannerPity && After.UpdatedWorldTick!=Pull.WorldTick) ||
        !MatchesOriginPull(Store,Pull,Result,Copy,true,FromHeroic,Error))
    {
        if (Error.IsEmpty()) Error=TEXT("The exact acquired copy is no longer available in its recorded form.");
        return false;
    }
    Out=MoveTemp(Copy);
    return true;
}

FOGEntityId FOGAcquisitionRequest::PlanResult(const FOGEntityId& Plan,int64 Ordinal)
{
    if (!Plan.IsValid() || Ordinal<1) return {};
    return OGSovereigntyJson::StableId(TEXT("gacha_plan_result"),Plan.ToString()+TEXT(":")+LexToString(Ordinal));
}

FOGEntityId FOGAcquisitionRequest::Identity(const FOGContentId& Banner,const FOGEntityId& Ruler,
    int64 Seed,int32 Count,const FString& Confirmation,const FOGContentId& Ticket,const FOGContentId& Designation)
{
    FString Material=TEXT("noworld:reviewed_acquisition:v1:");
    for (const auto& Part:{Banner.ToString(),Ruler.ToString(),LexToString(Seed),LexToString(Count),Confirmation,Ticket.ToString(),Designation.ToString()})
        Material+=LexToString(Part.Len())+TEXT(":")+Part;
    FGuid Guid; FGuid::ParseExact(FMD5::HashAnsiString(*Material),EGuidFormats::Digits,Guid); return FOGEntityId(Guid);
}
bool FOGAcquisitionRequest::Read(IOGWorldStore& Store,const FOGEntityId& Request,const FOGEntityId& Ruler,
    bool& Found,TArray<FOGGachaPullResult>& Out,FString& Error,
    const FOGContentId& ExecutionRule,const FOGEntityId& SourceEvent,const FOGEntityId& Plan,int64 Ordinal,
    TSet<FOGEntityId>* HeroicCopies)
{
    if (HeroicCopies) HeroicCopies->Reset();
    Out.Reset(); FOGWorldEvent Receipt;
    if (!Store.TryReadWorldEvent(Request,Found,Receipt,Error)) return false;
    if (!Found) return true;
    TSharedPtr<FJsonObject> Payload; FString Encoded,Schema,Banner;
    const TArray<TSharedPtr<FJsonValue>>* Copies=nullptr;
    if (!Request.IsValid() || !Ruler.IsValid() || Receipt.EventId!=Request || Receipt.WorldTick<0 ||
        Receipt.EventType!=TEXT("gacha.acquisition_committed") || Receipt.PrimaryEntity!=Ruler ||
        !UOGDefinitionLibrary::ValidateUnambiguousJson(Receipt.PayloadJson,Error) ||
        !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Receipt.PayloadJson),Payload) || !Payload ||
        !Payload->TryGetStringField(TEXT("schema"),Schema) ||
        (Schema!=TEXT("noworld.acquisition_result.v1") && Schema!=TEXT("noworld.acquisition_result.v2")) ||
        !Payload->TryGetStringField(TEXT("banner_id"),Banner) || !FOGContentId(Banner).IsValid() ||
        !Payload->TryGetArrayField(TEXT("manifestation_ids"),Copies) || !Copies ||
        !Payload->TryGetStringField(TEXT("results_base64"),Encoded))
    { Error=TEXT("The acquisition request identity belongs to a different canonical result."); return false; }
    const bool Exact=Schema==TEXT("noworld.acquisition_result.v2");
    FString Scope,StoredOrdinal;
    if ((Plan.IsValid() || Ordinal!=0) &&
        (PlanResult(Plan,Ordinal)!=Request || ExecutionRule.IsValid() || SourceEvent.IsValid() ||
         (Exact && (!Payload->TryGetStringField(TEXT("plan_id"),Scope) || Scope!=Plan.ToString() ||
          !Payload->TryGetStringField(TEXT("ordinal_exact"),StoredOrdinal) || StoredOrdinal!=LexToString(Ordinal) ||
          !Receipt.RelatedEntities.Contains(Plan)))))
    { Error=TEXT("The result is not at this acquisition plan position."); return false; }
    if ((!Plan.IsValid() && (Payload->HasField(TEXT("plan_id")) || Payload->HasField(TEXT("ordinal_exact")))) ||
        (!ExecutionRule.IsValid() && (Payload->HasField(TEXT("execution_rule_id")) || Payload->HasField(TEXT("source_event_id")))))
    { Error=TEXT("The acquisition result belongs to a different operation."); return false; }
    FString Rule,Origin;
    if (ExecutionRule.IsValid() || SourceEvent.IsValid())
        if (!ExecutionRule.IsValid() || !SourceEvent.IsValid() ||
            !Payload->TryGetStringField(TEXT("execution_rule_id"),Rule) || Rule!=ExecutionRule.ToString() ||
            !Payload->TryGetStringField(TEXT("source_event_id"),Origin) || Origin!=SourceEvent.ToString() ||
            !Receipt.RelatedEntities.Contains(SourceEvent))
        { Error=TEXT("The acquisition retry belongs to a different authored rule or causal source event."); return false; }
    TArray<uint8> Bytes;
    if (!FBase64::Decode(Encoded,Bytes)) { Error=TEXT("The retained acquisition result is unreadable."); return false; }
    FMemoryReader Memory(Bytes,true); FObjectAndNameAsStringProxyArchive Archive(Memory,false);
    int32 Count=0; Archive<<Count;
    if (Count<1 || Count>10 || Copies->Num()!=Count || (Plan.IsValid() && Count!=1))
    { Error=TEXT("The retained acquisition result differs from the original draw contract."); return false; }
    TArray<FOGGachaPullResult> Results; Results.SetNum(Count);
    TSet<FOGEntityId> Seen,VerifiedHeroic;
    for (int32 Index=0;Index<Count;++Index)
    {
        auto& Result=Results[Index];
        FOGGachaPullResult::StaticStruct()->SerializeItem(Archive,&Result,nullptr);
        FString CopyId; const auto& Pity=Result.UpdatedState;
        if (Archive.IsError() || Result.BannerId.ToString()!=Banner || !Result.IdentityId.IsValid() ||
            !Result.VersionId.IsValid() || !Result.ManifestationId.IsValid() || Seen.Contains(Result.ManifestationId) ||
            !(*Copies)[Index] || !(*Copies)[Index]->TryGetString(CopyId) || CopyId!=Result.ManifestationId.ToString() ||
            !Result.PaymentResourceId.IsValid() || Result.PaymentAmount<0 || Result.RngDrawCount<0 ||
            Pity.RulerId!=Ruler || Pity.PityCategory.IsNone() || Pity.TotalPulls<0 || Pity.PullsSinceTopRarity<0 ||
            Pity.UpdatedWorldTick<0 || Pity.UpdatedWorldTick>Receipt.WorldTick ||
            (Result.bAdvancedBannerPity && Pity.UpdatedWorldTick!=Receipt.WorldTick))
        { Error=TEXT("The saved acquisition payment, count or copy order is inconsistent."); return false; }
        Seen.Add(Result.ManifestationId);
        bool HasCopy=false; FOGCharacterManifestationRecord Copy; FOGWorldEvent Pull; bool HasPull=false,FromHeroic=false;
        if (Archive.IsError() || !Store.TryReadCharacterManifestation(Result.ManifestationId,HasCopy,Copy,Error) || !HasCopy ||
            Copy.IdentityId!=Result.IdentityId || !Receipt.RelatedEntities.Contains(Copy.ManifestationId) ||
            !Store.TryReadWorldEvent(Copy.OriginPullEventId,HasPull,Pull,Error) || !HasPull || Pull.EventType!=TEXT("gacha_pull") ||
            Copy.ManifestationId!=Result.ManifestationId || Pull.PrimaryEntity!=Ruler || Pull.WorldTick!=Receipt.WorldTick ||
            !Pull.RelatedEntities.Contains(Copy.ManifestationId) || !MatchesOriginPull(Store,Pull,Result,Copy,Exact,FromHeroic,Error))
        { if (Error.IsEmpty()) Error=TEXT("The acquisition result no longer identifies its actual independently acquired copies."); return false; }
        if (HeroicCopies && FromHeroic) VerifiedHeroic.Add(Copy.ManifestationId);
    }
    if (Archive.IsError() || Memory.Tell()!=Memory.TotalSize())
    { Error=TEXT("The exact acquisition result has an unsupported payload."); return false; }
    if (HeroicCopies) *HeroicCopies=MoveTemp(VerifiedHeroic);
    Out=MoveTemp(Results); return true;
}
bool FOGAcquisitionRequest::Commit(IOGWorldStore& Store,const FOGEntityId& Request,const FOGEntityId& Ruler,
    const FOGContentId& Banner,int64 Tick,const TArray<FOGGachaPullResult>& Results,FString& Error,
    const FOGContentId& ExecutionRule,const FOGEntityId& SourceEvent,const FOGEntityId& Plan,int64 Ordinal)
{
    if (!Store.IsWriteTransactionActive() || !Request.IsValid() || !Ruler.IsValid() || !Banner.IsValid() ||
        Results.IsEmpty() || Results.Num()>10 || Tick<0 || ((Plan.IsValid() || Ordinal!=0) &&
        (PlanResult(Plan,Ordinal)!=Request || Results.Num()!=1 || ExecutionRule.IsValid() || SourceEvent.IsValid())))
    { Error=TEXT("Acquisition confirmation must commit inside its complete canonical draw transaction."); return false; }
    TArray<uint8> Bytes; FMemoryWriter Memory(Bytes,true); FObjectAndNameAsStringProxyArchive Archive(Memory,false);
    int32 Count=Results.Num(); Archive<<Count;
    FOGWorldEvent Receipt; Receipt.EventId=Request; Receipt.EventType=TEXT("gacha.acquisition_committed");
    Receipt.PrimaryEntity=Ruler; Receipt.WorldTick=Tick;
    TArray<TSharedPtr<FJsonValue>> Copies;
    for (const auto& Result:Results)
    {
        if (Result.BannerId!=Banner || !Result.ManifestationId.IsValid() ||
            Receipt.RelatedEntities.Contains(Result.ManifestationId)) return false;
        auto Saved=Result; FOGGachaPullResult::StaticStruct()->SerializeItem(Archive,&Saved,nullptr);
        Receipt.RelatedEntities.AddUnique(Result.ManifestationId);
        Copies.Add(MakeShared<FJsonValueString>(Result.ManifestationId.ToString()));
    }
    if (Archive.IsError()) { Error=TEXT("The exact acquisition result could not be retained."); return false; }
    auto Payload=MakeShared<FJsonObject>(); Payload->SetStringField(TEXT("schema"),TEXT("noworld.acquisition_result.v2"));
    Payload->SetStringField(TEXT("banner_id"),Banner.ToString()); Payload->SetArrayField(TEXT("manifestation_ids"),Copies);
    Payload->SetStringField(TEXT("results_base64"),FBase64::Encode(Bytes));
    if (Plan.IsValid())
    {
        Payload->SetStringField(TEXT("plan_id"),Plan.ToString());
        Payload->SetStringField(TEXT("ordinal_exact"),LexToString(Ordinal));
        Receipt.RelatedEntities.AddUnique(Plan);
    }
    if (ExecutionRule.IsValid() || SourceEvent.IsValid())
    {
        if (!ExecutionRule.IsValid() || !SourceEvent.IsValid())
        { Error=TEXT("An authored acquisition must retain both its execution rule and real source event."); return false; }
        Payload->SetStringField(TEXT("execution_rule_id"),ExecutionRule.ToString());
        Payload->SetStringField(TEXT("source_event_id"),SourceEvent.ToString()); Receipt.RelatedEntities.AddUnique(SourceEvent);
    }
    if (!FJsonSerializer::Serialize(Payload.ToSharedRef(),TJsonWriterFactory<>::Create(&Receipt.PayloadJson))) return false;
    return Store.AppendWorldEvent(Receipt,Error);
}
