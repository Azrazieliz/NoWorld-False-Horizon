#pragma once

#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Misc/LexFromString.h"
#include "World/OGStrategicRuleExecution.h"
#include "World/OGMilitaryExecutionDefinition.h"
#include "World/OGRealityGraphService.h"

/** Only this internal reader can request candidate operation identities.
 * The existing military services re-read every matching full record. */
struct FOGMilitaryCandidateReader
{
    static bool ForCommitments(IOGWorldStore& Store,const TArray<FOGArmyRecord>& Forces,
        TArray<FOGEntityId>& Out,FString& Error)
    {
        TArray<FOGEntityId> Ids;
        Ids.Reserve(Forces.Num());
        for (const auto& Army:Forces) Ids.Add(Army.ArmyId);
        return Store.ListMilitaryCandidates(false,Ids,Out,Error);
    }

    static bool ForEncounter(IOGWorldStore& Store,const TMap<FOGEntityId,int32>& Teams,
        TArray<FOGEntityId>& Out,FString& Error)
    {
        TArray<FOGEntityId> Ids;
        Teams.GetKeys(Ids);
        return Store.ListMilitaryCandidates(true,Ids,Out,Error);
    }
};

namespace OGMilitaryLogistics
{
inline FString Json(const TSharedPtr<FJsonObject>& Object)
{
    FString Out;
    FJsonSerializer::Serialize(Object.ToSharedRef(),TJsonWriterFactory<>::Create(&Out));
    return Out;
}
inline bool Parse(const FString& Text,TSharedPtr<FJsonObject>& Out,FString& Error)
{
    if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text),Out) || !Out.IsValid())
    { Error=TEXT("Strategic execution state is not a JSON object."); return false; }
    return true;
}
inline FOGEntityId Id(const TSharedPtr<FJsonObject>& Object,const TCHAR* Key)
{
    FString Text; FGuid Guid;
    if (Object.IsValid() && Object->TryGetStringField(Key,Text)) FGuid::Parse(Text,Guid);
    return FOGEntityId(Guid);
}
inline void Put(const TSharedPtr<FJsonObject>& Object,const TCHAR* Key,const FOGEntityId& Value)
{ Object->SetStringField(Key,Value.ToString()); }
inline void PutTick(const TSharedPtr<FJsonObject>& Object,const TCHAR* Key,int64 Value)
{ Object->SetStringField(Key,LexToString(Value)); }
inline bool Tick(const TSharedPtr<FJsonObject>& Object,const TCHAR* Key,int64& Value,FString& Error)
{
    FString Text;
    if (!Object->TryGetStringField(Key,Text) || !LexTryParseString(Value,*Text))
    { Error=FString::Printf(TEXT("Strategic execution is missing exact integer %s."),Key); return false; }
    return true;
}
inline void PutIds(const TSharedPtr<FJsonObject>& Object,const TCHAR* Key,const TArray<FOGEntityId>& Values)
{
    TArray<TSharedPtr<FJsonValue>> Rows;
    for (const auto& Value:Values) Rows.Add(MakeShared<FJsonValueString>(Value.ToString()));
    Object->SetArrayField(Key,Rows);
}
inline bool Ids(const TSharedPtr<FJsonObject>& Object,const TCHAR* Key,TArray<FOGEntityId>& Out,FString& Error)
{
    const TArray<TSharedPtr<FJsonValue>>* Rows=nullptr;
    Out.Reset();
    if (!Object->TryGetArrayField(Key,Rows)) { Error=TEXT("Strategic execution is missing entity bindings."); return false; }
    for (const auto& Row:*Rows)
    {
        FString Text; FGuid Guid;
        if (!Row->TryGetString(Text) || !FGuid::Parse(Text,Guid) || !Guid.IsValid())
        { Error=TEXT("Strategic execution contains an invalid entity binding."); return false; }
        Out.Add(FOGEntityId(Guid));
    }
    return true;
}
inline bool Read(IOGWorldStore& Store,const FOGEntityId& Entity,FName RequiredKind,
    TSharedPtr<FJsonObject>& Out,int64& Created,FString& Error)
{
    bool Found=false; FName Kind; FString State; int64 Revision=0;
    if (!Store.TryReadEntity(Entity,Found,Kind,State,Revision,Error)) return false;
    if (!Found || Kind!=RequiredKind) { Error=TEXT("Strategic operation entity was not found."); return false; }
    return Parse(State,Out,Error) && Tick(Out,TEXT("created_tick"),Created,Error);
}
inline bool Write(IOGWorldStore& Store,const FOGEntityId& Entity,FName Kind,
    const TSharedPtr<FJsonObject>& State,int64 Created,int64 At,FString& Error)
{
    PutTick(State,TEXT("updated_tick"),At);
    return Store.UpsertEntity(Entity,Kind,Created,Json(State),Error);
}
inline bool Condition(IOGWorldStore& Store,const FString& Predicate,
    const FOGStrategicRuleContext& Context,bool& Result,FString& Error)
{ return FOGStrategicRuleExecution::Evaluate(Store,Predicate,Context,Result,Error); }
inline bool Consume(IOGWorldStore& Store,const FOGEntityId& Owner,
    const TArray<FOGProjectResourceCost>& Costs,int64 At,FString& Error)
{
    TMap<FOGContentId,int64> Totals;
    for (const auto& Cost:Costs)
    {
        int64& Total=Totals.FindOrAdd(Cost.ResourceId);
        if (!Cost.ResourceId.IsValid() || Cost.Amount<0 || Total>MAX_int64-Cost.Amount)
        { Error=TEXT("Invalid or unrepresentable strategic resource cost."); return false; }
        Total+=Cost.Amount;
    }
    for (const auto& Cost:Totals)
    {
        bool Found=false; int64 Amount=0;
        if (!Store.TryReadResourceBalance(Owner,Cost.Key,Found,Amount,Error,At)) return false;
        if (Amount<Cost.Value) { Error=TEXT("Strategic operation lacks its actual required resources."); return false; }
        if (!Store.SetResourceBalance(Owner,Cost.Key,Amount-Cost.Value,Error,At)) return false;
    }
    return true;
}
inline bool CanConsume(IOGWorldStore& Store,const FOGEntityId& Owner,
    const TArray<FOGProjectResourceCost>& Costs,int64 At,bool& Available,FString& Error)
{
    Available=true;
    TMap<FOGContentId,int64> Totals;
    for (const auto& Cost:Costs)
    {
        int64& Total=Totals.FindOrAdd(Cost.ResourceId);
        if (!Cost.ResourceId.IsValid() || Cost.Amount<0 || Total>MAX_int64-Cost.Amount)
        { Error=TEXT("Strategic resource requirements cannot be represented exactly."); return false; }
        Total+=Cost.Amount;
    }
    for (const auto& Cost:Totals)
    {
        bool Found=false; int64 Amount=0;
        if (!Store.TryReadResourceBalance(Owner,Cost.Key,Found,Amount,Error,At)) return false;
        Available&=Amount>=Cost.Value;
    }
    return true;
}
inline bool Credit(IOGWorldStore& Store,const FOGEntityId& Owner,const FOGContentId& Resource,int64 Amount,int64 At,FString& Error)
{
    bool Found=false; int64 Current=0;
    if (!Owner.IsValid() || Amount<0 || !Store.TryReadResourceBalance(Owner,Resource,Found,Current,Error,At)) return false;
    if (Current>MAX_int64-Amount) { Error=TEXT("Resource transfer exceeds the persistent counter representation."); return false; }
    return Store.SetResourceBalance(Owner,Resource,Current+Amount,Error,At);
}
inline int64 Fraction(int64 Amount,int32 Bps)
{ return (Amount/10000)*Bps+((Amount%10000)*Bps)/10000; }
inline bool ValidCosts(const TArray<FOGProjectResourceCost>& Costs,FString& Error)
{
    for (const auto& Cost:Costs) if (!Cost.ResourceId.IsValid() || Cost.Amount<0)
    { Error=TEXT("Strategic costs require a resource identity and a nonnegative amount."); return false; }
    return true;
}
inline bool ValidateComparison(const FOGMilitaryCapabilityComparison& C,FString& Error)
{
    if (!C.CapabilityId.IsValid() || C.OwnMultiplier<0 || C.OpposingMultiplier<0 ||
        !C.Minimum.HasValidExactEncoding() || C.Minimum.GetSign()<0 ||
        (C.Aggregation!=TEXT("sum") && C.Aggregation!=TEXT("max")) ||
        (C.Comparison!=TEXT("gte") && C.Comparison!=TEXT("gt") && C.Comparison!=TEXT("lte") &&
         C.Comparison!=TEXT("lt") && C.Comparison!=TEXT("eq")))
    { Error=TEXT("Military capability comparison has invalid authored operands."); return false; }
    return true;
}
inline bool MatchComparison(int32 Compare,FName Operator)
{
    return Operator==TEXT("gt") ? Compare>0 : Operator==TEXT("gte") ? Compare>=0 :
        Operator==TEXT("lt") ? Compare<0 : Operator==TEXT("lte") ? Compare<=0 : Compare==0;
}
inline bool AddCapability(TMap<FOGContentId,FOGLargeNumber>& Values,const FOGContentId& Id,
    const FOGLargeNumber& Value,FName Aggregation,FString& Error)
{
    auto& Current=Values.FindOrAdd(Id);
    if (Aggregation==TEXT("max")) { if (FOGLargeNumber::Compare(Value,Current)>0) Current=Value; return true; }
    FOGLargeNumber Sum;
    if (!FOGLargeNumber::TryAccumulate(Current,Value,Sum))
    { Error=TEXT("Capability accumulation cannot be represented exactly."); return false; }
    Current=MoveTemp(Sum); return true;
}
inline bool Emit(IOGWorldStore& Store,FName Type,const FOGEntityId& Primary,int64 At,
    const TSharedPtr<FJsonObject>& Payload,const TArray<FOGEntityId>& Related,
    FOGEntityId& EventId,FString& Error,const FOGEntityId& Reserved=FOGEntityId())
{
    FOGWorldEvent Event;
    Event.EventId=Reserved.IsValid()?Reserved:FOGEntityId::NewId(); Event.EventType=Type; Event.PrimaryEntity=Primary;
    Event.WorldTick=At; Event.RelatedEntities=Related; Event.PayloadJson=Json(Payload);
    Event.bChronicleEligible=true;
    if (!Store.AppendWorldEvent(Event,Error)) return false;
    EventId=Event.EventId; return true;
}
inline TSharedPtr<FJsonObject> ConsequenceAssessment(const TSet<FOGEntityId>& Scopes,
    int32 Requested,int32 Maximum,bool Protected)
{
    auto Result=MakeShared<FJsonObject>(); TArray<TSharedPtr<FJsonValue>> Rows;
    TArray<FOGEntityId> Ordered=Scopes.Array();
    Ordered.Sort([](const auto& A,const auto& B){return A.ToString()<B.ToString();});
    for (const auto& Scope:Ordered)
    {
        auto Row=MakeShared<FJsonObject>(); Put(Row,TEXT("scope_id"),Scope);
        Row->SetNumberField(TEXT("requested_loss_bps"),Requested); Row->SetNumberField(TEXT("maximum_loss_bps"),Maximum);
        Row->SetBoolField(TEXT("protected_collapse"),Protected); Row->SetBoolField(TEXT("causally_locked"),false);
        Rows.Add(MakeShared<FJsonValueObject>(Row));
    }
    Result->SetArrayField(TEXT("consequence_scopes"),MoveTemp(Rows)); return Result;
}
inline bool ArmyConsequenceOwner(IOGWorldStore& Store,const FOGArmyRecord& Army,FOGEntityId& Owner,FString& Error)
{
    bool Found=false; FOGFactionRecord Faction;
    if (!Store.TryReadFaction(Army.FactionId,Found,Faction,Error)) return false;
    if (!Found) { Error=TEXT("Army consequence has lost its canonical faction."); return false; }
    Owner=Faction.LeaderRulerId.IsValid() ? Faction.LeaderRulerId : Faction.FactionId; return true;
}
/** Projects the existing clock through actual local mappings; never creates time. */
bool Deadline(IOGWorldStore& Store,const FOGEntityId& Location,int64 Start,int64 Duration,
    bool bLocal,int64& Out,FString& Error);
bool ReadArmies(IOGWorldStore& Store,const TArray<FOGEntityId>& Ids,
    TArray<FOGArmyRecord>& Out,FString& Error);
bool ForcesOnWarSides(const FOGWarRecord& War,const TArray<FOGArmyRecord>& Own,const TArray<FOGArmyRecord>& Opposing);
bool ReadCapabilities(IOGWorldStore& Store,const TArray<FOGArmyRecord>& Armies,
    const TArray<FOGMilitaryNamedContribution>& Named,const FOGStrategicRuleContext& Context,
    FName Aggregation,TMap<FOGContentId,FOGLargeNumber>& Out,FString& Error);
bool CompareCapabilities(IOGWorldStore& Store,const TArray<FOGArmyRecord>& Own,
    const TArray<FOGArmyRecord>& Opposing,const TArray<FOGMilitaryNamedContribution>& Named,
    const FOGStrategicRuleContext& Context,const TArray<FOGMilitaryCapabilityComparison>& Comparisons,
    bool& Match,FString& Error);
bool ChangeArmy(IOGWorldStore& Store,FOGArmyRecord& Army,const FOGMilitaryArmyConsequence& Change,
    int64 Tick,TSharedPtr<FJsonObject>& OutEvidence,FString& Error);
bool ProjectArmyPopulation(FOGArmyRecord& Army,const FOGMilitaryArmyConsequence& Change,
    int64& OutLost,FString& Error);
}
