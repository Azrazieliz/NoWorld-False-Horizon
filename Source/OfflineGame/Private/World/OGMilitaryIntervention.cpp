#include "World/OGMilitaryIntervention.h"
#include "OGMilitaryAdmission.h"
#include "Combat/OGCombatActionJournal.h"
#include "Combat/OGTurnBattle.h"
#include "Persistence/OGWorldStore.h"
#include "World/OGSovereigntyService.h"
#include "World/OGWorldSurface.h"
#include "OGMilitaryLogisticsInternal.h"
#include "OGSovereigntyJson.h"
#include "JsonObjectConverter.h"
#include "Misc/ScopeExit.h"
#include "Misc/SecureHash.h"

namespace OGMilitaryIntervention
{
using namespace OGMilitaryLogistics;
namespace
{
using FRecord=TSharedPtr<FJsonObject>;
using FRows=TArray<TSharedPtr<FJsonValue>>;
constexpr const TCHAR* AdmissionKey=TEXT("phase_admission_receipt_id");
constexpr const TCHAR* ObservationKey=TEXT("physical_intervention_v1");

bool Fail(FString& Error,const TCHAR* Reason) { Error=Reason; return false; }

bool Earlier(IOGWorldStore& Store,const FOGEntityId& A,const FOGEntityId& B,bool& Before,FString& Error)
{
    bool Comparable=false; Before=false;
    if (!Store.WasEventAppendedBefore(A,B,Comparable,Before,Error)) return false;
    return Comparable || Fail(Error,TEXT("A strategic intervention lost one of its ordered receipts."));
}

bool TeamNumber(double Value,int32& Team)
{
    if (!FMath::IsFinite(Value) || Value<0 || Value>MAX_int32 || Value!=static_cast<int32>(Value)) return false;
    Team=static_cast<int32>(Value);
    return true;
}

struct FAction
{
    FOGEntityId Battle,Opening,Ruler,Source,Receipt,Claim;
    int64 Opened=-1,At=-1;
    TMap<FOGEntityId,int32> Teams;
    TSet<int32> Living;
    TSet<FOGEntityId> Targets,Changed;
    bool Terminal=false,Command=false,Direct=false;
};

/** RelatedEntities also contains passive spectators and indirect
 * dependencies. Only the exact native roster and formation assign sides. */
bool Formation(const FOGWorldEvent& Opening,const FRecord& Body,FAction& A)
{
    const FRows *Units=nullptr,*Teams=nullptr;
    if (!Body->TryGetArrayField(TEXT("opening_units"),Units) || !Units ||
        !Body->TryGetArrayField(TEXT("opening_formation"),Teams) || !Teams) return false;
    TSet<FOGEntityId> Roster; TSet<int32> Seen;
    for (const auto& Value:*Units)
    {
        const FRecord* Seat=nullptr;
        if (!Value || !Value->TryGetObject(Seat) || !Seat || !*Seat) return false;
        const auto Unit=Id(*Seat,TEXT("unit_id"));
        if (!Unit.IsValid() || Roster.Contains(Unit) || !Opening.RelatedEntities.Contains(Unit)) return false;
        Roster.Add(Unit);
    }
    for (const auto& Value:*Teams)
    {
        const FRecord* Side=nullptr; const FRows* Lanes=nullptr; int32 Team=0; double Number=0;
        if (!Value || !Value->TryGetObject(Side) || !Side || !*Side ||
            !(*Side)->TryGetNumberField(TEXT("team_index"),Number) || !TeamNumber(Number,Team) ||
            Seen.Contains(Team) || !(*Side)->TryGetArrayField(TEXT("lanes"),Lanes) || !Lanes) return false;
        Seen.Add(Team);
        for (const auto& Lane:*Lanes)
        {
            const FRecord* Row=nullptr; TArray<FOGEntityId> Ordered; FString Ignored;
            if (!Lane || !Lane->TryGetObject(Row) || !Row || !*Row ||
                !Ids(*Row,TEXT("ordered_unit_ids"),Ordered,Ignored)) return false;
            for (const auto& Unit:Ordered)
            {
                if (!Roster.Contains(Unit) || A.Teams.Contains(Unit)) return false;
                A.Teams.Add(Unit,Team);
            }
        }
    }
    for (int32 Team:A.Living) if (!Seen.Contains(Team)) return false;
    return Seen.Num()>=2;
}

bool ReadAction(IOGWorldStore& Store,const FOGWorldEvent& Event,FAction& A,bool& Tactical,FString& Error)
{
    Tactical=false; A={};
    A.Command=Event.EventType==TEXT("combat.ruler_command");
    A.Direct=A.Command || Event.EventType==TEXT("combat.turn_action_resolved") ||
        Event.EventType==TEXT("combat.world_impact_resolved");
    const bool Periodic=Event.EventType==TEXT("combat.world_clock_advanced") ||
        Event.EventType==TEXT("combat.native_fields_observed");
    if (!A.Direct && !Periodic)
    {
        // These are legitimate combat observations, not resolved attacks.
        if (Event.EventType==TEXT("combat.earned_kits_admitted") || Event.EventType==TEXT("combat.world_party_configured") ||
            Event.EventType==TEXT("combat.world_party_switched") || Event.EventType==TEXT("combat.world_withdrawal_changed") ||
            Event.EventType==TEXT("combat.world_projectile_launched") || Event.EventType==TEXT("combat.world_projectile_contact") ||
            Event.EventType==TEXT("combat.world_projectile_retired")) return true;
        return Fail(Error,TEXT("That event is not a military intervention source."));
    }
    FRecord Body; double Version=0,Status=0;
    if (!Parse(Event.PayloadJson,Body,Error)) return false;
    if (!Body->TryGetNumberField(TEXT("combat_receipt_chain_version"),Version) || Version!=1 ||
        !Body->TryGetNumberField(TEXT("battle_status_after"),Status)) return true;
    A.Terminal=Status==static_cast<uint8>(EOGTurnBattleStatus::Completed);
    if (Periodic && !A.Terminal) return true;
    FString TerminalProof;
    if (A.Terminal && (!Body->TryGetStringField(TEXT("terminal_reward_roster_proof"),TerminalProof) || TerminalProof.IsEmpty())) return true;
    A.Battle=Id(Body,TEXT("battle_id")); A.Ruler=Event.PrimaryEntity;
    A.Receipt=Event.EventId; A.At=Event.WorldTick;
    if (!A.Battle.IsValid() || !A.Ruler.IsValid() || !Event.RelatedEntities.Contains(A.Battle)) return true;
    A.Opening=FOGCombatActionJournal::EncounterOpeningReceiptId(A.Battle);
    A.Claim=OGSovereigntyJson::StableId(TEXT("military_intervention_v1"),A.Battle.ToString());
    const auto Previous=Id(Body,TEXT("previous_combat_receipt_id"));
    if (!Previous.IsValid() || Previous==A.Receipt) return true;
    const FRows *Living=nullptr,*Deltas=nullptr;
    if (!Body->TryGetArrayField(TEXT("living_team_indices_after"),Living) || !Living ||
        !Body->TryGetArrayField(TEXT("unit_deltas"),Deltas) || !Deltas) return true;
    for (const auto& Value:*Living)
    {
        double Number=0; int32 Team=0;
        if (!Value || !Value->TryGetNumber(Number) || !TeamNumber(Number,Team) || A.Living.Contains(Team)) return true;
        A.Living.Add(Team);
    }
    for (const auto& Value:*Deltas)
    {
        const FRecord* Row=nullptr;
        if (!Value || !Value->TryGetObject(Row) || !Row || !*Row) return true;
        const auto Unit=Id(*Row,TEXT("unit_id"));
        FString Before,After; double From=0,To=0;
        if (!Unit.IsValid() || !Event.RelatedEntities.Contains(Unit)) return true;
        if (((*Row)->TryGetStringField(TEXT("hp_exact_before"),Before) &&
             (*Row)->TryGetStringField(TEXT("hp_exact_after"),After) && Before!=After) ||
            ((*Row)->TryGetNumberField(TEXT("presence_before"),From) &&
             (*Row)->TryGetNumberField(TEXT("presence_after"),To) && From!=To)) A.Changed.Add(Unit);
    }
    if (Periodic && A.Changed.IsEmpty()) return true;
    bool Found=false; FOGWorldEvent Opening; FRecord Root;
    if (!Store.TryReadWorldEvent(A.Opening,Found,Opening,Error)) return false;
    if (!Found || Opening.EventId!=A.Opening || Opening.EventType!=TEXT("combat.encounter_started") ||
        Opening.PrimaryEntity!=A.Ruler || Opening.WorldTick<0 || Opening.WorldTick>A.At ||
        !Opening.RelatedEntities.Contains(A.Battle)) return true;
    A.Opened=Opening.WorldTick;
    if (!Parse(Opening.PayloadJson,Root,Error)) return false;
    if (Id(Root,TEXT("battle_id"))!=A.Battle ||
        !Root->TryGetNumberField(TEXT("combat_receipt_chain_version"),Version) || Version!=1 ||
        Root->HasField(TEXT("previous_combat_receipt_id")) || !Formation(Opening,Root,A)) return true;
    if (A.Direct)
    {
        TArray<FOGEntityId> Targets; FString Ignored;
        A.Source=Id(Body,TEXT("source_unit_id"));
        if (!Id(Body,TEXT("action_id")).IsValid() || !Event.RelatedEntities.Contains(A.Source) ||
            (A.Command?A.Source!=A.Ruler:!A.Teams.Contains(A.Source)) ||
            !Ids(Body,TEXT("target_unit_ids"),Targets,Ignored)) return true;
        for (const auto& Target:Targets)
            if (A.Teams.Contains(Target) && Event.RelatedEntities.Contains(Target)) A.Targets.Add(Target);
    }
    bool Ordered=false;
    if (Previous!=A.Opening)
    {
        FOGWorldEvent Parent; FRecord Prior;
        if (!Store.TryReadWorldEvent(Previous,Found,Parent,Error)) return false;
        if (!Found || Parent.EventId!=Previous || Parent.PrimaryEntity!=A.Ruler ||
            Parent.WorldTick<A.Opened || Parent.WorldTick>A.At || !Parent.RelatedEntities.Contains(A.Battle) ||
            !FOGCombatActionJournal::IsEncounterReceipt(Parent.EventType) || Parent.EventType==TEXT("combat.encounter_started")) return true;
        if (!Parse(Parent.PayloadJson,Prior,Error) || !Earlier(Store,A.Opening,Previous,Ordered,Error)) return false;
        if (!Ordered || Id(Prior,TEXT("battle_id"))!=A.Battle ||
            !Prior->TryGetNumberField(TEXT("combat_receipt_chain_version"),Version) || Version!=1 ||
            !Id(Prior,TEXT("previous_combat_receipt_id")).IsValid()) return true;
    }
    if (!Earlier(Store,Previous,A.Receipt,Ordered,Error)) return false;
    Tactical=Ordered;
    return true;
}

bool Paid(IOGWorldStore& Store,const FOGEntityId& Operation,const FRecord& State,const FAction& A,
    bool& Eligible,FString& Error)
{
    Eligible=false;
    const auto Admission=Id(State,AdmissionKey);
    if (!Admission.IsValid()) return true; // An unanchored historical phase stays on its ordinary timer.
    int64 Start=0; bool Found=false,Before=false; FOGWorldEvent PaidEvent; FRecord P;
    if (!Tick(State,TEXT("phase_start_tick"),Start,Error)) return false;
    if (Start>A.Opened) return true;
    if (!Store.TryReadWorldEvent(Admission,Found,PaidEvent,Error)) return false;
    const bool Initial=PaidEvent.EventType==TEXT("war.operation_started");
    FString Outcome,Phase;
    if (!Found || PaidEvent.EventId!=Admission || PaidEvent.PrimaryEntity!=Operation || PaidEvent.WorldTick!=Start ||
        (!Initial && PaidEvent.EventType!=TEXT("war.operation_reconsidered")) ||
        !PaidEvent.RelatedEntities.Contains(Id(State,TEXT("war_id"))) ||
        !PaidEvent.RelatedEntities.Contains(Id(State,TEXT("order_id"))) ||
        !Parse(PaidEvent.PayloadJson,P,Error) || Id(P,TEXT("operation_id"))!=Operation ||
        !P->TryGetStringField(Initial?TEXT("status"):TEXT("outcome"),Outcome) || Outcome!=TEXT("active") ||
        !P->TryGetStringField(TEXT("phase_id"),Phase) || Phase!=State->GetStringField(TEXT("phase_id")))
        return Fail(Error,TEXT("The military phase lost its actual paid admission receipt."));
    if (!Earlier(Store,Admission,A.Opening,Before,Error)) return false;
    Eligible=Before;
    return true;
}

struct FSide
{
    TArray<FOGEntityId> Units;
    int32 Team=INDEX_NONE;
    bool Mixed=false;
};

struct FParties
{
    FSide Own,Opposing;
    FOGEntityId Operation,Admission,Location;
    bool Separated() const
    {
        return !Own.Mixed && !Opposing.Mixed && Own.Team>=0 && Opposing.Team>=0 && Own.Team!=Opposing.Team;
    }
};

bool Locate(IOGWorldStore& Store,const FAction& A,const FOGEntityId& Location,
    const FOGEntityId& Unit,FSide& Side,FString& Error)
{
    const auto* Team=A.Teams.Find(Unit);
    if (!Team || Side.Units.Contains(Unit)) return true;
    FOGWorldPresenceRecord Position; bool Found=false;
    if (!Store.TryReadWorldPresence(Unit,Found,Position,Error)) return false;
    // A later presence update cannot prove a participant was here when
    // this encounter opened. Do not infer this from ownership or a menu.
    if (!Found || Position.EntityId!=Unit || Position.LocationId!=Location ||
        Position.UpdatedWorldTick<0 || Position.UpdatedWorldTick>A.Opened) return true;
    if (Side.Team!=INDEX_NONE && Side.Team!=*Team) Side.Mixed=true;
    Side.Team=*Team; Side.Units.Add(Unit);
    return true;
}

bool Participants(IOGWorldStore& Store,const FAction& A,const FRecord& State,
    const FOGEntityId& Operation,FParties& Out,FString& Error)
{
    Out={};
    const auto Location=Id(State,TEXT("location_id")),WarId=Id(State,TEXT("war_id")),Front=Id(State,TEXT("front_id"));
    bool Found=false;
    if (!Location.IsValid() || !WarId.IsValid()) return true;
    FOGWarRecord War; FOGWarOrderRecord Order;
    if (!Store.TryReadWar(WarId,Found,War,Error)) return false;
    if (!Found || War.Status!=EOGWarStatus::Active || War.StartWorldTick>A.Opened) return true;
    if (!Store.TryReadWarOrder(Id(State,TEXT("order_id")),Found,Order,Error)) return false;
    if (!Found || Order.WarId!=WarId || Order.FrontId!=Front || Order.IssuedWorldTick>A.Opened ||
        Order.IssuerEntityId!=Id(State,TEXT("owner_id")) || Order.IntentId.ToString()!=State->GetStringField(TEXT("definition_id")) ||
        (Order.OutcomeState!=TEXT("executing") && Order.OutcomeState!=TEXT("delayed"))) return true;
    if (Front.IsValid())
    {
        FOGWarFrontRecord Row;
        if (!Store.TryReadWarFront(Front,Found,Row,Error)) return false;
        if (!Found || Row.WarId!=WarId || Row.LocationId!=Location ||
            Row.StartWorldTick>A.Opened || (Row.bHasEndWorldTick && Row.EndWorldTick<=A.At)) return true;
    }
    FOGLocationRecord Site;
    if (!Store.TryReadLocation(Location,Found,Site,Error)) return false;
    if (!Found || !Site.bPhysicallyAccessible || Site.CreatedWorldTick>A.Opened || Site.LatestGeometryWorldTick>A.At) return true;
    FOGWorldSiteGround Ground;
    if (!FOGWorldSurfaceService::ReadSupportAt(Store,Location,A.At,Ground,Error)) return false;
    if (!Ground.CanRealize()) return true;
    TArray<FOGEntityId> OwnIds,OpponentIds; TArray<FOGArmyRecord> Own,Opposing;
    if (!Ids(State,TEXT("army_ids"),OwnIds,Error) || !Ids(State,TEXT("opposing_army_ids"),OpponentIds,Error) ||
        !ReadArmies(Store,OwnIds,Own,Error) || !ReadArmies(Store,OpponentIds,Opposing,Error)) return false;
    TOptional<int32> WarSide;
    for (const bool Attacking:{true,false})
    {
        auto& Side=Attacking?Out.Own:Out.Opposing;
        for (const auto& Army:(Attacking?Own:Opposing))
        {
            const auto* Faction=War.Participants.FindByPredicate([&](const auto& Row){return Row.FactionId==Army.FactionId;});
            if (!Faction || (!Attacking && !WarSide.IsSet()) ||
                (WarSide.IsSet() && (Faction->SideIndex==WarSide.GetValue())!=Attacking)) { Out={}; return true; }
            if (Attacking) WarSide=Faction->SideIndex;
            if (Army.Headcount<=0 || Army.LocationId!=Location || Army.State==TEXT("destroyed") ||
                Army.State==TEXT("withdrawn") || Army.State==TEXT("in_transit") ||
                Army.State==TEXT("captured") || Army.State==TEXT("missing")) continue;
            for (const auto& Commander:Army.CommanderEntityIds)
                if (!Locate(Store,A,Location,Commander,Side,Error)) return false;
            if (A.Teams.Contains(A.Ruler))
            {
                FOGFactionRecord Record;
                if (!Store.TryReadFaction(Army.FactionId,Found,Record,Error)) return false;
                if (!Found) continue;
                bool Authorized=Record.LeaderRulerId==A.Ruler;
                FOGEntityId Territory;
                if (!Authorized && Attacking && Order.IssuerEntityId==A.Ruler && Record.LeaderRulerId.IsValid() &&
                    OGMilitaryAdmission::EnrolledScope(State,Army,Territory) && Territory.IsValid() &&
                    !FOGSovereigntyService(Store).HasDelegatedPermission(Record.LeaderRulerId,A.Ruler,Territory,
                        TEXT("military"),A.At,Authorized,Error)) return false;
                if (Authorized && !Locate(Store,A,Location,A.Ruler,Side,Error)) return false;
            }
        }
        Side.Units.Sort([](const auto& L,const auto& R){return L.ToString()<R.ToString();});
    }
    Out.Operation=Operation; Out.Location=Location; Out.Admission=Id(State,AdmissionKey);
    return true;
}

bool Involves(const FAction& A,const FParties& Parties,FRecord& Facts)
{
    Facts.Reset();
    if (!Parties.Separated()) return false;
    const auto Affected=[&](const FSide& Side)
    { return Side.Units.ContainsByPredicate([&](const auto& Id){return A.Changed.Contains(Id);}); };
    const auto Opposed=[&](const FSide& Side,const FSide& Other)
    {
        const auto* Team=A.Teams.Find(A.Source);
        if (!A.Direct || !Team || *Team!=Side.Team || (A.Command && !Side.Units.Contains(A.Ruler))) return false;
        if (Affected(Other)) return true;
        if (!Side.Units.Contains(A.Source)) return false;
        for (const auto& Target:A.Targets)
            if (const auto* TargetTeam=A.Teams.Find(Target); TargetTeam && *TargetTeam==Other.Team) return true;
        return false;
    };
    const bool Own=Opposed(Parties.Own,Parties.Opposing),Enemy=Opposed(Parties.Opposing,Parties.Own);
    const bool OwnChanged=Affected(Parties.Own),EnemyChanged=Affected(Parties.Opposing);
    if (!Own && !Enemy && !(A.Terminal && (OwnChanged || EnemyChanged))) return false;
    Facts=MakeShared<FJsonObject>();
    Facts->SetBoolField(TEXT("own_action"),Own);
    Facts->SetBoolField(TEXT("opposing_action"),Enemy);
    Facts->SetBoolField(TEXT("own_named_change"),OwnChanged);
    Facts->SetBoolField(TEXT("opposing_named_change"),EnemyChanged);
    Facts->SetBoolField(TEXT("personal_action"),A.Direct && !A.Command && A.Source==A.Ruler &&
        ((Own && Parties.Own.Units.Contains(A.Ruler)) || (Enemy && Parties.Opposing.Units.Contains(A.Ruler))));
    Facts->SetBoolField(TEXT("terminal"),A.Terminal);
    Facts->SetBoolField(TEXT("own_contending"),A.Living.Contains(Parties.Own.Team));
    Facts->SetBoolField(TEXT("opposing_contending"),A.Living.Contains(Parties.Opposing.Team));
    return true;
}

FString Fingerprint(const FAction& A,const FParties& P)
{
    FString Key=A.Opening.ToString()+TEXT("|")+P.Operation.ToString()+TEXT("|")+P.Admission.ToString()+
        TEXT("|")+P.Location.ToString();
    for (const auto* Side:{&P.Own,&P.Opposing})
    {
        Key+=TEXT("|team:")+LexToString(Side->Team);
        for (const auto& Unit:Side->Units) Key+=TEXT("|")+Unit.ToString();
    }
    FTCHARToUTF8 Bytes(*Key); uint8 Digest[20];
    FSHA1::HashBuffer(Bytes.Get(),Bytes.Length(),Digest);
    return BytesToHex(Digest,20).ToLower();
}

FOGEntityId FirstActionKey(const FString& Scope,const FAction& A)
{
    return OGSovereigntyJson::StableId(TEXT("military_binding_anchor"),Scope+TEXT("|")+A.Receipt.ToString());
}

bool ReadBinding(IOGWorldStore& Store,const FAction& A,FOGWorldEvent& Claim,bool& Found,
    bool& InOrder,FString& Key,FString& Error)
{
    InOrder=false;
    if (!Store.TryReadWorldEvent(A.Claim,Found,Claim,Error)) return false;
    if (!Found) return true;
    FRecord P;
    if (Claim.EventType!=TEXT("war.operation_intervention_bound") || Claim.EventId!=A.Claim ||
        Claim.WorldTick<A.Opened || !Claim.PrimaryEntity.IsValid() ||
        !Parse(Claim.PayloadJson,P,Error) || !P->TryGetStringField(TEXT("scope_fingerprint"),Key) || Key.IsEmpty() ||
        !Id(P,TEXT("first_action_key")).IsValid())
        return Fail(Error,TEXT("The encounter's retained operation binding is inconsistent."));
    bool AfterOpening=false,AfterAction=false;
    if (!Earlier(Store,A.Opening,A.Claim,AfterOpening,Error) ||
        !Earlier(Store,A.Receipt,A.Claim,AfterAction,Error)) return false;
    if (!AfterOpening) return Fail(Error,TEXT("The strategic binding predates its tactical opening."));
    // Of the actions before the binding (including the same World tick),
    // only the actual action that established this scope can be replayed.
    const bool First=Id(P,TEXT("first_action_key"))==FirstActionKey(Key,A);
    InOrder=First ? AfterAction && Claim.WorldTick==A.At : !AfterAction && Claim.WorldTick<=A.At;
    return true;
}

bool Apply(IOGWorldStore& Store,const FAction& A,FString& Error)
{
    FOGWorldEvent Claim; bool Bound=false,InOrder=false; FString Scope;
    if (!ReadBinding(Store,A,Claim,Bound,InOrder,Scope,Error)) return false;
    if (Bound && !InOrder) return true;
    TArray<FOGEntityId> Candidates;
    if (Bound) Candidates.Add(Claim.PrimaryEntity);
    else if (!FOGMilitaryCandidateReader::ForEncounter(Store,A.Teams,Candidates,Error)) return false;
    FParties Selected; FRecord Active,Summary; int64 Created=0;
    for (const auto& Operation:Candidates)
    {
        FRecord State; int64 Issued=0,Updated=0,Due=-1;
        if (!Read(Store,Operation,TEXT("military_operation"),State,Issued,Error)) return false;
        const auto Status=State->GetStringField(TEXT("status"));
        if (Issued>A.Opened || (Status!=TEXT("active") && Status!=TEXT("awaiting_outcome")) ||
            !Id(State,AdmissionKey).IsValid() || Id(State,TEXT("physical_outcome_id"))==A.Receipt) continue;
        if (!Tick(State,TEXT("updated_tick"),Updated,Error) || !Tick(State,TEXT("next_due_tick"),Due,Error)) return false;
        if (Updated>A.At || (Due>=0 && Due<A.At) || State->HasField(TEXT("physical_resolution_pending")) ||
            State->HasField(TEXT("owner_reconsideration_receipt_id"))) continue;
        if (const auto Previous=Id(State,TEXT("physical_outcome_id")); Previous.IsValid())
        {
            bool Later=false;
            if (!Earlier(Store,Previous,A.Receipt,Later,Error)) return false;
            if (!Later) continue; // queued post-commit redelivery of an older action
        }
        bool Admitted=false;
        if (!Paid(Store,Operation,State,A,Admitted,Error)) return false;
        if (!Admitted) continue;
        FParties Parties; FRecord Facts;
        if (!Participants(Store,A,State,Operation,Parties,Error)) return false;
        if (!Involves(A,Parties,Facts) || (Bound && Scope!=Fingerprint(A,Parties))) continue;
        if (Active) return true; // ambiguous engagements confer no intervention
        Selected=MoveTemp(Parties); Active=State; Summary=Facts; Created=Issued;
    }
    if (!Active) return true;
    FOGMilitaryOperationPlan Plan; int32 Index=INDEX_NONE; double Phase=0; int64 Sequence=0;
    if (!FJsonObjectConverter::JsonObjectStringToUStruct(Active->GetStringField(TEXT("plan_json")),&Plan,0,0) ||
        !Active->TryGetNumberField(TEXT("phase_index"),Phase) || !TeamNumber(Phase,Index) ||
        !Plan.Phases.IsValidIndex(Index) || Active->GetStringField(TEXT("phase_id"))!=Plan.Phases[Index].PhaseId.ToString() ||
        !Tick(Active,TEXT("sequence"),Sequence,Error) || Sequence<0 || Sequence==MAX_int64)
        return Fail(Error,TEXT("The encounter's strategic phase cannot be read at this boundary."));
    if (!Bound)
    {
        // A single private receipt locks this battle to the paid operation;
        // later retargeting or another front cannot claim it a second time.
        // The fingerprint is not a new source of battle or command facts.
        auto Marker=MakeShared<FJsonObject>(); Scope=Fingerprint(A,Selected);
        Marker->SetStringField(TEXT("scope_fingerprint"),Scope);
        Put(Marker,TEXT("first_action_key"),FirstActionKey(Scope,A));
        Claim.EventId=A.Claim; Claim.WorldTick=A.At; Claim.PrimaryEntity=Selected.Operation;
        Claim.EventType=TEXT("war.operation_intervention_bound"); Claim.bChronicleEligible=false;
        Claim.PayloadJson=Json(Marker);
        if (!Store.AppendWorldEvent(Claim,Error)) return false;
    }
    auto Proof=MakeShared<FJsonObject>(); Put(Proof,TEXT("opening_id"),A.Opening); Put(Proof,TEXT("binding_id"),A.Claim);
    Put(Proof,TEXT("admission_id"),Selected.Admission); Put(Proof,TEXT("action_receipt_id"),A.Receipt);
    PutIds(Proof,TEXT("own"),Selected.Own.Units); PutIds(Proof,TEXT("opposing"),Selected.Opposing.Units);
    Proof->SetObjectField(TEXT("facts"),Summary);
    Active->SetObjectField(ObservationKey,Proof); Put(Active,TEXT("physical_outcome_id"),A.Receipt);
    Active->RemoveField(TEXT("physical_evidence"));
    if (Plan.Phases[Index].bResolveOnPhysicalCombatReceipt)
    {
        Active->SetBoolField(TEXT("physical_resolution_pending"),true);
        PutTick(Active,TEXT("next_due_tick"),A.At);
    }
    PutTick(Active,TEXT("sequence"),Sequence+1);
    return Write(Store,Selected.Operation,TEXT("military_operation"),Active,Created,A.At,Error);
}
}

bool Observe(IOGWorldStore& Store,const FOGEntityId& ReceiptId,int64 At,FString& Error)
{
    if (!ReceiptId.IsValid() || At<0 || !Store.BeginTransaction(Error)) return false;
    bool Committed=false; ON_SCOPE_EXIT { if (!Committed) { FString Ignored; Store.RollbackTransaction(Ignored); } };
    bool Found=false,Tactical=false;
    FOGWorldEvent Event; FAction A;
    if (!Store.TryReadWorldEvent(ReceiptId,Found,Event,Error)) return false;
    if (!Found || Event.EventId!=ReceiptId || Event.WorldTick!=At)
        return Fail(Error,TEXT("Military observation requires the actual committed native receipt at its boundary."));
    if (!ReadAction(Store,Event,A,Tactical,Error) || (Tactical && !Apply(Store,A,Error)) ||
        !Store.CommitTransaction(Error)) return false;
    Committed=true;
    return true;
}

bool Verify(IOGWorldStore& Store,const FOGEntityId& Operation,const FRecord& State,int64 At,FString& Error)
{
    if (!State->HasField(ObservationKey))
    {
        if (State->HasField(AdmissionKey) && (State->HasField(TEXT("physical_outcome_id")) ||
            State->HasField(TEXT("physical_resolution_pending"))))
            return Fail(Error,TEXT("The paid military phase is missing its tactical participation proof."));
        return true;
    }
    const FRecord *Slot=nullptr,*Summary=nullptr;
    if (!State->TryGetObjectField(ObservationKey,Slot) || !Slot || !*Slot ||
        !(*Slot)->TryGetObjectField(TEXT("facts"),Summary) || !Summary || !*Summary ||
        !Id(State,AdmissionKey).IsValid() || Id(*Slot,TEXT("admission_id"))!=Id(State,AdmissionKey) ||
        !Id(State,TEXT("physical_outcome_id")).IsValid() ||
        Id(*Slot,TEXT("action_receipt_id"))!=Id(State,TEXT("physical_outcome_id")))
        return Fail(Error,TEXT("A strategic intervention is not bound to this paid phase."));
    FOGWorldEvent Event,Claim; FAction A; bool Found=false,Tactical=false,Admitted=false,InOrder=false; FString Scope;
    if (!Store.TryReadWorldEvent(Id(State,TEXT("physical_outcome_id")),Found,Event,Error)) return false;
    if (!Found || Event.WorldTick>At || Event.EventId!=Id(*Slot,TEXT("action_receipt_id")) ||
        !ReadAction(Store,Event,A,Tactical,Error) || !Tactical ||
        A.Opening!=Id(*Slot,TEXT("opening_id")) || A.Claim!=Id(*Slot,TEXT("binding_id")) ||
        !Paid(Store,Operation,State,A,Admitted,Error) || !Admitted ||
        !ReadBinding(Store,A,Claim,Found,InOrder,Scope,Error) || !Found || !InOrder || Claim.PrimaryEntity!=Operation)
        return Fail(Error,TEXT("The strategic outcome lacks its original paid phase, encounter and tactical evidence."));
    // Rejoin the immutable participation proof. A participant wounded or
    // moved as a consequence must not have to stand here again to prove it.
    FParties P; P.Operation=Operation; P.Admission=Id(State,AdmissionKey); P.Location=Id(State,TEXT("location_id"));
    if (!Ids(*Slot,TEXT("own"),P.Own.Units,Error) || !Ids(*Slot,TEXT("opposing"),P.Opposing.Units,Error)) return false;
    for (auto* Side:{&P.Own,&P.Opposing})
    {
        for (const auto& Unit:Side->Units)
        {
            const auto* Team=A.Teams.Find(Unit);
            if (!Team || (Side->Team!=INDEX_NONE && Side->Team!=*Team))
                return Fail(Error,TEXT("A retained strategic participant does not belong to this opening side."));
            Side->Team=*Team;
        }
    }
    FRecord Facts;
    if (!Involves(A,P,Facts) || Scope!=Fingerprint(A,P) ||
        !Json(Facts).Equals(Json(*Summary),ESearchCase::CaseSensitive))
        return Fail(Error,TEXT("Military participation or tactical evidence differs from its original encounter."));
    return true;
}

void Project(const FRecord& State,FOGStrategicRuleContext& Context)
{
    const FRecord *Slot=nullptr,*Facts=nullptr;
    if (!State->TryGetObjectField(ObservationKey,Slot) || !Slot || !*Slot ||
        !(*Slot)->TryGetObjectField(TEXT("facts"),Facts) || !Facts || !*Facts) return;
    Context.Bindings.Add(TEXT("physical_outcome"),Id(*Slot,TEXT("action_receipt_id")));
    Context.Facts->SetObjectField(TEXT("physical_intervention"),*Facts);
}

void Retire(const FRecord& State)
{
    for (const auto* Key:{ObservationKey,AdmissionKey,TEXT("physical_outcome_id"),TEXT("physical_evidence"),
        TEXT("physical_resolution_pending")}) State->RemoveField(Key);
}
}
