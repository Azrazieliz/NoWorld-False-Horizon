#include "World/OGDomainCoreService.h"
#include "World/OGDomainManagement.h"
#include "World/OGDomainConceptSynthesis.h"
#include "World/OGRealityGraphService.h"
#include "World/OGSovereigntyService.h"
#include "World/OGTerritoryControlService.h"
#include "World/OGStrategicRuleExecution.h"
#include "OGSovereigntyJson.h"

using namespace OGSovereigntyJson;

namespace
{
FOGEntityId CoreRuntimeId(const FOGEntityId& CoreId) { return StableId(TEXT("domain_core_runtime"),CoreId.ToString()); }

bool ReadCore(IOGWorldStore& Store,const FOGEntityId& CoreId,int64 Tick,FOGDomainCoreRecord& Core,
    FOGTerritoryRecord& Territory,TSharedPtr<FJsonObject>& Runtime,UOGDomainProfileDefinition*& Profile,FString& Error)
{
    bool Found=false;
    if (!Store.TryReadDomainCore(CoreId,Found,Core,Error) || !Found || Core.CreatedWorldTick>Tick ||
        !Store.TryReadTerritory(Core.TerritoryId,Found,Territory,Error) || !Found ||
        !Load(Store,CoreRuntimeId(CoreId),TEXT("domain_core_runtime"),Found,Runtime,Error))
    { if (Error.IsEmpty()) Error=TEXT("The Domain operation requires its actual Core and Territory."); return false; }
    FString ProfileText; int64 LastTick=0;
    if (!Found || !Runtime->TryGetStringField(TEXT("profile_id"),ProfileText) ||
        !Integer(Runtime,TEXT("last_world_tick"),LastTick) || LastTick>Tick)
    { Error=TEXT("The Core has no admitted operational profile at this chronology."); return false; }
    auto* Library=UOGDefinitionLibrary::Get();
    Profile=Library?Cast<UOGDomainProfileDefinition>(Library->Resolve(UOGDomainProfileDefinition::SystemId(),FOGContentId(ProfileText))):nullptr;
    if (!Profile || !Profile->ValidateDefinition(Error))
    { if (Error.IsEmpty()) Error=TEXT("The Core's exact authored operational profile is not installed."); return false; }
    return true;
}

bool LocalTick(IOGWorldStore& Store,const FOGTerritoryRecord& Territory,int64 Tick,int64& Out,FString& Error)
{
    FOGEntityId Reality,Time; FOGLocalTimeProjection Projection;
    if (!FOGRealityGraphService(Store).ResolveLocationRealityTime(Territory.RootLocationId,Tick,Reality,Time,Error) ||
        !FOGWorldTimeService(Store).ProjectCanonicalTick(Time,Tick,Projection,Error)) return false;
    Out=Projection.LocalTick; return true;
}

bool CanonicalLocalDeadline(IOGWorldStore& Store,const FOGEntityId& TimeDomain,int64 StartWorld,
    int64 LocalDue,int64& Out,FString& Error)
{
    int64 Low=StartWorld,High=StartWorld,Step=1; FOGLocalTimeProjection Projection;
    if (!FOGWorldTimeService(Store).ProjectCanonicalTick(TimeDomain,High,Projection,Error)) return false;
    while (Projection.LocalTick<LocalDue)
    {
        if (High==MAX_int64) { Error=TEXT("The authored local deadline has no representable canonical boundary."); return false; }
        Low=High; High=Step>MAX_int64-High?MAX_int64:High+Step; Step=Step>MAX_int64/2?MAX_int64:Step*2;
        if (!FOGWorldTimeService(Store).ProjectCanonicalTick(TimeDomain,High,Projection,Error)) return false;
    }
    while (High-Low>1)
    {
        const int64 Middle=Low+(High-Low)/2;
        if (!FOGWorldTimeService(Store).ProjectCanonicalTick(TimeDomain,Middle,Projection,Error)) return false;
        if (Projection.LocalTick>=LocalDue) High=Middle; else Low=Middle;
    }
    Out=High; return true;
}

bool NextHeartRuinEvaluation(IOGWorldStore& Store,const FOGTerritoryRecord& Territory,
    const UOGDomainProfileDefinition& Profile,const TSharedPtr<FJsonObject>& Runtime,int64 Tick,
    TOptional<int64>& Out,FString& Error)
{
    Out.Reset();
    if (Profile.HeartRuinEligibilityJson.IsEmpty()) return true;
    bool Found=false; FOGTerritoryDomainStateRecord Domain;
    if (!Store.TryReadTerritoryDomainState(Territory.TerritoryId,Found,Domain,Error)) return false;
    if (!Found || Domain.ActiveCoreId.IsValid() || !Domain.bHasHeartLostWorldTick ||
        Domain.DomainState==TEXT("ruined") || Domain.DomainState==TEXT("reconstituting") || Domain.HeartLostWorldTick>Tick) return true;
    int64 LastWorld=Domain.HeartLostWorldTick;
    if (!Integer(Runtime,TEXT("heart_ruin_last_world_tick"),LastWorld,LastWorld)) return false;
    LastWorld=FMath::Max(LastWorld,Domain.HeartLostWorldTick);
    FOGEntityId Reality,Time; FOGLocalTimeProjection Start;
    if (!FOGRealityGraphService(Store).ResolveLocationRealityTime(Territory.RootLocationId,LastWorld,Reality,Time,Error) ||
        !FOGWorldTimeService(Store).ProjectCanonicalTick(Time,LastWorld,Start,Error)) return false;
    if (Start.LocalTick>MAX_int64-Profile.HeartRuinEvaluationIntervalLocalTicks)
    { Error=TEXT("Lost-heart evaluation exceeds representable local chronology."); return false; }
    int64 Due=0;
    if (!CanonicalLocalDeadline(Store,Time,LastWorld,Start.LocalTick+Profile.HeartRuinEvaluationIntervalLocalTicks,Due,Error)) return false;
    Out=Due; return true;
}

bool OperationDeadline(IOGWorldStore& Store,const FOGTerritoryRecord& Territory,int64 CreatedWorld,
    const TSharedPtr<FJsonObject>& Runtime,const FOGDomainOperationRule& Op,bool IncludeEvaluation,
    TOptional<int64>& Out,FString& Error)
{
    Out.Reset(); int64 LastWorld=CreatedWorld; const TSharedPtr<FJsonObject>* Prior=nullptr;
    const bool HasPrior=Child(Runtime,TEXT("operations"))->TryGetObjectField(Op.OperationId.ToString(),Prior);
    if (!IncludeEvaluation && (!HasPrior || !(*Prior)->HasField(TEXT("last_world_tick")))) return true;
    if (HasPrior)
    {
        int64 Executed=CreatedWorld,Evaluated=CreatedWorld;
        if (!Integer(*Prior,TEXT("last_world_tick"),Executed,CreatedWorld) ||
            (IncludeEvaluation && !Integer(*Prior,TEXT("last_evaluated_world_tick"),Evaluated,CreatedWorld))) return false;
        LastWorld=FMath::Max(Executed,Evaluated);
    }
    FOGEntityId Reality,Time; FOGLocalTimeProjection Start;
    if (!FOGRealityGraphService(Store).ResolveLocationRealityTime(Territory.RootLocationId,LastWorld,Reality,Time,Error) ||
        !FOGWorldTimeService(Store).ProjectCanonicalTick(Time,LastWorld,Start,Error)) return false;
    if (Start.LocalTick>MAX_int64-Op.LocalCooldownTicks)
    { Error=TEXT("The next Core operation exceeds exact local chronology."); return false; }
    int64 Due=0;
    if (!CanonicalLocalDeadline(Store,Time,LastWorld,Start.LocalTick+Op.LocalCooldownTicks,Due,Error)) return false;
    Out=Due; return true;
}

bool AddProjectTargetFacts(IOGWorldStore& Store,const FOGEntityId& Target,
    const TSharedPtr<FJsonObject>& Facts,FOGProjectRecord& OutProject,bool& Found,FString& Error)
{
    Found=false; Facts->RemoveField(TEXT("target_project"));
    if (!Target.IsValid()) return true;
    if (!Store.TryReadProject(Target,Found,OutProject,Error)) return false;
    if (!Found) return true;
    auto Project=MakeShared<FJsonObject>(); Project->SetStringField(TEXT("project_id"),Target.ToString());
    Project->SetStringField(TEXT("owner_id"),OutProject.OwnerEntityId.ToString()); Project->SetStringField(TEXT("location_id"),OutProject.LocationId.ToString());
    Project->SetBoolField(TEXT("completed"),OutProject.Status==EOGProjectStatus::Completed);
    PutInteger(Project,TEXT("resolve_world_tick"),OutProject.ResolveWorldTick);
    Facts->SetObjectField(TEXT("target_project"),Project); return true;
}

bool BuildCoreFacts(IOGWorldStore& Store,const FOGDomainCoreRecord& Core,const FOGTerritoryRecord& Territory,
    const TSharedPtr<FJsonObject>& Runtime,int64 Tick,TSharedPtr<FJsonObject>& Facts,FString& Error)
{
    Facts=MakeShared<FJsonObject>();
    auto State=MakeShared<FJsonObject>();
    State->SetStringField(TEXT("core_id"),Core.CoreId.ToString()); State->SetStringField(TEXT("territory_id"),Core.TerritoryId.ToString());
    State->SetStringField(TEXT("controller_id"),Core.ControllerRulerId.ToString());
    State->SetStringField(TEXT("durability"),Core.CurrentDurability.ToExactString()); State->SetStringField(TEXT("maximum_durability"),Core.MaxDurability.ToExactString());
    State->SetStringField(TEXT("lifecycle"),Core.Lifecycle==EOGDomainCoreLifecycle::Dormant?TEXT("dormant"):
        Core.Lifecycle==EOGDomainCoreLifecycle::Awakened?TEXT("awakened"):Core.Lifecycle==EOGDomainCoreLifecycle::Broken?TEXT("broken"):TEXT("absorbed"));
    State->SetObjectField(TEXT("conditions"),Child(Runtime,TEXT("conditions")));
    int64 Debt=0; if (!Integer(Runtime,TEXT("reserve_debt"),Debt)) { Error=TEXT("Domain Reserve debt is malformed."); return false; }
    PutInteger(State,TEXT("reserve_debt"),Debt); PutInteger(State,TEXT("age_world_ticks"),Tick-Core.CreatedWorldTick);
    PutInteger(State,TEXT("population"),Territory.Population);
    TArray<FOGDomainCoreConceptRecord> Concepts;
    if (!Store.ListDomainCoreConcepts(Core.CoreId,Concepts,Error)) return false;
    auto ConceptFacts=MakeShared<FJsonObject>();
    for (const auto& Concept:Concepts)
    {
        TSharedPtr<FJsonObject> Value; if (!Read(Concept.StateJson,Value,Error)) return false;
        Value->SetNumberField(TEXT("grade"),Concept.Grade); if (!Value->HasField(TEXT("state"))) Value->SetStringField(TEXT("state"),TEXT("active"));
        ConceptFacts->SetObjectField(Concept.ConceptId.ToString(),Value);
    }
    State->SetObjectField(TEXT("concepts"),ConceptFacts); Facts->SetObjectField(TEXT("core"),State);
    bool Found=false; FOGTerritoryDomainStateRecord Domain;
    if (!Store.TryReadTerritoryDomainState(Core.TerritoryId,Found,Domain,Error)) return false;
    if (Found)
    {
        State->SetStringField(TEXT("domain_state"),Domain.DomainState.ToString());
        if (Domain.bHasHeartLostWorldTick)
        {
            PutInteger(State,TEXT("heart_lost_elapsed_world_ticks"),Tick-Domain.HeartLostWorldTick);
            FOGEntityId Reality,Time; FOGLocalTimeProjection Start,End;
            if (!FOGRealityGraphService(Store).ResolveLocationRealityTime(Territory.RootLocationId,Domain.HeartLostWorldTick,Reality,Time,Error) ||
                !FOGWorldTimeService(Store).ProjectCanonicalTick(Time,Domain.HeartLostWorldTick,Start,Error) ||
                !FOGWorldTimeService(Store).ProjectCanonicalTick(Time,Tick,End,Error)) return false;
            if (End.LocalTick<Start.LocalTick || static_cast<uint64>(End.LocalTick)-static_cast<uint64>(Start.LocalTick)>static_cast<uint64>(MAX_int64))
            { Error=TEXT("Lost-heart local age exceeds exact stored representation."); return false; }
            PutInteger(State,TEXT("heart_lost_elapsed_local_ticks"),static_cast<int64>(static_cast<uint64>(End.LocalTick)-static_cast<uint64>(Start.LocalTick)));
        }
    }
    TSharedPtr<FJsonObject> Geography;
    if (!Load(Store,StableId(TEXT("territory_geometry"),Core.TerritoryId.ToString()),TEXT("territory_geometry"),Found,Geography,Error)) return false;
    if (Found) Facts->SetObjectField(TEXT("geography"),Geography);
    return true;
}

bool Controls(IOGWorldStore& Store,const FOGEntityId& Actor,const FOGDomainCoreRecord& Core,int64 Tick,bool& Out,FString& Error)
{
    Out=false; FOGTerritoryEffectiveControlResult Control;
    if (!FOGTerritoryControlService(Store).EvaluateEffectiveControl(Core.TerritoryId,Tick,Control,Error)) return false;
    if (Control.EffectiveRulerIds.Contains(Actor) && Core.ControllerRulerId==Actor) { Out=true; return true; }
    if (!Core.ControllerRulerId.IsValid() || !Control.EffectiveRulerIds.Contains(Core.ControllerRulerId)) return true;
    return FOGSovereigntyService(Store).HasDelegatedPermission(Actor,Core.ControllerRulerId,Core.TerritoryId,TEXT("domain"),Tick,Out,Error);
}

void WriteReferences(const TArray<FOGDefinitionReference>& References,TArray<TSharedPtr<FJsonValue>>& Out)
{
    for (const auto& Ref:References)
    {
        auto Entry=MakeShared<FJsonObject>(); Entry->SetStringField(TEXT("system"),Ref.System.ToString());
        Entry->SetStringField(TEXT("id"),Ref.Id.ToString()); Entry->SetNumberField(TEXT("minimum_version"),Ref.MinimumVersion);
        Out.Add(MakeShared<FJsonValueObject>(Entry));
    }
}

bool ApplyConcepts(IOGWorldStore& Store,FOGDomainCoreRecord& Core,const TArray<FOGDomainConceptChange>& Changes,
    const FOGContentId& Rule,int64 Tick,FString& Error)
{
    TArray<FOGDomainCoreConceptRecord> Existing;
    if (!Store.ListDomainCoreConcepts(Core.CoreId,Existing,Error)) return false;
    for (const auto& Change:Changes)
    {
        FOGDomainCoreConceptRecord Concept; bool Retained=false;
        for (const auto& Prior:Existing) if (Prior.ConceptId==Change.ConceptId) { Concept=Prior; Retained=true; break; }
        Concept.CoreId=Core.CoreId; Concept.ConceptId=Change.ConceptId; Concept.Grade=Change.Grade;
        if (!Retained) Concept.OriginSourceCoreId=Core.CoreId;
        if (Rule.IsValid()) Concept.SynthesisRuleId=Rule;
        TSharedPtr<FJsonObject> State; if (!Read(Change.PropertiesJson,State,Error)) return false;
        State->SetStringField(TEXT("state"),Change.State.ToString()); PutInteger(State,TEXT("updated_world_tick"),Tick);
        TArray<TSharedPtr<FJsonValue>> Abilities; WriteReferences(Change.Abilities,Abilities); State->SetArrayField(TEXT("abilities"),Abilities);
        if (Retained)
        {
            TSharedPtr<FJsonObject> Before; if (!Read(Concept.StateJson,Before,Error)) return false;
            State->SetObjectField(TEXT("previous"),Before);
        }
        Concept.StateJson=Write(State);
        if (!Store.UpsertDomainCoreConcept(Concept,Error)) return false;
        Core.Aspects.RemoveAll([&](const auto& Aspect){ return Aspect.AspectId==Change.ConceptId; });
        if (Change.State!=TEXT("lost")) { FOGDomainCoreAspect Aspect; Aspect.AspectId=Change.ConceptId; Aspect.Grade=Change.Grade; Core.Aspects.Add(Aspect); }
    }
    return true;
}

bool MergeConditions(const FString& Json,const TSharedPtr<FJsonObject>& Runtime,FString& Error)
{
    TSharedPtr<FJsonObject> Changes; if (!Read(Json,Changes,Error)) return false;
    auto Conditions=Child(Runtime,TEXT("conditions"));
    for (const auto& Pair:Changes->Values) Conditions->SetField(Pair.Key,Pair.Value);
    return true;
}

bool Flag(const TSharedPtr<FJsonObject>& Runtime,const TCHAR* Key)
{ bool Value=false; Child(Runtime,TEXT("conditions"))->TryGetBoolField(Key,Value); return Value; }

bool ReserveWouldAccrue(IOGWorldStore& Store,const FOGTerritoryRecord& Territory,const UOGDomainProfileDefinition& Profile,
    const TSharedPtr<FJsonObject>& Runtime,int64 Tick,bool& Out,FString& Error)
{
    Out=false;
    int64 LastTick=0,LastLocal=0,Carry=0;
    if (!Integer(Runtime,TEXT("last_world_tick"),LastTick) || LastTick>Tick ||
        !Integer(Runtime,TEXT("last_local_tick"),LastLocal) || !Integer(Runtime,TEXT("reserve_remainder"),Carry) || Carry<0)
    { Error=TEXT("The Domain resource chronology is malformed."); return false; }
    bool WasEligible=false; Runtime->TryGetBoolField(TEXT("generation_eligible"),WasEligible);
    if (!WasEligible || Profile.ReservePerInterval<=0 || Profile.ReserveIntervalLocalTicks<=0) return true;
    FOGEntityId Time;
    if (!Id(Runtime,TEXT("time_domain_id"),Time,false))
    { Error=TEXT("Invalid Domain time ownership."); return false; }
    if (!Time.IsValid())
    {
        FOGEntityId Reality;
        if (!FOGRealityGraphService(Store).ResolveLocationRealityTime(Territory.RootLocationId,Tick,Reality,Time,Error)) return false;
    }
    FOGLocalTimeProjection End;
    if (!FOGWorldTimeService(Store).ProjectCanonicalTick(Time,Tick,End,Error)) return false;
    if (End.LocalTick<LastLocal)
    { Error=TEXT("Domain Reserve cannot accrue across a backwards local chronology."); return false; }
    const uint64 Interval=static_cast<uint64>(Profile.ReserveIntervalLocalTicks);
    const uint64 RetainedCarry=static_cast<uint64>(Carry);
    const uint64 Elapsed=static_cast<uint64>(End.LocalTick)-static_cast<uint64>(LastLocal);
    Out=RetainedCarry>=Interval || Elapsed>=Interval-RetainedCarry;
    return true;
}

bool Accrue(IOGWorldStore& Store,const FOGDomainCoreRecord& Core,const FOGTerritoryRecord& Territory,
    UOGDomainProfileDefinition& Profile,const TSharedPtr<FJsonObject>& Runtime,int64 Tick,
    FOGOptionalPackageHost* Host,FString& Error)
{
    TSharedPtr<FJsonObject> DefinitionProvenance;
    if (!FOGStrategicRuleExecution::CaptureDefinitionProvenance(Store,Profile,Host,DefinitionProvenance,Error)) return false;
    Runtime->SetObjectField(TEXT("provenance"),DefinitionProvenance);
    int64 LastTick=0,LastLocal=0,Debt=0,Carry=0;
    if (!Integer(Runtime,TEXT("last_world_tick"),LastTick) || !Integer(Runtime,TEXT("last_local_tick"),LastLocal) ||
        !Integer(Runtime,TEXT("reserve_debt"),Debt) || !Integer(Runtime,TEXT("reserve_remainder"),Carry) ||
        LastTick>Tick || Debt<0 || Carry<0)
    { Error=TEXT("The Domain resource chronology is malformed."); return false; }
    FOGEntityId Reality,CurrentTime,RetainedTime;
    if (!FOGRealityGraphService(Store).ResolveLocationRealityTime(Territory.RootLocationId,Tick,Reality,CurrentTime,Error)) return false;
    if (!Id(Runtime,TEXT("time_domain_id"),RetainedTime,false)) { Error=TEXT("Invalid Domain time ownership."); return false; }
    if (!RetainedTime.IsValid()) RetainedTime=CurrentTime;
    FOGLocalTimeProjection End,Current;
    if (!FOGWorldTimeService(Store).ProjectCanonicalTick(RetainedTime,Tick,End,Error) ||
        !FOGWorldTimeService(Store).ProjectCanonicalTick(CurrentTime,Tick,Current,Error)) return false;
    if (End.LocalTick<LastLocal) { Error=TEXT("Domain Reserve cannot accrue across a backwards local chronology."); return false; }
    bool WasEligible=false; Runtime->TryGetBoolField(TEXT("generation_eligible"),WasEligible);
    int64 Generated=0;
    if (WasEligible && Profile.ReservePerInterval>0 && Profile.ReserveIntervalLocalTicks>0)
    {
        const uint64 Interval=static_cast<uint64>(Profile.ReserveIntervalLocalTicks);
        const uint64 Elapsed=static_cast<uint64>(End.LocalTick)-static_cast<uint64>(LastLocal);
        uint64 Periods=Elapsed/Interval; const uint64 Remainder=Elapsed%Interval+static_cast<uint64>(Carry);
        if (Periods>MAX_uint64-Remainder/Interval) { Error=TEXT("Domain Reserve elapsed interval count cannot be represented."); return false; }
        Periods+=Remainder/Interval; Carry=static_cast<int64>(Remainder%Interval);
        if (Periods>static_cast<uint64>(MAX_int64/Profile.ReservePerInterval))
        { Error=TEXT("Domain Reserve generation exceeds exact resource storage."); return false; }
        Generated=static_cast<int64>(Periods)*Profile.ReservePerInterval;
        if (Generated>0)
        {
            bool Found=false; int64 Balance=0;
            if (!Store.TryReadResourceBalance(Core.CoreId,Profile.ReserveResourceId,Found,Balance,Error,Tick)) return false;
            const int64 Recovery=FMath::Min(Debt,Generated); Debt-=Recovery;
            if (Balance>MAX_int64-(Generated-Recovery)) { Error=TEXT("Domain Reserve storage cannot represent this accrual."); return false; }
            Balance+=Generated-Recovery;
            if (!Store.SetResourceBalance(Core.CoreId,Profile.ReserveResourceId,Balance,Error,Tick)) return false;
            if (Debt==0 && Balance>0) Child(Runtime,TEXT("conditions"))->SetBoolField(TEXT("exhausted"),false);
            auto Payload=MakeShared<FJsonObject>(); PutInteger(Payload,TEXT("generated"),Generated); PutInteger(Payload,TEXT("debt_recovered"),Recovery);
            Payload->SetObjectField(TEXT("definition_provenance"),DefinitionProvenance);
            PutInteger(Payload,TEXT("from_world_tick"),LastTick); PutInteger(Payload,TEXT("to_world_tick"),Tick);
            if (!Emit(Store,StableId(TEXT("domain_reserve_accrual"),Core.CoreId.ToString()+TEXT(":")+FString::Printf(TEXT("%lld:%lld"),(long long)LastTick,(long long)Tick)),
                TEXT("domain.reserve_accrued"),Core.CoreId,Tick,Payload,{Core.TerritoryId,Core.ControllerRulerId},Error)) return false;
        }
    }
    FOGStrategicRuleContext Context; Context.ActorId=Core.ControllerRulerId.IsValid()?Core.ControllerRulerId:Core.CoreId;
    Context.SubjectId=Core.CoreId; Context.TerritoryId=Core.TerritoryId; Context.LocationId=Territory.RootLocationId; Context.WorldTick=Tick; Context.PackageHost=Host;
    if (!BuildCoreFacts(Store,Core,Territory,Runtime,Tick,Context.Facts,Error)) return false;
    bool Eligible=false;
    if (Profile.ReservePerInterval>0 && Core.Lifecycle==EOGDomainCoreLifecycle::Awakened && Core.CurrentDurability.GetSign()>0 &&
        !Flag(Runtime,TEXT("sealed")) && !Flag(Runtime,TEXT("suppressed")) &&
        !FOGStrategicRuleExecution::Evaluate(Store,Profile.ReserveEligibilityJson,Context,Eligible,Error)) return false;
    Runtime->SetBoolField(TEXT("generation_eligible"),Eligible);
    Runtime->SetNumberField(TEXT("requested_loss_bps"),Profile.RequestedIrreversibleLossBps);
    Runtime->SetNumberField(TEXT("maximum_loss_bps"),Profile.MaximumOfflineLossBps);
    Runtime->SetBoolField(TEXT("protected_collapse"),Profile.bProtectedCatastrophicCollapse);
    bool CausallyLocked=false;
    if (!FOGStrategicRuleExecution::Evaluate(Store,Profile.CausallyLockedPredicateJson,Context,CausallyLocked,Error)) return false;
    Runtime->SetBoolField(TEXT("causally_locked"),CausallyLocked);
    PutInteger(Runtime,TEXT("reserve_debt"),Debt); PutInteger(Runtime,TEXT("reserve_remainder"),Carry);
    PutInteger(Runtime,TEXT("last_world_tick"),Tick); PutInteger(Runtime,TEXT("last_local_tick"),Current.LocalTick);
    Runtime->SetStringField(TEXT("time_domain_id"),CurrentTime.ToString());
    return Save(Store,CoreRuntimeId(Core.CoreId),TEXT("domain_core_runtime"),Tick,Runtime,Error);
}
}

bool FOGDomainCoreService::Crystallize(const FOGEntityId& RulerId,const FOGEntityId& TerritoryId,
    const FOGContentId& ProfileId,const FOGEntityId& RequestId,int64 WorldTick,FOGEntityId& OutCoreId,
    FString& OutError,FOGOptionalPackageHost* Host)
{
    OutCoreId={}; FTransaction Transaction(Store,OutError); if (!Transaction) return false;
    auto Payload=MakeShared<FJsonObject>(); Payload->SetStringField(TEXT("ruler_id"),RulerId.ToString()); Payload->SetStringField(TEXT("territory_id"),TerritoryId.ToString());
    Payload->SetStringField(TEXT("profile_id"),ProfileId.ToString()); const auto CoreId=StableId(TEXT("domain_genesis"),RequestId.ToString());
    Payload->SetStringField(TEXT("core_id"),CoreId.ToString()); bool Replayed=false;
    if (!Receipt(Store,RequestId,TEXT("domain_core.crystallized"),TerritoryId,WorldTick,Payload,Replayed,OutError)) return false;
    if (Replayed) { OutCoreId=CoreId; return Transaction.Commit(); }
    auto* Library=UOGDefinitionLibrary::Get(); auto* Profile=Library?Cast<UOGDomainProfileDefinition>(Library->Resolve(UOGDomainProfileDefinition::SystemId(),ProfileId)):nullptr;
    if (!Profile || !Profile->ValidateDefinition(OutError)) { if (OutError.IsEmpty()) OutError=TEXT("Core genesis requires an installed authored Domain profile."); return false; }
    bool Found=false; FOGTerritoryRecord Territory;
    if (!Store.TryReadTerritory(TerritoryId,Found,Territory,OutError) || !Found) { if (OutError.IsEmpty()) OutError=TEXT("Ordinary Territory must precede Domain genesis."); return false; }
    FOGTerritoryEffectiveControlResult Control;
    if (!FOGTerritoryControlService(Store).EvaluateEffectiveControl(TerritoryId,WorldTick,Control,OutError)) return false;
    if (!Control.EffectiveRulerIds.Contains(RulerId)) { OutError=TEXT("Core genesis requires genuine sovereign control."); return false; }
    FOGTerritoryDomainStateRecord Domain;
    if (!Store.TryReadTerritoryDomainState(TerritoryId,Found,Domain,OutError)) return false;
    if (Found && (Domain.ActiveCoreId.IsValid() || Domain.bHasHeartLostWorldTick || Domain.DomainState==TEXT("ruined") || Domain.DomainState==TEXT("reconstituting")))
    { OutError=TEXT("A lost Domain heart requires exceptional reconstitution, not ordinary genesis."); return false; }
    TArray<FOGEntityId> CoreIds;
    if (!Store.ListEntityIdsByKind(TEXT("domain_core"),CoreIds,OutError)) return false;
    for (const auto& ExistingId:CoreIds)
    {
        FOGDomainCoreRecord Existing;
        if (!Store.TryReadDomainCore(ExistingId,Found,Existing,OutError)) return false;
        if (Found && Existing.TerritoryId==TerritoryId && Existing.Lifecycle!=EOGDomainCoreLifecycle::Absorbed && Existing.CurrentDurability.GetSign()>0)
        { OutError=TEXT("This Territory already retains a living or crystallizing Core."); return false; }
    }
    FOGStrategicRuleContext Context; Context.ActorId=RulerId; Context.SubjectId=TerritoryId; Context.TerritoryId=TerritoryId;
    Context.LocationId=Territory.RootLocationId; Context.WorldTick=WorldTick; Context.PackageHost=Host;
    if (!FOGSovereigntyService(Store).BuildFacts(RulerId,WorldTick,Context.Facts,OutError)) return false;
    bool Eligible=false;
    if (!FOGStrategicRuleExecution::Evaluate(Store,Profile->GenesisEligibilityJson,Context,Eligible,OutError)) return false;
    if (!Eligible) { OutError=TEXT("The Territory has not achieved its authored Core genesis conditions."); return false; }
    int64 Local=0; if (!LocalTick(Store,Territory,WorldTick,Local,OutError)) return false;
    FOGDomainCoreRecord Core; Core.CoreId=CoreId; Core.TerritoryId=TerritoryId; Core.ControllerRulerId=RulerId;
    Core.Lifecycle=EOGDomainCoreLifecycle::Dormant; Core.MaxDurability=Profile->InitialMaximumDurability; Core.CurrentDurability=Core.MaxDurability;
    Core.CreatedWorldTick=WorldTick;
    if (!Store.UpsertDomainCore(Core,WorldTick,OutError) || !ApplyConcepts(Store,Core,Profile->InnateConcepts,ProfileId,WorldTick,OutError) ||
        !Store.UpsertDomainCore(Core,WorldTick,OutError)) return false;
    auto Runtime=MakeShared<FJsonObject>(); Runtime->SetStringField(TEXT("core_id"),CoreId.ToString()); Runtime->SetStringField(TEXT("profile_id"),ProfileId.ToString());
    PutInteger(Runtime,TEXT("last_world_tick"),WorldTick); PutInteger(Runtime,TEXT("last_local_tick"),Local);
    PutInteger(Runtime,TEXT("created_local_tick"),Local);
    PutInteger(Runtime,TEXT("reserve_remainder"),0); PutInteger(Runtime,TEXT("reserve_debt"),0); Runtime->SetBoolField(TEXT("generation_eligible"),false);
    if (!Accrue(Store,Core,Territory,*Profile,Runtime,WorldTick,Host,OutError)) return false;
    Payload->SetObjectField(TEXT("definition_provenance"),Child(Runtime,TEXT("provenance")));
    if (!Save(Store,CoreRuntimeId(CoreId),TEXT("domain_core_runtime"),WorldTick,Runtime,OutError) ||
        !Emit(Store,RequestId,TEXT("domain_core.crystallized"),TerritoryId,WorldTick,Payload,{RulerId,CoreId},OutError)) return false;
    OutCoreId=CoreId; return Transaction.Commit();
}

bool FOGDomainCoreService::ExecuteOperation(const FOGEntityId& RulerId,const FOGEntityId& CoreId,
    const FOGContentId& OperationId,const FOGEntityId& TargetId,const FOGEntityId& RequestId,int64 WorldTick,
    FString& OutError,FOGOptionalPackageHost* Host)
{
    return ExecuteOperationInternal(RulerId,CoreId,OperationId,TargetId,RequestId,WorldTick,false,OutError,Host);
}

bool FOGDomainCoreService::ReadConstructionContext(const FOGDomainConceptConstructionRequest& Request,int64 WorldTick,
    UOGDomainProfileDefinition*& OutProfile,FOGDomainOperationRule& OutOperation,FOGStrategicRuleContext& OutContext,
    bool& bEligible,FString& Reason,FString& OutError,FOGOptionalPackageHost* Host)
{
    OutProfile=nullptr; OutOperation={}; OutContext={}; bEligible=false; Reason.Reset();
    if (!Request.ActorId.IsValid() || !Request.CoreId.IsValid() || !Request.OperationId.IsValid() || WorldTick<0)
    { OutError=TEXT("Concept construction review requires actual actor, Core and operation identities."); return false; }
    FOGDomainCoreRecord Core; FOGTerritoryRecord Territory; TSharedPtr<FJsonObject> Runtime;
    if (!ReadCore(Store,Request.CoreId,WorldTick,Core,Territory,Runtime,OutProfile,OutError)) return false;
    bool Authorized=false;
    if (!Controls(Store,Request.ActorId,Core,WorldTick,Authorized,OutError)) return false;
    if (!Authorized) { OutError=TEXT("Concept construction is outside the actor's current effective or delegated Domain Authority."); return false; }
    const auto* Operation=OutProfile->Operations.FindByPredicate([&](const auto& Value){return Value.OperationId==Request.OperationId;});
    if (!Operation || !Operation->ConceptSynthesis.Id.IsValid() || Operation->Kind!=EOGDomainOperationKind::TransformConcept || Operation->bAutonomous)
    { OutError=TEXT("The actual Core operation does not authorize an explicit Concept construction."); return false; }
    OutOperation=*Operation;
    const auto Unavailable=[&](const FString& Text){Reason=Text; return true;};
    if (Core.Lifecycle==EOGDomainCoreLifecycle::Absorbed || Core.Lifecycle==EOGDomainCoreLifecycle::Broken)
        return Unavailable(TEXT("The current Core lifecycle cannot perform Concept construction."));
    TOptional<int64> Ready;
    if (!OperationDeadline(Store,Territory,Core.CreatedWorldTick,Runtime,*Operation,false,Ready,OutError)) return false;
    if (Ready.IsSet() && Ready.GetValue()>WorldTick) return Unavailable(TEXT("The actual operation is still recovering on its canonical local clock."));
    bool ReserveDue=false;
    if (!ReserveWouldAccrue(Store,Territory,*OutProfile,Runtime,WorldTick,ReserveDue,OutError)) return false;
    if (ReserveDue) return Unavailable(TEXT("The Core has actual Reserve accrual still to settle before an exact read-only construction review."));
    OutContext.ActorId=Request.ActorId; OutContext.SubjectId=Request.CoreId; OutContext.TargetId=Request.TargetId;
    OutContext.TerritoryId=Core.TerritoryId; OutContext.LocationId=Territory.RootLocationId; OutContext.WorldTick=WorldTick; OutContext.PackageHost=Host;
    OutContext.Evidence=MakeShared<FJsonObject>();
    if (!BuildCoreFacts(Store,Core,Territory,Runtime,WorldTick,OutContext.Facts,OutError)) return false;
    bool HasProject=false; FOGProjectRecord Project;
    if (!AddProjectTargetFacts(Store,Request.TargetId,OutContext.Facts,Project,HasProject,OutError) ||
        !FOGStrategicRuleExecution::Evaluate(Store,Operation->EligibilityJson,OutContext,bEligible,OutError)) return false;
    if (!bEligible) return Unavailable(TEXT("The current Domain operation prerequisites are not established."));
    bEligible=false; TMap<FOGContentId,int64> Costs;
    for (const auto& Cost:Operation->ActorCosts)
    {
        if (Cost.Amount<0 || !Cost.ResourceId.IsValid() || Costs.FindRef(Cost.ResourceId)>MAX_int64-Cost.Amount)
        { OutError=TEXT("The exact source-owned construction cost cannot be represented."); return false; }
        Costs.FindOrAdd(Cost.ResourceId)+=Cost.Amount;
    }
    bool Found=false;
    for (const auto& Cost:Costs)
    {
        int64 Balance=0;
        if (!Store.TryReadResourceBalance(Request.ActorId,Cost.Key,Found,Balance,OutError,WorldTick)) return false;
        if (Balance<Cost.Value) return Unavailable(TEXT("The actor does not currently have the exact construction resources."));
    }
    int64 Reserve=0,Debt=0;
    if (!Integer(Runtime,TEXT("reserve_debt"),Debt) || Debt<0) return false;
    if (Operation->ReserveCost>0)
    {
        if (!Store.TryReadResourceBalance(Core.CoreId,OutProfile->ReserveResourceId,Found,Reserve,OutError,WorldTick)) return false;
        const int64 Deficit=Operation->ReserveCost>Reserve?Operation->ReserveCost-Reserve:0;
        if (Deficit>0 && !Operation->bAllowOverdraw) return Unavailable(TEXT("The Core does not currently have the source-owned Reserve cost."));
        if (Debt>MAX_int64-Deficit) { OutError=TEXT("The construction overdraw cannot be represented exactly."); return false; }
    }
    bEligible=true; return true;
}

bool FOGDomainCoreService::ExecuteConceptConstruction(const FOGDomainConceptConstructionRequest& Request,int64 WorldTick,
    FOGContentId& OutConcept,FString& OutError,FOGOptionalPackageHost* Host)
{
    OutConcept={};
    return ExecuteOperationInternal(Request.ActorId,Request.CoreId,Request.OperationId,Request.TargetId,Request.RequestId,
        WorldTick,false,OutError,Host,&Request,&OutConcept);
}

bool FOGDomainCoreService::ExecuteOperationInternal(const FOGEntityId& RulerId,const FOGEntityId& CoreId,
    const FOGContentId& OperationId,const FOGEntityId& TargetId,const FOGEntityId& RequestId,int64 WorldTick,
    bool bAutonomous,FString& OutError,FOGOptionalPackageHost* Host,
    const FOGDomainConceptConstructionRequest* Construction,FOGContentId* OutConcept)
{
    FTransaction Transaction(Store,OutError); if (!Transaction) return false;
    auto Payload=MakeShared<FJsonObject>(); Payload->SetStringField(TEXT("ruler_id"),RulerId.ToString()); Payload->SetStringField(TEXT("core_id"),CoreId.ToString());
    Payload->SetStringField(TEXT("operation_id"),OperationId.ToString()); Payload->SetStringField(TEXT("target_id"),TargetId.ToString());
    bool Replayed=false;
    if (Construction)
    {
        if (!RequestId.IsValid() || !RulerId.IsValid() || !CoreId.IsValid() || WorldTick<0 || bAutonomous)
        { OutError=TEXT("Concept construction requires a persistent explicit request and canonical actor chronology."); return false; }
        Payload->SetObjectField(TEXT("construction_request"),FOGDomainConceptSynthesisService::SerializeRequest(*Construction));
        bool Found=false; FOGWorldEvent PreviousEvent;
        if (!Store.TryReadWorldEvent(RequestId,Found,PreviousEvent,OutError)) return false;
        if (Found)
        {
            TSharedPtr<FJsonObject> Previous; const TSharedPtr<FJsonObject>* Proof=nullptr;
            FString Concept,ProofConcept,Schema; FOGEntityId ProofReceipt; int64 ProofTick=-1;
            if (!Read(PreviousEvent.PayloadJson,Previous,OutError) || !Previous->TryGetStringField(TEXT("result_concept_id"),Concept) ||
                !FOGContentId(Concept).IsValid() || !Previous->TryGetObjectField(TEXT("concept_construction"),Proof) ||
                !(*Proof)->TryGetStringField(TEXT("schema"),Schema) || Schema!=TEXT("noworld.domain_concept_construction.v1") ||
                !(*Proof)->TryGetStringField(TEXT("concept_id"),ProofConcept) || ProofConcept!=Concept ||
                !Id(*Proof,TEXT("receipt_id"),ProofReceipt) || ProofReceipt!=RequestId ||
                !Integer(*Proof,TEXT("world_tick"),ProofTick) || ProofTick<0 || ProofTick!=PreviousEvent.WorldTick)
            { if (OutError.IsEmpty()) OutError=TEXT("The reused construction request has no original Concept result."); return false; }
            Previous->RemoveField(TEXT("definition_provenance")); Previous->RemoveField(TEXT("concept_construction")); Previous->RemoveField(TEXT("result_concept_id"));
            if (PreviousEvent.EventType!=TEXT("domain_core.operation_resolved") || PreviousEvent.PrimaryEntity!=CoreId ||
                PreviousEvent.WorldTick>WorldTick || Write(Previous)!=Write(Payload))
            { OutError=TEXT("The construction request identity already belongs to a different canonical intent."); return false; }
            if (OutConcept) *OutConcept=FOGContentId(Concept); Replayed=true;
        }
    }
    else if (!Receipt(Store,RequestId,TEXT("domain_core.operation_resolved"),CoreId,WorldTick,Payload,Replayed,OutError)) return false;
    if (Replayed) return Transaction.Commit();
    FOGDomainCoreRecord Core; FOGTerritoryRecord Territory; TSharedPtr<FJsonObject> Runtime; UOGDomainProfileDefinition* Profile=nullptr;
    if (!ReadCore(Store,CoreId,WorldTick,Core,Territory,Runtime,Profile,OutError)) return false;
    if (!Accrue(Store,Core,Territory,*Profile,Runtime,WorldTick,Host,OutError)) return false;
    Payload->SetObjectField(TEXT("definition_provenance"),Child(Runtime,TEXT("provenance")));
    const FOGDomainOperationRule* Op=Profile->Operations.FindByPredicate([&](const auto& Value){ return Value.OperationId==OperationId; });
    if (!Op) { OutError=TEXT("The Core profile does not own this Domain operation."); return false; }
    if (Op->ConceptSynthesis.Id.IsValid()!=(Construction!=nullptr))
    { OutError=TEXT("This Core operation requires its exact source-owned Concept construction intent and explicit inputs."); return false; }
    if (bAutonomous && !Op->bAutonomous) { OutError=TEXT("This operation is not an authored autonomous Core behavior."); return false; }
    if (Core.Lifecycle==EOGDomainCoreLifecycle::Absorbed)
    { OutError=TEXT("An absorbed Core is retained history and cannot execute independent powers."); return false; }
    if (Core.Lifecycle==EOGDomainCoreLifecycle::Broken && Op->Kind!=EOGDomainOperationKind::Reconstitute)
    { OutError=TEXT("A Broken heart requires its exceptional reconstitution operation."); return false; }
    if (!bAutonomous || Op->Kind==EOGDomainOperationKind::Capture || Op->Kind==EOGDomainOperationKind::Reconstitute)
    {
        bool Authorized=false;
        if (Op->Kind==EOGDomainOperationKind::Capture || Op->Kind==EOGDomainOperationKind::Reconstitute)
        {
            if (!FOGTerritoryControlService(Store).HasSecuredControlAtLocation(Territory.RootLocationId,RulerId,Core.TerritoryId,WorldTick,Authorized,OutError)) return false;
        }
        else if (!Controls(Store,RulerId,Core,WorldTick,Authorized,OutError)) return false;
        if (!Authorized) { OutError=TEXT("The Domain command lacks effective or delegated sovereign Authority."); return false; }
    }
    int64 Local=0; if (!LocalTick(Store,Territory,WorldTick,Local,OutError)) return false;
    auto Operations=Child(Runtime,TEXT("operations")); TOptional<int64> Ready;
    if (!OperationDeadline(Store,Territory,Core.CreatedWorldTick,Runtime,*Op,false,Ready,OutError)) return false;
    if (Ready.IsSet() && Ready.GetValue()>WorldTick)
    { OutError=TEXT("The Domain operation has not completed its authored local recovery interval."); return false; }
    FOGStrategicRuleContext Context; Context.ActorId=RulerId.IsValid()?RulerId:CoreId; Context.SubjectId=CoreId; Context.TargetId=TargetId;
    Context.TerritoryId=Core.TerritoryId; Context.LocationId=Territory.RootLocationId; Context.WorldTick=WorldTick; Context.PackageHost=Host;
    if (Construction) Context.Evidence=MakeShared<FJsonObject>();
    if (!BuildCoreFacts(Store,Core,Territory,Runtime,WorldTick,Context.Facts,OutError)) return false;
    bool HasTargetProject=false; FOGProjectRecord TargetProject;
    if (!AddProjectTargetFacts(Store,TargetId,Context.Facts,TargetProject,HasTargetProject,OutError)) return false;
    bool Eligible=false;
    if (!FOGStrategicRuleExecution::Evaluate(Store,Op->EligibilityJson,Context,Eligible,OutError)) return false;
    if (!Eligible) { OutError=TEXT("The Domain operation's authored capability, condition or infrastructure requirements are not satisfied."); return false; }
    FOGDomainConceptConstruction Compiled;
    if (Construction)
    {
        if (!FOGDomainConceptSynthesisService::Compile(Store,Host,*Construction,*Profile,*Op,Context,nullptr,Compiled,OutError)) return false;
        if (!Compiled.bQualified) { OutError=Compiled.Reason; return false; }
        Compiled.Proof->SetStringField(TEXT("receipt_id"),RequestId.ToString()); PutInteger(Compiled.Proof,TEXT("world_tick"),WorldTick);
        TSharedPtr<FJsonObject> Properties; if (!Read(Compiled.ResultConcept.PropertiesJson,Properties,OutError)) return false;
        auto Marker=Child(Properties,TEXT("constructed_power")); Marker->SetStringField(TEXT("receipt_id"),RequestId.ToString()); PutInteger(Marker,TEXT("world_tick"),WorldTick);
        Compiled.ResultConcept.PropertiesJson=Write(Properties);
        Payload->SetObjectField(TEXT("concept_construction"),Compiled.Proof);
        Payload->SetStringField(TEXT("result_concept_id"),Compiled.ResultConcept.ConceptId.ToString());
    }
    if (!Spend(Store,Context.ActorId,Op->ActorCosts,WorldTick,OutError)) return false;
    int64 Balance=0,Debt=0; bool Found=false;
    if (!Integer(Runtime,TEXT("reserve_debt"),Debt) || Debt<0) { OutError=TEXT("Invalid retained Domain Reserve debt."); return false; }
    if (Op->ReserveCost>0)
    {
        if (!Store.TryReadResourceBalance(CoreId,Profile->ReserveResourceId,Found,Balance,OutError,WorldTick)) return false;
        const int64 Deficit=Op->ReserveCost>Balance?Op->ReserveCost-Balance:0;
        if (Deficit>0 && !Op->bAllowOverdraw) { OutError=TEXT("The Domain lacks its authored Reserve cost."); return false; }
        if (Debt>MAX_int64-Deficit) { OutError=TEXT("Domain overdraw exceeds persistent numerical representation."); return false; }
        Debt+=Deficit;
        if (!Store.SetResourceBalance(CoreId,Profile->ReserveResourceId,FMath::Max<int64>(0,Balance-Op->ReserveCost),OutError,WorldTick)) return false;
        PutInteger(Runtime,TEXT("reserve_debt"),Debt);
        if (Deficit>0)
        {
            Child(Runtime,TEXT("conditions"))->SetBoolField(TEXT("exhausted"),true);
            if (!MergeConditions(Op->OverdrawStateJson,Runtime,OutError)) return false;
            if (Op->OverdrawDamage.GetSign()>0)
            {
                if (!ApplyCoreDurabilityDamage(CoreId,Op->OverdrawDamage,WorldTick,OutError) || !Store.TryReadDomainCore(CoreId,Found,Core,OutError)) return false;
            }
        }
    }
    auto Conditions=Child(Runtime,TEXT("conditions"));
    switch (Op->Kind)
    {
    case EOGDomainOperationKind::Awaken:
        if (Core.Lifecycle!=EOGDomainCoreLifecycle::Dormant || Core.CurrentDurability.GetSign()<=0)
        { OutError=TEXT("Only an intact crystallized Core can awaken."); return false; }
        Core.Lifecycle=EOGDomainCoreLifecycle::Awakened;
        break;
    case EOGDomainOperationKind::Suppress: Conditions->SetBoolField(TEXT("suppressed"),true); break;
    case EOGDomainOperationKind::Seal: Conditions->SetBoolField(TEXT("sealed"),true); break;
    case EOGDomainOperationKind::Isolate: Conditions->SetBoolField(TEXT("isolated"),true); break;
    case EOGDomainOperationKind::Corrupt: Conditions->SetBoolField(TEXT("corrupted"),true); break;
    case EOGDomainOperationKind::Destabilize: Conditions->SetBoolField(TEXT("unstable"),true); break;
    case EOGDomainOperationKind::Destroy:
        if (Core.CurrentDurability.GetSign()>0 &&
            (!ApplyCoreDurabilityDamage(CoreId,Core.CurrentDurability,WorldTick,OutError) || !Store.TryReadDomainCore(CoreId,Found,Core,OutError))) return false;
        break;
    case EOGDomainOperationKind::Capture:
        if (!CaptureIntactCore(CoreId,RulerId,WorldTick,OutError) || !Store.TryReadDomainCore(CoreId,Found,Core,OutError)) return false;
        break;
    case EOGDomainOperationKind::Reconstitute:
    {
        FOGProjectRecord Project;
        if (!Store.TryReadProject(TargetId,Found,Project,OutError)) return false;
        if (!Found || Project.Status!=EOGProjectStatus::Completed || Project.LocationId!=Territory.RootLocationId ||
            Project.ResolveWorldTick>WorldTick || Op->DurabilityChange.GetSign()<=0)
        { OutError=TEXT("Exceptional heart recovery requires its completed local Project and authored restored durability."); return false; }
        FOGTerritoryDomainStateRecord Domain;
        if (!Store.TryReadTerritoryDomainState(Core.TerritoryId,Found,Domain,OutError)) return false;
        if (!Found || !Domain.bHasHeartLostWorldTick || Domain.ActiveCoreId.IsValid())
        { OutError=TEXT("This Domain has no lost heart to reconstitute."); return false; }
        Domain.DomainState=TEXT("reconstituting"); Domain.ReconstitutionProjectId=TargetId;
        if (!Store.UpsertTerritoryDomainState(Domain,OutError)) return false;
        Core.Lifecycle=EOGDomainCoreLifecycle::Awakened; Core.ControllerRulerId=RulerId;
        break;
    }
    case EOGDomainOperationKind::ActivatePower:
    case EOGDomainOperationKind::DeactivatePower:
    {
        auto Powers=Child(Runtime,TEXT("active_powers"));
        if (Op->Kind==EOGDomainOperationKind::ActivatePower)
        {
            TArray<TSharedPtr<FJsonValue>> Values; WriteReferences(Op->Powers,Values);
            Powers->SetArrayField(OperationId.ToString(),Values);
        }
        else
        {
            // Deactivation lists exact shared references; it never removes
            // intrinsic character World Manifestation or unrelated abilities.
            for (auto& Pair:Powers->Values)
            {
                TArray<TSharedPtr<FJsonValue>> Values=Pair.Value->AsArray();
                Values.RemoveAll([&](const auto& Value)
                {
                    auto Entry=Value->AsObject(); FString System,IdText;
                    if (!Entry || !Entry->TryGetStringField(TEXT("system"),System) || !Entry->TryGetStringField(TEXT("id"),IdText)) return false;
                    return Op->Powers.ContainsByPredicate([&](const auto& Ref){ return Ref.System==FName(*System) && Ref.Id.ToString()==IdText; });
                });
                Pair.Value=MakeShared<FJsonValueArray>(Values);
            }
        }
        break;
    }
    default: break;
    }
    if (Op->NewMaximumDurability.GetSign()>0) Core.MaxDurability=Op->NewMaximumDurability;
    if (!Op->DurabilityChange.IsZero() && Op->Kind!=EOGDomainOperationKind::Destroy)
    {
        FOGLargeNumber Result;
        if (!FOGLargeNumber::TryAccumulate(Core.CurrentDurability,Op->DurabilityChange,Result))
        { OutError=TEXT("The Domain durability change cannot be represented exactly."); return false; }
        if (Result.GetSign()<=0)
        {
            if (Core.CurrentDurability.GetSign()>0 &&
                (!ApplyCoreDurabilityDamage(CoreId,Core.CurrentDurability,WorldTick,OutError) || !Store.TryReadDomainCore(CoreId,Found,Core,OutError))) return false;
        }
        else if (Core.Lifecycle!=EOGDomainCoreLifecycle::Broken || Op->Kind==EOGDomainOperationKind::Reconstitute)
            Core.CurrentDurability=FOGLargeNumber::Compare(Result,Core.MaxDurability)>0?Core.MaxDurability:Result;
    }
    if (FOGLargeNumber::Compare(Core.CurrentDurability,Core.MaxDurability)>0) Core.CurrentDurability=Core.MaxDurability;
    TArray<FOGDomainConceptChange> Concepts=Construction?Compiled.InputChanges:Op->Concepts;
    if (Construction) Concepts.Add(Compiled.ResultConcept);
    if (!MergeConditions(Op->StateChangesJson,Runtime,OutError) || !ApplyConcepts(Store,Core,Concepts,OperationId,WorldTick,OutError) ||
        !Store.UpsertDomainCore(Core,WorldTick,OutError)) return false;
    // Sentience, Avatars, Incarnations and exceptional extraction refer to the
    // common character/physical identity; no synthetic Core-born NPC is created.
    for (const TCHAR* Field:{TEXT("avatar_entity_id"),TEXT("incarnation_entity_id"),TEXT("extracted_location_id")})
    {
        FOGEntityId Related;
        if (!Id(Conditions,Field,Related,false)) { OutError=TEXT("Domain identity bridge is malformed."); return false; }
        if (Related.IsValid())
        {
            FName Kind; FString State; int64 Revision=0;
            if (!Store.TryReadEntity(Related,Found,Kind,State,Revision,OutError) || !Found)
            { if (OutError.IsEmpty()) OutError=TEXT("Domain identity bridge references an unavailable canonical entity."); return false; }
        }
    }
    if (Op->Kind==EOGDomainOperationKind::Reconstitute)
    { if (!CompleteHeartReconstitution(Core.TerritoryId,CoreId,WorldTick,OutError)) return false; }
    else if (Core.Lifecycle==EOGDomainCoreLifecycle::Awakened)
    { if (!ActivateAwakenedCoreAsHeart(CoreId,WorldTick,OutError)) return false; }
    auto OperationState=MakeShared<FJsonObject>(); PutInteger(OperationState,TEXT("last_local_tick"),Local);
    PutInteger(OperationState,TEXT("last_world_tick"),WorldTick); OperationState->SetStringField(TEXT("receipt_id"),RequestId.ToString());
    Operations->SetObjectField(OperationId.ToString(),OperationState);
    if (!Accrue(Store,Core,Territory,*Profile,Runtime,WorldTick,Host,OutError)) return false;
    if (!Save(Store,CoreRuntimeId(CoreId),TEXT("domain_core_runtime"),WorldTick,Runtime,OutError) ||
        !Emit(Store,RequestId,TEXT("domain_core.operation_resolved"),CoreId,WorldTick,Payload,{Core.TerritoryId,RulerId,TargetId},OutError)) return false;
    if (!Transaction.Commit()) return false;
    if (Construction && OutConcept) *OutConcept=Compiled.ResultConcept.ConceptId;
    return true;
}

bool FOGDomainCoreService::ResolveFusion(const FOGEntityId& RulerId,const FOGEntityId& AbsorberId,
    const FOGEntityId& AbsorbedId,const FOGContentId& RuleId,const FOGEntityId& RequestId,int64 WorldTick,
    FOGDomainCoreFusionRecord& OutFusion,FString& OutError,FOGOptionalPackageHost* Host)
{
    OutFusion={}; FTransaction Transaction(Store,OutError); if (!Transaction) return false;
    auto Payload=MakeShared<FJsonObject>(); Payload->SetStringField(TEXT("ruler_id"),RulerId.ToString());
    Payload->SetStringField(TEXT("absorber_id"),AbsorberId.ToString()); Payload->SetStringField(TEXT("absorbed_id"),AbsorbedId.ToString());
    Payload->SetStringField(TEXT("rule_id"),RuleId.ToString()); bool Replayed=false;
    if (!Receipt(Store,RequestId,TEXT("domain_core.synthesis_resolved"),AbsorberId,WorldTick,Payload,Replayed,OutError)) return false;
    if (Replayed)
    {
        TArray<FOGDomainCoreFusionRecord> History;
        if (!Store.ListDomainCoreFusionsForResult(AbsorberId,History,OutError)) return false;
        for (const auto& Entry:History)
            if (Entry.AbsorbedCoreId==AbsorbedId && Entry.SynthesisRuleId==RuleId) { OutFusion=Entry; return Transaction.Commit(); }
        OutError=TEXT("The synthesis receipt has no retained fusion lineage."); return false;
    }
    auto* Library=UOGDefinitionLibrary::Get(); auto* Rule=Library?Cast<UOGDomainFusionRuleDefinition>(Library->Resolve(UOGDomainFusionRuleDefinition::SystemId(),RuleId)):nullptr;
    if (!Rule || !Rule->ValidateDefinition(OutError)) { if (OutError.IsEmpty()) OutError=TEXT("Core fusion requires its installed directional synthesis rule."); return false; }
    TSharedPtr<FJsonObject> RuleProvenance;
    if (!FOGStrategicRuleExecution::CaptureDefinitionProvenance(Store,*Rule,Host,RuleProvenance,OutError)) return false;
    Payload->SetObjectField(TEXT("definition_provenance"),RuleProvenance);
    FOGDomainCoreRecord Absorber,Absorbed; FOGTerritoryRecord Territory; TSharedPtr<FJsonObject> Runtime; UOGDomainProfileDefinition* Profile=nullptr;
    if (!RefreshOperationalState(AbsorberId,WorldTick,OutError,Host) || !RefreshOperationalState(AbsorbedId,WorldTick,OutError,Host)) return false;
    if (!ReadCore(Store,AbsorberId,WorldTick,Absorber,Territory,Runtime,Profile,OutError)) return false;
    bool Found=false;
    if (!Store.TryReadDomainCore(AbsorbedId,Found,Absorbed,OutError) || !Found) { if (OutError.IsEmpty()) OutError=TEXT("The absorbed Core does not exist."); return false; }
    bool OwnsAbsorber=false,OwnsAbsorbed=false;
    if (!Controls(Store,RulerId,Absorber,WorldTick,OwnsAbsorber,OutError) || !Controls(Store,RulerId,Absorbed,WorldTick,OwnsAbsorbed,OutError)) return false;
    if (!OwnsAbsorber || !OwnsAbsorbed) { OutError=TEXT("Core fusion requires actual or delegated control of both independent hearts."); return false; }
    TArray<FOGDomainCoreConceptRecord> A,B;
    if (!EnsureConceptProjection(Absorber,A,OutError) || !EnsureConceptProjection(Absorbed,B,OutError)) return false;
    const auto HasConcept=[](const TArray<FOGDomainCoreConceptRecord>& Values,const FOGContentId& Id)
    {
        for (const auto& Value:Values)
        {
            if (Value.ConceptId!=Id) continue;
            TSharedPtr<FJsonObject> State; FString Error,Status;
            if (!Read(Value.StateJson,State,Error)) return false;
            return !State->TryGetStringField(TEXT("state"),Status) || Status==TEXT("active");
        }
        return false;
    };
    for (const auto& Id:Rule->RequiredAbsorberConcepts) if (!HasConcept(A,Id)) { OutError=TEXT("Absorber Concepts do not match this directional synthesis."); return false; }
    for (const auto& Id:Rule->RequiredAbsorbedConcepts) if (!HasConcept(B,Id)) { OutError=TEXT("Absorbed Concepts do not match this directional synthesis."); return false; }
    FOGStrategicRuleContext Context; Context.ActorId=RulerId; Context.SubjectId=AbsorberId; Context.TargetId=AbsorbedId;
    Context.TerritoryId=Absorber.TerritoryId; Context.LocationId=Territory.RootLocationId; Context.WorldTick=WorldTick; Context.PackageHost=Host;
    Context.Bindings.Add(TEXT("absorber"),AbsorberId); Context.Bindings.Add(TEXT("absorbed"),AbsorbedId);
    if (!BuildCoreFacts(Store,Absorber,Territory,Runtime,WorldTick,Context.Facts,OutError)) return false;
    auto OtherFacts=MakeShared<FJsonObject>(); OtherFacts->SetStringField(TEXT("durability"),Absorbed.CurrentDurability.ToExactString());
    auto OtherConcepts=MakeShared<FJsonObject>();
    for (const auto& Concept:B)
    { TSharedPtr<FJsonObject> State; if (!Read(Concept.StateJson,State,OutError)) return false; State->SetNumberField(TEXT("grade"),Concept.Grade); OtherConcepts->SetObjectField(Concept.ConceptId.ToString(),State); }
    OtherFacts->SetObjectField(TEXT("concepts"),OtherConcepts); Context.Facts->SetObjectField(TEXT("absorbed"),OtherFacts);
    bool Eligible=false;
    if (!FOGStrategicRuleExecution::Evaluate(Store,Rule->EligibilityJson,Context,Eligible,OutError)) return false;
    if (!Eligible) { OutError=TEXT("Core compatibility, capacity or authored synthesis requirements are not satisfied."); return false; }
    if (!Accrue(Store,Absorber,Territory,*Profile,Runtime,WorldTick,Host,OutError) || !Spend(Store,RulerId,Rule->Costs,WorldTick,OutError)) return false;
    FOGDomainCoreFusionRequest Request; Request.AbsorberCoreId=AbsorberId; Request.AbsorbedCoreId=AbsorbedId;
    Request.SynthesisRuleId=RuleId; Request.OutcomeKind=Rule->OutcomeKind; Request.InstabilityStateJson=Rule->InstabilityStateJson;
    for (const auto& Change:Rule->ResultConcepts)
    {
        const bool Existing=A.ContainsByPredicate([&](const auto& Value){ return Value.ConceptId==Change.ConceptId; }) ||
            B.ContainsByPredicate([&](const auto& Value){ return Value.ConceptId==Change.ConceptId; });
        if (!Existing)
        {
            FOGDomainCoreSynthesisConcept Added; Added.ConceptId=Change.ConceptId; Added.Grade=Change.Grade;
            Added.StateJson=Change.PropertiesJson; Request.SynthesizedConcepts.Add(Added);
        }
    }
    if (!FuseCores(Request,WorldTick,OutFusion,OutError) || !Store.TryReadDomainCore(AbsorberId,Found,Absorber,OutError) ||
        !RefreshOperationalState(AbsorbedId,WorldTick,OutError,Host) ||
        !ApplyConcepts(Store,Absorber,Rule->ResultConcepts,RuleId,WorldTick,OutError) || !MergeConditions(Rule->InstabilityStateJson,Runtime,OutError) ||
        !Store.UpsertDomainCore(Absorber,WorldTick,OutError) || !Accrue(Store,Absorber,Territory,*Profile,Runtime,WorldTick,Host,OutError) ||
        !Emit(Store,RequestId,TEXT("domain_core.synthesis_resolved"),AbsorberId,WorldTick,Payload,{AbsorbedId,OutFusion.FusionId,RulerId},OutError)) return false;
    return Transaction.Commit();
}

bool FOGDomainCoreService::ReadAvailablePowers(const FOGEntityId& CoreId,const FOGEntityId& LocationId,
    int64 WorldTick,FOGDomainPowerProjection& Out,FString& OutError,FOGOptionalPackageHost* Host) const
{
    Out={}; FOGDomainCoreRecord Core; FOGTerritoryRecord Territory; TSharedPtr<FJsonObject> Runtime; UOGDomainProfileDefinition* Profile=nullptr;
    if (!ReadCore(Store,CoreId,WorldTick,Core,Territory,Runtime,Profile,OutError)) return false;
    TSharedPtr<FJsonObject> DefinitionProvenance;
    if (!FOGStrategicRuleExecution::CaptureDefinitionProvenance(Store,*Profile,Host,DefinitionProvenance,OutError)) return false;
    Out.CoreId=CoreId; Out.TerritoryId=Core.TerritoryId; Out.ControllerRulerId=Core.ControllerRulerId;
    Out.ConditionsJson=Write(Child(Runtime,TEXT("conditions")));
    if (Core.Lifecycle!=EOGDomainCoreLifecycle::Awakened || Core.CurrentDurability.GetSign()<=0 ||
        Flag(Runtime,TEXT("sealed")) || Flag(Runtime,TEXT("suppressed"))) return true;
    bool Found=false; FOGTerritoryDomainStateRecord Domain;
    if (!Store.TryReadTerritoryDomainState(Core.TerritoryId,Found,Domain,OutError)) return false;
    if (!Found || Domain.ActiveCoreId!=CoreId) return true;
    FOGTerritoryControlService Territories(Store); TArray<FOGTerritoryClaimRecord> Claims;
    if (!Territories.ListActiveClaimsForLocation(LocationId,Claims,OutError,WorldTick)) return false;
    bool Within=false;
    for (const auto& Claim:Claims) if (Claim.TerritoryId==Core.TerritoryId && Effective(Claim,WorldTick)) Within=true;
    if (!Within && Flag(Runtime,TEXT("isolated"))) return true;
    FOGTerritoryEffectiveControlResult Control;
    if (!Territories.EvaluateEffectiveControl(Core.TerritoryId,WorldTick,Control,OutError)) return false;
    Out.bContested=Control.bContested;
    if (Profile->AuthorityAvailabilityJson.IsEmpty()) return true; // No invented projection law.
    FOGStrategicRuleContext Context; Context.ActorId=Core.ControllerRulerId.IsValid()?Core.ControllerRulerId:CoreId;
    Context.SubjectId=CoreId; Context.LocationId=LocationId; Context.TerritoryId=Core.TerritoryId; Context.WorldTick=WorldTick; Context.PackageHost=Host;
    if (!BuildCoreFacts(Store,Core,Territory,Runtime,WorldTick,Context.Facts,OutError)) return false;
    Context.Facts->SetBoolField(TEXT("within_domain"),Within); Context.Facts->SetBoolField(TEXT("contested"),Control.bContested);
    Context.Facts->SetBoolField(TEXT("controller_has_effective_control"),Control.EffectiveRulerIds.Contains(Core.ControllerRulerId));
    bool Available=false;
    if (!FOGStrategicRuleExecution::Evaluate(Store,Profile->AuthorityAvailabilityJson,Context,Available,OutError)) return false;
    if (!Available) return true;
    TArray<TSharedPtr<FJsonValue>> References;
    for (const auto& Pair:Child(Runtime,TEXT("active_powers"))->Values) References.Append(Pair.Value->AsArray());
    TArray<FOGDomainCoreConceptRecord> Concepts;
    if (!Store.ListDomainCoreConcepts(CoreId,Concepts,OutError)) return false;
    for (const auto& Concept:Concepts)
    {
        TSharedPtr<FJsonObject> State; if (!Read(Concept.StateJson,State,OutError)) return false;
        FString Status=TEXT("active"); int64 Updated=0;
        if ((State->HasField(TEXT("state")) && !State->TryGetStringField(TEXT("state"),Status)) ||
            (State->HasField(TEXT("updated_world_tick")) && (!Integer(State,TEXT("updated_world_tick"),Updated) || Updated<0)))
        { OutError=TEXT("The retained Concept has malformed activity or chronology."); return false; }
        if (Status!=TEXT("active") || Updated>WorldTick) continue;
        const TArray<TSharedPtr<FJsonValue>>* Abilities=nullptr;
        if (State->HasField(TEXT("abilities")))
        {
            if (!State->TryGetArrayField(TEXT("abilities"),Abilities))
            { OutError=TEXT("The retained Concept has no well-formed native power references."); return false; }
            References.Append(*Abilities);
        }
        if (State->HasField(TEXT("constructed_power"))) Out.ConstructedPowerConcepts.AddUnique(Concept.ConceptId);
    }
    auto* Library=UOGDefinitionLibrary::Get(); TSet<FString> Seen;
    for (const auto& Value:References)
    {
        auto Ref=Value->AsObject(); FString System,IdText; int64 Version=0;
        if (!Ref || !Ref->TryGetStringField(TEXT("system"),System) || !Ref->TryGetStringField(TEXT("id"),IdText) ||
            !Integer(Ref,TEXT("minimum_version"),Version,1) || Version<=0 || Version>MAX_int32)
        { OutError=TEXT("A retained Domain power has malformed shared definition identity."); return false; }
        const FString Key=System+TEXT("|")+IdText; if (Seen.Contains(Key)) continue;
        if (!Library || !Library->Resolve(FName(*System),FOGContentId(IdText)))
        { OutError=TEXT("An active Domain power's actual mechanical definition is unavailable."); return false; }
        Seen.Add(Key); FOGDefinitionReference Reference; Reference.System=FName(*System); Reference.Id=FOGContentId(IdText); Reference.MinimumVersion=static_cast<int32>(Version);
        Out.Powers.Add(Reference);
    }
    return true;
}

bool FOGDomainCoreService::RefreshOperationalState(const FOGEntityId& CoreId,int64 WorldTick,FString& OutError,FOGOptionalPackageHost* Host)
{
    FTransaction Transaction(Store,OutError); if (!Transaction) return false;
    bool Found=false; TSharedPtr<FJsonObject> Runtime;
    if (!Load(Store,CoreRuntimeId(CoreId),TEXT("domain_core_runtime"),Found,Runtime,OutError)) return false;
    if (!Found) return Transaction.Commit();
    FOGDomainCoreRecord Core; FOGTerritoryRecord Territory; UOGDomainProfileDefinition* Profile=nullptr;
    if (!ReadCore(Store,CoreId,WorldTick,Core,Territory,Runtime,Profile,OutError) ||
        !Accrue(Store,Core,Territory,*Profile,Runtime,WorldTick,Host,OutError)) return false;
    return Transaction.Commit();
}

bool FOGDomainCoreService::AdvanceCore(const FOGEntityId& CoreId,int64 WorldTick,FString& OutError,FOGOptionalPackageHost* Host)
{
    FTransaction Transaction(Store,OutError); if (!Transaction) return false;
    FOGDomainCoreRecord Core; FOGTerritoryRecord Territory; TSharedPtr<FJsonObject> Runtime; UOGDomainProfileDefinition* Profile=nullptr;
    if (!ReadCore(Store,CoreId,WorldTick,Core,Territory,Runtime,Profile,OutError) || !Accrue(Store,Core,Territory,*Profile,Runtime,WorldTick,Host,OutError)) return false;
    FOGStrategicRuleContext Context; Context.ActorId=Core.ControllerRulerId.IsValid()?Core.ControllerRulerId:CoreId;
    Context.SubjectId=CoreId; Context.TerritoryId=Core.TerritoryId; Context.LocationId=Territory.RootLocationId; Context.WorldTick=WorldTick; Context.PackageHost=Host;
    if (!BuildCoreFacts(Store,Core,Territory,Runtime,WorldTick,Context.Facts,OutError)) return false;
    TOptional<int64> HeartEvaluation;
    if (!NextHeartRuinEvaluation(Store,Territory,*Profile,Runtime,WorldTick,HeartEvaluation,OutError)) return false;
    if (HeartEvaluation.IsSet() && HeartEvaluation.GetValue()<=WorldTick)
    {
        bool Ruined=false;
        if (!FOGStrategicRuleExecution::Evaluate(Store,Profile->HeartRuinEligibilityJson,Context,Ruined,OutError)) return false;
        FOGTerritoryDomainStateRecord Domain;
        if (!RefreshDomainHeartConsequences(Core.TerritoryId,WorldTick,Ruined,Domain,OutError)) return false;
        PutInteger(Runtime,TEXT("heart_ruin_last_world_tick"),WorldTick);
        if (!Save(Store,CoreRuntimeId(CoreId),TEXT("domain_core_runtime"),WorldTick,Runtime,OutError)) return false;
        if (Ruined && Domain.DomainState==TEXT("ruined"))
        {
            auto Payload=MakeShared<FJsonObject>(); Payload->SetStringField(TEXT("core_id"),CoreId.ToString());
            Payload->SetObjectField(TEXT("definition_provenance"),Child(Runtime,TEXT("provenance")));
            Payload->SetStringField(TEXT("profile_id"),Profile->DefinitionId.ToString()); Payload->SetObjectField(TEXT("facts"),Context.Facts);
            const auto ReceiptId=StableId(TEXT("domain_heart_ruined"),CoreId.ToString()+FString::Printf(TEXT(":%lld"),(long long)Domain.HeartLostWorldTick));
            if (!Emit(Store,ReceiptId,TEXT("domain.heart_ruined"),Core.TerritoryId,WorldTick,Payload,{CoreId},OutError)) return false;
        }
    }
    int64 Local=0;
    if (!LocalTick(Store,Territory,WorldTick,Local,OutError)) return false;
    for (const auto& Op:Profile->Operations)
    {
        if (!Op.bAutonomous || Core.Lifecycle==EOGDomainCoreLifecycle::Absorbed ||
            (Core.Lifecycle==EOGDomainCoreLifecycle::Broken && Op.Kind!=EOGDomainOperationKind::Reconstitute)) continue;
        TOptional<int64> Due;
        if (!OperationDeadline(Store,Territory,Core.CreatedWorldTick,Runtime,Op,true,Due,OutError)) return false;
        if (!Due.IsSet() || Due.GetValue()>WorldTick) continue;
        auto Operations=Child(Runtime,TEXT("operations"));
        Context.ActorId=Core.ControllerRulerId.IsValid()?Core.ControllerRulerId:CoreId;
        Context.TargetId={};
        if (!BuildCoreFacts(Store,Core,Territory,Runtime,WorldTick,Context.Facts,OutError)) return false;
        bool HasTarget=Op.AutonomousTargetEntityKind.IsNone();
        if (!HasTarget)
        {
            TArray<FOGEntityId> Candidates;
            if (!Store.ListEntityIdsByKind(Op.AutonomousTargetEntityKind,Candidates,OutError)) return false;
            Candidates.Sort([](const auto& A,const auto& B){return A.ToString()<B.ToString();});
            for (const auto& Candidate:Candidates)
            {
                Context.TargetId=Candidate; bool HasProject=false; FOGProjectRecord Project;
                if (!AddProjectTargetFacts(Store,Candidate,Context.Facts,Project,HasProject,OutError)) return false;
                if (Op.Kind==EOGDomainOperationKind::Reconstitute)
                {
                    if (!HasProject || Project.Status!=EOGProjectStatus::Completed || Project.ResolveWorldTick>WorldTick ||
                        Project.LocationId!=Territory.RootLocationId) continue;
                    Context.ActorId=Project.OwnerEntityId;
                }
                bool Matches=false;
                if (!FOGStrategicRuleExecution::Evaluate(Store,Op.AutonomousTargetEligibilityJson,Context,Matches,OutError)) return false;
                if (Matches) { HasTarget=true; break; }
            }
        }
        bool Eligible=false;
        if (HasTarget && !FOGStrategicRuleExecution::Evaluate(Store,Op.EligibilityJson,Context,Eligible,OutError)) return false;
        if (Eligible)
        {
            const auto Request=StableId(TEXT("domain_autonomous_operation"),CoreId.ToString()+Op.OperationId.ToString()+FString::Printf(TEXT(":%lld"),(long long)WorldTick));
            if (!ExecuteOperationInternal(Context.ActorId,CoreId,Op.OperationId,Context.TargetId,Request,WorldTick,true,OutError,Host)) return false;
            if (!ReadCore(Store,CoreId,WorldTick,Core,Territory,Runtime,Profile,OutError)) return false;
            Operations=Child(Runtime,TEXT("operations"));
        }
        auto Evaluation=Child(Operations,*Op.OperationId.ToString()); PutInteger(Evaluation,TEXT("last_evaluated_local_tick"),Local);
        PutInteger(Evaluation,TEXT("last_evaluated_world_tick"),WorldTick);
        if (!Save(Store,CoreRuntimeId(CoreId),TEXT("domain_core_runtime"),WorldTick,Runtime,OutError)) return false;
    }
    return Transaction.Commit();
}

bool FOGDomainCoreService::NextAdvanceDeadline(const FOGEntityId& CoreId,int64 WorldTick,
    TOptional<int64>& OutDeadline,FString& OutError) const
{
    OutDeadline.Reset(); FOGDomainCoreRecord Core; FOGTerritoryRecord Territory; TSharedPtr<FJsonObject> Runtime; UOGDomainProfileDefinition* Profile=nullptr;
    if (!ReadCore(Store,CoreId,WorldTick,Core,Territory,Runtime,Profile,OutError)) return false;
    if (!NextHeartRuinEvaluation(Store,Territory,*Profile,Runtime,WorldTick,OutDeadline,OutError)) return false;
    if (Core.Lifecycle==EOGDomainCoreLifecycle::Absorbed) return true;
    for (const auto& Op:Profile->Operations)
    {
        if (!Op.bAutonomous || (Core.Lifecycle==EOGDomainCoreLifecycle::Broken && Op.Kind!=EOGDomainOperationKind::Reconstitute)) continue;
        TOptional<int64> Due;
        if (!OperationDeadline(Store,Territory,Core.CreatedWorldTick,Runtime,Op,true,Due,OutError)) return false;
        if (Due.IsSet() && (!OutDeadline.IsSet() || Due.GetValue()<OutDeadline.GetValue())) OutDeadline=Due;
    }
    bool Generating=false; Runtime->TryGetBoolField(TEXT("generation_eligible"),Generating);
    if (Generating && Profile->ReserveIntervalLocalTicks>0)
    {
        int64 LastLocal=0,LastWorld=0,Carry=0;
        if (!Integer(Runtime,TEXT("last_local_tick"),LastLocal) || !Integer(Runtime,TEXT("last_world_tick"),LastWorld) ||
            !Integer(Runtime,TEXT("reserve_remainder"),Carry) || Carry<0 || Carry>=Profile->ReserveIntervalLocalTicks) return false;
        const int64 Remaining=Profile->ReserveIntervalLocalTicks-Carry;
        if (LastLocal>MAX_int64-Remaining) { OutError=TEXT("The next Reserve interval exceeds local chronology storage."); return false; }
        const int64 LocalDue=LastLocal+Remaining; int64 High=0; FOGEntityId Reality,Time;
        if (!Id(Runtime,TEXT("time_domain_id"),Time,false)) return false;
        if (!Time.IsValid() && !FOGRealityGraphService(Store).ResolveLocationRealityTime(Territory.RootLocationId,LastWorld,Reality,Time,OutError)) return false;
        if (!CanonicalLocalDeadline(Store,Time,LastWorld,LocalDue,High,OutError)) return false;
        if (!OutDeadline.IsSet() || High<OutDeadline.GetValue()) OutDeadline=High;
    }
    return true;
}

bool FOGDomainCoreService::AdvanceAll(IOGWorldStore& Store,int64 WorldTick,FString& OutError,FOGOptionalPackageHost* Host)
{
    TArray<FOGEntityId> RuntimeIds;
    if (!Store.ListEntityIdsByKind(TEXT("domain_core_runtime"),RuntimeIds,OutError)) return false;
    for (const auto& RuntimeId:RuntimeIds)
    {
        bool Found=false; TSharedPtr<FJsonObject> State; FOGEntityId CoreId;
        if (!Load(Store,RuntimeId,TEXT("domain_core_runtime"),Found,State,OutError) || !Found || !Id(State,TEXT("core_id"),CoreId)) return false;
        int64 Last=0; if (!Integer(State,TEXT("last_world_tick"),Last)) return false;
        if (Last>WorldTick) continue;
        if (!FOGDomainCoreService(Store).AdvanceCore(CoreId,WorldTick,OutError,Host)) return false;
    }
    return true;
}


namespace
{
bool BeginDomainInspection(IOGWorldStore& Store,int64 Tick,FOGCanonicalReadStamp& Stamp,FString& Error)
{
    Error.Reset();
    if (!IsInGameThread() || Tick<0 || Store.IsWriteTransactionActive() || !Store.TryGetCanonicalReadStamp(Stamp))
    { Error=TEXT("Domain inspection requires stable current canonical state."); return false; }
    return true;
}
bool FinishDomainInspection(IOGWorldStore& Store,const FOGCanonicalReadStamp& Before,FString& Error)
{
    FOGCanonicalReadStamp After;
    if (!Store.TryGetCanonicalReadStamp(After) || Before!=After)
    { Error=TEXT("The Domain changed during inspection."); return false; }
    return true;
}
FString DomainInspectionWitness(const TSharedPtr<FJsonObject>& Object)
{ return FMD5::HashAnsiString(*Write(Object)); } // Staleness only; never execution authority.
TSharedPtr<FJsonObject> DomainDecisionState(const TSharedPtr<FJsonObject>& Runtime)
{
    auto State=MakeShared<FJsonObject>(); State->Values=Runtime->Values;
    // Accrual and autonomous inspection can advance these clocks without
    // changing the reviewed operation, actual balance, or active Core state.
    for (const TCHAR* Field:{TEXT("last_world_tick"),TEXT("last_local_tick"),TEXT("reserve_remainder"),
        TEXT("heart_ruin_last_world_tick"),TEXT("provenance")}) State->RemoveField(Field);
    const TSharedPtr<FJsonObject>* Operations=nullptr;
    if (Runtime->TryGetObjectField(TEXT("operations"),Operations) && Operations && Operations->IsValid())
    {
        auto Execution=MakeShared<FJsonObject>();
        for (const auto& Pair:(*Operations)->Values)
        {
            if (!Pair.Value || Pair.Value->Type!=EJson::Object)
            { Execution->SetField(Pair.Key,Pair.Value); continue; }
            auto Operation=MakeShared<FJsonObject>(); Operation->Values=Pair.Value->AsObject()->Values;
            Operation->RemoveField(TEXT("last_evaluated_world_tick"));
            Operation->RemoveField(TEXT("last_evaluated_local_tick"));
            if (!Operation->Values.IsEmpty()) Execution->SetObjectField(Pair.Key,Operation);
        }
        if (Execution->Values.IsEmpty()) State->RemoveField(TEXT("operations"));
        else State->SetObjectField(TEXT("operations"),Execution);
    }
    return State;
}
}

bool FOGDomainManagement::Inspect(IOGWorldStore& Store,FOGOptionalPackageHost* Host,
    const FOGEntityId& Ruler,const FOGEntityId& CoreId,int64 Tick,FOGDomainCoreInspection& Out,FString& Error)
{
    Out=FOGDomainCoreInspection(); FOGCanonicalReadStamp Stamp;
    if (!Ruler.IsValid() || !BeginDomainInspection(Store,Tick,Stamp,Error)) return false;
    FOGDomainCoreInspection Candidate;
    TSharedPtr<FJsonObject> Runtime; UOGDomainProfileDefinition* Profile=nullptr;
    if (!ReadCore(Store,CoreId,Tick,Candidate.Core,Candidate.Territory,Runtime,Profile,Error)) return false;
    bool Allowed=Candidate.Core.ControllerRulerId==Ruler;
    if (!Allowed && !Controls(Store,Ruler,Candidate.Core,Tick,Allowed,Error)) return false;
    // A broken heart has no controller. Its owning, secured Territory still
    // needs its actual recovery information; an absent ruler loses no claim here.
    if (!Allowed && Candidate.Core.Lifecycle==EOGDomainCoreLifecycle::Broken &&
        !FOGTerritoryControlService(Store).HasSecuredControlAtLocation(Candidate.Territory.RootLocationId,Ruler,
            Candidate.Territory.TerritoryId,Tick,Allowed,Error)) return false;
    if (!Allowed) { Error=TEXT("This Core is outside the Ruler's known management authority."); return false; }
    TSharedPtr<FJsonObject> Provenance;
    if (!FOGStrategicRuleExecution::CaptureDefinitionProvenance(Store,*Profile,Host,Provenance,Error)) return false;
    Candidate.ProfileId=Profile->DefinitionId; Candidate.ReserveResourceId=Profile->ReserveResourceId;
    if (!Integer(Runtime,TEXT("reserve_debt"),Candidate.ReserveDebt) || Candidate.ReserveDebt<0 ||
        !Integer(Runtime,TEXT("last_world_tick"),Candidate.LastSettledWorldTick))
    { Error=TEXT("The stored Domain Reserve state is unavailable."); return false; }
    bool Found=false;
    if (Candidate.ReserveResourceId.IsValid() && !Store.TryReadResourceBalance(CoreId,Candidate.ReserveResourceId,
        Found,Candidate.StoredReserve,Error,Tick)) return false;
    if (!Store.TryReadTerritoryDomainState(Candidate.Territory.TerritoryId,Candidate.bHasDomainState,Candidate.Domain,Error) ||
        !Store.ListDomainCoreConcepts(CoreId,Candidate.Concepts,Error)) return false;
    for (const TCHAR* Condition:{TEXT("sealed"),TEXT("suppressed"),TEXT("isolated"),TEXT("corrupted"),TEXT("unstable"),TEXT("exhausted")})
        if (Flag(Runtime,Condition)) Candidate.Conditions.Add(FName(Condition));
    Candidate.Operations=Profile->Operations;
    auto Witness=MakeShared<FJsonObject>();
    Witness->SetStringField(TEXT("ruler"),Ruler.ToString()); Witness->SetStringField(TEXT("core"),CoreId.ToString());
    Witness->SetStringField(TEXT("controller"),Candidate.Core.ControllerRulerId.ToString());
    Witness->SetStringField(TEXT("territory"),Candidate.Core.TerritoryId.ToString());
    Witness->SetStringField(TEXT("root_location"),Candidate.Territory.RootLocationId.ToString());
    Witness->SetStringField(TEXT("durability"),Candidate.Core.CurrentDurability.ToExactString());
    Witness->SetStringField(TEXT("maximum"),Candidate.Core.MaxDurability.ToExactString());
    Witness->SetNumberField(TEXT("lifecycle"),static_cast<int32>(Candidate.Core.Lifecycle));
    Witness->SetObjectField(TEXT("source"),Provenance);
    Witness->SetObjectField(TEXT("runtime"),DomainDecisionState(Runtime));
    Witness->SetStringField(TEXT("domain_state"),Candidate.Domain.DomainState.ToString());
    Witness->SetStringField(TEXT("domain_heart"),Candidate.Domain.ActiveCoreId.ToString());
    Witness->SetStringField(TEXT("domain_detail"),Candidate.Domain.StateJson);
    Witness->SetBoolField(TEXT("heart_lost"),Candidate.Domain.bHasHeartLostWorldTick);
    if (Candidate.Domain.bHasHeartLostWorldTick) PutInteger(Witness,TEXT("heart_lost_tick"),Candidate.Domain.HeartLostWorldTick);
    Witness->SetStringField(TEXT("epoch"),LexToString(Stamp.DatabaseEpoch));
    PutInteger(Witness,TEXT("reserve"),Candidate.StoredReserve);
    auto Concepts=MakeShared<FJsonObject>();
    for (const auto& Concept:Candidate.Concepts)
    {
        auto Value=MakeShared<FJsonObject>(); Value->SetNumberField(TEXT("grade"),Concept.Grade);
        Value->SetStringField(TEXT("state"),Concept.StateJson); Value->SetStringField(TEXT("source"),Concept.OriginSourceCoreId.ToString());
        Value->SetStringField(TEXT("synthesis"),Concept.SynthesisRuleId.ToString());
        Concepts->SetObjectField(Concept.ConceptId.ToString(),Value);
    }
    Witness->SetObjectField(TEXT("concepts"),Concepts);
    if (!FinishDomainInspection(Store,Stamp,Error)) return false;
    Candidate.SourceWitness=DomainInspectionWitness(Witness); Out=MoveTemp(Candidate); return true;
}

bool FOGDomainManagement::ReviewOperation(IOGWorldStore& Store,FOGOptionalPackageHost* Host,
    const FOGEntityId& Ruler,const FOGEntityId& CoreId,const FOGContentId& Operation,
    const FOGEntityId& Target,int64 Tick,FOGDomainOperationReview& Out,FString& Error)
{
    Out=FOGDomainOperationReview(); FOGCanonicalReadStamp Stamp;
    if (!BeginDomainInspection(Store,Tick,Stamp,Error)) return false;
    FOGDomainCoreInspection Inspection;
    if (!Inspect(Store,Host,Ruler,CoreId,Tick,Inspection,Error)) return false;
    const auto* Op=Inspection.Operations.FindByPredicate([&](const auto& Rule){return Rule.OperationId==Operation;});
    if (!Op) { Error=TEXT("This operation is not part of the current Core profile."); return false; }
    FOGDomainOperationReview Candidate;
    Candidate.ActorId=Ruler; Candidate.CoreId=CoreId; Candidate.TargetId=Target; Candidate.OperationId=Operation;
    Candidate.Kind=Op->Kind; Candidate.ReserveResourceId=Inspection.ReserveResourceId;
    Candidate.ReserveCost=Op->ReserveCost; Candidate.StoredReserve=Inspection.StoredReserve; Candidate.ReserveDebt=Inspection.ReserveDebt;
    Candidate.bAllowsOverdraw=Op->bAllowOverdraw; Candidate.OverdrawDamage=Op->OverdrawDamage;
    Candidate.DurabilityChange=Op->DurabilityChange; Candidate.NewMaximumDurability=Op->NewMaximumDurability;
    Candidate.bMayRequest=true;
    const auto Block=[&](FName Reason)
    { if (Candidate.bMayRequest) Candidate.BlockedReason=Reason; Candidate.bMayRequest=false; };
    if (Inspection.Core.Lifecycle==EOGDomainCoreLifecycle::Absorbed) Block(TEXT("absorbed"));
    if (Inspection.Core.Lifecycle==EOGDomainCoreLifecycle::Broken && Op->Kind!=EOGDomainOperationKind::Reconstitute) Block(TEXT("broken"));
    if (Op->ConceptSynthesis.Id.IsValid()) Block(TEXT("concept_construction"));
    bool Allowed=false;
    if (Op->Kind==EOGDomainOperationKind::Capture || Op->Kind==EOGDomainOperationKind::Reconstitute)
    {
        if (!FOGTerritoryControlService(Store).HasSecuredControlAtLocation(Inspection.Territory.RootLocationId,Ruler,
            Inspection.Core.TerritoryId,Tick,Allowed,Error)) return false;
    }
    else if (!Controls(Store,Ruler,Inspection.Core,Tick,Allowed,Error)) return false;
    if (!Allowed) Block(TEXT("authority"));
    TSharedPtr<FJsonObject> Runtime; bool Found=false;
    if (!Load(Store,CoreRuntimeId(CoreId),TEXT("domain_core_runtime"),Found,Runtime,Error) || !Found) return false;
    TOptional<int64> Ready;
    if (!OperationDeadline(Store,Inspection.Territory,Inspection.Core.CreatedWorldTick,Runtime,*Op,false,Ready,Error)) return false;
    if (Ready.IsSet() && Ready.GetValue()>Tick) Block(TEXT("recovering"));
    if (Op->Kind==EOGDomainOperationKind::Awaken &&
        (Inspection.Core.Lifecycle!=EOGDomainCoreLifecycle::Dormant || Inspection.Core.CurrentDurability.GetSign()<=0)) Block(TEXT("awakening"));
    TMap<FOGContentId,int64> Costs;
    for (const auto& Cost:Op->ActorCosts)
    {
        if (!Cost.ResourceId.IsValid() || Cost.Amount<0 || Costs.FindRef(Cost.ResourceId)>MAX_int64-Cost.Amount)
        { Error=TEXT("The authored Domain costs cannot be represented."); return false; }
        Costs.FindOrAdd(Cost.ResourceId)+=Cost.Amount;
    }
    TArray<FOGContentId> Keys; Costs.GetKeys(Keys); Keys.Sort([](const auto& A,const auto& B){return A.ToString()<B.ToString();});
    auto Witness=MakeShared<FJsonObject>(); Witness->SetStringField(TEXT("source"),Inspection.SourceWitness);
    Witness->SetStringField(TEXT("operation"),Operation.ToString()); Witness->SetStringField(TEXT("target"),Target.ToString());
    Witness->SetNumberField(TEXT("kind"),static_cast<int32>(Candidate.Kind));
    PutInteger(Witness,TEXT("reserve_cost"),Candidate.ReserveCost);
    Witness->SetBoolField(TEXT("overdraw"),Candidate.bAllowsOverdraw);
    Witness->SetStringField(TEXT("overdraw_damage"),Candidate.OverdrawDamage.ToExactString());
    Witness->SetStringField(TEXT("durability_change"),Candidate.DurabilityChange.ToExactString());
    Witness->SetStringField(TEXT("new_maximum"),Candidate.NewMaximumDurability.ToExactString());
    auto Balances=MakeShared<FJsonObject>();
    for (const auto& Id:Keys)
    {
        FOGDomainManagementResource Resource; Resource.Id=Id; Resource.Cost=Costs.FindChecked(Id);
        if (!Store.TryReadResourceBalance(Ruler,Id,Found,Resource.Balance,Error,Tick)) return false;
        if (Resource.Balance<Resource.Cost) Block(TEXT("resources"));
        auto ResourceWitness=MakeShared<FJsonObject>();
        PutInteger(ResourceWitness,TEXT("cost"),Resource.Cost); PutInteger(ResourceWitness,TEXT("balance"),Resource.Balance);
        Balances->SetObjectField(Id.ToString(),ResourceWitness); Candidate.Resources.Add(Resource);
    }
    Witness->SetObjectField(TEXT("balances"),Balances);
    if (Target.IsValid())
    {
        FName Kind; FString State; int64 Revision=0;
        if (!Store.TryReadEntity(Target,Found,Kind,State,Revision,Error)) return false;
        if (!Found) Block(TEXT("target"));
        Witness->SetStringField(TEXT("target_state"),State); PutInteger(Witness,TEXT("target_revision"),Revision);
    }
    if (Op->Kind==EOGDomainOperationKind::Reconstitute)
    {
        FOGProjectRecord Project;
        if (!Target.IsValid()) Block(TEXT("reconstitution"));
        else if (!Store.TryReadProject(Target,Found,Project,Error)) return false;
        else if (!Found || Project.Status!=EOGProjectStatus::Completed || Project.LocationId!=Inspection.Territory.RootLocationId ||
            Project.ResolveWorldTick>Tick || Op->DurabilityChange.GetSign()<=0 || !Inspection.bHasDomainState ||
            !Inspection.Domain.bHasHeartLostWorldTick || Inspection.Domain.ActiveCoreId.IsValid()) Block(TEXT("reconstitution"));
    }
    Witness->SetBoolField(TEXT("request_available"),Candidate.bMayRequest);
    Witness->SetStringField(TEXT("blocked"),Candidate.BlockedReason.ToString());
    if (!FinishDomainInspection(Store,Stamp,Error)) return false;
    Candidate.Witness=DomainInspectionWitness(Witness); Out=MoveTemp(Candidate); return true;
}

bool FOGDomainManagement::ReviewGenesis(IOGWorldStore& Store,FOGOptionalPackageHost* Host,
    const FOGEntityId& Ruler,const FOGEntityId& TerritoryId,const FOGContentId& ProfileId,
    int64 Tick,FOGDomainGenesisReview& Out,FString& Error)
{
    Out=FOGDomainGenesisReview(); FOGCanonicalReadStamp Stamp;
    if (!Ruler.IsValid() || !BeginDomainInspection(Store,Tick,Stamp,Error)) return false;
    auto* Library=UOGDefinitionLibrary::Get();
    auto* Profile=Library?Cast<UOGDomainProfileDefinition>(Library->Resolve(UOGDomainProfileDefinition::SystemId(),ProfileId)):nullptr;
    if (!Profile || !Profile->ValidateDefinition(Error))
    { if (Error.IsEmpty()) Error=TEXT("The Domain profile is not available."); return false; }
    TSharedPtr<FJsonObject> Provenance;
    if (!FOGStrategicRuleExecution::CaptureDefinitionProvenance(Store,*Profile,Host,Provenance,Error)) return false;
    FOGDomainGenesisReview Candidate; Candidate.ActorId=Ruler; Candidate.TerritoryId=TerritoryId;
    Candidate.ProfileId=ProfileId; Candidate.InitialDurability=Profile->InitialMaximumDurability;
    bool Found=false; FOGTerritoryRecord Territory;
    if (!Store.TryReadTerritory(TerritoryId,Found,Territory,Error) || !Found)
    { if (Error.IsEmpty()) Error=TEXT("Core crystallization needs an existing Territory."); return false; }
    FOGTerritoryEffectiveControlResult Control;
    if (!FOGTerritoryControlService(Store).EvaluateEffectiveControl(TerritoryId,Tick,Control,Error)) return false;
    Candidate.bAvailable=Control.EffectiveRulerIds.Contains(Ruler);
    FOGTerritoryDomainStateRecord Domain;
    if (!Store.TryReadTerritoryDomainState(TerritoryId,Found,Domain,Error)) return false;
    if (Found && (Domain.ActiveCoreId.IsValid() || Domain.bHasHeartLostWorldTick || Domain.DomainState==TEXT("ruined") || Domain.DomainState==TEXT("reconstituting")))
        Candidate.bAvailable=false;
    TArray<FOGEntityId> CoreIds;
    if (!Store.ListEntityIdsByKind(TEXT("domain_core"),CoreIds,Error)) return false;
    for (const auto& ExistingId:CoreIds)
    {
        FOGDomainCoreRecord Existing;
        if (!Store.TryReadDomainCore(ExistingId,Found,Existing,Error)) return false;
        if (Found && Existing.TerritoryId==TerritoryId && Existing.Lifecycle!=EOGDomainCoreLifecycle::Absorbed && Existing.CurrentDurability.GetSign()>0)
        { Candidate.bAvailable=false; break; }
    }
    if (Candidate.bAvailable)
    {
        FOGStrategicRuleContext Context; Context.ActorId=Ruler; Context.SubjectId=TerritoryId; Context.TerritoryId=TerritoryId;
        Context.LocationId=Territory.RootLocationId; Context.WorldTick=Tick; Context.PackageHost=Host;
        if (!FOGSovereigntyService(Store).BuildFacts(Ruler,Tick,Context.Facts,Error) ||
            !FOGStrategicRuleExecution::Evaluate(Store,Profile->GenesisEligibilityJson,Context,Candidate.bAvailable,Error)) return false;
        if (Candidate.bAvailable) { int64 Local=0; if (!LocalTick(Store,Territory,Tick,Local,Error)) return false; }
    }
    auto Witness=MakeShared<FJsonObject>(); Witness->SetStringField(TEXT("ruler"),Ruler.ToString());
    Witness->SetStringField(TEXT("territory"),TerritoryId.ToString()); Witness->SetStringField(TEXT("root"),Territory.RootLocationId.ToString());
    Witness->SetObjectField(TEXT("source"),Provenance); Witness->SetBoolField(TEXT("available"),Candidate.bAvailable);
    Witness->SetStringField(TEXT("initial_durability"),Candidate.InitialDurability.ToExactString());
    Witness->SetStringField(TEXT("epoch"),LexToString(Stamp.DatabaseEpoch));
    if (!FinishDomainInspection(Store,Stamp,Error)) return false;
    Candidate.Witness=DomainInspectionWitness(Witness); Out=MoveTemp(Candidate); return true;
}
