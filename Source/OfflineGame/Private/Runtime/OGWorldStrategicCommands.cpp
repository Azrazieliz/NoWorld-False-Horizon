#include "Runtime/OGWorldStrategicRuntime.h"

#include "Content/OGDefinitionLibrary.h"
#include "Dom/JsonObject.h"
#include "Events/OGWorldEvent.h"
#include "JsonObjectConverter.h"
#include "Misc/LexFromString.h"
#include "Misc/ScopeExit.h"
#include "Misc/SecureHash.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "World/OGCivilizationLogisticsService.h"
#include "World/OGDomainCoreService.h"
#include "World/OGFactionWarService.h"
#include "World/OGSovereigntyService.h"
#include "World/OGStrategicRuleExecution.h"
#include "World/OGTerritoryControlService.h"

namespace
{
FString CommandJson(const TSharedPtr<FJsonObject>& Object)
{
    FString Json;
    FJsonSerializer::Serialize(Object.ToSharedRef(), TJsonWriterFactory<>::Create(&Json));
    return Json;
}
FOGEntityId CommandStableId(const FString& Key)
{
    FGuid Guid;
    FGuid::ParseExact(FMD5::HashAnsiString(*Key), EGuidFormats::Digits, Guid);
    return FOGEntityId(Guid);
}
bool CommandObject(const FString& Json, TSharedPtr<FJsonObject>& Out, FString& Error)
{
    if (FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json), Out) && Out) return true;
    Error = TEXT("The strategic command requires a JSON object payload."); return false;
}
bool CommandId(const TSharedPtr<FJsonObject>& Object, const TCHAR* Field, FOGEntityId& Out, FString& Error)
{
    Out = {};
    if (!Object->HasField(Field)) return true;
    FString Value;
    if (Object->TryGetStringField(Field, Value) && FGuid::Parse(Value, Out.Value) && Out.IsValid()) return true;
    Error = FString::Printf(TEXT("Strategic command field %s requires a persistent identity."), Field); return false;
}
void CommandIds(const TSharedPtr<FJsonObject>& Object, const TCHAR* Field, const TArray<FOGEntityId>& Ids)
{
    TArray<TSharedPtr<FJsonValue>> Rows;
    for (const auto& Id : Ids) Rows.Add(MakeShared<FJsonValueString>(Id.ToString()));
    Object->SetArrayField(Field, Rows);
}
TSharedPtr<FJsonObject> CommandIntent(const FOGEntityId& Ruler, const FOGWorldStrategicCommand& Command)
{
    auto Intent = MakeShared<FJsonObject>();
    Intent->SetNumberField(TEXT("action"), static_cast<uint8>(Command.Action));
    Intent->SetStringField(TEXT("request_id"), Command.RequestId.ToString());
    Intent->SetStringField(TEXT("ruler_id"), Ruler.ToString());
    Intent->SetStringField(TEXT("subject_id"), Command.SubjectId.ToString());
    Intent->SetStringField(TEXT("target_id"), Command.TargetId.ToString());
    Intent->SetStringField(TEXT("territory_id"), Command.TerritoryId.ToString());
    Intent->SetStringField(TEXT("location_id"), Command.LocationId.ToString());
    Intent->SetStringField(TEXT("definition_id"), Command.DefinitionId.ToString());
    Intent->SetStringField(TEXT("operation"), Command.Operation.ToString());
    Intent->SetStringField(TEXT("amount_exact"), LexToString(Command.Amount));
    CommandIds(Intent, TEXT("participants"), Command.Participants);
    CommandIds(Intent, TEXT("opponents"), Command.Opponents);
    TArray<TSharedPtr<FJsonValue>> Resources;
    for (const auto& Resource : Command.Resources)
    {
        auto Row = MakeShared<FJsonObject>(); Row->SetStringField(TEXT("resource_id"), Resource.ResourceId.ToString());
        Row->SetStringField(TEXT("amount_exact"), LexToString(Resource.Amount));
        Resources.Add(MakeShared<FJsonValueObject>(Row));
    }
    Intent->SetArrayField(TEXT("resources"), Resources);
    // Retain the exact caller intent, including authored extension fields. The
    // canonical observation tick belongs to the receipt, not the retry identity.
    Intent->SetStringField(TEXT("payload_json"), Command.PayloadJson);
    return Intent;
}
bool FactionAuthority(IOGWorldStore& Store, const FOGEntityId& Ruler, const FOGEntityId& FactionId,
    const FOGEntityId& Territory, int64 Tick, bool& Allowed, FString& Error)
{
    bool Found = false; FOGFactionRecord Faction;
    Allowed = false;
    if (!Store.TryReadFaction(FactionId, Found, Faction, Error)) return false;
    if (!Found) { Error = TEXT("The military command refers to an absent faction."); return false; }
    Allowed = Faction.LeaderRulerId == Ruler;
    if (!Allowed && Faction.LeaderRulerId.IsValid() && Territory.IsValid() &&
        !FOGSovereigntyService(Store).HasDelegatedPermission(Faction.LeaderRulerId, Ruler, Territory,
            TEXT("military"), Tick, Allowed, Error)) return false;
    return true;
}
bool RequireFaction(IOGWorldStore& Store, const FOGEntityId& Ruler, const FOGEntityId& Faction,
    const FOGEntityId& Territory, int64 Tick, FString& Error)
{
    bool Allowed = false;
    if (!FactionAuthority(Store, Ruler, Faction, Territory, Tick, Allowed, Error)) return false;
    if (Allowed) return true;
    Error = TEXT("This military command requires actual faction leadership or delegated military Authority."); return false;
}
bool RequireArmy(IOGWorldStore& Store, const FOGEntityId& Ruler, const FOGEntityId& ArmyId,
    const FOGEntityId& Territory, int64 Tick, FString& Error)
{
    bool Found = false; FOGArmyRecord Army;
    if (!Store.TryReadArmy(ArmyId, Found, Army, Error)) return false;
    if (!Found) { Error = TEXT("The commanded Army does not exist."); return false; }
    return RequireFaction(Store, Ruler, Army.FactionId, Territory, Tick, Error);
}
bool RequireTerritory(IOGWorldStore& Store, const FOGEntityId& Ruler,
    const FOGEntityId& Territory, int64 Tick, FString& Error)
{
    FOGTerritoryEffectiveControlResult Control;
    if (!FOGTerritoryControlService(Store).EvaluateEffectiveControl(Territory, Tick, Control, Error)) return false;
    if (Control.EffectiveRulerIds.Contains(Ruler)) return true;
    Error = TEXT("Territorial development requires actual current control of the selected holding."); return false;
}
}

bool FOGWorldStrategicRuntime::Execute(const FOGEntityId& Ruler, const FOGWorldStrategicCommand& Command,
    FOGWorldStrategicCommandResult& Out, FString& Error)
{
    Out = {}; Error.Reset();
    const int64 Tick = Clock.GetCanonicalWorldTick();
    if (!bAttached || !Store.IsOpen() || !Clock.IsBoundToStore(Store) || Store.IsWriteTransactionActive() ||
        Tick < 0 || !Ruler.IsValid() || !Command.RequestId.IsValid())
    { Error = TEXT("Strategic commands require the live canonical session, its Ruler and a stable request identity."); return false; }
    TSharedPtr<FJsonObject> Payload;
    if (!CommandObject(Command.PayloadJson, Payload, Error)) return false;
    const auto Intent = CommandIntent(Ruler, Command);
    const FString Fingerprint = FMD5::HashAnsiString(*CommandJson(Intent));
    const FOGEntityId ReceiptId = CommandStableId(TEXT("world_strategic_command:") + Ruler.ToString() + TEXT(":") + Command.RequestId.ToString());
    bool Found = false; FOGWorldEvent Previous;
    if (!Store.TryReadWorldEvent(ReceiptId, Found, Previous, Error)) return false;
    if (Found)
    {
        TSharedPtr<FJsonObject> Saved; FString PriorFingerprint, ExactDue;
        if (Previous.EventType != TEXT("world.strategic_command_applied") || Previous.PrimaryEntity != Ruler ||
            !CommandObject(Previous.PayloadJson, Saved, Error) ||
            !Saved->TryGetStringField(TEXT("request_fingerprint"), PriorFingerprint) || PriorFingerprint != Fingerprint ||
            !CommandId(Saved, TEXT("result_entity_id"), Out.EntityId, Error) ||
            !Saved->TryGetStringField(TEXT("next_due_world_tick_exact"), ExactDue) ||
            !LexTryParseString(Out.NextDueWorldTick, *ExactDue) || ExactDue != LexToString(Out.NextDueWorldTick) ||
            !Saved->TryGetStringField(TEXT("result_state_json"), Out.StateJson))
        { if (Error.IsEmpty()) Error = TEXT("This request identity already belongs to a different strategic intent."); return false; }
        Out.ReceiptId = ReceiptId; return true;
    }
    if (auto* Library = UOGDefinitionLibrary::Get()) Library->EnsureDiscovered();
    if (!Store.BeginTransaction(Error)) return false;
    bool Committed = false;
    RootRegistrations.Reset();
    ON_SCOPE_EXIT
    {
        if (!Committed) { FString RollbackError; if (!Store.RollbackTransaction(RollbackError)) Error += TEXT(" | Rollback: ") + RollbackError; }
        RootRegistrations.Reset();
    };
    FOGStrategicDefinitionScope DefinitionScope(Store, Host);
    FOGDomainCoreService Cores(Store);
    FOGSovereigntyService Sovereignty(Store);
    FOGFactionWarService Military(Store);
    FOGCivilizationLogisticsService Civilization(Store);
    switch (Command.Action)
    {
    case EOGWorldStrategicAction::CrystallizeCore:
        if (!Cores.Crystallize(Ruler, Command.TerritoryId, Command.DefinitionId, Command.RequestId,
            Tick, Out.EntityId, Error, Host)) return false;
        break;
    case EOGWorldStrategicAction::CoreOperation:
        if (!Cores.ExecuteOperation(Ruler, Command.SubjectId, Command.DefinitionId, Command.TargetId,
            Command.RequestId, Tick, Error, Host)) return false;
        Out.EntityId = Command.SubjectId;
        break;
    case EOGWorldStrategicAction::FuseCores:
    {
        FOGDomainCoreFusionRecord Fusion;
        if (!Cores.ResolveFusion(Ruler, Command.SubjectId, Command.TargetId, Command.DefinitionId,
            Command.RequestId, Tick, Fusion, Error, Host)) return false;
        Out.EntityId = Fusion.ResultCoreId;
        break;
    }
    case EOGWorldStrategicAction::SetMainTerritory:
        if (!Sovereignty.SetMainTerritory(Ruler, Command.TerritoryId, Command.RequestId, Tick, Error)) return false;
        Out.EntityId = Command.TerritoryId;
        break;
    case EOGWorldStrategicAction::AcquireTerritory:
    {
        FOGTerritoryClaimRecord Claim;
        if (!FOGTerritoryControlService(Store).ResolveAcquisition(Ruler, Command.TerritoryId, Command.DefinitionId,
            Command.TargetId, Command.RequestId, Tick, Claim, Error)) return false;
        Out.EntityId = Claim.ClaimId;
        break;
    }
    case EOGWorldStrategicAction::SetDelegation:
    {
        FOGSovereignDelegationRequest Request;
        Request.RequestId = Command.RequestId; Request.SuperiorRulerId = Ruler;
        Request.SubordinateRulerId = Command.TargetId; Request.TerritoryIds = Command.Participants;
        if (!CommandId(Payload, TEXT("consent_event_id"), Request.ConsentEventId, Error)) return false;
        Payload->TryGetBoolField(TEXT("revoke"), Request.bRevoke);
        const TArray<TSharedPtr<FJsonValue>>* Permissions = nullptr;
        if (Payload->TryGetArrayField(TEXT("permissions"), Permissions))
            for (const auto& Value : *Permissions)
            {
                FString Permission;
                if (!Value->TryGetString(Permission) || FName(*Permission).IsNone())
                { Error = TEXT("Delegation permissions require explicit authored operation names."); return false; }
                Request.Permissions.AddUnique(FName(*Permission));
            }
        const TSharedPtr<FJsonObject>* Terms = nullptr;
        if (Payload->TryGetObjectField(TEXT("authority_terms"), Terms)) Request.AuthorityTermsJson = CommandJson(*Terms);
        if (!Sovereignty.SetDelegation(Request, Tick, Error)) return false;
        Out.EntityId = CommandStableId(TEXT("sovereign_delegation:") + Ruler.ToString() + Command.TargetId.ToString());
        break;
    }
    case EOGWorldStrategicAction::ConstituteArmy:
    {
        if (!RequireFaction(Store, Ruler, Command.SubjectId, Command.TerritoryId, Tick, Error)) return false;
        for (const auto& Commander : Command.Participants)
        {
            if (Commander == Ruler) continue;
            FOGCharacterManifestationRecord Character;
            if (!Store.TryReadCharacterManifestation(Commander, Found, Character, Error)) return false;
            bool Commandable = false;
            if (!Sovereignty.CanCommandManifestation(Ruler, Commander, Tick, NAME_None, Commandable, Error)) return false;
            if (!Found || !Commandable || !Character.IsLiveLifecycle() || Character.AcquisitionWorldTick > Tick)
            { Error = TEXT("Named Army commanders must be available members of the commanding Ruler's actual roster."); return false; }
        }
        if (!Military.ConstituteArmy(Ruler, Command.SubjectId, Command.LocationId, Command.DefinitionId,
            Command.Amount, Command.Participants, Tick, Out.EntityId, Error)) return false;
        break;
    }
    case EOGWorldStrategicAction::DeclareWar:
    {
        if (!RequireFaction(Store, Ruler, Command.SubjectId, Command.TerritoryId, Tick, Error)) return false;
        FOGEntityId Objective;
        if (!CommandId(Payload, TEXT("objective_target_id"), Objective, Error)) return false;
        if (!Objective.IsValid()) Objective = Command.TerritoryId.IsValid() ? Command.TerritoryId : Command.LocationId;
        if (!Military.DeclareWar(Command.SubjectId, Command.TargetId, Command.Operation, Objective, Tick, Out.EntityId, Error)) return false;
        break;
    }
    case EOGWorldStrategicAction::LeaveWar:
        if (!RequireFaction(Store, Ruler, Command.TargetId, Command.TerritoryId, Tick, Error) ||
            !Military.LeaveWar(Command.SubjectId, Command.TargetId, Command.Operation, Tick, Error)) return false;
        Out.EntityId = Command.SubjectId;
        break;
    case EOGWorldStrategicAction::CreateFront:
    {
        FOGWarRecord War; bool Allowed = false;
        if (!Store.TryReadWar(Command.SubjectId, Found, War, Error) || !Found) return false;
        for (const auto& Participant : War.Participants)
        {
            bool ControlsFaction = false;
            if (!FactionAuthority(Store, Ruler, Participant.FactionId, Command.TerritoryId, Tick, ControlsFaction, Error)) return false;
            Allowed |= ControlsFaction;
        }
        if (!Allowed) { Error = TEXT("A new front requires command of an actual participating faction."); return false; }
        if (!Military.CreateWarFront(Command.SubjectId, Command.LocationId, Command.TargetId, Tick,
            Command.PayloadJson, Out.EntityId, Error)) return false;
        break;
    }
    case EOGWorldStrategicAction::MilitaryOperation:
    {
        FOGMilitaryOperationRequest Request;
        Request.IssuerId = Ruler; Request.WarId = Command.SubjectId; Request.FrontId = Command.TargetId;
        Request.TerritoryId = Command.TerritoryId; Request.LocationId = Command.LocationId; Request.DefinitionId = Command.DefinitionId;
        Request.ArmyIds = Command.Participants; Request.OpposingArmyIds = Command.Opponents;
        for (const auto& Army : Request.ArmyIds)
            if (!RequireArmy(Store, Ruler, Army, Command.TerritoryId, Tick, Error)) return false;
        FString Objective; if (Payload->TryGetStringField(TEXT("objective_id"), Objective)) Request.ObjectiveId = FOGContentId(Objective);
        if (!CommandId(Payload, TEXT("order_id"), Request.OrderId, Error)) return false;
        const TArray<TSharedPtr<FJsonValue>>* Facilities = nullptr;
        if (Payload->TryGetArrayField(TEXT("facility_ids"), Facilities))
            for (const auto& Value : *Facilities)
            {
                FString Text; FOGEntityId Id;
                if (!Value->TryGetString(Text) || !FGuid::Parse(Text, Id.Value) || !Id.IsValid())
                { Error = TEXT("Military facilities require exact canonical identities."); return false; }
                Request.FacilityIds.AddUnique(Id);
            }
        if (!Military.StartMilitaryOperation(Request, Tick, Out.EntityId, Out.NextDueWorldTick, Error)) return false;
        break;
    }
    case EOGWorldStrategicAction::SaveTransportRoute:
    {
        FOGLogisticsRouteRecord Route;
        if (!FJsonObjectConverter::JsonObjectToUStruct(Payload.ToSharedRef(), &Route, 0, 0))
        { Error = TEXT("Transport route intent does not match the canonical route contract."); return false; }
        if (!Route.RouteId.IsValid()) Route.RouteId = CommandStableId(TEXT("world_strategic_route:") + Ruler.ToString() + Command.RequestId.ToString());
        FOGLogisticsRouteRecord Prior;
        if (!Store.TryReadLogisticsRoute(Route.RouteId, Found, Prior, Error)) return false;
        if (Found && Prior.OwnerEntityId != Ruler)
        { Error = TEXT("A transport command cannot replace another owner's route."); return false; }
        Route.OwnerEntityId = Ruler; Route.LatestKnownWorldTick = Tick;
        if (!Civilization.SaveAuthoredLogisticsRoute(Route, Command.SubjectId, Tick, Error)) return false;
        Out.EntityId = Route.RouteId;
        break;
    }
    case EOGWorldStrategicAction::StartShipment:
    {
        FOGShipmentRequest Request;
        Request.OwnerId = Ruler; Request.ProviderId = Command.SubjectId; Request.DestinationOwnerId = Command.TargetId;
        Request.RouteIds = Command.Participants; Request.Cargo = Command.Resources;
        if (!CommandId(Payload, TEXT("moving_army_id"), Request.MovingArmyId, Error) ||
            !CommandId(Payload, TEXT("reinforce_army_id"), Request.ReinforceArmyId, Error) ||
            !CommandId(Payload, TEXT("source_owner_id"), Request.SourceOwnerId, Error)) return false;
        if (Request.MovingArmyId.IsValid() && !RequireArmy(Store, Ruler, Request.MovingArmyId, Command.TerritoryId, Tick, Error)) return false;
        if (Request.ReinforceArmyId.IsValid() && !RequireArmy(Store, Ruler, Request.ReinforceArmyId, Command.TerritoryId, Tick, Error)) return false;
        if (!Civilization.StartShipment(Request, Tick, Out.EntityId, Out.NextDueWorldTick, Error)) return false;
        break;
    }
    case EOGWorldStrategicAction::BeginCivilizationDevelopment:
        if (!RequireTerritory(Store, Ruler, Command.TerritoryId, Tick, Error) ||
            !Civilization.BeginCivilizationDevelopment(Command.SubjectId, Command.TerritoryId, Command.DefinitionId, Tick, Error)) return false;
        Out.EntityId = Command.SubjectId;
        break;
    case EOGWorldStrategicAction::SetCivilizationManager:
        if (!Civilization.SetCivilizationManager(Command.SubjectId, Command.TerritoryId, Ruler, Command.TargetId,
            Command.RequestId, Tick, Error)) return false;
        Out.EntityId = Command.SubjectId;
        break;
    case EOGWorldStrategicAction::RerouteShipment:
        if (!Civilization.RerouteShipment(Command.SubjectId, Ruler, Command.Participants, Command.TargetId,
            Tick, Out.NextDueWorldTick, Error)) return false;
        Out.EntityId = Command.SubjectId;
        break;
    default:
        Error = TEXT("The requested strategic action has no canonical execution service."); return false;
    }
    if (!Synchronize(Tick, false, Error)) return false;
    FName Kind; int64 Revision = 0;
    if (!Store.TryReadEntity(Out.EntityId, Found, Kind, Out.StateJson, Revision, Error)) return false;
    if (!Found) Out.StateJson = TEXT("{}");
    auto Receipt = MakeShared<FJsonObject>();
    Receipt->SetObjectField(TEXT("intent"), Intent);
    Receipt->SetStringField(TEXT("request_fingerprint"), Fingerprint);
    Receipt->SetStringField(TEXT("result_entity_id"), Out.EntityId.ToString());
    Receipt->SetStringField(TEXT("next_due_world_tick_exact"), LexToString(Out.NextDueWorldTick));
    Receipt->SetStringField(TEXT("result_state_json"), Out.StateJson);
    FOGWorldEvent Event;
    Event.EventId = ReceiptId; Event.EventType = TEXT("world.strategic_command_applied"); Event.WorldTick = Tick;
    Event.PrimaryEntity = Ruler; Event.RelatedEntities = {Out.EntityId, Command.RequestId};
    Event.PayloadJson = CommandJson(Receipt);
    if (!Store.AppendWorldEvent(Event, Error) || !Clock.CommitTransactionWithDueActions(RootRegistrations, Error)) return false;
    Committed = true; Out.ReceiptId = ReceiptId;
    return true;
}
