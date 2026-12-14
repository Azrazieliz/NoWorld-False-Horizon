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
#include "World/OGLogisticsManagement.h"
#include "World/OGDomainCoreService.h"
#include "World/OGDomainManagement.h"
#include "World/OGDomainConstructionManagement.h"
#include "World/OGFactionWarService.h"
#include "World/OGMilitaryObjectives.h"
#include "World/OGMilitaryWait.h"
#include "World/OGSovereigntyService.h"
#include "World/OGStrategicRuleExecution.h"
#include "World/OGTerritoryControlService.h"
#include "World/OGCharacterWorldStateService.h"
#include "World/OGIndividualAutonomyService.h"
#include "World/OGWorldExplorationService.h"
#include "Objects/OGObjectActionService.h"
#include "Progression/OGCharacterAdvancementService.h"
#include "../Progression/OGDirectedAdvancement.h"
#include "Progression/OGCharacterSkillSelectionService.h"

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
bool CommandShipment(const FOGEntityId& Ruler,const FOGWorldStrategicCommand& Command,
    const TSharedPtr<FJsonObject>& Payload,FOGShipmentRequest& Request,FString& Error)
{
    Request={};
    Request.OwnerId = Ruler; Request.ProviderId = Command.SubjectId; Request.DestinationOwnerId = Command.TargetId;
    Request.RouteIds = Command.Participants; Request.Cargo = Command.Resources;
    if (!CommandId(Payload, TEXT("moving_army_id"), Request.MovingArmyId, Error) ||
        !CommandId(Payload, TEXT("reinforce_army_id"), Request.ReinforceArmyId, Error) ||
        !CommandId(Payload, TEXT("source_owner_id"), Request.SourceOwnerId, Error)) return false;
    const TArray<TSharedPtr<FJsonValue>>* Cargo=nullptr;
    if (Payload->HasField(TEXT("physical_cargo")) && (!Payload->TryGetArrayField(TEXT("physical_cargo"),Cargo) || !Cargo))
    { Error=TEXT("Physical cargo must be a list of selected goods."); return false; }
    if (Cargo)
        for (const auto& Value:*Cargo)
        {
            if (!Value || Value->Type!=EJson::Object) { Error=TEXT("Shipment physical cargo must name exact existing item units."); return false; }
            const auto Row=Value->AsObject(); FOGShipmentPhysicalCargo Item; FString Units; int64 Count=0;
            if (!CommandId(Row,TEXT("item_id"),Item.ItemId,Error) || !Item.ItemId.IsValid() ||
                !Row->TryGetStringField(TEXT("units_exact"),Units) || !LexTryParseString(Count,*Units) ||
                Units!=LexToString(Count) || Count<=0 || Count>MAX_int32)
            { if (Error.IsEmpty()) Error=TEXT("Shipment cargo units require an exact positive physical item count."); return false; }
            Item.Units=static_cast<int32>(Count); Request.PhysicalCargo.Add(Item);
        }
    return true;
}
bool CommandMilitaryRequest(const FOGEntityId& Ruler,const FOGWorldStrategicCommand& Command,
    const TSharedPtr<FJsonObject>& Payload,FOGMilitaryOperationRequest& Request,FString& Error)
{
    Request={}; Request.IssuerId=Ruler; Request.WarId=Command.SubjectId; Request.FrontId=Command.TargetId;
    Request.TerritoryId=Command.TerritoryId; Request.LocationId=Command.LocationId; Request.DefinitionId=Command.DefinitionId;
    Request.ArmyIds=Command.Participants; Request.OpposingArmyIds=Command.Opponents;
    FString Objective;
    if (Payload->TryGetStringField(TEXT("objective_id"),Objective)) Request.ObjectiveId=FOGContentId(Objective);
    if (!OGMilitaryObjectives::ReadIntent(Payload,Request,Error)) return false;
    if (!CommandId(Payload,TEXT("order_id"),Request.OrderId,Error)) return false;
    const TArray<TSharedPtr<FJsonValue>>* Facilities=nullptr;
    if (Payload->HasField(TEXT("facility_ids")))
    {
        if (!Payload->TryGetArrayField(TEXT("facility_ids"),Facilities) || !Facilities) return false;
        for (const auto& Value:*Facilities)
        {
            FString Text; FOGEntityId Id;
            if (!Value || !Value->TryGetString(Text) || !FGuid::Parse(Text,Id.Value) || !Id.IsValid() || Request.FacilityIds.Contains(Id))
            { Error=TEXT("Military facilities require distinct exact canonical identities."); return false; }
            Request.FacilityIds.Add(Id);
        }
    }
    return true;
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
bool RequireIndividual(IOGWorldStore& Store,const FOGEntityId& Ruler,const FOGEntityId& Individual,
    int64 Tick,bool Management,FString& Error)
{
    bool Allowed=false; FOGCharacterWorldStateService Service(Store);
    if (!(Management?Service.CanManageIndividual(Ruler,Individual,Tick,NAME_None,Allowed,Error):
        Service.CanCommandIndividual(Ruler,Individual,Tick,NAME_None,Allowed,Error))) return false;
    if (!Allowed) { Error=TEXT("The Living World command requires this Ruler's actual contract Authority over the individual."); return false; }
    return true;
}
bool ReadIndividualCause(IOGWorldStore& Store,const TSharedPtr<FJsonObject>& Payload,const FOGEntityId& Ruler,
    const FOGEntityId& Individual,int64 Tick,FOGEntityId& Source,FString& Error)
{
    if (!CommandId(Payload,TEXT("source_event_id"),Source,Error) || !Source.IsValid())
    { Error=TEXT("This individual operation requires its actual source event receipt."); return false; }
    bool Found=false; FOGWorldEvent Event;
    if (!Store.TryReadWorldEvent(Source,Found,Event,Error)) return false;
    if (!Found || Event.WorldTick<0 || Event.WorldTick>Tick ||
        (Event.PrimaryEntity!=Ruler && Event.PrimaryEntity!=Individual && !Event.RelatedEntities.Contains(Ruler) && !Event.RelatedEntities.Contains(Individual)))
    { Error=TEXT("The selected event does not establish a canonical cause involving the acting individual or Ruler."); return false; }
    return true;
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
    if (Command.Action==EOGWorldStrategicAction::MilitaryOperation &&
        (Payload->HasField(TEXT("objective_scope")) || Payload->HasField(TEXT("declare_objective"))) &&
        (!Payload->HasField(TEXT("military_review_witness")) ||
            !UOGDefinitionLibrary::ValidateUnambiguousJson(Command.PayloadJson,Error)))
    { if (Error.IsEmpty()) Error=TEXT("A scoped military objective requires the current reviewed command."); return false; }
    if (Command.Action==EOGWorldStrategicAction::CoreOperation &&
        (Payload->HasField(TEXT("concept_inputs")) || Payload->HasField(TEXT("construction_review_witness"))) &&
        !UOGDefinitionLibrary::ValidateUnambiguousJson(Command.PayloadJson,Error)) return false;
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
    if (Command.Action==EOGWorldStrategicAction::CharacterSkillSelection)
    {
        const bool bReviewed=Command.Operation==TEXT("reviewed_skill_selection") || Payload->HasField(TEXT("selection_review_witness"));
        FString Witness;
        if (bReviewed && (Command.Operation!=TEXT("reviewed_skill_selection") ||
            !UOGDefinitionLibrary::ValidateUnambiguousJson(Command.PayloadJson,Error) ||
            !Payload->TryGetStringField(TEXT("selection_review_witness"),Witness) || Witness.IsEmpty()))
        { if (Error.IsEmpty()) Error=TEXT("A player skill command requires its displayed kit review."); return false; }
        FOGCharacterSkillSelectionRequest Request; Request.ActorId=Ruler; Request.SubjectId=Command.SubjectId;
        Request.RequestId=Command.RequestId; const TSharedPtr<FJsonObject>* Selections=nullptr;
        if (!Payload->TryGetObjectField(TEXT("selections"),Selections))
        { Error=TEXT("A skill selection command requires the actual learned skill IDs and selected states."); return false; }
        for (const auto& Pair:(*Selections)->Values)
        {
            bool Selected=false;
            if (!Pair.Value || !Pair.Value->TryGetBool(Selected) || !FOGContentId(Pair.Key).IsValid())
            { Error=TEXT("Learned skill selections map exact content IDs to boolean states."); return false; }
            Request.Selections.Add(FOGContentId(Pair.Key),Selected);
        }
        return ExecuteGameplayAction([&](int64 Observed,const FOGWorldStrategicEffectExecutor&,FString& Failure)
        {
            if (!RequireIndividual(Store,Ruler,Request.SubjectId,Observed,true,Failure)) return false;
            FOGCharacterSkillSelectionService Skills(Store,Host,KitBoundary);
            if (bReviewed)
            {
                // The native clock has now advanced. A former selection, a
                // changed Version, or different equipment may invalidate it.
                FOGPlayerTechniqueReview Current;
                if (!Skills.ReadPlayerReview(Ruler,Request.SubjectId,Observed,Current,Failure) ||
                    Current.Witness!=Witness)
                { if (Failure.IsEmpty()) Failure=TEXT("The displayed technique choices changed."); return false; }
                for (const auto& IntentRow:Request.Selections)
                {
                    const auto* Choice=Current.Choices.FindByPredicate([&](const auto& Row)
                        { return Row.SkillId==IntentRow.Key; });
                    if (!Choice || !Choice->bSelectable || Choice->bSelected==IntentRow.Value)
                    { Failure=TEXT("Only changed, player-selectable learned techniques may be applied."); return false; }
                }
            }
            bool Applied=false;
            if (!Skills.Execute(Request,Observed,Applied,Failure)) return false;
            bool Exists=false; FOGWorldEvent Selection;
            if (!Store.TryReadWorldEvent(Request.RequestId,Exists,Selection,Failure) || !Exists) return false;
            if (bReviewed && (!Applied || Selection.PrimaryEntity!=Request.SubjectId ||
                Selection.EventType!=TEXT("character.skill_selection_changed")))
            { Failure=TEXT("The reviewed technique command did not produce its matching event."); return false; }
            Out.EntityId=Request.SubjectId; Out.ReceiptId=ReceiptId; Out.StateJson=Selection.PayloadJson;
            auto Result=MakeShared<FJsonObject>(); Result->SetObjectField(TEXT("intent"),Intent);
            Result->SetStringField(TEXT("request_fingerprint"),Fingerprint);
            Result->SetStringField(TEXT("result_entity_id"),Out.EntityId.ToString());
            Result->SetStringField(TEXT("next_due_world_tick_exact"),TEXT("-1"));
            Result->SetStringField(TEXT("result_state_json"),Out.StateJson);
            Result->SetBoolField(TEXT("skill_selection_applied"),Applied);
            FOGWorldEvent Event; Event.EventId=ReceiptId; Event.EventType=TEXT("world.strategic_command_applied");
            Event.PrimaryEntity=Ruler; Event.WorldTick=Observed; Event.RelatedEntities={Out.EntityId,Request.RequestId};
            Event.PayloadJson=CommandJson(Result); return Store.AppendWorldEvent(Event,Failure);
        },Error);
    }
    if (Command.Action==EOGWorldStrategicAction::CharacterAdvancement)
    {
        FOGCharacterAdvancementRequest Request; Request.ActorId=Ruler; Request.SubjectId=Command.SubjectId;
        Request.DefinitionId=Command.DefinitionId; Request.RequestId=Command.RequestId;
        if (!ReadIndividualCause(Store,Payload,Ruler,Command.SubjectId,Tick,Request.SourceEventId,Error)) return false;
        const TSharedPtr<FJsonObject>* Inputs=nullptr;
        if (Payload->TryGetObjectField(TEXT("selections"),Inputs))
            for (const auto& Pair:(*Inputs)->Values)
            {
                FString Value; FGuid Id;
                if (!Pair.Value || !Pair.Value->TryGetString(Value) || !FGuid::Parse(Value,Id) || !Id.IsValid())
                { Error=TEXT("Development selections must identify actual canonical input instances."); return false; }
                Request.Selections.Add(FName(*Pair.Key),FOGEntityId(Id));
            }
        if (!Request.ReadSkillInputs(Payload,TEXT("skill_inputs"),TEXT("skill_input_sequences"),Error)) return false;
        const bool Ok=ExecuteGameplayAction([&](int64 Observed,const FOGWorldStrategicEffectExecutor& Effects,FString& Failure)
        {
            if (!RequireIndividual(Store,Ruler,Command.SubjectId,Observed,true,Failure)) return false;
            // Rebuild the offer after the canonical clock pump and inside
            // this action's frame. No UI price, prediction or output is applied.
            bool Reviewed=false;
            if (!FOGDirectedAdvancement::CheckCommand(Store,Host,Request,Observed,Command.PayloadJson,Payload,Reviewed,Failure) ||
                Reviewed!=(Command.Operation==TEXT("reviewed_advancement")))
            { if (Failure.IsEmpty()) Failure=TEXT("The expected owner development review is missing."); return false; }
            bool Applied=false;
            if (!FOGCharacterAdvancementService(Store,Host,KitBoundary).Execute(Request,Observed,Effects,Applied,Failure)) return false;
            if (Reviewed && !Applied)
            { Failure=TEXT("The reviewed development was not earned or was already applied."); return false; }
            Out.EntityId=Command.SubjectId; Out.ReceiptId=ReceiptId;
            bool Exists=false; FName Kind; int64 Revision=0;
            if (!Store.TryReadEntity(Out.EntityId,Exists,Kind,Out.StateJson,Revision,Failure)) return false;
            auto Result=MakeShared<FJsonObject>(); Result->SetObjectField(TEXT("intent"),Intent);
            Result->SetStringField(TEXT("request_fingerprint"),Fingerprint);
            Result->SetStringField(TEXT("result_entity_id"),Out.EntityId.ToString());
            Result->SetStringField(TEXT("next_due_world_tick_exact"),TEXT("-1"));
            Result->SetStringField(TEXT("result_state_json"),Out.StateJson);
            Result->SetBoolField(TEXT("development_applied"),Applied);
            FOGWorldEvent Event; Event.EventId=ReceiptId; Event.EventType=TEXT("world.strategic_command_applied");
            Event.PrimaryEntity=Ruler; Event.WorldTick=Observed; Event.RelatedEntities={Out.EntityId,Request.RequestId,Request.SourceEventId};
            Event.PayloadJson=CommandJson(Result); return Store.AppendWorldEvent(Event,Failure);
        },Error);
        return Ok;
    }
    if (auto* Library = UOGDefinitionLibrary::Get()) Library->EnsureDiscovered();
    // A native review is an optional staleness guard, never action authority.
    // Core has already pumped the real clock. Recheck the exact selected
    // source/costs here so that due work cannot change a reviewed command on
    // the boundary between the interface and this transaction.
    if (Payload->HasField(TEXT("management_review_witness")))
    {
        FString Expected,Actual;
        if (!Payload->TryGetStringField(TEXT("management_review_witness"),Expected) || Expected.IsEmpty())
        { Error=TEXT("The Domain management review is unavailable."); return false; }
        if (Command.Action==EOGWorldStrategicAction::CoreOperation)
        {
            FOGDomainOperationReview Review;
            if (!FOGDomainManagement::ReviewOperation(Store,Host,Ruler,Command.SubjectId,Command.DefinitionId,
                Command.TargetId,Tick,Review,Error)) return false;
            if (!Review.bMayRequest) { Error=TEXT("The reviewed Core action is no longer available."); return false; }
            Actual=Review.Witness;
        }
        else if (Command.Action==EOGWorldStrategicAction::CrystallizeCore)
        {
            FOGDomainGenesisReview Review;
            if (!FOGDomainManagement::ReviewGenesis(Store,Host,Ruler,Command.TerritoryId,Command.DefinitionId,
                Tick,Review,Error)) return false;
            if (!Review.bAvailable) { Error=TEXT("Core crystallization is no longer available."); return false; }
            Actual=Review.Witness;
        }
        else { Error=TEXT("This command does not accept a Domain management review."); return false; }
        if (Expected!=Actual) { Error=TEXT("The Domain changed after review. Review its current state before confirming."); return false; }
    }
    if (Payload->HasField(TEXT("construction_review_witness")))
    {
        FString Expected;
        if (Command.Action!=EOGWorldStrategicAction::CoreOperation || !Payload->HasField(TEXT("concept_inputs")) ||
            !Payload->TryGetStringField(TEXT("construction_review_witness"),Expected) || Expected.IsEmpty())
        { Error=TEXT("The explicit Concept review is unavailable for this command."); return false; }
        FOGDomainConceptConstructionRequest Request;
        Request.ActorId=Ruler; Request.CoreId=Command.SubjectId; Request.TargetId=Command.TargetId;
        Request.OperationId=Command.DefinitionId; Request.RequestId=Command.RequestId;
        FOGDomainConstructionReview Review;
        if (!Request.ReadInputs(Payload,Error) ||
            !FOGDomainConstructionManagement::Review(Store,Host,Request,Tick,Review,Error)) return false;
        if (!Review.bMayRequest || Review.Witness!=Expected)
        { Error=TEXT("The selected Concepts, source or costs changed. Review the current construction before confirming."); return false; }
    }
    if (Payload->HasField(TEXT("military_review_witness")))
    {
        FString Expected;
        FOGMilitaryOperationRequest Request; FOGMilitaryOperationReview Review;
        if (Command.Action!=EOGWorldStrategicAction::MilitaryOperation ||
            !Payload->TryGetStringField(TEXT("military_review_witness"),Expected) || Expected.IsEmpty() ||
            !CommandMilitaryRequest(Ruler,Command,Payload,Request,Error) ||
            !FOGFactionWarService(Store).ReviewMilitaryOperation(Request,Tick,Host,Review,Error)) return false;
        if (!Review.bMayRequest || Review.Witness!=Expected)
        { Error=TEXT("The reviewed armies, front, operation source or costs changed. Review the current order before confirming."); return false; }
    }
    FOGLogisticsRouteReview ReviewedRoute;
    if (Payload->HasField(TEXT("new_route_witness")))
    {
        FString Expected;
        if (Command.Action!=EOGWorldStrategicAction::SaveTransportRoute ||
            !Payload->TryGetStringField(TEXT("new_route_witness"),Expected) || Expected.IsEmpty() ||
            !FOGLogisticsManagement::ReviewNewRoute(Store,Host,Ruler,Command.SubjectId,Command.RequestId,
                Command.LocationId,Command.TargetId,Command.DefinitionId,Tick,ReviewedRoute,Error) ||
            ReviewedRoute.Witness!=Expected)
        { if (Error.IsEmpty()) Error=TEXT("The route or its provider has changed. Review the connection again."); return false; }
    }
    if (Payload->HasField(TEXT("logistics_review_witness")))
    {
        FString Expected;
        if (Command.Action!=EOGWorldStrategicAction::StartShipment ||
            !Payload->TryGetStringField(TEXT("logistics_review_witness"),Expected) || Expected.IsEmpty())
        { Error=TEXT("The shipment review is unavailable for this command."); return false; }
        FOGShipmentRequest Request; FOGLogisticsDepartureReview Review;
        if (!CommandShipment(Ruler,Command,Payload,Request,Error) ||
            !FOGLogisticsManagement::ReviewShipment(Store,Host,Request,Tick,Review,Error)) return false;
        if (!Review.bMayRequest || Review.Witness!=Expected)
        { Error=TEXT("The route, cargo or departure charges changed. Review the shipment again."); return false; }
    }
    if (!Store.BeginTransaction(Error)) return false;
    bool Committed = false;
    ResetRootRegistrations();
    ON_SCOPE_EXIT
    {
        if (!Committed) { FString RollbackError; if (!Store.RollbackTransaction(RollbackError)) Error += TEXT(" | Rollback: ") + RollbackError; }
        ResetRootRegistrations();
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
        if (Payload->HasField(TEXT("concept_inputs")))
        {
            FOGDomainConceptConstructionRequest Request;
            Request.ActorId=Ruler; Request.CoreId=Command.SubjectId; Request.TargetId=Command.TargetId;
            Request.OperationId=Command.DefinitionId; Request.RequestId=Command.RequestId;
            FOGContentId ResultConcept;
            if (!Request.ReadInputs(Payload,Error) ||
                !FOGDomainConceptSynthesisService::Execute(Store,Host,Request,Tick,ResultConcept,Error)) return false;
        }
        else if (!Cores.ExecuteOperation(Ruler, Command.SubjectId, Command.DefinitionId, Command.TargetId,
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
        if (!CommandMilitaryRequest(Ruler,Command,Payload,Request,Error)) return false;
        for (const auto& Army:Request.ArmyIds)
            if (!RequireArmy(Store,Ruler,Army,Command.TerritoryId,Tick,Error)) return false;
        if (!Military.StartMilitaryOperation(Request, Tick, Out.EntityId, Out.NextDueWorldTick, Error)) return false;
        break;
    }
    case EOGWorldStrategicAction::SaveTransportRoute:
    {
        FOGLogisticsRouteRecord Route;
        if (!ReviewedRoute.Witness.IsEmpty()) Route=ReviewedRoute.Route;
        else if (!FJsonObjectConverter::JsonObjectToUStruct(Payload.ToSharedRef(), &Route, 0, 0))
        { Error = TEXT("Transport route intent does not match the canonical route contract."); return false; }
        if (!Route.RouteId.IsValid()) Route.RouteId = CommandStableId(TEXT("world_strategic_route:") + Ruler.ToString() + Command.RequestId.ToString());
        FOGLogisticsRouteRecord Prior;
        if (!Store.TryReadLogisticsRoute(Route.RouteId, Found, Prior, Error)) return false;
        if (Found && !ReviewedRoute.Witness.IsEmpty())
        { Error=TEXT("The reviewed new route is already in use."); return false; }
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
        if (!CommandShipment(Ruler,Command,Payload,Request,Error)) return false;
        if (Request.MovingArmyId.IsValid() && !RequireArmy(Store, Ruler, Request.MovingArmyId, Command.TerritoryId, Tick, Error)) return false;
        if (Request.ReinforceArmyId.IsValid() && !RequireArmy(Store, Ruler, Request.ReinforceArmyId, Command.TerritoryId, Tick, Error)) return false;
        if (!Civilization.StartShipment(Request, Tick, Out.EntityId, Out.NextDueWorldTick, Error)) return false;
        break;
    }
    case EOGWorldStrategicAction::BeginCivilizationDevelopment:
    {
        TMap<FName,FOGEntityId> Roles;
        if (!UOGDefinitionLibrary::ValidateUnambiguousJson(Command.PayloadJson,Error) ||
            !FOGCivilizationLogisticsService::DecodeSettlementRoles(Payload,nullptr,Roles,Error) ||
            !RequireTerritory(Store, Ruler, Command.TerritoryId, Tick, Error) ||
            !Civilization.BeginCivilizationDevelopment(Command.SubjectId,Command.TerritoryId,Command.DefinitionId,Tick,Error,Roles)) return false;
        Out.EntityId = Command.SubjectId;
        break;
    }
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
    case EOGWorldStrategicAction::ReconsiderMilitaryOrder:
    {
        FOGEntityId War; FString Witness;
        if (!UOGDefinitionLibrary::ValidateUnambiguousJson(Command.PayloadJson,Error) || Payload->Values.Num()!=2 ||
            !CommandId(Payload,TEXT("war_id"),War,Error) || !War.IsValid() ||
            !Payload->TryGetStringField(TEXT("military_wait_witness"),Witness) || Witness.IsEmpty() ||
            !Command.SubjectId.IsValid() || !Command.TargetId.IsValid() || !Command.TerritoryId.IsValid() ||
            Command.LocationId.IsValid() || !Command.DefinitionId.IsEmpty() || !Command.Operation.IsNone() ||
            !Command.Participants.IsEmpty() || !Command.Opponents.IsEmpty() || !Command.Resources.IsEmpty() || Command.Amount!=0)
        { if (Error.IsEmpty()) Error=TEXT("Only the reviewed original military order can be reconsidered."); return false; }
        if (!Military.ReconsiderMilitaryOrder(Ruler,War,Command.TerritoryId,Command.SubjectId,Command.TargetId,
            ReceiptId,Witness,Tick,Host,Error)) return false;
        Out.EntityId=Command.TargetId; Out.NextDueWorldTick=Tick; break;
    }
    case EOGWorldStrategicAction::ResumeShipment:
    {
        FString Witness; FOGLogisticsResumeReview Retained;
        if (!UOGDefinitionLibrary::ValidateUnambiguousJson(Command.PayloadJson,Error) ||
            Payload->Values.Num()!=1 || !Payload->TryGetStringField(TEXT("shipment_resume_witness"),Witness) || Witness.IsEmpty())
        { Error=TEXT("Review the waiting shipment before asking it to continue."); return false; }
        if (!Civilization.ResumeShipment(Command.SubjectId,Ruler,ReceiptId,Witness,Tick,Host,Retained,Out.NextDueWorldTick,Error)) return false;
        // A Ruler may retain cargo after losing command of an accompanying force.
        // Neither the staged clock change nor its receipt survives a failed check.
        for (const auto& Army:{Retained.MovingArmyId,Retained.ReinforceArmyId})
            if (Army.IsValid() && !RequireArmy(Store,Ruler,Army,Command.TerritoryId,Tick,Error)) return false;
        Out.EntityId=Command.SubjectId;
        break;
    }
    case EOGWorldStrategicAction::CancelObjectWork:
        if (!FOGObjectActionService(Store).CancelWork(Command.SubjectId,Ruler,Command.RequestId,Tick,Error)) return false;
        Out.EntityId=Command.SubjectId;
        break;
    case EOGWorldStrategicAction::CollectObjectWorkEscrow:
        if (!FOGObjectActionService(Store).CollectWorkEscrow(Command.SubjectId,Ruler,Command.RequestId,Tick,Error)) return false;
        Out.EntityId=Command.SubjectId;
        break;
    case EOGWorldStrategicAction::BeginExploration:
    {
        FOGWorldExplorationRequest Request; Request.RequestId=Command.RequestId; Request.OwnerId=Ruler;
        Request.ActorId=Command.SubjectId; Request.TargetId=Command.TargetId; Request.DefinitionId=Command.DefinitionId;
        if (!RequireIndividual(Store,Ruler,Request.ActorId,Tick,false,Error) ||
            !CommandId(Payload,TEXT("source_event_id"),Request.CauseEventId,Error) ||
            !FOGWorldExplorationService(Store).Begin(Request,Tick,Out.EntityId,Out.NextDueWorldTick,Error,Host)) return false;
        break;
    }
    case EOGWorldStrategicAction::BeginIndividualAutonomy:
    {
        if (!RequireIndividual(Store,Ruler,Command.SubjectId,Tick,false,Error)) return false;
        FOGEntityId Cause; if (!ReadIndividualCause(Store,Payload,Ruler,Command.SubjectId,Tick,Cause,Error)) return false;
        const TSharedPtr<FJsonObject>* Authored=nullptr; auto Bindings=MakeShared<FJsonObject>();
        if (Payload->TryGetObjectField(TEXT("bindings"),Authored))
            for (const auto& Binding:(*Authored)->Values)
            {
                FString Value; FOGEntityId Entity;
                if (!Binding.Value || !Binding.Value->TryGetString(Value) || !FGuid::Parse(Value,Entity.Value) || !Entity.IsValid())
                { Error=TEXT("Individual objectives require actual canonical entity bindings."); return false; }
                bool Exists=false; FName Kind; FString State; int64 Revision=0;
                if (!Store.TryReadEntity(Entity,Exists,Kind,State,Revision,Error)) return false;
                if (!Exists) { Error=TEXT("An individual objective binding refers to an absent entity."); return false; }
                Bindings->SetStringField(Binding.Key,Entity.ToString());
            }
        if (!FOGIndividualAutonomyService(Store).BeginProfile(Command.SubjectId,Ruler,Command.DefinitionId,
            CommandJson(Bindings),Cause,Tick,Out.EntityId,Error,Host)) return false;
        break;
    }
    case EOGWorldStrategicAction::BeginKnowledgeProfile:
        if (!RequireIndividual(Store,Ruler,Command.SubjectId,Tick,false,Error) ||
            !FOGCharacterWorldStateService(Store).BeginKnowledgeProfile(Command.SubjectId,Command.DefinitionId,Tick,Out.EntityId,Error,Host)) return false;
        break;
    case EOGWorldStrategicAction::CommunicateKnowledge:
    {
        if (!RequireIndividual(Store,Ruler,Command.SubjectId,Tick,false,Error)) return false;
        FOGKnowledgeCommunicationRequest Request; Request.RequestId=Command.RequestId;
        Request.SenderId=Command.SubjectId; Request.RecipientId=Command.TargetId; Request.DefinitionId=Command.DefinitionId;
        FString Fact;
        if (!Payload->TryGetStringField(TEXT("fact_key"),Fact) || Fact.IsEmpty() ||
            !CommandId(Payload,TEXT("subject_id"),Request.SubjectId,Error) ||
            !CommandId(Payload,TEXT("interpreter_id"),Request.InterpreterId,Error) ||
            !CommandId(Payload,TEXT("delivery_receipt_id"),Request.DeliveryReceiptId,Error) ||
            !CommandId(Payload,TEXT("carrier_id"),Request.CarrierEntityId,Error)) return false;
        Request.FactKey=FName(*Fact);
        if (!FOGCharacterWorldStateService(Store).CommunicateKnowledge(Request,Tick,Out.EntityId,Out.NextDueWorldTick,Error,Host)) return false;
        break;
    }
    case EOGWorldStrategicAction::ApplyMemoryOperation:
    {
        if (!RequireIndividual(Store,Ruler,Command.SubjectId,Tick,true,Error)) return false;
        FOGEntityId Cause;
        if (!ReadIndividualCause(Store,Payload,Ruler,Command.SubjectId,Tick,Cause,Error) ||
            !FOGCharacterWorldStateService(Store).ApplyMemoryOperation(Command.SubjectId,Command.Participants,
                Command.DefinitionId,Cause,Command.RequestId,Tick,Out.EntityId,Error,Host)) return false;
        if (!Out.EntityId.IsValid()) Out.EntityId=Command.SubjectId;
        break;
    }
    default:
        Error = TEXT("The requested strategic action has no canonical execution service."); return false;
    }
    if (!Synchronize(Tick, false, Error)) return false;
    FName Kind; int64 Revision = 0;
    if (!Store.TryReadEntity(Out.EntityId, Found, Kind, Out.StateJson, Revision, Error)) return false;
    if ((Command.Action==EOGWorldStrategicAction::MilitaryOperation ||
         Command.Action==EOGWorldStrategicAction::ReconsiderMilitaryOrder) &&
        (!Found || Kind!=TEXT("military_operation") || !OGMilitaryWait::CommandSummary(Ruler,Out.EntityId,Out.StateJson,Error)))
    { if (Error.IsEmpty()) Error=TEXT("The military command lost its original operation."); return false; }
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
