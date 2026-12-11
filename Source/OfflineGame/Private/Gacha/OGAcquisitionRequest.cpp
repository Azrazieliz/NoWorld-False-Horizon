#include "Gacha/OGAcquisitionRequest.h"
#include "Events/OGWorldEvent.h"
#include "Dom/JsonObject.h"
#include "Misc/Base64.h"
#include "Misc/SecureHash.h"
#include "Serialization/MemoryReader.h"
#include "Serialization/MemoryWriter.h"
#include "Serialization/ObjectAndNameAsStringProxyArchive.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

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
    const FOGContentId& ExecutionRule,const FOGEntityId& SourceEvent)
{
    Out.Reset(); FOGWorldEvent Receipt;
    if (!Store.TryReadWorldEvent(Request,Found,Receipt,Error)) return false;
    if (!Found) return true;
    TSharedPtr<FJsonObject> Payload; FString Encoded,Schema;
    if (Receipt.EventType!=TEXT("gacha.acquisition_committed") || Receipt.PrimaryEntity!=Ruler ||
        !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Receipt.PayloadJson),Payload) || !Payload ||
        !Payload->TryGetStringField(TEXT("schema"),Schema) || Schema!=TEXT("noworld.acquisition_result.v1") ||
        !Payload->TryGetStringField(TEXT("results_base64"),Encoded))
    { Error=TEXT("The acquisition request identity belongs to a different canonical result."); return false; }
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
    if (Count<1 || Count>10) { Error=TEXT("The retained acquisition result exceeds the existing draw contract."); return false; }
    TArray<FOGGachaPullResult> Results; Results.SetNum(Count);
    for (auto& Result:Results)
    {
        FOGGachaPullResult::StaticStruct()->SerializeItem(Archive,&Result,nullptr);
        bool HasCopy=false; FOGCharacterManifestationRecord Copy; FOGWorldEvent Pull; bool HasPull=false;
        if (Archive.IsError() || !Store.TryReadCharacterManifestation(Result.ManifestationId,HasCopy,Copy,Error) || !HasCopy ||
            Copy.IdentityId!=Result.IdentityId || !Receipt.RelatedEntities.Contains(Copy.ManifestationId) ||
            !Store.TryReadWorldEvent(Copy.OriginPullEventId,HasPull,Pull,Error) || !HasPull || Pull.EventType!=TEXT("gacha_pull") ||
            Pull.PrimaryEntity!=Ruler || Pull.WorldTick!=Receipt.WorldTick || !Pull.RelatedEntities.Contains(Copy.ManifestationId))
        { if (Error.IsEmpty()) Error=TEXT("The acquisition result no longer identifies its actual independently acquired copies."); return false; }
    }
    if (Archive.IsError() || Memory.Tell()!=Memory.TotalSize())
    { Error=TEXT("The exact acquisition result has an unsupported payload."); return false; }
    Out=MoveTemp(Results); return true;
}
bool FOGAcquisitionRequest::Commit(IOGWorldStore& Store,const FOGEntityId& Request,const FOGEntityId& Ruler,
    const FOGContentId& Banner,int64 Tick,const TArray<FOGGachaPullResult>& Results,FString& Error,
    const FOGContentId& ExecutionRule,const FOGEntityId& SourceEvent)
{
    if (!Store.IsWriteTransactionActive() || !Request.IsValid() || Results.IsEmpty() || Results.Num()>10 || Tick<0)
    { Error=TEXT("Acquisition confirmation must commit inside its complete canonical draw transaction."); return false; }
    TArray<uint8> Bytes; FMemoryWriter Memory(Bytes,true); FObjectAndNameAsStringProxyArchive Archive(Memory,false);
    int32 Count=Results.Num(); Archive<<Count;
    FOGWorldEvent Receipt; Receipt.EventId=Request; Receipt.EventType=TEXT("gacha.acquisition_committed");
    Receipt.PrimaryEntity=Ruler; Receipt.WorldTick=Tick;
    TArray<TSharedPtr<FJsonValue>> Copies;
    for (const auto& Result:Results)
    {
        if (Result.BannerId!=Banner || !Result.ManifestationId.IsValid()) return false;
        auto Saved=Result; FOGGachaPullResult::StaticStruct()->SerializeItem(Archive,&Saved,nullptr);
        Receipt.RelatedEntities.AddUnique(Result.ManifestationId);
        Copies.Add(MakeShared<FJsonValueString>(Result.ManifestationId.ToString()));
    }
    if (Archive.IsError()) { Error=TEXT("The exact acquisition result could not be retained."); return false; }
    auto Payload=MakeShared<FJsonObject>(); Payload->SetStringField(TEXT("schema"),TEXT("noworld.acquisition_result.v1"));
    Payload->SetStringField(TEXT("banner_id"),Banner.ToString()); Payload->SetArrayField(TEXT("manifestation_ids"),Copies);
    Payload->SetStringField(TEXT("results_base64"),FBase64::Encode(Bytes));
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
