#pragma once

#include "Dom/JsonObject.h"
#include "Misc/LexFromString.h"
#include "Misc/SecureHash.h"
#include "Persistence/OGWorldStore.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"

namespace OGSovereigntyJson
{
inline FString Write(const TSharedPtr<FJsonObject>& Object)
{
    FString Text;
    FJsonSerializer::Serialize(Object.ToSharedRef(),TJsonWriterFactory<>::Create(&Text));
    return Text;
}
inline bool Read(const FString& Text,TSharedPtr<FJsonObject>& Object,FString& Error)
{
    if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text),Object) || !Object)
    { Error=TEXT("Sovereignty state must be a JSON object."); return false; }
    return true;
}
inline FOGEntityId StableId(const FString& Namespace,const FString& Key)
{
    FGuid Guid;
    FGuid::ParseExact(FMD5::HashAnsiString(*(Namespace+TEXT(":")+Key)),EGuidFormats::Digits,Guid);
    return FOGEntityId(Guid);
}
inline bool Id(const TSharedPtr<FJsonObject>& Object,const TCHAR* Key,FOGEntityId& Out,bool bRequired=true)
{
    FString Text;
    Out=FOGEntityId();
    if (!Object->TryGetStringField(Key,Text) || Text.IsEmpty()) return !bRequired;
    return FGuid::Parse(Text,Out.Value) && Out.IsValid();
}
inline bool Integer(const TSharedPtr<FJsonObject>& Object,const TCHAR* Key,int64& Out,int64 Default=0)
{
    if (!Object->HasField(Key)) { Out=Default; return true; }
    FString Text;
    if (Object->TryGetStringField(Key,Text)) return LexTryParseString(Out,*Text) && FString::Printf(TEXT("%lld"),(long long)Out)==Text;
    double Number=0;
    if (!Object->TryGetNumberField(Key,Number) || !FMath::IsFinite(Number) || FMath::FloorToDouble(Number)!=Number ||
        Number>9007199254740991.0 || Number< -9007199254740991.0) return false;
    Out=static_cast<int64>(Number); return true;
}
inline void PutInteger(const TSharedPtr<FJsonObject>& Object,const TCHAR* Key,int64 Value)
{ Object->SetStringField(Key,FString::Printf(TEXT("%lld"),(long long)Value)); }
inline bool Load(const IOGWorldStore& Store,const FOGEntityId& Id,FName Kind,bool& Found,
    TSharedPtr<FJsonObject>& State,FString& Error)
{
    FName ExistingKind; FString Json; int64 Revision=0;
    if (!Store.TryReadEntity(Id,Found,ExistingKind,Json,Revision,Error)) return false;
    if (!Found) { State=MakeShared<FJsonObject>(); return true; }
    if (ExistingKind!=Kind) { Error=TEXT("Persistent sovereignty identity belongs to another entity kind."); return false; }
    return Read(Json,State,Error);
}
inline bool Save(IOGWorldStore& Store,const FOGEntityId& Id,FName Kind,int64 Tick,
    const TSharedPtr<FJsonObject>& State,FString& Error)
{
    bool Found=false; FName ExistingKind; FString Existing; int64 Revision=0;
    if (!Store.TryReadEntity(Id,Found,ExistingKind,Existing,Revision,Error)) return false;
    if (Found && ExistingKind!=Kind) { Error=TEXT("Persistent sovereignty identity collision."); return false; }
    return Store.UpsertEntity(Id,Kind,Tick,Write(State),Error);
}
inline TSharedPtr<FJsonObject> Child(const TSharedPtr<FJsonObject>& Object,const TCHAR* Key)
{
    const TSharedPtr<FJsonObject>* Existing=nullptr;
    if (Object->TryGetObjectField(Key,Existing) && Existing && *Existing) return *Existing;
    auto Value=MakeShared<FJsonObject>(); Object->SetObjectField(Key,Value); return Value;
}
inline bool Effective(const FOGTerritoryClaimRecord& Claim,int64 Tick)
{
    return (Claim.ControlState==TEXT("controlled") || Claim.ControlState==TEXT("effective")) &&
        Claim.ClaimStartWorldTick<=Tick && Claim.UpdatedWorldTick<=Tick &&
        (!Claim.bHasEffectiveControlStart || Claim.EffectiveControlStartWorldTick<=Tick);
}
inline bool Spend(IOGWorldStore& Store,const FOGEntityId& Owner,const TArray<FOGProjectResourceCost>& Costs,
    int64 Tick,FString& Error)
{
    TMap<FOGContentId,int64> Totals;
    for (const auto& Cost:Costs)
    {
        if (!Cost.ResourceId.IsValid() || Cost.Amount<0 || Totals.FindRef(Cost.ResourceId)>MAX_int64-Cost.Amount)
        { Error=TEXT("Invalid or unrepresentable authored sovereignty cost."); return false; }
        Totals.FindOrAdd(Cost.ResourceId)+=Cost.Amount;
    }
    for (const auto& Cost:Totals)
    {
        bool Found=false; int64 Balance=0;
        if (!Store.TryReadResourceBalance(Owner,Cost.Key,Found,Balance,Error,Tick)) return false;
        if (Balance<Cost.Value) { Error=TEXT("The sovereign action lacks its authored resources."); return false; }
        if (!Store.SetResourceBalance(Owner,Cost.Key,Balance-Cost.Value,Error,Tick)) return false;
    }
    return true;
}
/** Owns a nested savepoint when called by an engagement/project transaction. */
class FTransaction
{
public:
    FTransaction(IOGWorldStore& InStore,FString& InError):Store(InStore),Error(InError)
    { bOpen=Store.BeginTransaction(Error); }
    ~FTransaction() { if (bOpen) { FString Ignored; Store.RollbackTransaction(Ignored); } }
    explicit operator bool() const { return bOpen; }
    bool Commit() { if (!bOpen || !Store.CommitTransaction(Error)) return false; bOpen=false; return true; }
    bool Rollback() { if (!bOpen || !Store.RollbackTransaction(Error)) return false; bOpen=false; return true; }
private:
    IOGWorldStore& Store; FString& Error; bool bOpen=false;
};
inline bool Receipt(IOGWorldStore& Store,const FOGEntityId& Request,FName Kind,const FOGEntityId& Subject,
    int64 Tick,const TSharedPtr<FJsonObject>& Payload,bool& Replayed,FString& Error)
{
    Replayed=false;
    if (!Request.IsValid() || !Subject.IsValid() || Tick<0)
    { Error=TEXT("Sovereignty operations require persistent request, subject and canonical chronology."); return false; }
    bool Found=false; FOGWorldEvent Event;
    if (!Store.TryReadWorldEvent(Request,Found,Event,Error)) return false;
    if (Found)
    {
        TSharedPtr<FJsonObject> Previous,Requested;
        if (!Read(Event.PayloadJson,Previous,Error) || !Read(Write(Payload),Requested,Error)) return false;
        // Definition provenance is execution evidence, not a mutable command
        // argument. A receipt remains replayable after its package is updated.
        Previous->RemoveField(TEXT("definition_provenance")); Requested->RemoveField(TEXT("definition_provenance"));
        if (Event.EventType!=Kind || Event.PrimaryEntity!=Subject || Write(Previous)!=Write(Requested))
        { Error=TEXT("Sovereignty request identity was already used for a different operation."); return false; }
        Replayed=true;
    }
    return true;
}
inline bool Emit(IOGWorldStore& Store,const FOGEntityId& Request,FName Kind,const FOGEntityId& Subject,
    int64 Tick,const TSharedPtr<FJsonObject>& Payload,const TArray<FOGEntityId>& Related,FString& Error)
{
    FOGWorldEvent Event; Event.EventId=Request; Event.EventType=Kind; Event.PrimaryEntity=Subject;
    Event.WorldTick=Tick; Event.PayloadJson=Write(Payload); Event.bChronicleEligible=true;
    for (const auto& RelatedId:Related) if (RelatedId.IsValid()) Event.RelatedEntities.AddUnique(RelatedId);
    return Store.AppendWorldEvent(Event,Error);
}
}
