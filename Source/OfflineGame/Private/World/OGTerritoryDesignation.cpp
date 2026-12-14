#include "World/OGTerritoryControlService.h"

#include "Events/OGWorldEvent.h"
#include "OGSovereigntyJson.h"

namespace
{
bool StillRetained(const FOGTerritoryClaimRecord& Claim,int64 Tick)
{
    if (OGSovereigntyJson::Effective(Claim,Tick)) return true;
    return Claim.ControlState==TEXT("displaced") && Claim.ClaimStartWorldTick<=Tick &&
        Claim.UpdatedWorldTick<=Tick && Claim.bHasDisplacedWorldTick && Claim.DisplacedWorldTick<=Tick &&
        Claim.bHasReclaimDeadline && Tick<=Claim.ReclaimDeadlineWorldTick &&
        (!Claim.bHasEffectiveControlStart || Claim.EffectiveControlStartWorldTick<=Tick);
}

bool ReadEarlierChoice(IOGWorldStore& Store,const FOGEntityId& Ruler,int64 Tick,
    FOGEntityId& Choice,int64& ChosenAt,FString& Error)
{
    Choice={}; ChosenAt=-1;
    FOGWorldEventCursor Cursor;
    for (;;)
    {
        FOGWorldEventCursor Next;
        TArray<FOGWorldEvent> Page;
        if (!Store.ListWorldEventsPage(Ruler,TEXT("sovereignty.main_territory_changed"),false,
            64,Cursor,Page,Next,Error)) return false;
        for (const auto& Event:Page)
        {
            if (Event.PrimaryEntity!=Ruler || Event.WorldTick>Tick) continue;
            if (Event.WorldTick<ChosenAt) return true;
            TSharedPtr<FJsonObject> Payload;
            FOGEntityId Owner,Territory;
            if (!OGSovereigntyJson::Read(Event.PayloadJson,Payload,Error) ||
                !OGSovereigntyJson::Id(Payload,TEXT("ruler_id"),Owner) || Owner!=Ruler ||
                !OGSovereigntyJson::Id(Payload,TEXT("territory_id"),Territory) ||
                !Event.RelatedEntities.Contains(Territory))
            { Error=TEXT("A previous Main Territory order cannot be verified."); return false; }
            // Page order within a tick is the event identifier, not causal
            // order. Do not select an arbitrary winner for conflicting rows.
            if (ChosenAt==Event.WorldTick && Choice!=Territory) { Choice={}; return true; }
            Choice=Territory;
            ChosenAt=Event.WorldTick;
        }
        if (!Next.EventId.IsValid()) return true;
        if (Cursor.EventId.IsValid() && (Next.WorldTick>Cursor.WorldTick ||
            (Next.WorldTick==Cursor.WorldTick && Next.EventId.ToString()>=Cursor.EventId.ToString())))
        { Error=TEXT("Main Territory history failed to advance."); return false; }
        Cursor=Next;
    }
}

bool ReadPersonalDesignation(IOGWorldStore& Store,const FOGEntityId& Ruler,bool& Found,
    TSharedPtr<FJsonObject>& Runtime,FOGEntityId& Designated,int64& ObservedAt,FString& Error)
{
    using namespace OGSovereigntyJson;
    Designated={}; ObservedAt=-1;
    if (!Load(Store,StableId(TEXT("ruler_sovereignty_runtime"),Ruler.ToString()),
        TEXT("ruler_sovereignty_runtime"),Found,Runtime,Error)) return false;
    if (!Found) return true;
    FOGEntityId Owner,Request;
    if (!Id(Runtime,TEXT("ruler_id"),Owner) || Owner!=Ruler ||
        !Id(Runtime,TEXT("main_territory_id"),Designated,false) ||
        !Id(Runtime,TEXT("main_receipt_id"),Request,false) ||
        !Integer(Runtime,TEXT("main_observed_world_tick"),ObservedAt,-1) || ObservedAt< -1)
    { Error=TEXT("The personal Main Territory record is inconsistent."); return false; }
    // Older per-Ruler saves did not carry a request reference. Do not invent
    // either a date or an event for an old designation.
    if (!Request.IsValid()) return true;
    bool HasEvent=false;
    FOGWorldEvent Event;
    TSharedPtr<FJsonObject> Payload;
    FOGEntityId Territory;
    if (!Store.TryReadWorldEvent(Request,HasEvent,Event,Error)) return false;
    if (!HasEvent || Event.EventId!=Request || Event.PrimaryEntity!=Ruler ||
        Event.EventType!=TEXT("sovereignty.main_territory_changed") || Event.WorldTick!=ObservedAt ||
        !Designated.IsValid() || !Event.RelatedEntities.Contains(Designated) ||
        !Read(Event.PayloadJson,Payload,Error) || !Id(Payload,TEXT("ruler_id"),Owner) || Owner!=Ruler ||
        !Id(Payload,TEXT("territory_id"),Territory) || Territory!=Designated)
    { Error=TEXT("The Main Territory designation no longer matches its issued order."); return false; }
    return true;
}
}

bool FOGTerritoryControlService::ListRetainedHoldings(const FOGEntityId& RulerId,int64 WorldTick,
    TArray<FOGTerritoryClaimRecord>& OutClaims,FOGEntityId& OutMainTerritory,FString& OutError) const
{
    OutClaims.Reset(); OutMainTerritory={}; OutError.Reset();
    if (!RulerId.IsValid() || WorldTick<0)
    { OutError=TEXT("Holdings require a Ruler and an observation time."); return false; }
    TArray<FOGTerritoryClaimRecord> Claims;
    if (!Store.ListTerritoryClaimsByRuler(RulerId,Claims,OutError)) return false;
    Claims.RemoveAll([&](const auto& Claim)
        {return Claim.RulerId!=RulerId || !StillRetained(Claim,WorldTick);});
    Claims.Sort([](const auto& A,const auto& B)
    {
        const bool GraceA=A.ControlState==TEXT("displaced"),GraceB=B.ControlState==TEXT("displaced");
        if (GraceA!=GraceB) return !GraceA;
        if (A.UpdatedWorldTick!=B.UpdatedWorldTick) return A.UpdatedWorldTick>B.UpdatedWorldTick;
        return A.ClaimId.ToString()<B.ClaimId.ToString();
    });
    TSharedPtr<FJsonObject> State;
    bool Found=false;
    FOGEntityId Selected;
    int64 ObservedAt=-1;
    if (!ReadPersonalDesignation(Store,RulerId,Found,State,Selected,ObservedAt,OutError)) return false;
    if (Found && ObservedAt>WorldTick && !ReadEarlierChoice(Store,RulerId,WorldTick,Selected,ObservedAt,OutError))
        return false;
    for (const auto& Claim:Claims)
    {
        if (Found)
        {
            if (ObservedAt>WorldTick || Selected!=Claim.TerritoryId) continue;
            const int64 Since=Claim.bHasEffectiveControlStart?Claim.EffectiveControlStartWorldTick:Claim.ClaimStartWorldTick;
            if (ObservedAt>=0 && Since>ObservedAt) continue; // Fresh conquest, not continuity.
            OutMainTerritory=Selected;
            break;
        }
        // Only a legacy sole owner may read the former shared cache. Another
        // co-sovereign (or the next Ruler) does not inherit that choice.
        bool HasTerritory=false;
        FOGTerritoryRecord Territory;
        if (!Store.TryReadTerritory(Claim.TerritoryId,HasTerritory,Territory,OutError)) return false;
        if (HasTerritory && Territory.RulerId==RulerId && Territory.bMainTerritory)
        { OutMainTerritory=Claim.TerritoryId; break; }
    }
    OutClaims=MoveTemp(Claims);
    return true;
}

bool FOGTerritoryControlService::RefreshTerritoryProjection(const FOGEntityId& TerritoryId,int64 WorldTick,FString& OutError)
{
    using namespace OGSovereigntyJson;
    if (!Store.IsWriteTransactionActive() || !TerritoryId.IsValid() || WorldTick<0)
    { OutError=TEXT("Territory projection must share the control mutation."); return false; }
    bool Found=false;
    FOGTerritoryRecord Territory;
    TArray<FOGTerritoryClaimRecord> Claims;
    FOGTerritoryEffectiveControlResult Control;
    if (!Store.TryReadTerritory(TerritoryId,Found,Territory,OutError) || !Found ||
        !Store.ListTerritoryClaimsByTerritory(TerritoryId,Claims,OutError) ||
        !EvaluateEffectiveControl(TerritoryId,WorldTick,Control,OutError)) return false;
    const auto NextOwner=Control.EffectiveRulerIds.Num()==1?Control.EffectiveRulerIds[0]:FOGEntityId();
    const FName NextState=Control.EffectiveRulerIds.IsEmpty()?FName(TEXT("neutral")):
        (Control.bContested?FName(TEXT("contested")):(NextOwner.IsValid()?FName(TEXT("controlled")):FName(TEXT("co_sovereign"))));
    TSet<FOGEntityId> Affected,Retained;
    if (Territory.RulerId.IsValid()) Affected.Add(Territory.RulerId);
    for (const auto& Claim:Claims)
    {
        if (Claim.UpdatedWorldTick>WorldTick || Claim.ClaimStartWorldTick>WorldTick)
        { OutError=TEXT("A later control record cannot be rewritten by an earlier consequence."); return false; }
        if (StillRetained(Claim,WorldTick))
        {
            Affected.Add(Claim.RulerId);
            Retained.Add(Claim.RulerId);
        }
        else if (Claim.UpdatedWorldTick==WorldTick) Affected.Add(Claim.RulerId);
    }
    bool Main=false;
    for (const auto& Owner:Affected)
    {
        TSharedPtr<FJsonObject> Runtime;
        FOGEntityId Selected;
        int64 ObservedAt=-1;
        if (!ReadPersonalDesignation(Store,Owner,Found,Runtime,Selected,ObservedAt,OutError)) return false;
        const bool Legacy=!Found && Territory.bMainTerritory && Owner==Territory.RulerId;
        if (!Legacy && Selected!=TerritoryId) continue;
        if (ObservedAt>WorldTick)
        { OutError=TEXT("A newer Main Territory choice cannot be changed by earlier control."); return false; }
        const bool HasContinuity=Retained.Contains(Owner) && (ObservedAt<0 || Claims.ContainsByPredicate([&](const auto& Claim)
        {
            return Claim.RulerId==Owner && StillRetained(Claim,WorldTick) &&
                (Claim.bHasEffectiveControlStart?Claim.EffectiveControlStartWorldTick:Claim.ClaimStartWorldTick)<=ObservedAt;
        }));
        if (HasContinuity && Owner==NextOwner) Main=true;
        if (HasContinuity && !Legacy) continue;
        // Move a legacy choice to its actual owner before the denormalized
        // Territory row becomes neutral or shared. Grace preserves the choice,
        // not an exclusive right to operate from a displaced holding.
        Runtime->SetStringField(TEXT("ruler_id"),Owner.ToString());
        PutInteger(Runtime,TEXT("main_observed_world_tick"),WorldTick);
        Runtime->RemoveField(TEXT("main_receipt_id"));
        if (HasContinuity) Runtime->SetStringField(TEXT("main_territory_id"),TerritoryId.ToString());
        else Runtime->RemoveField(TEXT("main_territory_id"));
        if (!Save(Store,StableId(TEXT("ruler_sovereignty_runtime"),Owner.ToString()),
            TEXT("ruler_sovereignty_runtime"),WorldTick,Runtime,OutError)) return false;
    }
    if (Territory.ControlState==NextState && Territory.RulerId==NextOwner && Territory.bMainTerritory==Main)
        return true;
    Territory.ControlState=NextState;
    Territory.RulerId=NextOwner;
    Territory.bMainTerritory=Main;
    return Store.UpsertTerritory(Territory,WorldTick,OutError);
}
