#include "World/OGEcologyPopulation.h"
#include "World/OGWorldConstruction.h"
#include "World/OGEcologyHarvest.h"
#include "Persistence/OGWorldStore.h"
#include "Dom/JsonObject.h"
#include "Misc/LexFromString.h"

namespace
{
bool PopulationQuantity(const TSharedPtr<FJsonObject>& O,const TCHAR* Key,int64& Value,bool Positive=false)
{
    FString Text;
    return O && O->HasTypedField<EJson::String>(Key) && O->TryGetStringField(Key,Text) && LexTryParseString(Value,*Text) &&
        Value>=(Positive?1:0) && LexToString(Value)==Text;
}
bool PopulationSpan(const TSharedPtr<FJsonObject>& O,const TCHAR* Key,int32& Value)
{
    int64 Exact=0;
    if (!PopulationQuantity(O,Key,Exact,true) || Exact>MAX_int32) return false;
    Value=static_cast<int32>(Exact); return true;
}
bool PopulationPredicate(const TSharedPtr<FJsonObject>& O,FString& Value,FString& Error,
    const TCHAR* Key=TEXT("requirements_json"))
{
    return O && O->TryGetStringField(Key,Value) &&
        UOGDefinitionLibrary::ValidateUnambiguousJson(Value,Error) &&
        FOGStrategicRuleExecution::ValidatePredicate(Value,Error);
}
}

bool FOGEcologyPopulation::Parse(const TSharedPtr<FJsonObject>& O,FOGEcologyPopulation& Out,FString& Error)
{
    Out={};
    if (!PopulationQuantity(O,TEXT("initial_population"),Out.Initial) ||
        !PopulationQuantity(O,TEXT("capacity"),Out.Capacity,true) || Out.Initial>Out.Capacity ||
        !PopulationQuantity(O,TEXT("unsuitable_capacity"),Out.StressedCapacity) || Out.StressedCapacity>Out.Capacity ||
        !PopulationQuantity(O,TEXT("cycle_local_ticks"),Out.Interval,true) ||
        !PopulationQuantity(O,TEXT("initial_energy"),Out.InitialEnergy) ||
        !PopulationQuantity(O,TEXT("energy_capacity"),Out.EnergyCapacity,true) ||
        Out.InitialEnergy>Out.EnergyCapacity || (Out.Initial==0 && Out.InitialEnergy!=0) ||
        !PopulationQuantity(O,TEXT("maintenance_per_member"),Out.Maintenance,true) ||
        !PopulationQuantity(O,TEXT("habitat_supply_per_cycle"),Out.HabitatSupply) ||
        !PopulationQuantity(O,TEXT("maximum_decline_per_cycle"),Out.MaximumDecline,true))
    { Error=TEXT("A population needs exact authored units, capacities, biological time, energy and decline terms."); return false; }
    const TSharedPtr<FJsonObject>* Rule=nullptr;
    if (O->HasField(TEXT("reproduction")))
    {
        if (!O->TryGetObjectField(TEXT("reproduction"),Rule) || !Rule ||
            !PopulationQuantity(*Rule,TEXT("minimum_breeders"),Out.Breeders,true) || Out.Breeders>Out.Capacity ||
            !PopulationQuantity(*Rule,TEXT("maximum_births"),Out.Recruitment,true) ||
            !PopulationQuantity(*Rule,TEXT("energy_per_birth"),Out.BirthEnergy,true) ||
            !PopulationPredicate(*Rule,Out.BirthRequirements,Error))
        { if (Error.IsEmpty()) Error=TEXT("Population recruitment requires living breeders and explicit costs and conditions."); return false; }
    }
    if (O->HasField(TEXT("migration")))
    {
        const TArray<TSharedPtr<FJsonValue>>* Kinds=nullptr;
        if (!O->TryGetObjectField(TEXT("migration"),Rule) || !Rule || !*Rule ||
            !(*Rule)->TryGetStringField(TEXT("channel_id"),Out.Channel.Value) || !Out.Channel.IsValid() ||
            !PopulationSpan(*Rule,TEXT("ancestor_depth"),Out.AncestorDepth) ||
            !PopulationSpan(*Rule,TEXT("sites_per_cycle"),Out.DestinationChecks) ||
            !PopulationQuantity(*Rule,TEXT("maximum_migrants"),Out.MovementLimit,true) ||
            !PopulationQuantity(*Rule,TEXT("minimum_retained"),Out.Retain) || Out.Retain>=Out.Capacity ||
            !PopulationQuantity(*Rule,TEXT("minimum_local_ticks_per_leg"),Out.PassageTicks,true) ||
            !(*Rule)->TryGetArrayField(TEXT("traversable_kinds"),Kinds) || !Kinds || Kinds->IsEmpty() ||
            !PopulationPredicate(*Rule,Out.TravelRequirements,Error) ||
            !PopulationPredicate(*Rule,Out.ArrivalRequirements,Error,TEXT("arrival_requirements_json")))
        { if (Error.IsEmpty()) Error=TEXT("Migration requires a scoped channel, search effort, traversable geography, local time and bilateral admission."); return false; }
        for (const auto& Entry:*Kinds)
        {
            FString Kind;
            if (!Entry || Entry->Type!=EJson::String || !Entry->TryGetString(Kind) || Kind.TrimStartAndEnd()!=Kind ||
                Kind.IsEmpty() || Kind.Len()>=NAME_SIZE || FName(*Kind).IsNone() || Out.TraversableKinds.Contains(FName(*Kind)))
            { Error=TEXT("A migration corridor requires distinct canonical Location kinds."); return false; }
            Out.TraversableKinds.Add(FName(*Kind));
        }
    }
    if (O->HasField(TEXT("food")))
    {
        const TArray<TSharedPtr<FJsonValue>>* Rows=nullptr; TSet<FOGContentId> Seen;
        if (!O->TryGetArrayField(TEXT("food"),Rows) || !Rows)
        { Error=TEXT("Population food relationships must be an ordered list."); return false; }
        for (const auto& Row:*Rows)
        {
            FOGEcologyFoodLink Food;
            if (!Row || !Row->TryGetObject(Rule) || !Rule || !*Rule ||
                !(*Rule)->TryGetStringField(TEXT("harvest_rule_id"),Food.Rule.Value) || !Food.Rule.IsValid() ||
                Seen.Contains(Food.Rule) || !PopulationSpan(*Rule,TEXT("sites_per_cycle"),Food.Sites) ||
                !PopulationQuantity(*Rule,TEXT("maximum_units"),Food.Units,true) ||
                !PopulationQuantity(*Rule,TEXT("minimum_remaining"),Food.Protected) ||
                !PopulationQuantity(*Rule,TEXT("energy_per_unit"),Food.EnergyPerUnit,true) ||
                !PopulationPredicate(*Rule,Food.Requirements,Error))
            { if (Error.IsEmpty()) Error=TEXT("Each food link needs one distinct source, foraging effort, retained stock, yield and conditions."); return false; }
            Seen.Add(Food.Rule); Out.Food.Add(MoveTemp(Food));
        }
    }
    return true;
}

bool FOGEcologyPopulation::Validate(const FOGWorldConstructionArchetype& A,const TSharedPtr<FJsonObject>& Properties,
    const UOGEcologyHarvestDefinition* Rule,FString& Error)
{
    if (!Properties->HasField(TEXT("population_v1"))) return true;
    const TSharedPtr<FJsonObject>* Object=nullptr;
    FOGEcologyPopulation P;
    if (!A.EcologyDefinitionId.IsValid() || !Properties->TryGetObjectField(TEXT("population_v1"),Object) || !Object ||
        !Parse(*Object,P,Error) || (P.Initial>0)!=A.bInitialEcologyOccupied)
    { if (Error.IsEmpty()) Error=TEXT("A population must agree with its exact ecology source and initial occupancy."); return false; }
    if (Rule && ((P.Recruitment>0 && !Rule->bAllowReproduction) || (P.Channel.IsValid() && !Rule->bAllowMigration)))
    { Error=TEXT("The harvest source does not admit the selected reproduction or migration mechanism."); return false; }
    for (const auto& Food:P.Food)
        if (Food.Rule==A.EcologyDefinitionId ||
            !A.OperationalDefinitions.ContainsByPredicate([&](const auto& Ref)
                {return Ref.System==UOGEcologyHarvestDefinition::SystemId() && Ref.Id==Food.Rule;}))
        { Error=TEXT("Food relationships require a different installed population declared by the construction source."); return false; }
    return true;
}

bool FOGEcologyPopulation::Bind(IOGWorldStore& Store,const FOGEntityId& Location,int64 At,
    const TSharedPtr<FJsonObject>& Payload,FString& Error) const
{
    FOGEntityId Current=Location; TSet<FOGEntityId> Visited;
    const int32 Depth=Channel.IsValid()?AncestorDepth:1;
    for (int32 Index=0;Index<Depth;++Index)
    {
        FOGLocationRecord Site; bool Found=false;
        if (!Current.IsValid() || Visited.Contains(Current) ||
            !Store.TryReadLocation(Current,Found,Site,Error) || !Found || Site.CreatedWorldTick>At ||
            Site.LatestGeometryWorldTick>At || !Site.ParentLocationId.IsValid())
        { if (Error.IsEmpty()) Error=TEXT("This population's geographic scope has no exact physical ancestry."); return false; }
        Visited.Add(Current); Current=Site.ParentLocationId;
        if (Index==0) Payload->SetStringField(TEXT("population_parent_id"),Current.ToString());
    }
    FOGLocationRecord Root; bool Found=false;
    if (Visited.Contains(Current) || !Store.TryReadLocation(Current,Found,Root,Error) ||
        !Found || Root.CreatedWorldTick>At || Root.LatestGeometryWorldTick>At)
    { if (Error.IsEmpty()) Error=TEXT("A population cannot be established against an absent or future ancestor."); return false; }
    if (Channel.IsValid())
    {
        Payload->SetStringField(TEXT("population_network_root_id"),Current.ToString());
        Payload->SetStringField(TEXT("population_channel_id"),Channel.ToString());
    }
    return true;
}
