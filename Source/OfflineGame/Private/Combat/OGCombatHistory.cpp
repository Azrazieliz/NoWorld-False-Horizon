#include "Combat/OGCombatHistory.h"
#include "Combat/OGCombatActionJournal.h"
#include "OGCombatPersonalExperience.h"
#include "Combat/OGCanonicalRecurrenceEvidence.h"
#include "Combat/OGNativeEncounterDefinition.h"
#include "Combat/OGCombatVitalityService.h"
#include "Combat/OGNativeCombatMechanism.h"
#include "Characters/OGCharacterEffectiveKit.h"
#include "Characters/OGCharacterGameplayDefinition.h"
#include "Effects/OGNativeCombatEffect.h"
#include "Intelligence/OGCombatCandidateEvaluation.h"
#include "Progression/OGCharacterDevelopmentService.h"
#include "Progression/OGRankService.h"
#include "World/OGCharacterWorldStateService.h"
#include "World/OGOwnedEquipmentService.h"
#include "World/OGSovereigntyService.h"
#include "World/OGSovereigntyJson.h"
#include "Misc/Base64.h"
#include "Serialization/MemoryReader.h"
#include "Serialization/MemoryWriter.h"
#include "Serialization/ObjectAndNameAsStringProxyArchive.h"

using namespace OGSovereigntyJson;
namespace
{
FOGEntityId ArchiveKey(const FOGEntityId& Battle) { return StableId(TEXT("combat_history"),Battle.ToString()); }
FOGEntityId OutcomeKey(const FOGEntityId& Battle) { return StableId(TEXT("combat_history_outcome"),Battle.ToString()); }
FOGEntityId ArchiveReceipt(const FOGEntityId& Battle) { return StableId(TEXT("combat_history_recorded"),Battle.ToString()); }
FString Hash(const FString& Text)
{
    FTCHARToUTF8 Bytes(*Text); FSHAHash Value; FSHA1::HashBuffer(Bytes.Get(),Bytes.Length(),Value.Hash); return Value.ToString();
}
template<class T> bool EncodeStruct(const T& Input,FString& Out,FString& Error)
{
    T Copy=Input; TArray<uint8> Bytes; FMemoryWriter Memory(Bytes,true); FObjectAndNameAsStringProxyArchive Archive(Memory,false);
    T::StaticStruct()->SerializeItem(Archive,&Copy,nullptr);
    if (Archive.IsError()) { Error=TEXT("The exact historical preparation could not be retained."); return false; }
    Out=FBase64::Encode(Bytes); return true;
}
template<class T> bool DecodeStruct(const FString& Text,T& Out,FString& Error)
{
    TArray<uint8> Bytes;
    if (!FBase64::Decode(Text,Bytes)) { Error=TEXT("Historical preparation has invalid encoding."); return false; }
    FMemoryReader Memory(Bytes,true); FObjectAndNameAsStringProxyArchive Archive(Memory,false);
    T::StaticStruct()->SerializeItem(Archive,&Out,nullptr);
    if (Archive.IsError() || Memory.Tell()!=Memory.TotalSize()) { Error=TEXT("Historical preparation has invalid retained state."); return false; }
    return true;
}
FString SkillKey(const FOGCombatUnitState& Unit,const FOGContentId& Skill)
{
    const FString Identity=Unit.IdentityId.ToString(),Version=Unit.SkillSet.CurrentForm.ToString(),Id=Skill.ToString();
    return Unit.UnitEntityId.ToString()+TEXT(":")+LexToString(Identity.Len())+TEXT(":")+Identity+
        TEXT(":")+LexToString(Version.Len())+TEXT(":")+Version+TEXT(":")+LexToString(Id.Len())+TEXT(":")+Id;
}
FString RankKey(const FOGRankSuppressionQuery& Q)
{
    const FString Source=Q.SourceRankId.ToString(),Target=Q.TargetRankId.ToString(),Channel=Q.ChannelId.ToString();
    return Q.SourceUnitId.ToString()+TEXT(":")+Q.TargetUnitId.ToString()+TEXT(":")+
        LexToString(Source.Len())+TEXT(":")+Source+TEXT(":")+LexToString(Target.Len())+TEXT(":")+Target+
        TEXT(":")+LexToString(Q.SourceLevel)+TEXT(":")+LexToString(Q.TargetLevel)+TEXT(":")+
        LexToString(Channel.Len())+TEXT(":")+Channel;
}
bool DecodeView(const TSharedPtr<FJsonObject>& Archive,FOGCombatHistoryView& View,FString& Error)
{
    View={}; FString Encounter,Availability; const TArray<TSharedPtr<FJsonValue>>* Team=nullptr;
    if (!Id(Archive,TEXT("battle_id"),View.BattleId) || !Id(Archive,TEXT("ruler_id"),View.RulerId) ||
        !Id(Archive,TEXT("opening_receipt"),View.OpeningReceipt) || !Integer(Archive,TEXT("started_tick"),View.StartedWorldTick) ||
        !Archive->TryGetStringField(TEXT("encounter_id"),Encounter) || !Archive->TryGetStringField(TEXT("availability"),Availability) ||
        !Archive->TryGetBoolField(TEXT("replay_supported"),View.bReplayAvailable) || !Archive->TryGetArrayField(TEXT("original_team"),Team) || !Team)
    { Error=TEXT("Historical combat archive has an incomplete canonical envelope."); return false; }
    View.EncounterId=FOGContentId(Encounter); View.Availability=FText::FromString(Availability);
    for (const auto& Entry:*Team)
    {
        FString Text; FGuid Guid;
        if (!Entry || !Entry->TryGetString(Text) || !FGuid::Parse(Text,Guid) || !Guid.IsValid() || View.OriginalTeam.Contains(FOGEntityId(Guid)))
        { Error=TEXT("Historical team has an invalid or repeated individual."); return false; }
        View.OriginalTeam.Add(FOGEntityId(Guid));
    }
    return true;
}
bool DecodeExercise(const FString& Input,TSharedPtr<FJsonObject>& Payload,FOGHistoricalExerciseView& View,FString& Error)
{
    View={}; TSharedPtr<FJsonObject> Envelope; FString Schema,Data,Digest,Mode,Encounter,Saved;
    if (!OGSovereigntyJson::Read(Input,Envelope,Error) || !Envelope->TryGetStringField(TEXT("schema"),Schema) ||
        Schema!=TEXT("noworld.historical-exercise-file.v1") || !Envelope->TryGetStringField(TEXT("payload_json"),Data) ||
        !Envelope->TryGetStringField(TEXT("payload_hash"),Digest) || Digest!=Hash(Data) || !OGSovereigntyJson::Read(Data,Payload,Error) ||
        !Id(Payload,TEXT("session_id"),View.SessionId) || !Id(Payload,TEXT("ruler_id"),View.RulerId) ||
        !Id(Payload,TEXT("history_battle_id"),View.HistoricalBattleId) || !Integer(Payload,TEXT("actions"),View.ActionCount) ||
        !Integer(Payload,TEXT("prepared_world_tick"),View.PreparedWorldTick) || View.ActionCount<0 || View.PreparedWorldTick<0 ||
        !Payload->TryGetStringField(TEXT("mode"),Mode) || (Mode!=TEXT("historical") && Mode!=TEXT("current_evolved")) ||
        !Payload->TryGetStringField(TEXT("encounter_id"),Encounter) || !FOGContentId(Encounter).IsValid() ||
        !Payload->TryGetBoolField(TEXT("completed"),View.bCompleted) || !Payload->TryGetStringField(TEXT("saved_at_utc"),Saved) ||
        !FDateTime::ParseIso8601(*Saved,View.SavedAtUtc))
    { if (Error.IsEmpty()) Error=TEXT("The local exercise checkpoint is incomplete or damaged."); return false; }
    View.Mode=Mode==TEXT("historical")?EOGHistoricalTeamMode::Historical:EOGHistoricalTeamMode::CurrentEvolved;
    View.EncounterId=FOGContentId(Encounter); View.CheckpointHash=MoveTemp(Digest); return true;
}
}

bool FOGCombatHistoryService::RecordOpening(const FOGTurnBattle& Battle,const FOGTurnBattleState& Initial,
    const TArray<FOGNativePassiveBinding>& Passives,const FString& Rank,const FString& PackageClosure,
    const FString& SourceClosure,const FOGEntityId& Ruler,const FOGWorldEvent& Opening,FOGOptionalPackageHost* Host,FString& Error)
{
    if (!Store.IsWriteTransactionActive() || Opening.EventType!=TEXT("combat.encounter_started") || Opening.PrimaryEntity!=Ruler ||
        Initial.BattleId!=Battle.GetState().BattleId || Opening.EventId!=FOGCombatActionJournal::EncounterOpeningReceiptId(Initial.BattleId))
    { Error=TEXT("Historical capture requires its actual canonical opening transaction."); return false; }
    bool Found=false; TSharedPtr<FJsonObject> Previous;
    if (!Load(Store,ArchiveKey(Initial.BattleId),TEXT("combat_history"),Found,Previous,Error)) return false;
    if (Found) { Error=TEXT("The encounter already has an immutable historical opening."); return false; }
    FString Model,Unavailable; EOGCombatCandidateAvailability Availability;
    const bool Captured=FOGCombatCandidateEvaluation::CaptureObservation(Battle,FOGCombatCandidateGrant(),Model,Availability,Unavailable);
    const bool Supported=Captured && Availability==EOGCombatCandidateAvailability::Available;
    auto Archive=MakeShared<FJsonObject>(); Archive->SetStringField(TEXT("schema"),TEXT("noworld.combat_history.v1"));
    Archive->SetStringField(TEXT("battle_id"),Initial.BattleId.ToString()); Archive->SetStringField(TEXT("ruler_id"),Ruler.ToString());
    Archive->SetStringField(TEXT("encounter_id"),Initial.EncounterDefinitionId.ToString()); Archive->SetStringField(TEXT("opening_receipt"),Opening.EventId.ToString());
    PutInteger(Archive,TEXT("started_tick"),Opening.WorldTick); Archive->SetBoolField(TEXT("replay_supported"),Supported);
    Archive->SetStringField(TEXT("availability"),Supported?TEXT("Historical native replay is available after this encounter ends."):
        (Unavailable.IsEmpty()?TEXT("This encounter requires a detached model for its specialized or physical mechanics."):Unavailable));
    Archive->SetStringField(TEXT("model"),Supported?Model:FString()); Archive->SetStringField(TEXT("rank_base64"),Rank);
    Archive->SetStringField(TEXT("definition_packages"),PackageClosure); Archive->SetStringField(TEXT("definition_sources"),SourceClosure);
    FString InitialText; if (!EncodeStruct(Initial,InitialText,Error)) return false; Archive->SetStringField(TEXT("initial_state_base64"),InitialText);
    TArray<TSharedPtr<FJsonValue>> PassiveRows,Team;
    for (const auto& Passive:Passives)
    { FString Text; if (!EncodeStruct(Passive,Text,Error)) return false; PassiveRows.Add(MakeShared<FJsonValueString>(Text)); }
    Archive->SetArrayField(TEXT("initial_passives"),PassiveRows);
    for (const auto& Unit:Initial.Units)
    {
        bool Owned=Unit.UnitEntityId==Ruler;
        if (!Owned)
        {
            bool Copy=false; FOGCharacterManifestationRecord Manifestation;
            if (!Store.TryReadCharacterManifestation(Unit.UnitEntityId,Copy,Manifestation,Error)) return false;
            if (Copy)
            { if (!FOGSovereigntyService(Store).CanCommandManifestation(Ruler,Unit.UnitEntityId,Opening.WorldTick,NAME_None,Owned,Error)) return false; }
            else if (!FOGCharacterWorldStateService(Store).CanCommandIndividual(Ruler,Unit.UnitEntityId,Opening.WorldTick,NAME_None,Owned,Error)) return false;
        }
        if (Owned) Team.Add(MakeShared<FJsonValueString>(Unit.UnitEntityId.ToString()));
    }
    Archive->SetArrayField(TEXT("original_team"),Team);
    auto Receipt=MakeShared<FJsonObject>(); Receipt->SetStringField(TEXT("battle_id"),Initial.BattleId.ToString());
    Receipt->SetStringField(TEXT("opening_receipt"),Opening.EventId.ToString()); Receipt->SetStringField(TEXT("archive_hash"),Hash(Write(Archive)));
    if (!Save(Store,ArchiveKey(Initial.BattleId),TEXT("combat_history"),Opening.WorldTick,Archive,Error) ||
        !Emit(Store,ArchiveReceipt(Initial.BattleId),TEXT("combat.history_recorded"),Ruler,Opening.WorldTick,Receipt,{Initial.BattleId,Opening.EventId},Error)) return false;
    return true;
}

bool FOGCombatHistoryService::RecordCompletion(const FOGTurnBattle& Battle,const FOGEntityId& Ruler,const FOGWorldEvent& Receipt,FString& Error)
{
    if (Battle.GetState().Status!=EOGTurnBattleStatus::Completed) return true;
    bool Found=false; TSharedPtr<FJsonObject> Archive;
    if (!Load(Store,ArchiveKey(Battle.GetState().BattleId),TEXT("combat_history"),Found,Archive,Error)) return false;
    if (!Found) return true; // Older encounters retain their original history without manufacturing a snapshot.
    FOGEntityId Owner;
    if (!Store.IsWriteTransactionActive() || !Id(Archive,TEXT("ruler_id"),Owner) || Owner!=Ruler || Receipt.PrimaryEntity!=Ruler)
    { Error=TEXT("Historical completion requires the owning canonical combat transaction."); return false; }
    TSharedPtr<FJsonObject> Payload; FString Proof;
    if (!OGSovereigntyJson::Read(Receipt.PayloadJson,Payload,Error) ||
        !Payload->TryGetStringField(TEXT("terminal_reward_roster_proof"),Proof) || Proof!=FOGCombatActionJournal::TerminalRewardRosterProof(Battle.GetState()))
    { Error=TEXT("Historical completion lacks the actual terminal native roster."); return false; }
    TSharedPtr<FJsonObject> Outcome;
    if (!Load(Store,OutcomeKey(Battle.GetState().BattleId),TEXT("combat_history_outcome"),Found,Outcome,Error)) return false;
    if (Found)
    {
        FOGEntityId Previous;
        if (!Id(Outcome,TEXT("completion_receipt"),Previous) || Previous!=Receipt.EventId)
        { Error=TEXT("The immutable historical completion differs from the native receipt."); return false; }
        return true;
    }
    Outcome=MakeShared<FJsonObject>(); Outcome->SetStringField(TEXT("battle_id"),Battle.GetState().BattleId.ToString());
    Outcome->SetStringField(TEXT("ruler_id"),Ruler.ToString()); Outcome->SetStringField(TEXT("completion_receipt"),Receipt.EventId.ToString());
    PutInteger(Outcome,TEXT("ended_tick"),Receipt.WorldTick); Outcome->SetStringField(TEXT("terminal_roster_proof"),Proof);
    TSet<FOGEntityId> Issued;
    if (!FOGCombatPersonalExperience::Publish(Store,Battle,Receipt,*Payload,Issued,Error)) return false;
    if (!Issued.IsEmpty())
    {
        FOGCombatHistoryView Original;
        if (!DecodeView(Archive,Original,Error)) return false;
        TArray<TSharedPtr<FJsonValue>> Seats;
        for (int32 Seat=0;Seat<Original.OriginalTeam.Num();++Seat)
            if (Issued.Contains(Original.OriginalTeam[Seat])) Seats.Add(MakeShared<FJsonValueNumber>(Seat));
        if (!Seats.IsEmpty()) Outcome->SetArrayField(TEXT("personal_result_seats"),MoveTemp(Seats));
    }
    return Save(Store,OutcomeKey(Battle.GetState().BattleId),TEXT("combat_history_outcome"),Receipt.WorldTick,Outcome,Error);
}

bool FOGCombatHistoryService::LoadArchive(const FOGEntityId& Battle,const FOGEntityId& Ruler,TSharedPtr<FJsonObject>& Archive,
    FOGCombatHistoryView& View,FString& Error) const
{
    bool Found=false;
    if (!Load(Store,ArchiveKey(Battle),TEXT("combat_history"),Found,Archive,Error)) return false;
    if (!Found || !DecodeView(Archive,View,Error) || View.BattleId!=Battle || View.RulerId!=Ruler)
    { if (Error.IsEmpty()) Error=TEXT("This Ruler has no retained opening for that historical encounter."); return false; }
    FOGWorldEvent Opening,Record; TSharedPtr<FJsonObject> Payload; FString SavedHash;
    if (!Store.TryReadWorldEvent(View.OpeningReceipt,Found,Opening,Error)) return false;
    if (!Found || Opening.EventType!=TEXT("combat.encounter_started") || Opening.PrimaryEntity!=Ruler ||
        Opening.WorldTick!=View.StartedWorldTick || Opening.EventId!=FOGCombatActionJournal::EncounterOpeningReceiptId(Battle))
    { Error=TEXT("Historical opening has lost its exact canonical witness."); return false; }
    if (!OGSovereigntyJson::Read(Opening.PayloadJson,Payload,Error) ||
        !OGCanonicalRecurrence::VerifyOpening(Store,Opening,Payload,Battle,Error)) return false;
    if (!Store.TryReadWorldEvent(ArchiveReceipt(Battle),Found,Record,Error)) return false;
    if (!Found || Record.EventType!=TEXT("combat.history_recorded") || Record.PrimaryEntity!=Ruler || !Record.RelatedEntities.Contains(Battle) ||
        !OGSovereigntyJson::Read(Record.PayloadJson,Payload,Error) || !Payload->TryGetStringField(TEXT("archive_hash"),SavedHash) || SavedHash!=Hash(Write(Archive)))
    { Error=TEXT("Historical native data no longer matches its immutable capture receipt."); return false; }
    TSharedPtr<FJsonObject> Outcome;
    if (!Load(Store,OutcomeKey(Battle),TEXT("combat_history_outcome"),Found,Outcome,Error)) return false;
    if (Found)
    {
        FString Proof,ActualProof; FOGWorldEvent Terminal;
        FOGEntityId OutcomeBattle,OutcomeRuler,ReceiptBattle;
        if (!Id(Outcome,TEXT("battle_id"),OutcomeBattle) || OutcomeBattle!=Battle ||
            !Id(Outcome,TEXT("ruler_id"),OutcomeRuler) || OutcomeRuler!=Ruler ||
            !Id(Outcome,TEXT("completion_receipt"),View.CompletionReceipt) || !Integer(Outcome,TEXT("ended_tick"),View.EndedWorldTick) ||
            !Outcome->TryGetStringField(TEXT("terminal_roster_proof"),Proof) || !Store.TryReadWorldEvent(View.CompletionReceipt,Found,Terminal,Error)) return false;
        if (!Found || Terminal.EventId!=View.CompletionReceipt || Terminal.PrimaryEntity!=Ruler ||
            Terminal.WorldTick!=View.EndedWorldTick || Terminal.WorldTick<View.StartedWorldTick ||
            !Terminal.RelatedEntities.Contains(Battle) || !OGSovereigntyJson::Read(Terminal.PayloadJson,Payload,Error) ||
            !Id(Payload,TEXT("battle_id"),ReceiptBattle) || ReceiptBattle!=Battle ||
            !Payload->TryGetStringField(TEXT("terminal_reward_roster_proof"),ActualProof) ||
            Proof.IsEmpty() || !ActualProof.Equals(Proof,ESearchCase::CaseSensitive))
        { Error=TEXT("Historical completion has lost its real terminal outcome witness."); return false; }
        if (Outcome->HasField(TEXT("personal_result_seats")))
        {
            const TArray<TSharedPtr<FJsonValue>>* Seats=nullptr;
            if (!Outcome->TryGetArrayField(TEXT("personal_result_seats"),Seats) || !Seats ||
                Seats->IsEmpty() || Seats->Num()>View.OriginalTeam.Num())
            { Error=TEXT("The original team's contribution index is incomplete."); return false; }
            int32 Previous=INDEX_NONE;
            for (const auto& Item:*Seats)
            {
                double Number=-1;
                if (!Item || Item->Type!=EJson::Number || !Item->TryGetNumber(Number) || !FMath::IsFinite(Number) ||
                    Number<=Previous || Number>=View.OriginalTeam.Num() || FMath::FloorToDouble(Number)!=Number)
                { Error=TEXT("A contribution is outside the original team order."); return false; }
                Previous=static_cast<int32>(Number);
                View.ContributionSeats.Add(Previous);
            }
        }
        View.bCompleted=true;
    }
    View.bReplayAvailable&=View.bCompleted;
    // The archived diagnostic remains immutable evidence. The player-facing
    // projection communicates availability without exposing native model data.
    View.Availability=FText::FromString(!View.bCompleted?TEXT("Finish this encounter before opening a replay."):
        View.bReplayAvailable?TEXT("This battle is available as a historical exercise."):
        TEXT("A faithful replay of this battle is currently unavailable. Its real history remains preserved."));
    return true;
}
bool FOGCombatHistoryService::Read(const FOGEntityId& Battle,const FOGEntityId& Ruler,FOGCombatHistoryView& Out,FString& Error) const
{ TSharedPtr<FJsonObject> Archive; return LoadArchive(Battle,Ruler,Archive,Out,Error); }
bool FOGCombatHistoryService::ListPage(const FOGEntityId& Ruler,const FOGWorldEventCursor& Before,int32 Limit,
    TArray<FOGCombatHistoryView>& Out,FOGWorldEventCursor& Next,FString& Error) const
{
    Out.Reset(); Next={}; Error.Reset();
    FOGCanonicalReadStamp Begin,End;
    if (!IsInGameThread() || Store.IsWriteTransactionActive() || !Ruler.IsValid() ||
        Limit<=0 || Limit>=1000 || !Store.TryGetCanonicalReadStamp(Begin))
    { Error=TEXT("Combat history requires a settled World and one bounded ledger page."); return false; }
    // One lookahead receipt distinguishes a full last page. Never fetch the
    // next battle image or open every saved native model to count results.
    TArray<FOGWorldEvent> Rows; FOGWorldEventCursor After;
    if (!Store.ListWorldEventsPage(Ruler,TEXT("combat.history_recorded"),false,Limit+1,Before,Rows,After,Error)) return false;
    TArray<FOGCombatHistoryView> Views;
    for (int32 I=0;I<FMath::Min(Limit,Rows.Num());++I)
    {
        const auto& Row=Rows[I]; TSharedPtr<FJsonObject> Payload;
        FOGEntityId IdBattle,Opening; FOGCombatHistoryView View;
        if (Row.PrimaryEntity!=Ruler || Row.EventType!=TEXT("combat.history_recorded") ||
            !OGSovereigntyJson::Read(Row.PayloadJson,Payload,Error) || !Id(Payload,TEXT("battle_id"),IdBattle) ||
            Row.EventId!=ArchiveReceipt(IdBattle) || !Id(Payload,TEXT("opening_receipt"),Opening) ||
            !Row.RelatedEntities.Contains(IdBattle) || !Row.RelatedEntities.Contains(Opening) ||
            !Read(IdBattle,Ruler,View,Error) || Opening!=View.OpeningReceipt || Row.WorldTick!=View.StartedWorldTick)
        { if (Error.IsEmpty()) Error=TEXT("A historical capture no longer matches its original encounter."); return false; }
        Views.Add(MoveTemp(View));
    }
    if (!Store.TryGetCanonicalReadStamp(End) || Begin!=End)
    { Error=TEXT("The World changed during history review. Open the page again."); return false; }
    if (Rows.Num()>Limit)
    { Next.WorldTick=Rows[Limit-1].WorldTick; Next.EventId=Rows[Limit-1].EventId; }
    Out=MoveTemp(Views); return true;
}
namespace
{
bool ReadPersonalMoment(const FOGWorldEvent& Event,const TSharedPtr<FJsonObject>& Payload,
    const FOGCombatHistoryView& History,FOGCombatRecordMoment& Out)
{
    Out.bConclusion=Event.EventId==History.CompletionReceipt;
    if (Event.EventId==History.OpeningReceipt) { Out.Kind=EOGCombatRecordMoment::Opening; return true; }
    const bool RulerCommand=Event.EventType==TEXT("combat.ruler_command");
    if (!RulerCommand && Event.EventType!=TEXT("combat.turn_action_resolved"))
    { Out.Kind=EOGCombatRecordMoment::WorldConclusion; return Out.bConclusion; }
    FOGEntityId Source,Action;
    if (!Id(Payload,TEXT("source_unit_id"),Source) || !Event.RelatedEntities.Contains(Source) ||
        !Id(Payload,TEXT("action_id"),Action)) return false;
    if (RulerCommand)
    { Out.Kind=EOGCombatRecordMoment::RulerCommand; return Source==History.RulerId; }
    if (Payload->HasField(TEXT("ordinary_turns_after_exact")) &&
        (!Integer(Payload,TEXT("ordinary_turns_after_exact"),Out.OrdinaryTurn) || Out.OrdinaryTurn<1)) return false;
    FString Provenance;
    // Archive ownership alone does not disclose an opposing decision. Only
    // actual player contact or the player's own Auto may name a used skill.
    const int32 Seat=History.OriginalTeam.IndexOfByKey(Source);
    if (Seat==INDEX_NONE || !Payload->TryGetStringField(TEXT("command_provenance"),Provenance) ||
        (Provenance!=TEXT("local_player_turn_contact") && Provenance!=TEXT("local_player_auto_turn_contact"))) return true;
    Out.OriginalSeat=Seat;
    Out.Kind=Provenance==TEXT("local_player_turn_contact")?EOGCombatRecordMoment::PersonalTurn:EOGCombatRecordMoment::AutomaticTurn;
    FString Skill;
    if (!Payload->TryGetStringField(TEXT("skill_id"),Skill) || !FOGContentId(Skill).IsValid()) return false;
    Out.PersonalSkill=FOGContentId(Skill);
    const TArray<TSharedPtr<FJsonValue>>* Deltas=nullptr;
    if (!Payload->HasField(TEXT("unit_deltas"))) return true;
    if (!Payload->TryGetArrayField(TEXT("unit_deltas"),Deltas) || !Deltas) return false;
    bool Seen=false;
    for (const auto& Value:*Deltas)
    {
        const auto Row=Value && Value->Type==EJson::Object?Value->AsObject():TSharedPtr<FJsonObject>();
        FOGEntityId Unit;
        if (!Row || !Id(Row,TEXT("unit_id"),Unit)) return false;
        if (Unit!=Source) continue;
        if (Seen) return false;
        Seen=true;
        if (!Row->HasField(TEXT("hp_exact_before")) && !Row->HasField(TEXT("hp_exact_after"))) continue;
        FString Before,After;
        if (!Row->TryGetStringField(TEXT("hp_exact_before"),Before) || !Row->TryGetStringField(TEXT("hp_exact_after"),After) ||
            !FOGLargeNumber::TryParseExactString(Before,Out.HpBefore) || !FOGLargeNumber::TryParseExactString(After,Out.HpAfter) ||
            Out.HpBefore.GetSign()<0 || Out.HpAfter.GetSign()<0) return false;
        Out.bPersonalHpChanged=!(Out.HpBefore==Out.HpAfter);
    }
    return true;
}

bool ReadOriginalOutcome(const FOGCombatHistoryView& View,const TSharedPtr<FJsonObject>& Archive,
    const TSharedPtr<FJsonObject>& Terminal,EOGCombatRecordOutcome& Out,FString& Error)
{
    const TArray<TSharedPtr<FJsonValue>>* Living=nullptr;
    if (!Terminal->HasField(TEXT("living_team_indices_after"))) return true;
    if (!Terminal->TryGetArrayField(TEXT("living_team_indices_after"),Living) || !Living) return false;
    FString InitialText; FOGTurnBattleState Initial;
    if (!Archive->TryGetStringField(TEXT("initial_state_base64"),InitialText) || !DecodeStruct(InitialText,Initial,Error) ||
        Initial.BattleId!=View.BattleId || Initial.EncounterDefinitionId!=View.EncounterId) return false;
    TSet<int32> Starting,Owned,Remaining;
    for (const auto& Unit:Initial.Units)
    {
        Starting.Add(Unit.TeamIndex);
        if (View.OriginalTeam.Contains(Unit.UnitEntityId)) Owned.Add(Unit.TeamIndex);
    }
    for (const auto& Value:*Living)
    {
        double Side=0;
        if (!Value || Value->Type!=EJson::Number || !Value->TryGetNumber(Side) || !FMath::IsFinite(Side) ||
            Side<MIN_int32 || Side>MAX_int32 || Side!=static_cast<int32>(Side) ||
            !Starting.Contains(static_cast<int32>(Side)) || Remaining.Contains(static_cast<int32>(Side))) return false;
        Remaining.Add(static_cast<int32>(Side));
    }
    if (Remaining.IsEmpty()) Out=EOGCombatRecordOutcome::NoSide;
    else if (Remaining.Num()>1) Out=EOGCombatRecordOutcome::SeveralSides;
    else if (!Owned.IsEmpty())
        for (const int32 Team:Remaining) Out=Owned.Contains(Team)?EOGCombatRecordOutcome::OriginalSide:EOGCombatRecordOutcome::OtherSide;
    return true;
}
}

bool FOGCombatHistoryService::ReadRecordPage(const FOGEntityId& Battle,const FOGEntityId& Ruler,
    const FOGCombatRecordCursor& Before,int32 ReceiptBudget,FOGCombatRecordPage& Out,FString& Error) const
{
    Out={}; Error.Reset();
    const auto Invalid=[&]()
    { if (Error.IsEmpty()) Error=TEXT("The original encounter no longer has a consistent record for this page."); return false; };
    FOGCanonicalReadStamp Begin,End; FOGCombatHistoryView History; TSharedPtr<FJsonObject> Archive;
    if (!IsInGameThread() || Store.IsWriteTransactionActive() || ReceiptBudget<=0 || !Store.TryGetCanonicalReadStamp(Begin) ||
        !LoadArchive(Battle,Ruler,Archive,History,Error) || !History.bCompleted) return Invalid();
    const auto ReadReceipt=[&](const FOGEntityId& Receipt,int64 Ceiling,FOGWorldEvent& Event,TSharedPtr<FJsonObject>& Payload)
    {
        bool Found=false; FOGEntityId ReceiptBattle; double Status=0;
        if (!Receipt.IsValid() || !Store.TryReadWorldEvent(Receipt,Found,Event,Error) || !Found ||
            Event.EventId!=Receipt || Event.PrimaryEntity!=Ruler || !Event.RelatedEntities.Contains(Battle) ||
            Event.WorldTick<History.StartedWorldTick || Event.WorldTick>Ceiling ||
            !FOGCombatActionJournal::IsEncounterReceipt(Event.EventType) ||
            (Event.EventType==TEXT("combat.encounter_started"))!=(Receipt==History.OpeningReceipt) ||
            !OGSovereigntyJson::Read(Event.PayloadJson,Payload,Error) || !Id(Payload,TEXT("battle_id"),ReceiptBattle) ||
            ReceiptBattle!=Battle || !Payload->TryGetNumberField(TEXT("battle_status_after"),Status) ||
            Status!=static_cast<uint8>(Receipt==History.CompletionReceipt?EOGTurnBattleStatus::Completed:EOGTurnBattleStatus::Running))
            return false;
        return true;
    };
    FOGWorldEvent Root,Terminal; TSharedPtr<FJsonObject> First,Last;
    if (!ReadReceipt(History.OpeningReceipt,History.StartedWorldTick,Root,First) ||
        !ReadReceipt(History.CompletionReceipt,History.EndedWorldTick,Terminal,Last) ||
        !Terminal.bChronicleEligible || First->HasField(TEXT("previous_combat_receipt_id"))) return Invalid();
    FOGCombatRecordPage Page; Page.Battle=Battle; Page.Encounter=History.EncounterId;
    if (!ReadOriginalOutcome(History,Archive,Last,Page.Outcome,Error)) return Invalid();
    Page.bLinked=First->HasField(TEXT("combat_receipt_chain_version"));
    double OpeningVersion=0;
    if (Page.bLinked && (!First->HasTypedField<EJson::Number>(TEXT("combat_receipt_chain_version")) ||
        !First->TryGetNumberField(TEXT("combat_receipt_chain_version"),OpeningVersion) || OpeningVersion!=1)) return Invalid();
    auto Cursor=Before;
    if (!Before.HasMore())
    {
        Cursor.Battle=Battle; Cursor.Ruler=Ruler; Cursor.Terminal=History.CompletionReceipt;
        Cursor.Opening=History.OpeningReceipt; Cursor.Next=Cursor.CycleAnchor=History.CompletionReceipt;
        Cursor.CeilingTick=History.EndedWorldTick;
    }
    else if (!Page.bLinked || Cursor.Battle!=Battle || Cursor.Ruler!=Ruler ||
        Cursor.Terminal!=History.CompletionReceipt || Cursor.Opening!=History.OpeningReceipt) return Invalid();

    // The member cursor can only originate on this exact completed record.
    // Seek directly by original command seat; a large roster never forces
    // a full history walk and a later recruitment cannot reveal an opponent.
    if (Cursor.NextContributionSeat!=INDEX_NONE)
    {
        if (Cursor.Next!=History.CompletionReceipt || !Page.bLinked ||
            !History.ContributionSeats.IsValidIndex(Cursor.NextContributionSeat)) return Invalid();
        Page.bReviewingTeam=true;
        for (int32 ReadCount=0;ReadCount<ReceiptBudget &&
            History.ContributionSeats.IsValidIndex(Cursor.NextContributionSeat);++ReadCount)
        {
            const int32 Seat=History.ContributionSeats[Cursor.NextContributionSeat++];
            const auto& Subject=History.OriginalTeam[Seat];
            const auto PersonalId=FOGCombatPersonalExperience::IdFor(Battle,Subject);
            bool Found=false; FOGWorldEvent Personal;
            if (!Store.TryReadWorldEvent(PersonalId,Found,Personal,Error)) return false;
            if (!Found) return Invalid();
            TSharedPtr<FJsonObject> Payload;
            FOGEntityId Viewer;
            if (Personal.EventType!=FOGCombatPersonalExperience::EventType() || Personal.EventId!=PersonalId ||
                Personal.WorldTick!=History.EndedWorldTick || !Personal.RelatedEntities.Contains(History.CompletionReceipt) ||
                !OGSovereigntyJson::Read(Personal.PayloadJson,Payload,Error) ||
                !Id(Payload,TEXT("recap_ruler_id"),Viewer) || Viewer!=Ruler ||
                !FOGCombatPersonalExperience::Verify(Store,Personal,Subject,Payload,Error)) return Invalid();
            const TSharedPtr<FJsonObject>* Values=nullptr;
            if (!Payload->TryGetObjectField(TEXT("private_contribution"),Values) || !Values || !Values->IsValid())
                return Invalid();
            const auto Amount=[&](const TCHAR* Key,FOGLargeNumber& Value)
            {
                FString Exact;
                return (*Values)->TryGetStringField(Key,Exact) && FOGLargeNumber::TryParseExactString(Exact,Value) &&
                    Value.HasValidExactEncoding() && Value.GetSign()>=0 && Exact==Value.ToExactString();
            };
            auto& Row=Page.Contributions.AddDefaulted_GetRef(); Row.OriginalSeat=Seat; Row.bRuler=Subject==Ruler;
            if (!Amount(TEXT("direct_damage_exact"),Row.DirectDamage) ||
                !Amount(TEXT("periodic_damage_exact"),Row.PeriodicDamage) ||
                !Amount(TEXT("healing_exact"),Row.Healing)) return Invalid();
        }
        if (History.ContributionSeats.IsValidIndex(Cursor.NextContributionSeat)) Page.Older=Cursor;
        if (!Store.TryGetCanonicalReadStamp(End) || Begin!=End) return Invalid();
        Out=MoveTemp(Page); return true;
    }
    if (Page.bLinked && !History.ContributionSeats.IsEmpty())
    {
        Page.TeamReview=Cursor;
        Page.TeamReview.Next=History.CompletionReceipt;
        Page.TeamReview.NextContributionSeat=0;
    }

    // Same-tick receipts are linked by the executor's actual predecessor, not
    // by GUID sort order. Older unlinked captures show their terminal only.
    for (int32 I=0;I<ReceiptBudget && Cursor.Next.IsValid();++I)
    {
        FOGWorldEvent Current; TSharedPtr<FJsonObject> Payload;
        if (!ReadReceipt(Cursor.Next,Cursor.CeilingTick,Current,Payload)) return Invalid();
        if (Page.bLinked)
        {
            double Version=0;
            if (!Payload->HasTypedField<EJson::Number>(TEXT("combat_receipt_chain_version")) ||
                !Payload->TryGetNumberField(TEXT("combat_receipt_chain_version"),Version) || Version!=1) return Invalid();
        }
        if (Current.bChronicleEligible && (Current.EventId==History.CompletionReceipt || Current.EventId==History.OpeningReceipt ||
            Current.EventType==TEXT("combat.turn_action_resolved") || Current.EventType==TEXT("combat.ruler_command")))
        {
            FOGCombatRecordMoment Row;
            if (!ReadPersonalMoment(Current,Payload,History,Row)) return Invalid();
            Page.Moments.Add(MoveTemp(Row));
        }
        if (!Page.bLinked || Current.EventId==History.OpeningReceipt) { Cursor.Next={}; break; }
        FOGEntityId Previous;
        if (!Id(Payload,TEXT("previous_combat_receipt_id"),Previous) || Previous==Current.EventId ||
            Previous==Cursor.CycleAnchor || Previous==History.CompletionReceipt) return Invalid();
        // Constant-space cycle detection spans page boundaries. A corrupt
        // chain cannot make a recurring history page look like fresh play.
        if (--Cursor.UntilAnchor==0)
        {
            Cursor.CycleAnchor=Previous;
            if (Cursor.Span>MAX_uint64/2) return Invalid();
            Cursor.Span*=2; Cursor.UntilAnchor=Cursor.Span;
        }
        Cursor.Next=Previous; Cursor.CeilingTick=Current.WorldTick;
    }
    if (!Store.TryGetCanonicalReadStamp(End) || Begin!=End) return Invalid();
    if (Cursor.HasMore()) Page.Older=Cursor;
    Out=MoveTemp(Page); return true;
}

bool FOGCombatHistoryService::List(const FOGEntityId& Ruler,TArray<FOGCombatHistoryView>& Out,FString& Error) const
{
    Out.Reset(); TArray<FOGEntityId> Ids;
    if (!Store.ListEntityIdsByKind(TEXT("combat_history"),Ids,Error)) return false;
    for (const auto& Key:Ids)
    {
        bool Found=false; TSharedPtr<FJsonObject> Archive; FOGEntityId Owner,Battle;
        if (!Load(Store,Key,TEXT("combat_history"),Found,Archive,Error) || !Found ||
            !Id(Archive,TEXT("ruler_id"),Owner) || !Id(Archive,TEXT("battle_id"),Battle)) return false;
        if (Owner!=Ruler) continue;
        FOGCombatHistoryView View; if (!LoadArchive(Battle,Ruler,Archive,View,Error)) return false; Out.Add(MoveTemp(View));
    }
    Out.Sort([](const auto& A,const auto& B){return A.StartedWorldTick>B.StartedWorldTick;}); return true;
}

bool FOGHistoricalCombatReplay::RestoreModel(const FString& Model,FOGTurnBattle& Out,FString& Error) const
{
    TSharedPtr<FJsonObject> Root; FString Schema,Checkpoint; bool HasSkills=false;
    const TArray<TSharedPtr<FJsonValue>>* Skills=nullptr; const TArray<TSharedPtr<FJsonValue>>* Ranks=nullptr;
    if (!OGSovereigntyJson::Read(Model,Root,Error) || !Root->TryGetStringField(TEXT("schema"),Schema) || Schema!=TEXT("noworld.known-combat-model.v1") ||
        !Root->TryGetStringField(TEXT("checkpoint_base64"),Checkpoint) || !Root->TryGetBoolField(TEXT("skill_authority_present"),HasSkills) ||
        !Root->TryGetArrayField(TEXT("frozen_skill_authority"),Skills) || !Skills || !Root->TryGetArrayField(TEXT("frozen_rank_authority"),Ranks) || !Ranks)
    { Error=TEXT("The historical encounter has no supported detached native model."); return false; }
    TMap<FString,bool> SkillValues; TMap<FString,int32> RankValues;
    for (const auto& Value:*Skills)
    {
        const auto Row=Value && Value->Type==EJson::Object?Value->AsObject():TSharedPtr<FJsonObject>(); FString Key; bool Allowed=false;
        if (!Row || !Row->TryGetStringField(TEXT("key"),Key) || SkillValues.Contains(Key) || !Row->TryGetBoolField(TEXT("allowed"),Allowed)) return false;
        SkillValues.Add(Key,Allowed);
    }
    for (const auto& Value:*Ranks)
    {
        const auto Row=Value && Value->Type==EJson::Object?Value->AsObject():TSharedPtr<FJsonObject>(); FString Key; int64 Multiplier=0;
        if (!Row || !Row->TryGetStringField(TEXT("key"),Key) || RankValues.Contains(Key) || !Integer(Row,TEXT("multiplier_bps"),Multiplier) || Multiplier<0 || Multiplier>10000) return false;
        RankValues.Add(Key,static_cast<int32>(Multiplier));
    }
    FOGCombatRecoveryBindings Bindings;
    if (HasSkills) Bindings.SkillAuthority=[Values=MoveTemp(SkillValues)](const auto& Unit,const auto& Skill,bool& Allowed,FString& Why)
    { const auto* Value=Values.Find(SkillKey(Unit,Skill)); Allowed=Value && *Value;
      if (!Value) { Why=TEXT("This historical skill has no retained execution authority."); return false; } return true; };
    Bindings.Rank=[Values=MoveTemp(RankValues)](const auto& Query,int32& Multiplier,FString& Why)
    { const auto* Value=Values.Find(RankKey(Query)); Multiplier=Value?*Value:0;
      if (!Value) { Why=TEXT("This replay requires Rank evidence absent from its historical model."); return false; } return true; };
    TArray<uint8> Bytes;
    return FBase64::Decode(Checkpoint,Bytes) && Out.RestoreNativeCheckpointWithBindings(Bytes,MoveTemp(Bindings),Error);
}

bool FOGHistoricalCombatReplay::EvolveTeam(IOGWorldStore& Store,const TSharedPtr<FJsonObject>& Archive,int64 Tick,
    FOGOptionalPackageHost* Host,FOGTurnBattle& InOut,FString& FrozenModel,FString& Error) const
{
    FString InitialText,RankText; FOGTurnBattleState Initial;
    if (!Archive->TryGetStringField(TEXT("initial_state_base64"),InitialText) || !DecodeStruct(InitialText,Initial,Error) ||
        !Archive->TryGetStringField(TEXT("rank_base64"),RankText)) return false;
    auto* Library=UOGDefinitionLibrary::Get(); if (!Library) { Error=TEXT("The current evolved team has no installed native source library."); return false; }
    TArray<TUniquePtr<FOGDefinitionConsumerLease>> Sources;
    const auto Retain=[&](FName System,const FOGContentId& Id,UDataAsset* Asset)
    {
        auto Lease=Library->AcquireConsumer(System,Id,Asset,Host,Error);
        if (!Lease) return false; Sources.Add(MoveTemp(Lease)); return true;
    };
    TMap<FOGEntityId,FOGCharacterEffectiveKitProjection> CurrentKits;
    TArray<FOGNativePassiveBinding> Passives;
    const TArray<TSharedPtr<FJsonValue>>* OriginalPassives=nullptr;
    if (!Archive->TryGetArrayField(TEXT("initial_passives"),OriginalPassives) || !OriginalPassives) return false;
    for (const auto& Value:*OriginalPassives)
    {
        FString Encoded; FOGNativePassiveBinding Passive;
        if (!Value || !Value->TryGetString(Encoded) || !DecodeStruct(Encoded,Passive,Error)) return false;
        if (!History.OriginalTeam.Contains(Passive.OwnerUnitId)) Passives.Add(MoveTemp(Passive));
    }
    for (auto& Unit:Initial.Units)
    {
        if (!History.OriginalTeam.Contains(Unit.UnitEntityId)) continue;
        bool Owned=Unit.UnitEntityId==History.RulerId,Found=false; FOGCharacterManifestationRecord Copy;
        if (!Store.TryReadCharacterManifestation(Unit.UnitEntityId,Found,Copy,Error)) return false;
        FOGContentId Version=Unit.SkillSet.CurrentForm;
        if (Found)
        {
            if (Copy.IdentityId!=Unit.IdentityId || !Copy.IsLiveLifecycle() ||
                !FOGSovereigntyService(Store).CanCommandManifestation(History.RulerId,Unit.UnitEntityId,Tick,NAME_None,Owned,Error)) return false;
            Version=Copy.ActiveVersionId;
        }
        else
        {
            FOGWorldIndividualView Individual;
            if (!FOGCharacterWorldStateService(Store).ReadIndividual(Unit.UnitEntityId,Tick,Individual,Error)) return false;
            if (!Owned && !FOGCharacterWorldStateService(Store).CanCommandIndividual(History.RulerId,Unit.UnitEntityId,Tick,NAME_None,Owned,Error)) return false;
            TSharedPtr<FJsonObject> State; FString CurrentVersion,CurrentIdentity;
            if (!OGSovereigntyJson::Read(Individual.StateJson,State,Error) || !State->TryGetStringField(TEXT("version_id"),CurrentVersion) ||
                !State->TryGetStringField(TEXT("identity_id"),CurrentIdentity) || CurrentIdentity!=Unit.IdentityId.ToString())
            { Error=TEXT("A current evolved participant requires its actual continuing Identity and Version."); return false; }
            Version=FOGContentId(CurrentVersion);
        }
        if (!Owned) { Error=TEXT("A historical team member is no longer available under this Ruler's authority. Its historical Version remains replayable."); return false; }
        auto* Kit=Cast<UOGCharacterGameplayDefinition>(Library->Resolve(TEXT("character"),Version));
        if (!Kit || Kit->IdentityId!=Unit.IdentityId || !Kit->ValidateDefinition(Error) || !Retain(TEXT("character"),Version,Kit)) return false;
        FOGCharacterEffectiveKitProjection Effective;
        if (!FOGCharacterEffectiveKit::Resolve(Store,Unit.UnitEntityId,Unit.IdentityId,Version,Tick,Host,Effective,Error)) return false;
        Unit.SkillSet=Effective.Skills; Unit.EffectiveKitAuthorityJson=Effective.AuthorityJson;
        Unit.Stats=Kit->EncounterBaseStats; Unit.CurrentHp=Unit.Stats.MaxHp; Unit.DefaultActionDelay=Kit->EncounterActionDelay;
        Unit.bHasEquipmentStatProjection=false; Unit.bHasDevelopmentStatProjection=false;
        Unit.EquipmentDelayReference=0; Unit.EquipmentSpeedReference=0;
        if (!FOGOwnedEquipmentService(Store).ProjectCombatUnit(Unit,Error) ||
            !FOGCharacterDevelopmentService(Store).ProjectCombatUnit(Unit,Error,TOptional<int64>(Tick)) ||
            !FOGCombatVitalityService(Store).Project(Unit,Error)) return false;
        bool HasRank=false;
        if (!FOGRankService(Store).ResolveEffectiveRankAt(Unit.UnitEntityId,Tick,HasRank,Unit.RankProjection,Error)) return false;
        if (!HasRank) Unit.RankProjection={};
        if (FOGNativeCombatMechanisms::Find(Unit))
        { Error=TEXT("This evolved Version requires a specialized detached native adapter."); return false; }
        for (const auto& Skill:Unit.SkillSet.PassiveSkills)
        {
            const auto* Specification=Effective.FindSynthesizedPassive(Skill);
            if (!Specification)
            {
                auto* Passive=Cast<UOGNativeCombatPassive>(Library->Resolve(TEXT("passive"),Skill));
                if (!Passive || !Passive->ValidateDefinition(Error) || !Retain(TEXT("passive"),Skill,Passive)) return false;
                Specification=&Passive->Specification;
            }
            FOGNativePassiveBinding Binding; Binding.OwnerUnitId=Unit.UnitEntityId; Binding.Specification=*Specification; Passives.Add(MoveTemp(Binding));
        }
        CurrentKits.Add(Unit.UnitEntityId,MoveTemp(Effective));
    }
    auto Rank=InOut.RankSuppressionResolver;
    if (!RankText.IsEmpty())
    {
        FOGEncounterRankRules Rules; if (!DecodeStruct(RankText,Rules,Error) || !Rules.Validate(Error)) return false;
        Rank=[Rules](const FOGRankSuppressionQuery& Query,int32& Multiplier,FString& Why){return Rules.Resolve(Query,Multiplier,Why);};
    }
    FOGTurnBattle Candidate;
    if (!Candidate.Initialize(Initial,{}, {},{},MoveTemp(Rank),Passives,Error)) return false;
    Candidate.RequireNativeActionExecutors(true);
    // The historical enemy's exact native mechanics are retained by value.
    for (const auto& Effect:InOut.NativeEffectDefinitions)
        if (!Candidate.RegisterNativeEffect(Effect.Value,Error)) return false;
    for (const auto& Unit:Initial.Units)
    {
        if (!CurrentKits.Contains(Unit.UnitEntityId))
        {
            for (const auto& Resource:InOut.NativeResourceSpecifications)
                if (Resource.Key==FOGTurnBattle::NativePassiveKey(Unit.UnitEntityId,Resource.Value.ResourceId) &&
                    !Candidate.ConfigureNativeResource(Unit.UnitEntityId,Resource.Value,Error)) return false;
            continue;
        }
        const auto* Kit=Cast<UOGCharacterGameplayDefinition>(Library->Resolve(TEXT("character"),Unit.SkillSet.CurrentForm));
        TArray<FOGDefinitionReference> Resources=Kit->BattleResources; Resources.Append(CurrentKits.FindChecked(Unit.UnitEntityId).Resources);
        TSet<FOGContentId> Seen;
        for (const auto& Ref:Resources)
        {
            if (Seen.Contains(Ref.Id)) continue; Seen.Add(Ref.Id);
            auto* Resource=Cast<UOGCombatResourceDefinition>(Library->Resolve(Ref.System,Ref.Id));
            if (!Resource || !Retain(Ref.System,Ref.Id,Resource) || !Candidate.ConfigureNativeResource(Unit.UnitEntityId,Resource->Specification,Error)) return false;
        }
    }
    TFunction<bool(const FOGContentId&,TSet<FOGContentId>&)> AdmitEffect;
    AdmitEffect=[&](const FOGContentId& Id,TSet<FOGContentId>& Visiting)
    {
        if (Visiting.Contains(Id)) return true;
        Visiting.Add(Id); auto* Effect=Cast<UOGNativeCombatEffect>(Library->Resolve(TEXT("effect"),Id));
        if (!Effect || !Effect->ValidateDefinition(Error) || !Retain(TEXT("effect"),Id,Effect)) return false;
        TArray<FOGContentId> Effects,Fields; Effect->Specification.CollectMechanicalEffectReferences(Effects); Effect->Specification.CollectFieldReferences(Fields);
        if (!Fields.IsEmpty() || Effect->Specification.RequiresMechanicalCapabilities() || Effect->Specification.RequiresSpatialWitnesses())
        { Error=TEXT("The evolved kit requires canonical or physical evidence outside this detached replay model."); return false; }
        for (const auto& Dependency:Effects) if (!AdmitEffect(Dependency,Visiting)) return false;
        return Candidate.RegisterNativeEffect(Effect->Specification,Error);
    };
    const auto AdmitAbility=[&](const FOGNativeAbilityDefinition& Ability)
    {
        TArray<FOGContentId> Effects,Fields; Ability.CollectMechanicalEffectReferences(Effects); Ability.CollectFieldReferences(Fields);
        if (!Fields.IsEmpty()) { Error=TEXT("This evolved ability requires a physical detached field model."); return false; }
        TSet<FOGContentId> Visiting;
        for (const auto& Effect:Effects) if (!AdmitEffect(Effect,Visiting)) return false;
        return Candidate.RegisterNativeAbility(Ability,Error);
    };
    for (const auto& Passive:Passives) if (CurrentKits.Contains(Passive.OwnerUnitId))
    {
        TArray<FOGDefinitionReference> Dependencies; Passive.Specification.CollectRequiredDefinitions(Dependencies);
        TSet<FOGContentId> Visiting;
        for (const auto& Dependency:Dependencies)
        {
            if (Dependency.System==TEXT("effect") && !AdmitEffect(Dependency.Id,Visiting)) return false;
            if (Dependency.System==TEXT("combat_field"))
            { Error=TEXT("The current passive requires a physical detached field model."); return false; }
        }
    }
    for (const auto& Pair:InOut.NativeAbilities)
    {
        const auto& Ability=Pair.Value;
        const bool HistoricalSource=Initial.Units.ContainsByPredicate([&](const auto& Unit)
        { return !CurrentKits.Contains(Unit.UnitEntityId) && Ability.MatchesSource(Unit.IdentityId,Unit.SkillSet.CurrentForm) && Candidate.CanAdmitNativeAbility(Unit,Ability.SkillId); });
        if (HistoricalSource && !Candidate.RegisterNativeAbility(Ability,Error)) return false;
    }
    TMap<FString,bool> CurrentAuthority;
    for (const auto& Pair:CurrentKits)
    {
        const auto* Unit=Candidate.FindUnit(Pair.Key); if (!Unit) return false;
        TArray<FOGContentId> Skills=Unit->SkillSet.ActiveSkills; Skills.Append(Unit->SkillSet.GetUltimateSkills()); Skills.Append(Unit->SkillSet.PassiveSkills);
        for (const auto& Passive:Passives) if (Passive.OwnerUnitId==Pair.Key)
            for (const auto& Trigger:Passive.Specification.Triggers) for (const auto& Skill:Trigger.Trigger.ActionIds) Skills.AddUnique(Skill);
        for (const auto& Skill:Skills)
        {
            bool Allowed=false;
            if (!FOGCharacterEffectiveKit::CanExecute(Store,*Unit,Skill,Tick,Host,Allowed,Error)) return false;
            CurrentAuthority.Add(SkillKey(*Unit,Skill),Allowed);
            if (Unit->SkillSet.PassiveSkills.Contains(Skill)) continue;
            const auto* Ability=Pair.Value.FindSynthesizedAbility(Skill);
            if (!Ability)
            {
                auto* Definition=Cast<UOGNativeCombatAbility>(Library->Resolve(TEXT("ability"),Skill));
                if (!Definition || !Definition->ValidateInstalled(Error) || !Retain(TEXT("ability"),Skill,Definition)) return false;
                Ability=&Definition->Definition;
            }
            if (!AdmitAbility(*Ability)) return false;
        }
    }
    const auto HistoricalAuthority=InOut.SkillAuthority; const auto Team=History.OriginalTeam;
    Candidate.BindSkillAuthority([Values=MoveTemp(CurrentAuthority),HistoricalAuthority,Team](const FOGCombatUnitState& Unit,const FOGContentId& Skill,bool& Allowed,FString& Why)
    {
        if (!Team.Contains(Unit.UnitEntityId))
        { if (HistoricalAuthority) return HistoricalAuthority(Unit,Skill,Allowed,Why); Allowed=true; return true; }
        const auto* Value=Values.Find(SkillKey(Unit,Skill)); Allowed=Value && *Value;
        if (!Value) { Why=TEXT("The current evolved command lacks its real retained skill grant."); return false; } return true;
    });
    if (!Candidate.ResolveNativeOpeningReactions(Error)) return false;
    FString Model; EOGCombatCandidateAvailability Availability;
    if (!FOGCombatCandidateEvaluation::CaptureObservation(Candidate,FOGCombatCandidateGrant(),Model,Availability,Error) ||
        Availability!=EOGCombatCandidateAvailability::Available) return false;
    // The newly projected team is frozen again. No current-World resolver or
    // installed UObject is reachable from the resulting exercise.
    if (!RestoreModel(Model,InOut,Error)) return false;
    FrozenModel=MoveTemp(Model); return true;
}

FOGHistoricalCombatReplay::FOGHistoricalCombatReplay(const FOGHistoricalCombatReplay& Other)
    :Battle(Other.Battle?MakeUnique<FOGTurnBattle>(*Other.Battle):nullptr),History(Other.History),TeamMode(Other.TeamMode),
     SessionId(Other.SessionId),ActionCursor(Other.ActionCursor),PreparedWorldTick(Other.PreparedWorldTick),
     FrozenModelJson(Other.FrozenModelJson),HistoricalArchiveHash(Other.HistoricalArchiveHash) {}

void FOGHistoricalCombatReplay::Close()
{ Battle.Reset(); History={}; SessionId={}; ActionCursor=0; PreparedWorldTick=0;
  FrozenModelJson.Reset(); HistoricalArchiveHash.Reset(); TeamMode=EOGHistoricalTeamMode::Historical; }

bool FOGHistoricalCombatReplay::Open(IOGWorldStore& Store,const FOGEntityId& Ruler,const FOGEntityId& HistoricalBattle,
    EOGHistoricalTeamMode Mode,int64 CurrentTick,FOGOptionalPackageHost* Host,FString& Error)
{
    if (!IsInGameThread() || Store.IsWriteTransactionActive() || CurrentTick<0 ||
        static_cast<uint8>(Mode)>static_cast<uint8>(EOGHistoricalTeamMode::CurrentEvolved))
    { Error=TEXT("Historical replay requires a settled read-only World."); return false; }
    auto* Library=UOGDefinitionLibrary::Get(); if (Library) Library->EnsureDiscovered();
    const int64 SourceRevision=Library?Library->GetRevision():-1;
    FOGCanonicalReadStamp Before,After;
    if (!Store.TryGetCanonicalReadStamp(Before)) { Error=TEXT("Replay could not retain its exact historical read scope."); return false; }
    TSharedPtr<FJsonObject> Archive; FOGCombatHistoryView Selected;
    if (!FOGCombatHistoryService(Store).LoadArchive(HistoricalBattle,Ruler,Archive,Selected,Error)) return false;
    if (!Selected.bCompleted || !Selected.bReplayAvailable)
    { Error=Selected.Availability.ToString(); return false; }
    FString Model; if (!Archive->TryGetStringField(TEXT("model"),Model)) return false;
    auto Candidate=MakeUnique<FOGTurnBattle>(); if (!RestoreModel(Model,*Candidate,Error)) return false;
    // The evolving team remains exactly the historical participants. No caller
    // can exchange a new roster member into an old canonical clear.
    const auto Previous=History; History=Selected;
    if (Mode==EOGHistoricalTeamMode::CurrentEvolved && !EvolveTeam(Store,Archive,CurrentTick,Host,*Candidate,Model,Error))
    { History=Previous; return false; }
    if (!Store.TryGetCanonicalReadStamp(After) || Before!=After || (Library && Library->GetRevision()!=SourceRevision))
    { History=Previous; Error=TEXT("The World changed during replay preparation; no detached session was published."); return false; }
    SessionId=FOGEntityId::NewId(); Candidate->State.BattleId=SessionId;
    Battle=MoveTemp(Candidate); TeamMode=Mode; ActionCursor=0; PreparedWorldTick=CurrentTick;
    FrozenModelJson=MoveTemp(Model); HistoricalArchiveHash=Hash(Write(Archive)); return true;
}

bool FOGHistoricalCombatReplay::ExportCheckpoint(FString& Out,FString& Error) const
{
    Out.Reset();
    if (!IsInGameThread() || !Battle || !SessionId.IsValid() || HistoricalArchiveHash.IsEmpty() ||
        Battle->GetState().BattleId!=SessionId || !History.bCompleted || !History.CompletionReceipt.IsValid())
    { Error=TEXT("There is no settled detached historical exercise to save."); return false; }
    TSharedPtr<FJsonObject> Model; TArray<uint8> Bytes;
    if (!OGSovereigntyJson::Read(FrozenModelJson,Model,Error) || !Battle->ExportNativeCheckpoint(Bytes,Error)) return false;
    Model->SetStringField(TEXT("checkpoint_base64"),FBase64::Encode(Bytes));
    auto Data=MakeShared<FJsonObject>(); Data->SetStringField(TEXT("session_id"),SessionId.ToString());
    Data->SetStringField(TEXT("ruler_id"),History.RulerId.ToString()); Data->SetStringField(TEXT("history_battle_id"),History.BattleId.ToString());
    Data->SetStringField(TEXT("encounter_id"),History.EncounterId.ToString()); Data->SetStringField(TEXT("opening_receipt"),History.OpeningReceipt.ToString());
    Data->SetStringField(TEXT("completion_receipt"),History.CompletionReceipt.ToString()); Data->SetStringField(TEXT("archive_hash"),HistoricalArchiveHash);
    Data->SetStringField(TEXT("mode"),TeamMode==EOGHistoricalTeamMode::Historical?TEXT("historical"):TEXT("current_evolved"));
    PutInteger(Data,TEXT("actions"),ActionCursor); PutInteger(Data,TEXT("prepared_world_tick"),PreparedWorldTick);
    Data->SetBoolField(TEXT("completed"),Battle->GetState().Status==EOGTurnBattleStatus::Completed);
    Data->SetStringField(TEXT("saved_at_utc"),FDateTime::UtcNow().ToIso8601()); Data->SetStringField(TEXT("model_json"),Write(Model));
    const FString Payload=Write(Data); auto Envelope=MakeShared<FJsonObject>();
    Envelope->SetStringField(TEXT("schema"),TEXT("noworld.historical-exercise-file.v1"));
    Envelope->SetStringField(TEXT("payload_json"),Payload); Envelope->SetStringField(TEXT("payload_hash"),Hash(Payload));
    Out=Write(Envelope); return !Out.IsEmpty();
}
bool FOGHistoricalCombatReplay::DescribeCheckpoint(const FString& Input,FOGHistoricalExerciseView& Out,FString& Error)
{ TSharedPtr<FJsonObject> Payload; return DecodeExercise(Input,Payload,Out,Error); }
bool FOGHistoricalCombatReplay::RestoreCheckpoint(IOGWorldStore& Store,const FOGEntityId& Ruler,const FString& Input,int64 CurrentTick,FString& Error)
{
    if (!IsInGameThread() || Store.IsWriteTransactionActive() || CurrentTick<0)
    { Error=TEXT("Historical exercise recovery requires a settled read-only World."); return false; }
    FOGCanonicalReadStamp Before,After;
    if (!Store.TryGetCanonicalReadStamp(Before)) return false;
    TSharedPtr<FJsonObject> Data,Archive; FOGHistoricalExerciseView Saved; FOGCombatHistoryView Original;
    if (!DecodeExercise(Input,Data,Saved,Error) || Saved.RulerId!=Ruler ||
        !FOGCombatHistoryService(Store).LoadArchive(Saved.HistoricalBattleId,Ruler,Archive,Original,Error)) return false;
    FOGEntityId Opening,Completion; FString RetainedHash,Model,InitialText; FOGTurnBattleState Initial;
    if (!Original.bCompleted || !Original.bReplayAvailable || Original.EncounterId!=Saved.EncounterId ||
        Saved.PreparedWorldTick>CurrentTick || Original.EndedWorldTick>CurrentTick ||
        !Id(Data,TEXT("opening_receipt"),Opening) || Opening!=Original.OpeningReceipt ||
        !Id(Data,TEXT("completion_receipt"),Completion) || Completion!=Original.CompletionReceipt ||
        !Data->TryGetStringField(TEXT("archive_hash"),RetainedHash) || RetainedHash!=Hash(Write(Archive)) ||
        !Data->TryGetStringField(TEXT("model_json"),Model) || !Archive->TryGetStringField(TEXT("initial_state_base64"),InitialText) ||
        !DecodeStruct(InitialText,Initial,Error))
    { if (Error.IsEmpty()) Error=TEXT("The exercise no longer matches its authentic retained battle history."); return false; }
    auto Candidate=MakeUnique<FOGTurnBattle>(); if (!RestoreModel(Model,*Candidate,Error)) return false;
    const auto& State=Candidate->GetState();
    if (State.BattleId!=Saved.SessionId || State.EncounterDefinitionId!=Original.EncounterId ||
        State.ExecutionMode!=EOGCombatExecutionMode::Turn || State.Units.Num()!=Initial.Units.Num() ||
        (State.Status!=EOGTurnBattleStatus::Running && State.Status!=EOGTurnBattleStatus::Completed) ||
        (State.Status==EOGTurnBattleStatus::Completed)!=Saved.bCompleted)
    { Error=TEXT("The saved exercise is not the detached encounter that was selected."); return false; }
    for (const auto& Old:Initial.Units)
    {
        const auto* Unit=State.Units.FindByPredicate([&](const auto& Row){return Row.UnitEntityId==Old.UnitEntityId;});
        if (!Unit || Unit->IdentityId!=Old.IdentityId || Unit->TeamIndex!=Old.TeamIndex)
        { Error=TEXT("A saved exercise cannot substitute different historical participants or sides."); return false; }
    }
    if (!Store.TryGetCanonicalReadStamp(After) || Before!=After)
    { Error=TEXT("The World changed during historical exercise recovery."); return false; }
    Battle=MoveTemp(Candidate); History=MoveTemp(Original); SessionId=Saved.SessionId; TeamMode=Saved.Mode;
    ActionCursor=Saved.ActionCount; PreparedWorldTick=Saved.PreparedWorldTick;
    FrozenModelJson=MoveTemp(Model); HistoricalArchiveHash=MoveTemp(RetainedHash); return true;
}

bool FOGHistoricalCombatReplay::ListCommands(const FOGEntityId& SourceId,TArray<FOGNativeBattleCommand>& Out,FString& Error) const
{
    Out.Reset(); const auto* Source=Battle?Battle->FindUnit(SourceId):nullptr;
    if (!Source) { Error=TEXT("No historical replay participant is selected."); return false; }
    for (const auto& Unit:Battle->State.Units)
        if (FOGNativeCombatMechanisms::Find(Unit))
        { Error=TEXT("An installed mechanism cannot replace a historical exercise's frozen commands."); return false; }
    TArray<FOGContentId> Skills=Source->SkillSet.ActiveSkills; Skills.Append(Source->SkillSet.GetUltimateSkills());
    for (const auto& Skill:Skills)
    {
        const auto* Ability=Battle->ReadNativeAbilityDefinition(*Source,Skill); if (!Ability) continue;
        FOGNativeBattleCommand Command; Command.SkillId=Skill; Command.Id=FName(*Skill.ToString()); Command.Label=Skill.ToString();
        Command.bSelfTarget=Ability->Targets==EOGNativeAbilityTargets::Self; Command.ActiveSlot=Source->SkillSet.ActiveSkills.IndexOfByKey(Skill);
        Command.Hint=TEXT("Historical exercise — no canonical rewards or World changes."); Out.Add(MoveTemp(Command));
    }
    return true;
}
bool FOGHistoricalCombatReplay::Prepare(const FOGEntityId& SourceId,const FOGContentId& Skill,
    const TArray<FOGEntityId>& Targets,FOGHistoricalActionReview& Out,FString& Error) const
{
    Out={}; Error.Reset();
    const auto* Source=Battle?Battle->FindUnit(SourceId):nullptr;
    if (!IsInGameThread() || !Source || !SessionId.IsValid() || Battle->State.BattleId!=SessionId ||
        ActionCursor==MAX_int64 || Battle->State.Status!=EOGTurnBattleStatus::Running ||
        Battle->State.ExecutionMode!=EOGCombatExecutionMode::Turn)
    { Error=TEXT("The historical exercise is not accepting an action."); return false; }
    // Newly installed live mechanisms cannot silently change a retained
    // declarative skill, its reactions or its recipients after preparation.
    for (const auto& Unit:Battle->State.Units)
        if (FOGNativeCombatMechanisms::Find(Unit))
        { Error=TEXT("This historical team now requires a different detached mechanism."); return false; }
    const auto* Ability=Battle->ReadNativeAbilityDefinition(*Source,Skill);
    if (!Ability || (!Source->SkillSet.ActiveSkills.Contains(Skill) && !Source->SkillSet.IsUltimate(Skill)))
    { Error=TEXT("The selected skill is not in this historical participant's actual kit."); return false; }
    FOGNativeBattleCommand Command; Command.SkillId=Skill; Command.bSelfTarget=Ability->Targets==EOGNativeAbilityTargets::Self;
    FOGResolvedCombatAction Intent,Resolved; Command.BuildAction(*Source,Targets,Intent);
    Intent.ActionId=StableId(TEXT("historical_replay_action"),SessionId.ToString()+TEXT(":")+LexToString(ActionCursor));
    if (!Battle->ValidateResolvedAction(Intent,Resolved,Error)) return false;
    // One optional center may select the primary recipient of a field-wide
    // action. A supplied complete list must match the executor's exact order.
    if ((!Targets.IsEmpty() && (Resolved.TargetUnitIds.IsEmpty() || Targets[0]!=Resolved.TargetUnitIds[0])) ||
        (Targets.Num()>1 && Targets!=Resolved.TargetUnitIds))
    { Error=TEXT("Choose an eligible primary recipient. Area effects include every eligible participant."); return false; }
    Out.Session=SessionId; Out.Cursor=ActionCursor; Out.NextSequence=Battle->GetLog().GetNextSequence();
    Out.Action=MoveTemp(Resolved); return true;
}
bool FOGHistoricalCombatReplay::Preview(const FOGEntityId& Source,const FOGContentId& Skill,
    const TArray<FOGEntityId>& Targets,FOGHistoricalActionReview& Out,FString& Error) const
{
    Out={};
    if (!History.OriginalTeam.Contains(Source)) { Error=TEXT("Select a member of the historical player team."); return false; }
    return Prepare(Source,Skill,Targets,Out,Error);
}
bool FOGHistoricalCombatReplay::Apply(const FOGHistoricalActionReview& Review,FString& Error)
{
    const auto& Action=Review.Action; FOGHistoricalActionReview Fresh;
    if (!Prepare(Action.SourceUnitId,Action.SkillId,Action.TargetUnitIds,Fresh,Error)) return false;
    if (Review.Session!=Fresh.Session || Review.Cursor!=Fresh.Cursor || Review.NextSequence!=Fresh.NextSequence ||
        Action.ActionId!=Fresh.Action.ActionId || Action.TargetUnitIds!=Fresh.Action.TargetUnitIds ||
        Action.ActionDelay!=Fresh.Action.ActionDelay || Action.InterruptPriority!=Fresh.Action.InterruptPriority ||
        !Action.ResolutionJson.Equals(Fresh.Action.ResolutionJson,ESearchCase::CaseSensitive))
    { Error=TEXT("This exercise advanced. Review the current action and its recipients again."); return false; }
    if (!Battle->ApplyResolvedAction(Fresh.Action,Error,true)) return false;
    ++ActionCursor; return true;
}
bool FOGHistoricalCombatReplay::SubmitReviewed(const FOGHistoricalActionReview& Review,FString& Error)
{
    if (!History.OriginalTeam.Contains(Review.Action.SourceUnitId))
    { Error=TEXT("Select a member of the historical player team."); return false; }
    return Apply(Review,Error);
}
bool FOGHistoricalCombatReplay::Submit(const FOGEntityId& Source,const FOGContentId& Skill,const TArray<FOGEntityId>& Targets,FString& Error)
{
    FOGHistoricalActionReview Review;
    return Preview(Source,Skill,Targets,Review,Error) && SubmitReviewed(Review,Error);
}
bool FOGHistoricalCombatReplay::AdvanceOpponent(FString& Error)
{
    if (!Battle) { Error=TEXT("No historical exercise is active."); return false; }
    const int32 Index=Battle->SelectNextActingUnitIndex();
    if (!Battle->State.Units.IsValidIndex(Index)) { Error=TEXT("The historical exercise has no pending actor."); return false; }
    const auto& Source=Battle->State.Units[Index];
    if (History.OriginalTeam.Contains(Source.UnitEntityId)) { Error=TEXT("The historical player team is ready for its next command."); return false; }
    TArray<FOGNativeBattleCommand> Commands; if (!ListCommands(Source.UnitEntityId,Commands,Error)) return false;
    FOGNativeBattleCommandSet Set; Set.ApprovedSkills=Source.SkillSet; Set.Commands=MoveTemp(Commands);
    TArray<FOGResolvedCombatAction> Choices; FOGNativeBattleCommands::RankLegalAutoActions(*Battle,Source,Set,Choices);
    if (Choices.IsEmpty()) { Error=TEXT("No legal action is available to this historical opponent."); return false; }
    const auto& Best=Choices[0]; FOGHistoricalActionReview Review;
    if (!Prepare(Source.UnitEntityId,Best.SkillId,Best.TargetUnitIds,Review,Error)) return false;
    if (Best.SourceUnitId!=Review.Action.SourceUnitId || Best.ActionDelay!=Review.Action.ActionDelay ||
        Best.InterruptPriority!=Review.Action.InterruptPriority ||
        !Best.ResolutionJson.Equals(Review.Action.ResolutionJson,ESearchCase::CaseSensitive))
    { Error=TEXT("The historical opponent's ranked choice is no longer available."); return false; }
    return Apply(Review,Error);
}
