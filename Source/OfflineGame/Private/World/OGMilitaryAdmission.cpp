#include "OGMilitaryAdmission.h"
#include "OGMilitaryLogisticsInternal.h"
#include "Persistence/OGWorldStore.h"
#include "World/OGSovereigntyService.h"
#include "OGMilitaryObjectives.h"

namespace OGMilitaryAdmission
{
using namespace OGMilitaryLogistics;
namespace
{
using FRecord=TSharedPtr<FJsonObject>;
using FRows=TArray<TSharedPtr<FJsonValue>>;
constexpr const TCHAR* ScopesKey=TEXT("command_scopes_v1");

bool Decode(const FRecord& State,FOGMilitaryOperationRequest& R,FString& Error)
{
    R.LocationId=Id(State,TEXT("location_id")); R.TerritoryId=Id(State,TEXT("territory_id"));
    FString Objective;
    if (State->TryGetStringField(TEXT("objective_id"),Objective)) R.ObjectiveId=FOGContentId(Objective);
    if (!OGMilitaryObjectives::ReadIntent(State,R,Error)) return false;
    return (!State->HasField(TEXT("army_ids")) || Ids(State,TEXT("army_ids"),R.ArmyIds,Error)) &&
        (!State->HasField(TEXT("opposing_army_ids")) || Ids(State,TEXT("opposing_army_ids"),R.OpposingArmyIds,Error)) &&
        (!State->HasField(TEXT("facility_ids")) || Ids(State,TEXT("facility_ids"),R.FacilityIds,Error));
}

bool Same(const FOGMilitaryOperationRequest& A,const FOGMilitaryOperationRequest& B)
{
    // Order matters: the first assigned force supplies the army binding
    // and a facility/force ordinal can select a particular consequence.
    return A.OrderId==B.OrderId && A.IssuerId==B.IssuerId && A.WarId==B.WarId && A.FrontId==B.FrontId &&
        A.LocationId==B.LocationId && A.TerritoryId==B.TerritoryId && A.DefinitionId==B.DefinitionId &&
        A.ObjectiveId==B.ObjectiveId && A.ObjectiveScope==B.ObjectiveScope &&
        A.bDeclareObjective==B.bDeclareObjective && A.ArmyIds==B.ArmyIds && A.OpposingArmyIds==B.OpposingArmyIds &&
        A.FacilityIds==B.FacilityIds;
}

bool Rejoin(IOGWorldStore& Store,const FOGMilitaryOperationRequest& R,const TArray<FOGArmyRecord>& Own,
    const FOGEntityId& Operation,const FRecord& State,int64 At,FString& Denied,FString& Error)
{
    Denied.Reset();
    const auto Refuse=[&](const TCHAR* Why){ Denied=Why; return true; };
    if (!R.IssuerId.IsValid() || !R.DefinitionId.IsValid() || Own.IsEmpty() || Own.Num()!=R.ArmyIds.Num() || At<0)
        return Refuse(TEXT("The order has no current issuer or assigned force."));
    if (!R.ObjectiveId.IsEmpty() && !R.ObjectiveId.IsValid())
        return Refuse(TEXT("The selected objective has no valid content identity."));
    bool Found=false;
    FOGEntityId Recipient;
    bool Receives=!R.OrderId.IsValid();
    if (R.FrontId.IsValid())
    {
        FOGWarFrontRecord Front;
        if (!Store.TryReadWarFront(R.FrontId,Found,Front,Error)) return false;
        if (!Found || Front.WarId!=R.WarId || Front.StartWorldTick>At ||
            (Front.LocationId.IsValid() && Front.LocationId!=R.LocationId) ||
            (Front.bHasEndWorldTick && Front.EndWorldTick<=At))
            return Refuse(TEXT("The original front is no longer active at the selected location."));
    }
    if (R.LocationId.IsValid())
    {
        FOGLocationRecord Site;
        if (!Store.TryReadLocation(R.LocationId,Found,Site,Error)) return false;
        if (!Found || Site.CreatedWorldTick>At)
            return Refuse(TEXT("The operation's location does not exist at this boundary."));
    }
    if (R.OrderId.IsValid())
    {
        FOGWarOrderRecord Order;
        if (!Store.TryReadWarOrder(R.OrderId,Found,Order,Error)) return false;
        if (!Found || Order.OrderId!=R.OrderId || Order.IssuedWorldTick>At ||
            (!Operation.IsValid() && Order.OutcomeState!=TEXT("pending")))
            return Refuse(TEXT("The original order is no longer pending at this boundary."));
        if (Operation.IsValid())
        {
            FRecord Outcome;
            if (!Parse(Order.OutcomeJson,Outcome,Error)) return false;
            if (Order.OutcomeState!=TEXT("delayed") || Id(Outcome,TEXT("operation_id"))!=Operation)
            { Error=TEXT("The waiting operation has lost its exact original order response."); return false; }
        }
        FOGMilitaryOperationRequest Original;
        if (!DecodeOrder(Store,Order,Original,Error)) return false;
        if (!Same(Original,R)) return Refuse(TEXT("The current request differs from the original order."));
        Recipient=Order.RecipientEntityId;
        if (!Recipient.IsValid()) return Refuse(TEXT("The original order has lost its recipient."));
        Receives=Own.ContainsByPredicate([&](const auto& Army)
        {
            return Army.ArmyId==Recipient || Army.FactionId==Recipient || Army.CommanderEntityIds.Contains(Recipient);
        });
    }
    else if (Operation.IsValid())
    { Error=TEXT("The waiting operation has lost its original order."); return false; }

    const FRows* OriginalScopes=nullptr;
    if (Operation.IsValid() && State->HasField(ScopesKey) &&
        (!State->TryGetArrayField(ScopesKey,OriginalScopes) || !OriginalScopes || OriginalScopes->Num()!=Own.Num()))
    { Error=TEXT("The military command enrollment is incomplete."); return false; }
    TSet<FOGEntityId> Seen;
    FRows Scopes;
    for (int32 Index=0;Index<Own.Num();++Index)
    {
        const auto& Army=Own[Index];
        if (Army.ArmyId!=R.ArmyIds[Index] || Seen.Contains(Army.ArmyId))
            return Refuse(TEXT("The force roster is not the exact ordered set of assigned armies."));
        Seen.Add(Army.ArmyId);
        FOGFactionRecord Faction;
        if (!Store.TryReadFaction(Army.FactionId,Found,Faction,Error)) return false;
        if (!Found || Faction.FactionId!=Army.FactionId)
            return Refuse(TEXT("An assigned force has lost its faction."));
        auto Scope=R.TerritoryId;
        if (OriginalScopes)
        {
            const auto& Entry=(*OriginalScopes)[Index];
            const FRecord* Seat=nullptr;
            if (!Entry || !Entry->TryGetObject(Seat) || !Seat || !*Seat ||
                Id(*Seat,TEXT("army_id"))!=Army.ArmyId || !(*Seat)->HasField(TEXT("scope_id")))
            { Error=TEXT("Military command scope does not match the retained force."); return false; }
            if (Id(*Seat,TEXT("faction_id"))!=Army.FactionId)
                return Refuse(TEXT("An assigned force has changed faction."));
            Scope=Id(*Seat,TEXT("scope_id"));
            if (R.TerritoryId.IsValid() && Scope!=R.TerritoryId)
            { Error=TEXT("The actual order and retained military scope disagree."); return false; }
        }
        else if (!Scope.IsValid() && Army.LocationId.IsValid())
        {
            // Same fallback as autonomous command selection. Freeze the
            // original scope; moving later cannot silently swap delegations.
            FOGLocationRecord Origin;
            if (!Store.TryReadLocation(Army.LocationId,Found,Origin,Error)) return false;
            if (Found && Origin.CreatedWorldTick<=At) Scope=Origin.TerritoryId;
        }
        bool Authorized=R.IssuerId==Faction.FactionId || R.IssuerId==Faction.LeaderRulerId;
        if (!Authorized && Faction.LeaderRulerId.IsValid() && Scope.IsValid() &&
            !FOGSovereigntyService(Store).HasDelegatedPermission(Faction.LeaderRulerId,R.IssuerId,Scope,
                TEXT("military"),At,Authorized,Error)) return false;
        if (!Authorized) return Refuse(TEXT("The issuer no longer commands the assigned forces."));
        if (!Receives && Faction.LeaderRulerId.IsValid())
        {
            Receives=Recipient==Faction.LeaderRulerId;
            if (!Receives && Scope.IsValid() &&
                !FOGSovereigntyService(Store).HasDelegatedPermission(Faction.LeaderRulerId,Recipient,Scope,
                    TEXT("military"),At,Receives,Error)) return false;
        }
        if (State && !Operation.IsValid())
        {
            auto Row=MakeShared<FJsonObject>(); Put(Row,TEXT("army_id"),Army.ArmyId);
            Put(Row,TEXT("faction_id"),Army.FactionId); Put(Row,TEXT("scope_id"),Scope);
            Scopes.Add(MakeShared<FJsonValueObject>(Row));
        }
    }
    if (!Receives) return Refuse(TEXT("The original recipient is not assigned to these forces."));
    if (State && !Operation.IsValid()) State->SetArrayField(ScopesKey,MoveTemp(Scopes));
    return true;
}
}

bool DecodeOrder(IOGWorldStore& Store,const FOGWarOrderRecord& Order,FOGMilitaryOperationRequest& Out,FString& Error)
{
    Out={}; Out.IssuerId=Order.IssuerEntityId; Out.WarId=Order.WarId; Out.FrontId=Order.FrontId;
    Out.OrderId=Order.OrderId; Out.DefinitionId=Order.IntentId;
    FRecord Bindings;
    if (!Parse(Order.ConstraintsJson,Bindings,Error) || !Decode(Bindings,Out,Error)) return false;
    if (!Bindings->HasField(TEXT("army_ids"))) Out.ArmyIds.Add(Order.RecipientEntityId);
    if (!Out.LocationId.IsValid() && Out.FrontId.IsValid())
    {
        bool Found=false; FOGWarFrontRecord Front;
        if (!Store.TryReadWarFront(Out.FrontId,Found,Front,Error)) return false;
        if (Found) Out.LocationId=Front.LocationId;
    }
    return true;
}

bool Admit(IOGWorldStore& Store,const FOGMilitaryOperationRequest& R,const TArray<FOGArmyRecord>& Own,
    int64 At,const FRecord& Enrollment,FString& Denied,FString& Error)
{
    return Rejoin(Store,R,Own,{},Enrollment,At,Denied,Error);
}

bool Continue(IOGWorldStore& Store,const FOGEntityId& Operation,const FRecord& State,
    const TArray<FOGArmyRecord>& Own,int64 At,FString& Denied,FString& Error)
{
    FOGMilitaryOperationRequest R;
    R.OrderId=Id(State,TEXT("order_id")); R.WarId=Id(State,TEXT("war_id")); R.FrontId=Id(State,TEXT("front_id"));
    R.IssuerId=Id(State,TEXT("owner_id")); R.DefinitionId=FOGContentId(State->GetStringField(TEXT("definition_id")));
    if (!Decode(State,R,Error) || !Rejoin(Store,R,Own,Operation,State,At,Denied,Error)) return false;
    return !Denied.IsEmpty() || State->GetStringField(TEXT("status"))==TEXT("awaiting_outcome") ||
        OGMilitaryObjectives::RejoinUnpaid(Store,R,State,At,Denied,Error);
}

bool EnrolledScope(const FRecord& State,const FOGArmyRecord& Army,FOGEntityId& Out)
{
    Out=Id(State,TEXT("territory_id"));
    if (!State->HasField(ScopesKey)) return true;
    const FRows* Rows=nullptr;
    if (!State->TryGetArrayField(ScopesKey,Rows) || !Rows) return false;
    for (const auto& Row:*Rows)
    {
        const FRecord* Seat=nullptr;
        if (!Row || !Row->TryGetObject(Seat) || !Seat || !*Seat) return false;
        if (Id(*Seat,TEXT("army_id"))!=Army.ArmyId) continue;
        const auto Scope=Id(*Seat,TEXT("scope_id"));
        if (Id(*Seat,TEXT("faction_id"))!=Army.FactionId || (Out.IsValid() && Scope!=Out)) return false;
        Out=Scope;
        return true;
    }
    return false;
}
}
