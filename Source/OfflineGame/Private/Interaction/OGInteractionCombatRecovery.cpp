#include "Interaction/OGSystemicInteractionRuntime.h"
#include "Combat/OGCombatActionJournal.h"
#include "Combat/OGTurnBattle.h"
#include "Content/OGDefinitionLibrary.h"
#include "Persistence/OGWorldStore.h"
#include "Dom/JsonObject.h"
#include "Misc/Base64.h"
#include "Misc/ScopeExit.h"
#include "Misc/SecureHash.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/MemoryReader.h"
#include "Serialization/ObjectAndNameAsStringProxyArchive.h"

namespace
{
bool IsEncounterCombatReceipt(FName EventType)
{
    return EventType==TEXT("combat.encounter_started") || EventType==TEXT("combat.turn_action_resolved") ||
        EventType==TEXT("combat.ruler_command") || EventType==TEXT("combat.native_fields_observed") ||
        EventType==TEXT("combat.earned_kits_admitted") || EventType==TEXT("combat.world_mode_changed") ||
        EventType==TEXT("combat.world_projectile_launched") || EventType==TEXT("combat.world_projectile_contact") || EventType==TEXT("combat.world_projectile_retired") ||
        EventType==TEXT("combat.world_cast_started") || EventType==TEXT("combat.world_impact_resolved") ||
        EventType==TEXT("combat.world_cast_cancelled") || EventType==TEXT("combat.world_clock_advanced") ||
        EventType==TEXT("combat.world_party_configured") || EventType==TEXT("combat.world_party_switched") ||
        EventType==TEXT("combat.world_withdrawal_changed");
}
bool ReadObject(const FString& Json,TSharedPtr<FJsonObject>& Out,FString& Error)
{
    if (!UOGDefinitionLibrary::ValidateUnambiguousJson(Json,Error) ||
        !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json),Out) || !Out)
    { if (Error.IsEmpty()) Error=TEXT("Saved combat handoff requires exact canonical interaction objects."); return false; }
    return true;
}
bool Same(const FJsonObject& Object,const TCHAR* Key,const FString& Value)
{ FString Text; return Object.TryGetStringField(Key,Text) && Text==Value; }
bool ExactId(const FJsonObject& Object,const TCHAR* Key,FOGEntityId& Out,bool AllowEmpty=false)
{
    Out={}; FString Text;
    if (!Object.TryGetStringField(Key,Text)) return false;
    if (AllowEmpty && Text.IsEmpty()) return true;
    return FGuid::Parse(Text,Out.Value) && Out.IsValid() && Text==Out.ToString();
}
bool ExactTick(const FJsonObject& Object,const TCHAR* Key,int64& Out)
{ FString Text; return Object.TryGetStringField(Key,Text) && LexTryParseString(Out,*Text) && Text==LexToString(Out); }
bool SameOptionalRevision(const FJsonObject& Payload,const FString& Expected)
{
    FString Actual;
    return Payload.TryGetStringField(TEXT("graph_source_revision"),Actual)?Actual==Expected:
        Expected.IsEmpty() && !Payload.HasField(TEXT("graph_source_revision"));
}
FOGEntityId ClaimId(const FOGEntityId& Entity)
{
    FGuid Guid; FGuid::ParseExact(FMD5::HashAnsiString(*(TEXT("interaction.participant|")+Entity.ToString())),EGuidFormats::Digits,Guid);
    return FOGEntityId(Guid);
}
bool WriteObject(IOGWorldStore& Store,const FOGEntityId& Id,FName Kind,int64 Tick,
    const TSharedPtr<FJsonObject>& Object,FString& Error)
{
    FString Json;
    if (!FJsonSerializer::Serialize(Object.ToSharedRef(),TJsonWriterFactory<>::Create(&Json)))
    { Error=TEXT("Cannot preserve the original saved interaction during combat handoff."); return false; }
    return Store.UpsertEntity(Id,Kind,Tick,Json,Error);
}
bool SameRoles(const FJsonObject& Payload,const TArray<TSharedPtr<FJsonValue>>& Saved)
{
    const TArray<TSharedPtr<FJsonValue>>* Rows=nullptr;
    if (!Payload.TryGetArrayField(TEXT("participants"),Rows) || Rows->Num()!=Saved.Num()) return false;
    for (int32 I=0;I<Saved.Num();++I)
    {
        const auto& A=Saved[I]; const auto& B=(*Rows)[I]; FString Entity,Role;
        if (!A || A->Type!=EJson::Object || !B || B->Type!=EJson::Object ||
            !A->AsObject()->TryGetStringField(TEXT("entity_id"),Entity) ||
            !A->AsObject()->TryGetStringField(TEXT("role"),Role) ||
            !Same(*B->AsObject(),TEXT("entity_id"),Entity) || !Same(*B->AsObject(),TEXT("role"),Role)) return false;
    }
    return true;
}
struct FClaim
{
    FOGEntityId Entity,Id;
    TSharedPtr<FJsonObject> State;
};
}

bool FOGSystemicInteractionRuntime::SuspendSavedSessionsForCombat(IOGWorldStore& Store,
    const FOGTurnBattleState& State,const FOGEntityId& ReceiptId,int64 Tick,
    const TArray<FOGEntityId>& SessionIds,FString& Error)
{
    Error.Reset();
    if (SessionIds.IsEmpty()) return true;
    if (!IsInGameThread() || !Store.IsOpen() || Store.IsWriteTransactionActive() || Tick<0 ||
        !State.BattleId.IsValid() || !ReceiptId.IsValid() ||
        (State.Status!=EOGTurnBattleStatus::Running && State.Status!=EOGTurnBattleStatus::Completed))
    { Error=TEXT("Saved interaction handoff requires the original settled combat recovery boundary."); return false; }
    TSet<FOGEntityId> Distinct;
    for (int32 I=0;I<SessionIds.Num();++I)
    {
        if (!SessionIds[I].IsValid() || Distinct.Contains(SessionIds[I]) ||
            (I>0 && SessionIds[I-1].ToString()>=SessionIds[I].ToString()))
        { Error=TEXT("Saved interaction handoff requires the exact ordered retained session identities."); return false; }
        Distinct.Add(SessionIds[I]);
    }
    if (!Store.BeginTransaction(Error)) return false;
    bool Committed=false;
    ON_SCOPE_EXIT { if (!Committed) { FString Ignored; Store.RollbackTransaction(Ignored); } };
    FOGCanonicalTransactionFrame Frame;
    if (!Store.TryGetActiveTransactionFrame(Frame))
    { Error=TEXT("Cannot establish the saved interaction suspension transaction."); return false; }

    bool Found=false; FOGWorldEvent Combat; TSharedPtr<FJsonObject> CombatPayload;
    double Status=-1;
    if (!Store.TryReadWorldEvent(ReceiptId,Found,Combat,Error)) return false;
    if (!Found || Combat.EventId!=ReceiptId || !IsEncounterCombatReceipt(Combat.EventType) ||
        !Combat.PrimaryEntity.IsValid() || Combat.WorldTick<0 || Combat.WorldTick>Tick ||
        !Combat.RelatedEntities.Contains(State.BattleId) || !ReadObject(Combat.PayloadJson,CombatPayload,Error) ||
        !Same(*CombatPayload,TEXT("battle_id"),State.BattleId.ToString()) ||
        !CombatPayload->TryGetNumberField(TEXT("battle_status_after"),Status) || Status!=static_cast<uint8>(State.Status))
    { if (Error.IsEmpty()) Error=TEXT("Saved interaction suspension has no exact original combat receipt."); return false; }
    FName Kind; FString Json; int64 Revision=0,CheckpointTick=-1;
    TSharedPtr<FJsonObject> Recovery; const TSharedPtr<FJsonObject>* Marker=nullptr;
    if (!Store.TryReadEntity(FOGCombatActionJournal::EncounterRecoveryRecordId(Combat.PrimaryEntity),Found,Kind,Json,Revision,Error)) return false;
    FString RecoveryState;
    if (!Found || Kind!=TEXT("native_encounter_recovery") || !ReadObject(Json,Recovery,Error) ||
        !Same(*Recovery,TEXT("schema"),TEXT("noworld.native_encounter_recovery.v1")) ||
        !Same(*Recovery,TEXT("ruler_id"),Combat.PrimaryEntity.ToString()) ||
        !Same(*Recovery,TEXT("battle_id"),State.BattleId.ToString()) || !Same(*Recovery,TEXT("receipt_id"),ReceiptId.ToString()) ||
        !Recovery->TryGetStringField(TEXT("state"),RecoveryState) ||
        (State.Status==EOGTurnBattleStatus::Completed?RecoveryState!=TEXT("completed"):
            (RecoveryState!=TEXT("available") && RecoveryState!=TEXT("provider_required"))) ||
        !ExactTick(*Recovery,TEXT("world_tick_exact"),CheckpointTick) || CheckpointTick<Combat.WorldTick || CheckpointTick>Tick ||
        !Recovery->TryGetObjectField(TEXT("interaction_handoff"),Marker))
    { if (Error.IsEmpty()) Error=TEXT("Saved interaction suspension must retain the original combat checkpoint and handoff marker."); return false; }
    int64 OriginalTick=-1; FString Encoded;
    const TArray<TSharedPtr<FJsonValue>>* Named=nullptr;
    if (!Same(**Marker,TEXT("schema"),TEXT("noworld.interaction_combat_handoff.v1")) ||
        !Same(**Marker,TEXT("battle_id"),State.BattleId.ToString()) ||
        !Same(**Marker,TEXT("ruler_id"),Combat.PrimaryEntity.ToString()) ||
        !Same(**Marker,TEXT("receipt_id"),ReceiptId.ToString()) ||
        !ExactTick(**Marker,TEXT("world_tick_exact"),OriginalTick) || OriginalTick!=Combat.WorldTick ||
        !(*Marker)->TryGetArrayField(TEXT("session_ids"),Named) || Named->Num()!=SessionIds.Num() ||
        !(*Marker)->TryGetStringField(TEXT("battle_state_base64"),Encoded))
    { Error=TEXT("The durable combat handoff does not name this exact original receipt and session set."); return false; }
    for (int32 I=0;I<SessionIds.Num();++I)
        if (!(*Named)[I] || (*Named)[I]->Type!=EJson::String || (*Named)[I]->AsString()!=SessionIds[I].ToString())
        { Error=TEXT("A caller cannot replace the saved combat handoff's named sessions."); return false; }
    TArray<uint8> Bytes;
    if (!FBase64::Decode(Encoded,Bytes) || Bytes.IsEmpty())
    { Error=TEXT("The original combat handoff participant snapshot is unavailable."); return false; }
    FMemoryReader Memory(Bytes,true); FObjectAndNameAsStringProxyArchive Archive(Memory,false);
    FOGTurnBattleState Original;
    FOGTurnBattleState::StaticStruct()->SerializeItem(Archive,&Original,nullptr);
    if (Archive.IsError() || Memory.IsError() || Memory.Tell()!=Memory.TotalSize() ||
        !FOGTurnBattleState::StaticStruct()->CompareScriptStruct(&Original,&State,0))
    { Error=TEXT("Saved interaction handoff requires the complete original typed combat participant snapshot."); return false; }

    for (const auto& Session:SessionIds)
    {
        TSharedPtr<FJsonObject> Record; FOGEntityId Ruler;
        if (!Store.TryReadEntity(Session,Found,Kind,Json,Revision,Error)) return false;
        if (!Found || Kind!=TEXT("interaction_session") || !ReadObject(Json,Record,Error) || !ExactId(*Record,TEXT("ruler_id"),Ruler))
        { if (Error.IsEmpty()) Error=TEXT("A named saved interaction has no retained canonical session."); return false; }
        FOGSystemicInteractionRuntime Reader(Store,Ruler);
        if (!Reader.ReadSavedSession(Session,Tick,Record,Error)) return false;
        FString Phase,Graph,SourceRevision,SourceHash,CurrentNode,LastCompleted,Context,ContextEvent,Location;
        int64 Sequence=-1,Occurrence=-1; FOGEntityId Frontier;
        double Elapsed=-1,Pacing=-1;
        const TArray<TSharedPtr<FJsonValue>>* Participants=nullptr; const TArray<TSharedPtr<FJsonValue>>* Queue=nullptr;
        if (!Record->TryGetStringField(TEXT("phase"),Phase) ||
            (Phase!=TEXT("active") && Phase!=TEXT("suspended") && Phase!=TEXT("closed")) ||
            !Record->TryGetStringField(TEXT("graph_id"),Graph) || !FOGContentId(Graph).IsValid() ||
            !Record->TryGetStringField(TEXT("source_revision"),SourceRevision) ||
            !Record->TryGetStringField(TEXT("source_contract_hash"),SourceHash) || SourceHash.IsEmpty() ||
            !Record->TryGetStringField(TEXT("current_node"),CurrentNode) || !Record->TryGetStringField(TEXT("last_completed_node"),LastCompleted) ||
            !Record->TryGetStringField(TEXT("context"),Context) || !Record->TryGetStringField(TEXT("context_event_id"),ContextEvent) ||
            !Record->TryGetStringField(TEXT("location_id"),Location) ||
            !ExactId(*Record,TEXT("frontier_event_id"),Frontier) || !ExactTick(*Record,TEXT("journal_sequence_exact"),Sequence) || Sequence<0 ||
            !ExactTick(*Record,TEXT("action_occurrence_exact"),Occurrence) || Occurrence<0 ||
            !Record->TryGetNumberField(TEXT("elapsed_seconds"),Elapsed) || !FMath::IsFinite(Elapsed) || Elapsed<0 ||
            !Record->TryGetNumberField(TEXT("pacing"),Pacing) || !FMath::IsFinite(Pacing) || Pacing<0 ||
            !Record->TryGetArrayField(TEXT("queue"),Queue) || !Record->TryGetArrayField(TEXT("participants"),Participants) || Participants->IsEmpty())
        { Error=TEXT("The named session cannot retain its original source and action cursor during suspension."); return false; }
        for (const auto& Value:*Queue)
            if (!Value || Value->Type!=EJson::String || Value->AsString().IsEmpty())
            { Error=TEXT("The retained interaction queue is unavailable; combat recovery cannot invent it."); return false; }
        FOGWorldEvent Entry,Last; TSharedPtr<FJsonObject> EntryPayload,LastPayload;
        if (!Store.TryReadWorldEvent(Session,Found,Entry,Error)) return false;
        if (!Found || Entry.EventType!=TEXT("interaction.entered") || Entry.PrimaryEntity!=Ruler ||
            Entry.WorldTick<0 || Entry.WorldTick>OriginalTick || !ReadObject(Entry.PayloadJson,EntryPayload,Error) ||
            !Same(*EntryPayload,TEXT("session_id"),Session.ToString()) || !Same(*EntryPayload,TEXT("graph_id"),Graph) ||
            !Same(*EntryPayload,TEXT("source_contract_hash"),SourceHash) || !SameOptionalRevision(*EntryPayload,SourceRevision) ||
            !SameRoles(*EntryPayload,*Participants))
        { if (Error.IsEmpty()) Error=TEXT("The saved session has no original matching graph and participant admission."); return false; }
        if (!Store.TryReadWorldEvent(Frontier,Found,Last,Error)) return false;
        if (!Found || !ReadObject(Last.PayloadJson,LastPayload,Error) || !SameRoles(*LastPayload,*Participants) ||
            !Same(*LastPayload,TEXT("graph_id"),Graph) || !Same(*LastPayload,TEXT("source_contract_hash"),SourceHash) ||
            (Phase!=TEXT("closed") && (!SameOptionalRevision(*LastPayload,SourceRevision) ||
                !Same(*LastPayload,TEXT("action_occurrence_exact"),LexToString(Occurrence)))) ||
            (Phase==TEXT("active") && (Last.EventType==TEXT("interaction.suspended") || Last.EventType==TEXT("interaction.exited"))) ||
            (Phase==TEXT("suspended") && Last.EventType!=TEXT("interaction.suspended")) ||
            (Phase==TEXT("closed") && Last.EventType!=TEXT("interaction.exited")))
        { if (Error.IsEmpty()) Error=TEXT("The saved session cursor disagrees with its exact retained frontier."); return false; }
        if (Phase==TEXT("active") && HasLiveSession(Store,Session))
        { Error=TEXT("The named interaction still has its actual live coordinator; finish its live combat handoff first."); return false; }

        TArray<FClaim> Claims; TArray<TSharedPtr<FJsonValue>> Bindings,Overlap;
        TSet<FOGEntityId> Entities;
        for (const auto& Value:*Participants)
        {
            const auto Participant=Value && Value->Type==EJson::Object?Value->AsObject():nullptr;
            FOGEntityId Entity,Manifestation; FString Role;
            if (!Participant || !ExactId(*Participant,TEXT("entity_id"),Entity) || Entities.Contains(Entity) ||
                !ExactId(*Participant,TEXT("manifestation_id"),Manifestation,true) || !Participant->TryGetStringField(TEXT("role"),Role))
            { Error=TEXT("The saved interaction participant binding is missing or repeated."); return false; }
            Entities.Add(Entity);
            auto Binding=MakeShared<FJsonObject>(); Binding->SetStringField(TEXT("entity_id"),Entity.ToString());
            Binding->SetStringField(TEXT("role"),Role);
            if (Manifestation.IsValid()) Binding->SetStringField(TEXT("manifestation_id"),Manifestation.ToString());
            Bindings.Add(MakeShared<FJsonValueObject>(Binding));
            if (const auto* Unit=State.Units.FindByPredicate([&](const auto& Row)
                {return Row.UnitEntityId==Entity && Row.Presence!=EOGCombatPresence::Removed;}))
            {
                auto Row=MakeShared<FJsonObject>(); Row->SetStringField(TEXT("entity_id"),Entity.ToString());
                Row->SetNumberField(TEXT("presence"),static_cast<uint8>(Unit->Presence));
                Row->SetBoolField(TEXT("retained_actual_body"),false); Overlap.Add(MakeShared<FJsonValueObject>(Row));
            }
            FClaim Claim; Claim.Entity=Entity; Claim.Id=ClaimId(Entity);
            if (!Store.TryReadEntity(Claim.Id,Found,Kind,Json,Revision,Error)) return false;
            FOGEntityId ClaimedSession,ClaimedRuler,ClaimReceipt; bool Active=false;
            if (!Found || Kind!=TEXT("interaction_participant_claim") || !ReadObject(Json,Claim.State,Error) ||
                !Same(*Claim.State,TEXT("entity_id"),Entity.ToString()) ||
                !ExactId(*Claim.State,TEXT("session_id"),ClaimedSession) || !ExactId(*Claim.State,TEXT("ruler_id"),ClaimedRuler) ||
                !ExactId(*Claim.State,TEXT("receipt_id"),ClaimReceipt) || !Claim.State->TryGetBoolField(TEXT("active"),Active))
            { if (Error.IsEmpty()) Error=TEXT("Saved handoff cannot infer a missing participant coordination claim."); return false; }
            if (Phase==TEXT("active"))
            {
                if (!Active || ClaimedSession!=Session || ClaimedRuler!=Ruler || ClaimReceipt!=Frontier)
                { Error=TEXT("The active saved interaction no longer owns this exact participant claim and frontier."); return false; }
                Claims.Add(MoveTemp(Claim));
            }
            else if (ClaimedSession==Session && (Active || ClaimedRuler!=Ruler || ClaimReceipt!=Frontier))
            { Error=TEXT("A settled saved interaction still contradicts its own participant release proof."); return false; }
        }
        if (Overlap.IsEmpty())
        { Error=TEXT("The retained combat marker cannot suspend a session without an actual non-Removed participant overlap."); return false; }
        if (Phase!=TEXT("active")) continue;
        if (Sequence==MAX_int64)
        { Error=TEXT("The saved interaction journal is exhausted; its original checkpoint remains retained."); return false; }

        FOGWorldEvent Event; Event.EventId=SessionEventId(Session,Sequence+1); Event.EventType=TEXT("interaction.suspended");
        Event.WorldTick=Tick; Event.PrimaryEntity=Ruler;
        auto Payload=MakeShared<FJsonObject>(); Payload->SetStringField(TEXT("session_id"),Session.ToString());
        Payload->SetStringField(TEXT("journal_sequence_exact"),LexToString(Sequence+1));
        Payload->SetStringField(TEXT("action_occurrence_exact"),LexToString(Occurrence));
        Payload->SetStringField(TEXT("current_node"),CurrentNode); Payload->SetNumberField(TEXT("elapsed_seconds"),Elapsed);
        Payload->SetStringField(TEXT("graph_id"),Graph); Payload->SetStringField(TEXT("source_contract_hash"),SourceHash);
        if (!SourceRevision.IsEmpty()) Payload->SetStringField(TEXT("graph_source_revision"),SourceRevision);
        Payload->SetStringField(TEXT("context"),Context); Payload->SetStringField(TEXT("context_event_id"),ContextEvent);
        Payload->SetStringField(TEXT("location_id"),Location); Payload->SetStringField(TEXT("reason"),TEXT("combat_started"));
        Payload->SetStringField(TEXT("previous_frontier_event_id"),Frontier.ToString());
        Payload->SetBoolField(TEXT("saved_session_recovery"),true); Payload->SetArrayField(TEXT("participants"),Bindings);
        if (const auto Cursor=Record->Values.FindRef(TEXT("motion_cursor")))
            Payload->SetField(TEXT("motion_cursor"),Cursor);
        auto Handoff=MakeShared<FJsonObject>(); Handoff->SetStringField(TEXT("battle_id"),State.BattleId.ToString());
        Handoff->SetStringField(TEXT("receipt_id"),ReceiptId.ToString()); Handoff->SetArrayField(TEXT("participants"),Overlap);
        Payload->SetObjectField(TEXT("combat_handoff"),Handoff);
        Event.RelatedEntities={State.BattleId,ReceiptId};
        Event.RelatedEntities.AddUnique(Session); Event.RelatedEntities.AddUnique(Frontier);
        for (const auto& Entity:Entities) Event.RelatedEntities.AddUnique(Entity);
        if (!FJsonSerializer::Serialize(Payload,TJsonWriterFactory<>::Create(&Event.PayloadJson)) || !Store.AppendWorldEvent(Event,Error)) return false;
        for (const auto& Claim:Claims)
        {
            Claim.State->SetBoolField(TEXT("active"),false); Claim.State->SetStringField(TEXT("receipt_id"),Event.EventId.ToString());
            if (!WriteObject(Store,Claim.Id,TEXT("interaction_participant_claim"),Tick,Claim.State,Error)) return false;
        }
        // Preserve the original graph/hash, occurrence, elapsed cursor, queue,
        // participant snapshots and every unknown source-owned sibling field.
        Record->SetStringField(TEXT("phase"),TEXT("suspended")); Record->SetStringField(TEXT("frontier_event_id"),Event.EventId.ToString());
        Record->SetStringField(TEXT("journal_sequence_exact"),LexToString(Sequence+1)); Record->SetStringField(TEXT("updated_tick_exact"),LexToString(Tick));
        if (!WriteObject(Store,Session,TEXT("interaction_session"),Tick,Record,Error)) return false;
    }
    FOGCanonicalTransactionFrame After;
    if (!Store.TryGetActiveTransactionFrame(After) || After!=Frame)
    { Error=TEXT("Saved interaction handoff lost its original canonical transaction."); return false; }
    if (!Store.CommitTransaction(Error)) return false;
    Committed=true;
    return true;
}
