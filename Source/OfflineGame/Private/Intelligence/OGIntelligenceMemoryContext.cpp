#include "Intelligence/OGIntelligenceMemoryContext.h"
#include "Content/OGDefinitionLibrary.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"

namespace
{
using FObject=TSharedPtr<FJsonObject>;
bool ReadState(const FString& Text,FObject& Out,FString& Error)
{
    if (!UOGDefinitionLibrary::ValidateUnambiguousJson(Text,Error) ||
        !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text),Out) || !Out)
    { if (Error.IsEmpty()) Error=TEXT("Semantic memory state is not an unambiguous object."); return false; }
    return true;
}
bool Entry(IOGWorldStore& Store,const FOGEntityId& Owner,const FOGSemanticMemoryRecord& Row,int64 Tick,FObject& Out,FString& Error)
{
    Out.Reset();
    if (Row.OwnerEntityId!=Owner || !Row.MemoryId.IsValid() || !Row.SourceEventId.IsValid() ||
        !Row.MemoryTypeId.IsValid() || Row.SalienceBps<0 || Row.SalienceBps>10000) return true;
    FObject State; if (!ReadState(Row.StateJson,State,Error)) return false;
    FString Access,Revision; int64 Updated=0;
    // Unclassified legacy states are not evidence of access. Never expose the
    // identity, contents or source of a forgotten/sealed/revised memory.
    if (!State->TryGetStringField(TEXT("access_state"),Access) ||
        (Access!=TEXT("accessible") && Access!=TEXT("consolidated"))) return true;
    if (!State->TryGetStringField(TEXT("updated_tick"),Revision) ||
        !LexTryParseString(Updated,*Revision) || LexToString(Updated)!=Revision || Updated<0 || Updated>Tick) return true;
    bool Found=false; FOGWorldEvent Cause;
    if (!Store.TryReadWorldEvent(Row.SourceEventId,Found,Cause,Error)) return false;
    if (!Found || Cause.WorldTick>Updated || Cause.WorldTick<0) return true;
    const auto* Meaning=State->Values.Find(TEXT("semantic_value"));
    if (!Meaning || !Meaning->IsValid() || (*Meaning)->Type!=EJson::Object) return true;
    auto Result=MakeShared<FJsonObject>();
    Result->SetStringField(TEXT("memory_id"),Row.MemoryId.ToString());
    Result->SetStringField(TEXT("memory_type_id"),Row.MemoryTypeId.ToString());
    Result->SetStringField(TEXT("subject_id"),Row.SubjectEntityId.ToString());
    Result->SetStringField(TEXT("source_event_id"),Row.SourceEventId.ToString());
    Result->SetStringField(TEXT("updated_tick"),Revision);
    Result->SetStringField(TEXT("source_tick"),LexToString(Cause.WorldTick));
    Result->SetStringField(TEXT("access_state"),Access);
    Result->SetNumberField(TEXT("salience_bps"),Row.SalienceBps);
    Result->SetField(TEXT("semantic_value"),*Meaning);
    FString Fact; if (State->TryGetStringField(TEXT("fact_key"),Fact)) Result->SetStringField(TEXT("fact_key"),Fact);
    FString Operation; if (State->TryGetStringField(TEXT("last_operation_receipt"),Operation))
        Result->SetStringField(TEXT("last_operation_receipt"),Operation);
    // Exact semantic inputs may be used for a source-defined transition. We
    // do not export the underlying receipt payload or foreign memory records.
    Out=MoveTemp(Result); return true;
}
}

bool FOGIntelligenceMemoryContext::ReadEntry(IOGWorldStore& Store,const FOGEntityId& Owner,const FOGEntityId& Memory,
    int64 Tick,TSharedPtr<FJsonObject>& Out,FString& Error)
{
    Out.Reset(); bool Found=false; FOGSemanticMemoryRecord Row;
    if (!Store.TryReadSemanticMemory(Memory,Found,Row,Error)) return false;
    return !Found || (Row.MemoryId==Memory && Entry(Store,Owner,Row,Tick,Out,Error));
}
bool FOGIntelligenceMemoryContext::Project(IOGWorldStore& Store,const FOGEntityId& Owner,int64 Tick,int32 MaximumEntries,
    int32 MaximumBytes,TSharedPtr<FJsonObject>& Out,FString& Error)
{
    Out.Reset();
    if (!Owner.IsValid() || Tick<0 || MaximumEntries<=0 || MaximumBytes<=0)
    { Error=TEXT("Invalid private semantic memory projection grant."); return false; }
    TArray<TSharedPtr<FJsonValue>> Entries; int64 Used=0; bool Complete=true;
    const auto ProjectRow=[&](const FOGSemanticMemoryRecord& Row,bool& Continue)->bool
    {
        FObject Value; if (!Entry(Store,Owner,Row,Tick,Value,Error)) return false;
        if (!Value) return true;
        // Only a further *visible* entry can mark this perspective incomplete.
        // Do not leak the existence or number of hidden memories at the limit.
        if (Entries.Num()>=MaximumEntries || Used>=MaximumBytes)
        { Complete=false; Continue=false; return true; }
        FString Text;
        if (!FJsonSerializer::Serialize(Value.ToSharedRef(),TJsonWriterFactory<>::Create(&Text)))
        { Error=TEXT("Could not encode a visible semantic memory."); return false; }
        const int64 Size=static_cast<int64>(FTCHARToUTF8(*Text).Length())+1;
        if (Size>static_cast<int64>(MaximumBytes)-Used)
        { Complete=false; return true; } // a later, smaller entry may still fit
        Used+=Size; Entries.Add(MakeShared<FJsonValueObject>(Value));
        return true;
    };
    if (!Store.VisitSemanticMemoriesByOwner(Owner,ProjectRow,Error)) return false;
    Out=MakeShared<FJsonObject>(); Out->SetArrayField(TEXT("entries"),Entries);
    Out->SetBoolField(TEXT("complete"),Complete); Out->SetStringField(TEXT("scope"),TEXT("accessible_own_semantic_memories"));
    return true;
}
