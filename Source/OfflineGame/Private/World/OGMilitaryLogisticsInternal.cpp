#include "OGMilitaryLogisticsInternal.h"

bool OGMilitaryLogistics::Deadline(IOGWorldStore& Store,const FOGEntityId& Location,int64 Start,
    int64 Duration,bool bLocal,int64& Out,FString& Error)
{
    if (Start<0 || Duration<0) { Error=TEXT("Strategic duration must be authored and nonnegative."); return false; }
    if (Duration==0) { Out=Start; return true; }
    if (!bLocal)
    {
        if (Start>MAX_int64-Duration) { Error=TEXT("Strategic deadline exceeds the canonical clock range."); return false; }
        Out=Start+Duration; return true;
    }
    // Locations may bind time/reality through any parent; use the shared physical resolver.
    FOGEntityId Reality,TimeDomain;
    if (!FOGRealityGraphService(Store).ResolveLocationRealityTime(Location,Start,Reality,TimeDomain,Error)) return false;
    FOGWorldTimeService Time(Store); FOGLocalTimeProjection Initial;
    if (!Time.ProjectCanonicalTick(TimeDomain,Start,Initial,Error)) return false;
    if (Initial.LocalTick>MAX_int64-Duration) { Error=TEXT("Strategic local deadline exceeds its time representation."); return false; }
    const int64 Target=Initial.LocalTick+Duration;
    int64 Low=Start,High=Start;
    int64 Step=1;
    for (;;)
    {
        High=Start>MAX_int64-Step ? MAX_int64 : Start+Step;
        FOGLocalTimeProjection Projection;
        if (!Time.ProjectCanonicalTick(TimeDomain,High,Projection,Error)) return false;
        if (Projection.LocalTick>=Target) break;
        if (High==MAX_int64) { Error=TEXT("The current local time mapping cannot reach the authored deadline."); return false; }
        Low=High; Step=Step>MAX_int64/2 ? MAX_int64 : Step*2;
    }
    while (High-Low>1)
    {
        const int64 Middle=Low+(High-Low)/2;
        FOGLocalTimeProjection Projection;
        if (!Time.ProjectCanonicalTick(TimeDomain,Middle,Projection,Error)) return false;
        if (Projection.LocalTick>=Target) High=Middle; else Low=Middle;
    }
    Out=High; return true;
}

bool OGMilitaryLogistics::ReadArmies(IOGWorldStore& Store,const TArray<FOGEntityId>& Ids,
    TArray<FOGArmyRecord>& Out,FString& Error)
{
    Out.Reset(); TSet<FOGEntityId> Unique;
    for (const auto& Id:Ids)
    {
        bool Found=false; FOGArmyRecord Army;
        if (!Id.IsValid() || Unique.Contains(Id)) { Error=TEXT("Army bindings must be distinct canonical identities."); return false; }
        if (!Store.TryReadArmy(Id,Found,Army,Error)) return false;
        if (!Found) { Error=TEXT("Military operation references a missing Army."); return false; }
        Unique.Add(Id); Out.Add(MoveTemp(Army));
    }
    return true;
}

bool OGMilitaryLogistics::ReadCapabilities(IOGWorldStore& Store,const TArray<FOGArmyRecord>& Armies,
    const TArray<FOGMilitaryNamedContribution>& Named,const FOGStrategicRuleContext& Context,
    FName Aggregation,TMap<FOGContentId,FOGLargeNumber>& Out,FString& Error)
{
    Out.Reset(); TSet<FOGEntityId> ObservedCommanders;
    for (const auto& Army:Armies)
    {
        if (Army.Headcount<=0 || Army.State==TEXT("destroyed") || Army.State==TEXT("captured")) continue;
        TArray<FOGArmyCapabilityRecord> Capabilities;
        if (!Store.ListArmyCapabilities(Army.ArmyId,Capabilities,Error)) return false;
        if (Capabilities.IsEmpty()) { Error=TEXT("Army has no actual capability constitution."); return false; }
        for (const auto& Capability:Capabilities)
        {
            if (!Capability.Magnitude.HasValidExactEncoding() || Capability.Magnitude.GetSign()<0)
            { Error=TEXT("Army capability state is invalid."); return false; }
            if (!AddCapability(Out,Capability.CapabilityId,Capability.Magnitude,Aggregation,Error)) return false;
        }
        for (const auto& Commander:Army.CommanderEntityIds)
        {
            if (ObservedCommanders.Contains(Commander)) continue;
            bool Found=false; FOGWorldPresenceRecord Presence;
            if (!Store.TryReadWorldPresence(Commander,Found,Presence,Error)) return false;
            // Remote intervention is declared by authored conditions on an assigned commander.
            FOGStrategicRuleContext NamedContext=Context;
            NamedContext.ActorId=Commander;
            NamedContext.SubjectId=Army.ArmyId;
            NamedContext.Bindings.Add(TEXT("army"),Army.ArmyId);
            NamedContext.Facts=MakeShared<FJsonObject>();
            if (Context.Facts.IsValid()) NamedContext.Facts->Values=Context.Facts->Values;
            NamedContext.Facts->SetBoolField(TEXT("commander_present"),Found && Presence.LocationId==Army.LocationId && Presence.UpdatedWorldTick<=Context.WorldTick);
            for (const auto& Contribution:Named)
            {
                bool Eligible=false;
                if (!Condition(Store,Contribution.RequirementsJson,NamedContext,Eligible,Error)) return false;
                if (Eligible && !AddCapability(Out,Contribution.CapabilityId,Contribution.Magnitude,Contribution.Aggregation,Error)) return false;
            }
            ObservedCommanders.Add(Commander);
        }
    }
    return true;
}

bool OGMilitaryLogistics::CompareCapabilities(IOGWorldStore& Store,const TArray<FOGArmyRecord>& Own,
    const TArray<FOGArmyRecord>& Opposing,const TArray<FOGMilitaryNamedContribution>& Named,
    const FOGStrategicRuleContext& Context,const TArray<FOGMilitaryCapabilityComparison>& Comparisons,
    bool& Match,FString& Error)
{
    Match=true;
    TMap<FName,TMap<FOGContentId,FOGLargeNumber>> OwnByAggregation,OpponentByAggregation;
    for (const auto& Comparison:Comparisons)
    {
        if (!ValidateComparison(Comparison,Error)) return false;
        if (!OwnByAggregation.Contains(Comparison.Aggregation))
        {
            TMap<FOGContentId,FOGLargeNumber> A,B;
            if (!ReadCapabilities(Store,Own,Named,Context,Comparison.Aggregation,A,Error) ||
                !ReadCapabilities(Store,Opposing,Named,Context,Comparison.Aggregation,B,Error)) return false;
            OwnByAggregation.Add(Comparison.Aggregation,MoveTemp(A));
            OpponentByAggregation.Add(Comparison.Aggregation,MoveTemp(B));
        }
        const auto& A=OwnByAggregation.FindChecked(Comparison.Aggregation);
        const auto& B=OpponentByAggregation.FindChecked(Comparison.Aggregation);
        const auto OwnValue=A.FindRef(Comparison.CapabilityId);
        FOGLargeNumber OpponentValue=Comparison.OpposingCapabilityId.IsValid() ? B.FindRef(Comparison.OpposingCapabilityId) : Comparison.Minimum;
        int32 Compared=0;
        if (!FOGLargeNumber::TryCompareIntegerScaled(OwnValue,Comparison.OwnMultiplier,OpponentValue,Comparison.OpposingMultiplier,Compared))
        { Error=TEXT("Military comparison cannot be evaluated exactly."); return false; }
        if (!MatchComparison(Compared,Comparison.Comparison)) { Match=false; return true; }
    }
    return true;
}

bool OGMilitaryLogistics::ProjectArmyPopulation(FOGArmyRecord& Army,const FOGMilitaryArmyConsequence& Change,
    int64& OutLost,FString& Error)
{
    OutLost=0;
    if (Army.Headcount<0 || Change.CasualtyBps<0 || Change.CasualtyBps>10000 || Change.AdditionalCasualties<0)
    { Error=TEXT("Authored military casualties are invalid."); return false; }
    const int64 Proportional=Fraction(Army.Headcount,Change.CasualtyBps);
    OutLost=Proportional+FMath::Min(Army.Headcount-Proportional,Change.AdditionalCasualties);
    Army.Headcount-=OutLost;
    if (!Change.State.IsNone()) Army.State=Change.State;
    if (Army.Headcount==0) Army.State=TEXT("destroyed");
    return true;
}
bool OGMilitaryLogistics::ChangeArmy(IOGWorldStore& Store,FOGArmyRecord& Army,
    const FOGMilitaryArmyConsequence& Change,int64 At,TSharedPtr<FJsonObject>& Evidence,FString& Error)
{
    Evidence=MakeShared<FJsonObject>(); Put(Evidence,TEXT("army_id"),Army.ArmyId);
    PutTick(Evidence,TEXT("before_headcount"),Army.Headcount); int64 Lost=0;
    if (!ProjectArmyPopulation(Army,Change,Lost,Error)) return false;
    if (!Consume(Store,Army.ArmyId,Change.ConsumedResources,At,Error)) return false;
    TArray<FOGArmyCapabilityRecord> Capabilities;
    if (!Store.ListArmyCapabilities(Army.ArmyId,Capabilities,Error)) return false;
    for (const auto& Update:Change.Capabilities)
    {
        if (Update.RetainedBps<0 || Update.RetainedBps>10000 || !Update.AddedMagnitude.HasValidExactEncoding() || Update.AddedMagnitude.GetSign()<0)
        { Error=TEXT("Authored military capability consequence is invalid."); return false; }
        auto* Existing=Capabilities.FindByPredicate([&](const auto& C){return C.CapabilityId==Update.CapabilityId;});
        FOGArmyCapabilityRecord Value;
        if (Existing) Value=*Existing;
        Value.ArmyId=Army.ArmyId; Value.CapabilityId=Update.CapabilityId;
        const auto Scaled=FOGLargeNumber::ScaleByBasisPoints(Value.Magnitude,Update.RetainedBps);
        if (!FOGLargeNumber::TryAccumulate(Scaled,Update.AddedMagnitude,Value.Magnitude)) return false;
        if (!Store.UpsertArmyCapability(Value,Error)) return false;
    }
    PutTick(Evidence,TEXT("casualties"),Lost); PutTick(Evidence,TEXT("after_headcount"),Army.Headcount);
    Evidence->SetStringField(TEXT("state"),Army.State.ToString());
    return Store.UpsertArmy(Army,At,Error);
}
