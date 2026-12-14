#include "Interaction/OGSystemicInteractionRuntime.h"
#include "Interaction/OGInteractionSupportWitness.h"
#include "Combat/OGTurnBattle.h"
#include "Persistence/OGWorldStore.h"
#include "Dom/JsonObject.h"
#include "Content/OGDefinitionLibrary.h"
#include "World/OGIndividualAutonomyService.h"
#include "Misc/SecureHash.h"
#include "Serialization/JsonSerializer.h"

namespace
{
const FName SessionKind(TEXT("interaction_session")),ClaimKind(TEXT("interaction_participant_claim"));
TMap<IOGWorldStore*,TMap<FOGEntityId,FOGSystemicInteractionRuntime*>> LiveSessions;
FOGEntityId StableInteractionId(const FString& Value)
{
    FGuid Guid; FGuid::ParseExact(FMD5::HashAnsiString(*Value),EGuidFormats::Digits,Guid); return FOGEntityId(Guid);
}
bool ParseState(const FString& Json,TSharedPtr<FJsonObject>& Out,FString& Error)
{
    if (!UOGDefinitionLibrary::ValidateUnambiguousJson(Json,Error) ||
        !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json),Out) || !Out)
    { if (Error.IsEmpty()) Error=TEXT("Interaction continuity state is not an exact canonical object."); return false; }
    return true;
}
bool ExactInteger(const FJsonObject& Object,const TCHAR* Key,int64& Out)
{
    FString Text; return Object.TryGetStringField(Key,Text) && LexTryParseString(Out,*Text) && LexToString(Out)==Text;
}
bool ExactId(const FJsonObject& Object,const TCHAR* Key,FOGEntityId& Out,bool Empty=false)
{
    FString Text; FGuid Id;
    if (!Object.TryGetStringField(Key,Text)) return false;
    if (Empty && Text.IsEmpty()) { Out={}; return true; }
    if (!FGuid::Parse(Text,Id)) return false;
    Out=FOGEntityId(Id); return Out.IsValid() && Out.ToString()==Text;
}
bool SameText(const FJsonObject& Object,const TCHAR* Key,const FString& Expected)
{ FString Text; return Object.TryGetStringField(Key,Text) && Text==Expected; }
bool WriteState(IOGWorldStore& Store,const FOGEntityId& Id,FName Kind,int64 Tick,
    const TSharedPtr<FJsonObject>& State,FString& Error)
{
    FString Json;
    if (!FJsonSerializer::Serialize(State.ToSharedRef(),TJsonWriterFactory<>::Create(&Json)))
    { Error=TEXT("Cannot retain exact interaction continuity."); return false; }
    return Store.UpsertEntity(Id,Kind,Tick,Json,Error);
}
}

FOGEntityId FOGSystemicInteractionRuntime::SessionEventId(const FOGEntityId& Session,int64 Sequence)
{ return StableInteractionId(TEXT("interaction.journal|")+Session.ToString()+TEXT("|")+LexToString(Sequence)); }
bool FOGSystemicInteractionRuntime::ClaimLiveSession(FString& Error)
{
    auto& Sessions=LiveSessions.FindOrAdd(&Store);
    if (const auto* Owner=Sessions.Find(SessionId); Owner && *Owner!=this)
    { Error=TEXT("This canonical interaction already has its live native coordinator."); return false; }
    Sessions.Add(SessionId,this); return true;
}
void FOGSystemicInteractionRuntime::ReleaseLiveSession()
{
    if (auto* Sessions=LiveSessions.Find(&Store))
    {
        if (Sessions->FindRef(SessionId)==this) Sessions->Remove(SessionId);
        if (Sessions->IsEmpty()) LiveSessions.Remove(&Store);
    }
}
bool FOGSystemicInteractionRuntime::HasLiveSession(IOGWorldStore& Store,const FOGEntityId& Session)
{
    const auto* Sessions=LiveSessions.Find(&Store);
    return Sessions && Sessions->Contains(Session);
}
bool FOGSystemicInteractionRuntime::CaptureCombatHandoffRecovery(IOGWorldStore& Store,
    const FOGTurnBattleState& State,FOGInteractionCombatRecoveryWitness& Out,FString& Error)
{
    Out=FOGInteractionCombatRecoveryWitness();
    if (!IsInGameThread()) { Error=TEXT("Interaction ownership is captured on the game thread."); return false; }
    const auto* Sessions=LiveSessions.Find(&Store); if (!Sessions) return true;
    for (const auto& Pair:*Sessions)
        if (Pair.Value && (Pair.Value->IsActive() || Pair.Value->bCommittingEvent) && Pair.Value->HasCombatParticipants(State) &&
            !Pair.Value->CaptureCombatHandoffRecovery(State,Out,Error)) return false;
    Out.SessionIds.Sort([](const auto& A,const auto& B){return A.ToString()<B.ToString();});
    Out.Bodies.Sort([](const auto& A,const auto& B){return A.ParticipantId.ToString()<B.ParticipantId.ToString();});
    return true;
}
bool FOGSystemicInteractionRuntime::CheckpointActiveSessions(IOGWorldStore& Store,int64 Tick,FString& Error)
{
    if (!IsInGameThread()) { Error=TEXT("Native interaction save boundaries run on the game thread."); return false; }
    const auto* Sessions=LiveSessions.Find(&Store); if (!Sessions) return true;
    const auto Snapshot=*Sessions;
    for (const auto& Pair:Snapshot)
        if (Pair.Value && Pair.Value->IsActive() && !Pair.Value->Checkpoint(Tick,Error)) return false;
    return true;
}
bool FOGSystemicInteractionRuntime::SuspendActiveSessions(IOGWorldStore& Store,int64 Tick,FString& Error)
{
    if (!IsInGameThread()) { Error=TEXT("Native interaction suspension runs on the game thread."); return false; }
    const auto* Sessions=LiveSessions.Find(&Store); if (!Sessions) return true;
    TArray<FOGEntityId> Ids; Sessions->GetKeys(Ids);
    Ids.Sort([](const auto& A,const auto& B){return A.ToString()<B.ToString();});
    for (const auto& Id:Ids)
    {
        const auto* Current=LiveSessions.Find(&Store);
        auto* Runtime=Current?Current->FindRef(Id):nullptr;
        if (Runtime && Runtime->IsActive() && !Runtime->Suspend(FName(TEXT("canonical_world_releasing")),Tick,Error)) return false;
    }
    if (LiveSessions.Contains(&Store))
    { Error=TEXT("Canonical release waits for every live interaction coordinator to retire."); return false; }
    return true;
}
bool FOGSystemicInteractionRuntime::HandoffActiveSessionsForCombat(IOGWorldStore& Store,
    const FOGTurnBattleState& State,const FOGEntityId& Receipt,int64 Tick,FString& Error,bool* ReleasedAny,
    TArray<FOGEntityId>* ReleasedBodyIds)
{
    if (ReleasedAny) *ReleasedAny=false;
    if (ReleasedBodyIds) ReleasedBodyIds->Reset();
    if (!IsInGameThread()) { Error=TEXT("Native interaction handoff runs on the game thread."); return false; }
    if (State.Status!=EOGTurnBattleStatus::Running && State.Status!=EOGTurnBattleStatus::Completed) return true;
    const auto* Sessions=LiveSessions.Find(&Store); if (!Sessions) return true;
    const auto Snapshot=*Sessions;
    for (const auto& Pair:Snapshot)
    {
        // A preceding suspension may deliver committed events. Recheck the
        // actual coordinator before using a pointer from the snapshot.
        const auto* Current=LiveSessions.Find(&Store);
        if (!Current || Current->FindRef(Pair.Key)!=Pair.Value) continue;
        if (Pair.Value && (Pair.Value->IsActive() || Pair.Value->bCommittingEvent) && Pair.Value->HasCombatParticipants(State))
        {
            TArray<FOGEntityId> Bodies;
            if (!Pair.Value->SuspendForCombat(State,Receipt,Tick,Error,&Bodies)) return false;
            if (ReleasedAny && !Pair.Value->IsActive()) *ReleasedAny=true;
            if (ReleasedBodyIds) for (const auto& Id:Bodies) ReleasedBodyIds->AddUnique(Id);
        }
    }
    return true;
}
bool FOGSystemicInteractionRuntime::ListRecoverableSessions(IOGWorldStore& Store,const FOGEntityId& Ruler,
    TArray<FOGEntityId>& Out,FString& Error)
{
    Out.Reset(); TArray<FOGEntityId> Ids;
    if (!Ruler.IsValid() || !Store.ListEntityIdsByKind(SessionKind,Ids,Error)) return false;
    for (const auto& Id:Ids)
    {
        bool Found=false; FName Kind; FString Json; int64 Revision=0; TSharedPtr<FJsonObject> Record;
        if (!Store.TryReadEntity(Id,Found,Kind,Json,Revision,Error) || !Found || Kind!=SessionKind || !ParseState(Json,Record,Error)) return false;
        FString Phase;
        if (SameText(*Record,TEXT("ruler_id"),Ruler.ToString()) && Record->TryGetStringField(TEXT("phase"),Phase) &&
            (Phase==TEXT("active") || Phase==TEXT("suspended"))) Out.Add(Id);
    }
    Out.Sort([](const auto& A,const auto& B){return A.ToString()<B.ToString();}); return true;
}
bool FOGSystemicInteractionRuntime::ReadActionProgress(double& Fraction) const
{
    Fraction=0;
    const auto* Node=bActive && !CurrentNode.IsNone()?FindNode(CurrentNode):nullptr;
    if (!Node || !FMath::IsFinite(Node->DurationSeconds) || Node->DurationSeconds<=0 ||
        !FMath::IsFinite(Elapsed)) return false;
    Fraction=FMath::Clamp(Elapsed/Node->DurationSeconds,0.0,1.0); return true;
}

bool FOGSystemicInteractionRuntime::ReadRecoverablePresentation(const FOGEntityId& Id,int64 Tick,
    FOGInteractionRecoveryView& Out,FString& Error) const
{
    Out={}; TSharedPtr<FJsonObject> Record;
    if (!ReadSavedSession(Id,Tick,Record,Error)) return false;
    FString Phase,GraphId; const TArray<TSharedPtr<FJsonValue>>* Roles=nullptr;
    FOGInteractionRecoveryView V; V.Session=Id;
    if (!Record->TryGetStringField(TEXT("phase"),Phase) || (Phase!=TEXT("active") && Phase!=TEXT("suspended")) ||
        !Record->TryGetStringField(TEXT("graph_id"),GraphId) ||
        !Record->TryGetStringField(TEXT("source_revision"),V.SourceRevision) ||
        !Record->TryGetStringField(TEXT("source_contract_hash"),V.SourceContractHash) ||
        !ExactId(*Record,TEXT("frontier_event_id"),V.Frontier) ||
        !ExactInteger(*Record,TEXT("updated_tick_exact"),V.UpdatedTick) ||
        !Record->TryGetArrayField(TEXT("participants"),Roles) || !Roles)
    { Error=TEXT("This saved activity has no verified recovery state."); return false; }
    V.GraphId=FOGContentId(GraphId); V.ParticipantCount=Roles->Num();
    if (!V.GraphId.IsValid() || V.ParticipantCount<=0) return false;
    Out=MoveTemp(V); return true;
}

bool FOGSystemicInteractionRuntime::ReadSavedSession(const FOGEntityId& Id,int64 Tick,
    TSharedPtr<FJsonObject>& Out,FString& Error) const
{
    Out.Reset(); bool Found=false; FName Kind; FString Json; int64 Revision=0;
    if (!Id.IsValid() || Tick<0 || !Store.TryReadEntity(Id,Found,Kind,Json,Revision,Error) || !Found || Kind!=SessionKind ||
        !ParseState(Json,Out,Error))
    { if (Error.IsEmpty()) Error=TEXT("No exact canonical interaction session exists to recover."); return false; }
    FOGEntityId Frontier; int64 Sequence=-1,Updated=-1; double Schema=0; FOGWorldEvent Receipt;
    if (!Out->TryGetNumberField(TEXT("schema"),Schema) || Schema!=1 || !SameText(*Out,TEXT("session_id"),Id.ToString()) ||
        !SameText(*Out,TEXT("ruler_id"),RulerId.ToString()) || !ExactId(*Out,TEXT("frontier_event_id"),Frontier) ||
        !ExactInteger(*Out,TEXT("journal_sequence_exact"),Sequence) || Sequence<0 ||
        !ExactInteger(*Out,TEXT("updated_tick_exact"),Updated) || Updated<0 || Updated>Tick ||
        !Store.TryReadWorldEvent(Frontier,Found,Receipt,Error) || !Found || Receipt.PrimaryEntity!=RulerId ||
        Receipt.WorldTick!=Updated || !Receipt.EventType.ToString().StartsWith(TEXT("interaction.")) ||
        (Sequence==0?Frontier!=Id:Frontier!=SessionEventId(Id,Sequence)))
    { Error=TEXT("The saved interaction has no matching exact canonical frontier receipt."); return false; }
    TSharedPtr<FJsonObject> Payload;
    if (!ParseState(Receipt.PayloadJson,Payload,Error) || !SameText(*Payload,TEXT("session_id"),Id.ToString()) ||
        !SameText(*Payload,TEXT("journal_sequence_exact"),LexToString(Sequence)))
    { if (Error.IsEmpty()) Error=TEXT("The interaction checkpoint does not match its own journal receipt."); return false; }
    const auto Committed=Payload->Values.FindRef(TEXT("motion_cursor"));
    const auto Saved=Out->Values.FindRef(TEXT("motion_cursor"));
    if ((Committed || Saved) && (!Committed || !Saved || Saved->Type!=EJson::Object ||
        !FJsonValue::CompareEqual(*Committed,*Saved)))
    { Error=TEXT("The original performance cursor differs from this exact journal receipt."); return false; }
    return true;
}
bool FOGSystemicInteractionRuntime::ValidateSessionFrontier(bool Entering,FString& Error) const
{
    if (SessionJournalSequence==MAX_int64)
    { Error=TEXT("Interaction journal sequence is exhausted."); return false; }
    bool Found=false; FName Kind; FString Json; int64 Revision=0;
    if (!Store.TryReadEntity(SessionId,Found,Kind,Json,Revision,Error)) return false;
    if (Entering)
    {
        if (Found || SessionFrontier.IsValid() || SessionJournalSequence!=-1)
        { Error=TEXT("A new interaction cannot replace an existing canonical session."); return false; }
        return true;
    }
    TSharedPtr<FJsonObject> Record;
    if (!Found || Kind!=SessionKind || !ParseState(Json,Record,Error) ||
        !SameText(*Record,TEXT("frontier_event_id"),SessionFrontier.ToString()) ||
        !SameText(*Record,TEXT("journal_sequence_exact"),LexToString(SessionJournalSequence)) ||
        !SameText(*Record,TEXT("ruler_id"),RulerId.ToString()))
    { Error=TEXT("This native interaction no longer owns the current canonical session frontier."); return false; }
    FString Phase;
    if (!Record->TryGetStringField(TEXT("phase"),Phase) || (Phase!=TEXT("active") && Phase!=TEXT("suspended")))
    { Error=TEXT("This canonical interaction has already ended."); return false; }
    return true;
}
bool FOGSystemicInteractionRuntime::RetainParticipantClaims(bool Active,const FOGEntityId& Receipt,int64 Tick,FString& Error)
{
    for (const auto& Participant:Participants)
    {
        const auto Entity=Participant.Binding.Character.EntityId;
        const auto Claim=StableInteractionId(TEXT("interaction.participant|")+Entity.ToString());
        bool Found=false; FName Kind; FString Json; int64 Revision=0; TSharedPtr<FJsonObject> State;
        if (!Store.TryReadEntity(Claim,Found,Kind,Json,Revision,Error)) return false;
        if (Found)
        {
            bool Claimed=false;
            if (Kind!=ClaimKind || !ParseState(Json,State,Error) || !SameText(*State,TEXT("entity_id"),Entity.ToString()) ||
                !State->TryGetBoolField(TEXT("active"),Claimed))
            { Error=TEXT("An interaction participant has an invalid canonical coordination claim."); return false; }
            if (Claimed && !SameText(*State,TEXT("session_id"),SessionId.ToString()))
            { Error=TEXT("An actual participant is already committed to another canonical interaction."); return false; }
            if (!Active && !SameText(*State,TEXT("session_id"),SessionId.ToString())) continue;
        }
        else State=MakeShared<FJsonObject>();
        State->SetStringField(TEXT("entity_id"),Entity.ToString()); State->SetStringField(TEXT("session_id"),SessionId.ToString());
        State->SetStringField(TEXT("ruler_id"),RulerId.ToString()); State->SetBoolField(TEXT("active"),Active);
        State->SetStringField(TEXT("receipt_id"),Receipt.ToString());
        if (!WriteState(Store,Claim,ClaimKind,Tick,State,Error)) return false;
    }
    return true;
}
TSharedRef<FJsonObject> FOGSystemicInteractionRuntime::MotionCursor(FName Type) const
{
    const bool Ended=Type==TEXT("interaction.exited") || Type==TEXT("interaction.action_interrupted") ||
        Type==TEXT("interaction.action_completed");
    const auto Cursor=MakeShared<FJsonObject>();
    Cursor->SetNumberField(TEXT("schema"),1);
    Cursor->SetBoolField(TEXT("masked"),Entry.bPrivacyPresentation);
    Cursor->SetStringField(TEXT("contract"),Graph.SourceContractHash);
    Cursor->SetStringField(TEXT("occurrence"),LexToString(ActionOccurrence));
    Cursor->SetStringField(TEXT("node"),Ended || CurrentNode.IsNone()?FString():CurrentNode.ToString());
    Cursor->SetNumberField(TEXT("elapsed"),Ended?0.:Elapsed);
    Cursor->SetNumberField(TEXT("pace"),Pacing);
    if (!Ended && !CurrentNode.IsNone() && !Participants.IsEmpty() && Participants[0].StagingSupport)
        Cursor->SetStringField(TEXT("support_binding"),Participants[0].StagingSupport->Identity);
    TArray<TSharedPtr<FJsonValue>> Bodies;
    if (!Ended) for (const auto& Participant:Participants)
    {
        if (!Participant.AdmittedLife.IsValid() || !Participant.Character.bHasManifestation) continue;
        const auto& Copy=Participant.Character.Manifestation;
        auto Body=MakeShared<FJsonObject>();
        Body->SetStringField(TEXT("entity"),Copy.ManifestationId.ToString());
        Body->SetStringField(TEXT("owner"),Copy.OwningRulerId.ToString());
        Body->SetStringField(TEXT("identity"),Copy.IdentityId.ToString());
        Body->SetStringField(TEXT("version"),Copy.ActiveVersionId.ToString());
        Body->SetStringField(TEXT("rig"),Participant.Binding.RigFamilyId.ToString());
        Body->SetStringField(TEXT("role"),Participant.Binding.Role.ToString());
        Body->SetStringField(TEXT("life"),Participant.AdmittedLife.ToString());
        Body->SetStringField(TEXT("location"),Participant.Character.bHasPresence?Participant.Character.Presence.LocationId.ToString():FString());
        if (Participant.VerifiedVersionTransition.IsValid())
        {
            Body->SetStringField(TEXT("version_receipt"),Participant.VerifiedVersionTransition.ToString());
            Body->SetBoolField(TEXT("retarget_pending"),Participant.bRetargetOriginal);
        }
        Bodies.Add(MakeShared<FJsonValueObject>(Body));
    }
    if (!Bodies.IsEmpty()) Cursor->SetArrayField(TEXT("bodies"),MoveTemp(Bodies));
    TArray<TSharedPtr<FJsonValue>> Tracks;
    if (!Ended && !CurrentNode.IsNone()) for (const auto& Participant:Participants)
    {
        const auto& Original=Participant.OriginalMotion;
        if (!Original.IsSet()) continue;
        auto Track=MakeShared<FJsonObject>();
        Track->SetStringField(TEXT("entity"),Participant.Binding.Character.EntityId.ToString());
        Track->SetStringField(TEXT("role"),Participant.Binding.Role.ToString());
        Track->SetStringField(TEXT("clip"),Original.Clip.ToString());
        Track->SetStringField(TEXT("scene"),Original.Scene.IsNone()?FString():Original.Scene.ToString());
        Track->SetStringField(TEXT("source_binding"),Original.Signature);
        if (!Original.ReferenceTake.IsEmpty()) Track->SetStringField(TEXT("measured_take"),Original.ReferenceTake);
        Tracks.Add(MakeShared<FJsonValueObject>(Track));
    }
    Cursor->SetArrayField(TEXT("tracks"),MoveTemp(Tracks));
    return Cursor;
}

bool FOGSystemicInteractionRuntime::RestoreMotionCursor(const FJsonObject& Record,FString& Error)
{
    // Older legitimate sessions had no original-selection witness. They may
    // select on first visible admission; never infer a previous source ID.
    const auto* Active=FindNode(CurrentNode);
    if (!Record.HasField(TEXT("motion_cursor")))
    {
        if (Active && Active->UsesSupportFrame())
        { Error=TEXT("A supported action cannot resume without its original physical frame."); return false; }
        return true;
    }
    const TSharedPtr<FJsonObject>* Cursor=nullptr;
    const TArray<TSharedPtr<FJsonValue>>* Tracks=nullptr;
    double Schema=0,Seconds=0,Rate=0; bool Masked=false;
    if (!Record.TryGetObjectField(TEXT("motion_cursor"),Cursor) || !Cursor || !*Cursor ||
        !(*Cursor)->TryGetNumberField(TEXT("schema"),Schema) || Schema!=1 ||
        !(*Cursor)->TryGetBoolField(TEXT("masked"),Masked) ||
        !SameText(**Cursor,TEXT("contract"),Graph.SourceContractHash) ||
        !SameText(**Cursor,TEXT("occurrence"),LexToString(ActionOccurrence)) ||
        !SameText(**Cursor,TEXT("node"),CurrentNode.IsNone()?FString():CurrentNode.ToString()) ||
        !(*Cursor)->TryGetNumberField(TEXT("elapsed"),Seconds) || Seconds!=Elapsed ||
        !(*Cursor)->TryGetNumberField(TEXT("pace"),Rate) || Rate!=Pacing ||
        !(*Cursor)->TryGetArrayField(TEXT("tracks"),Tracks) || !Tracks ||
        Tracks->Num()>Participants.Num() || (CurrentNode.IsNone() && !Tracks->IsEmpty()))
    { Error=TEXT("The original action phase, framing or source binding has changed."); return false; }
    // A resumed interaction never unmasks itself. Only an explicit later
    // user change can reveal an occurrence saved with privacy enabled.
    Entry.bPrivacyPresentation|=Masked;
    const auto IsMotionDigest=[](const FString& Value)
    {
        for (const auto Char:Value) if (!FChar::IsHexDigit(Char)) return false;
        return true;
    };
    if (Active && Active->UsesSupportFrame())
    {
        auto Required=MakeShared<FOGInteractionSupportWitness>();
        if (!(*Cursor)->TryGetStringField(TEXT("support_binding"),Required->Identity) ||
            Required->Identity.Len()!=40 || !IsMotionDigest(Required->Identity))
        { Error=TEXT("An original staging support is missing its exact source identity."); return false; }
        for (auto& Participant:Participants) Participant.StagingSupport=Required;
    }
    else if ((*Cursor)->HasField(TEXT("support_binding")))
    { Error=TEXT("The saved physical frame does not belong to this action."); return false; }
    FName Group;
    for (const auto& Value:*Tracks)
    {
        const auto Row=Value && Value->Type==EJson::Object?Value->AsObject():TSharedPtr<FJsonObject>();
        FOGEntityId Entity; FString Clip,Scene,Signature;
        if (!Row || !ExactId(*Row,TEXT("entity"),Entity) || !Row->TryGetStringField(TEXT("clip"),Clip) ||
            Clip.IsEmpty() || Clip.Len()>=NAME_SIZE || !Row->TryGetStringField(TEXT("scene"),Scene) ||
            Scene.Len()>=NAME_SIZE || !Row->TryGetStringField(TEXT("source_binding"),Signature) ||
            Signature.Len()!=40 || !IsMotionDigest(Signature))
        { Error=TEXT("A saved native track is missing its exact source identity."); return false; }
        auto* Participant=Participants.FindByPredicate([&](const auto& P){return P.Binding.Character.EntityId==Entity;});
        if (!Participant || !Participant->OriginalMotion.IsEmpty() ||
            !SameText(*Row,TEXT("role"),Participant->Binding.Role.ToString()))
        { Error=TEXT("The original native track no longer belongs to one exact role."); return false; }
        auto& Original=Participant->OriginalMotion;
        Original.Clip=FName(*Clip); Original.Scene=Scene.IsEmpty()?NAME_None:FName(*Scene);
        Original.Signature=MoveTemp(Signature);
        if (Row->HasField(TEXT("measured_take")) && (!Row->TryGetStringField(TEXT("measured_take"),Original.ReferenceTake) ||
            Original.ReferenceTake.Len()!=40 || !IsMotionDigest(Original.ReferenceTake)))
        { Error=TEXT("The measured original take is malformed."); return false; }
        if (!Original.IsSet() || (!Scene.IsEmpty() && Original.Scene.IsNone()) ||
            (!Group.IsNone() && !Original.Scene.IsNone() && Original.Scene!=Group))
        { Error=TEXT("The recovered native tracks disagree on their original scene."); return false; }
        if (!Original.Scene.IsNone()) Group=Original.Scene;
    }
    return true;
}

bool FOGSystemicInteractionRuntime::WriteSessionSnapshot(const FOGWorldEvent& Event,
    const TSharedRef<FJsonObject>& Cursor,FString& Error)
{
    const bool Completed=Event.EventType==TEXT("interaction.action_completed");
    const bool Interrupted=Event.EventType==TEXT("interaction.action_interrupted");
    const bool Closed=Event.EventType==TEXT("interaction.exited");
    const bool Suspended=Event.EventType==TEXT("interaction.suspended");
    auto Record=MakeShared<FJsonObject>(); Record->SetNumberField(TEXT("schema"),1);
    Record->SetObjectField(TEXT("motion_cursor"),Cursor);
    Record->SetStringField(TEXT("session_id"),SessionId.ToString()); Record->SetStringField(TEXT("ruler_id"),RulerId.ToString());
    Record->SetStringField(TEXT("graph_id"),Graph.GraphId.ToString()); Record->SetStringField(TEXT("source_revision"),Graph.SourceRevision);
    Record->SetStringField(TEXT("source_contract_hash"),Graph.SourceContractHash);
    Record->SetStringField(TEXT("frontier_event_id"),Event.EventId.ToString());
    Record->SetStringField(TEXT("journal_sequence_exact"),LexToString(SessionJournalSequence+1));
    Record->SetStringField(TEXT("action_occurrence_exact"),LexToString(ActionOccurrence));
    Record->SetStringField(TEXT("updated_tick_exact"),LexToString(Event.WorldTick));
    Record->SetStringField(TEXT("phase"),Closed?TEXT("closed"):Suspended?TEXT("suspended"):TEXT("active"));
    Record->SetStringField(TEXT("current_node"),(Completed || Interrupted || Closed)?FString():CurrentNode.ToString());
    Record->SetStringField(TEXT("last_completed_node"),Completed?CurrentNode.ToString():LastCompletedNode.ToString());
    Record->SetNumberField(TEXT("elapsed_seconds"),(Completed || Interrupted || Closed)?0:Elapsed);
    Record->SetNumberField(TEXT("pacing"),Pacing);
    Record->SetStringField(TEXT("context"),Entry.Context.ToString()); Record->SetStringField(TEXT("context_event_id"),Entry.ContextEventId.ToString());
    Record->SetStringField(TEXT("location_id"),Entry.LocationId.ToString());
    TArray<TSharedPtr<FJsonValue>> Queued,Bindings;
    if (!Closed && !Interrupted) for (const auto Node:Sequence) Queued.Add(MakeShared<FJsonValueString>(Node.ToString()));
    Record->SetArrayField(TEXT("queue"),MoveTemp(Queued));
    for (const auto& Participant:Participants)
    {
        FOGFoundationCharacterPhysicalProjection Current=Participant.Character;
        // Suspension cannot silently upgrade this occurrence to another
        // Version, owner or location after a participant was withdrawn.
        // Only a committed consequence can legitimately update its baseline.
        if (Completed && !Characters.ProjectPhysicalState(Participant.Binding.Character,Current,Error)) return false;
        auto Binding=MakeShared<FJsonObject>(); Binding->SetStringField(TEXT("entity_id"),Current.Context.EntityId.ToString());
        Binding->SetStringField(TEXT("role"),Participant.Binding.Role.ToString());
        Binding->SetStringField(TEXT("entity_kind"),Current.EntityKind.ToString());
        Binding->SetStringField(TEXT("rig_family"),Participant.Binding.RigFamilyId.ToString());
        Binding->SetStringField(TEXT("owner_id"),Current.Context.OwnerEntityId.ToString());
        Binding->SetStringField(TEXT("manifestation_id"),Current.Context.ManifestationId.ToString());
        Binding->SetStringField(TEXT("identity_id"),Current.bHasManifestation?Current.Manifestation.IdentityId.ToString():FString());
        Binding->SetStringField(TEXT("version_id"),Current.bHasManifestation?Current.Manifestation.ActiveVersionId.ToString():FString());
        Binding->SetStringField(TEXT("location_id"),Current.bHasPresence?Current.Presence.LocationId.ToString():FString());
        Bindings.Add(MakeShared<FJsonValueObject>(Binding));
    }
    Record->SetArrayField(TEXT("participants"),MoveTemp(Bindings));
    return RetainParticipantClaims(!Closed && !Suspended,Event.EventId,Event.WorldTick,Error) &&
        WriteState(Store,SessionId,SessionKind,Event.WorldTick,Record,Error);
}
bool FOGSystemicInteractionRuntime::RestoreSavedCursor(const TSharedPtr<FJsonObject>& Record,FString& Error)
{
    FString Node,Completed,Phase; double SavedElapsed=0,SavedPacing=0;
    const TArray<TSharedPtr<FJsonValue>>* Bindings=nullptr; const TArray<TSharedPtr<FJsonValue>>* Queued=nullptr;
    if (!Record || Graph.SourceContractHash.IsEmpty() ||
        !SameText(*Record,TEXT("graph_id"),Graph.GraphId.ToString()) ||
        !SameText(*Record,TEXT("source_revision"),Graph.SourceRevision) ||
        !SameText(*Record,TEXT("source_contract_hash"),Graph.SourceContractHash) ||
        !SameText(*Record,TEXT("context"),Entry.Context.ToString()) ||
        !SameText(*Record,TEXT("context_event_id"),Entry.ContextEventId.ToString()) ||
        !SameText(*Record,TEXT("location_id"),Entry.LocationId.ToString()) ||
        !Record->TryGetStringField(TEXT("phase"),Phase) || (Phase!=TEXT("active") && Phase!=TEXT("suspended")) ||
        !ExactId(*Record,TEXT("session_id"),SessionId) || !ExactId(*Record,TEXT("frontier_event_id"),SessionFrontier) ||
        !ExactInteger(*Record,TEXT("journal_sequence_exact"),SessionJournalSequence) ||
        !ExactInteger(*Record,TEXT("action_occurrence_exact"),ActionOccurrence) || ActionOccurrence<0 ||
        !Record->TryGetStringField(TEXT("current_node"),Node) || !Record->TryGetStringField(TEXT("last_completed_node"),Completed) ||
        !Record->TryGetNumberField(TEXT("elapsed_seconds"),SavedElapsed) || !FMath::IsFinite(SavedElapsed) || SavedElapsed<0 ||
        !Record->TryGetNumberField(TEXT("pacing"),SavedPacing) || !FMath::IsFinite(SavedPacing) || SavedPacing<0 ||
        !Record->TryGetArrayField(TEXT("participants"),Bindings) || Bindings->Num()!=Participants.Num() ||
        !Record->TryGetArrayField(TEXT("queue"),Queued))
    { Error=TEXT("Recovery requires the exact original graph, context and durable action occurrence."); return false; }
    for (int32 I=0;I<Participants.Num();++I)
    {
        const auto& P=Participants[I]; const auto& Value=(*Bindings)[I];
        const auto Row=Value && Value->Type==EJson::Object?Value->AsObject():TSharedPtr<FJsonObject>();
        const auto& Character=P.Character;
        if (!Row || !SameText(*Row,TEXT("entity_id"),P.Binding.Character.EntityId.ToString()) ||
            !SameText(*Row,TEXT("role"),P.Binding.Role.ToString()) ||
            !SameText(*Row,TEXT("entity_kind"),Character.EntityKind.ToString()) ||
            !SameText(*Row,TEXT("owner_id"),Character.Context.OwnerEntityId.ToString()) ||
            !SameText(*Row,TEXT("manifestation_id"),Character.Context.ManifestationId.ToString()) ||
            !SameText(*Row,TEXT("identity_id"),Character.bHasManifestation?Character.Manifestation.IdentityId.ToString():FString()) ||
            !SameText(*Row,TEXT("location_id"),Character.bHasPresence?Character.Presence.LocationId.ToString():FString()))
        { Error=TEXT("A saved interaction role no longer has the same actual canonical participant/body context."); return false; }
    }
    CurrentNode=Node.IsEmpty()?NAME_None:FName(*Node); LastCompletedNode=Completed.IsEmpty()?NAME_None:FName(*Completed);
    const auto* Current=FindNode(CurrentNode);
    if ((!CurrentNode.IsNone() && (!Current || ActionOccurrence<1 || SavedElapsed>Current->DurationSeconds)) ||
        (!LastCompletedNode.IsNone() && !FindNode(LastCompletedNode)) || (CurrentNode.IsNone() && SavedElapsed!=0))
    { Error=TEXT("The saved interaction cursor does not belong to its exact source action."); return false; }
    Sequence.Reset(); FName Prior=CurrentNode.IsNone()?LastCompletedNode:CurrentNode;
    for (const auto& Value:*Queued)
    {
        FString Name;
        if (!Value || !Value->TryGetString(Name) || !FindNode(FName(*Name)))
        { Error=TEXT("Saved interaction queue contains an unknown source action."); return false; }
        const FName Next(*Name); const auto* Previous=FindNode(Prior);
        if ((Prior.IsNone() && Next!=Graph.StartNode) || (!Prior.IsNone() && (!Previous || !Previous->NextNodes.Contains(Next))))
        { Error=TEXT("Saved interaction queue crosses an unauthored action transition."); return false; }
        Sequence.Add(Next); Prior=Next;
    }
    Elapsed=SavedElapsed; Pacing=SavedPacing;
    return RestoreMotionCursor(*Record,Error) && RestorePerformedBodies(*Record,Phase==TEXT("suspended"),Error);
}
bool FOGSystemicInteractionRuntime::Resume(const FOGEntityId& Saved,const FOGInteractionEntry& Request,
    const FOGInteractionActionGraph& Definition,int64 Tick,FString& Error)
{
    if (bActive || bCommittingEvent || Store.IsWriteTransactionActive())
    { Error=TEXT("Finish the current native interaction before recovering another session."); return false; }
    TSharedPtr<FJsonObject> Record;
    if (!ReadSavedSession(Saved,Tick,Record,Error)) return false;
    if (const auto* Sessions=LiveSessions.Find(&Store); Sessions && Sessions->Contains(Saved))
    { Error=TEXT("The saved interaction is still owned by an actual live coordinator."); return false; }
    TGuardValue<TSharedPtr<FJsonObject>> Recovering(PendingRecovery,Record);
    return Enter(Request,Definition,Tick,Error);
}
bool FOGSystemicInteractionRuntime::Checkpoint(int64 Tick,FString& Error)
{
    if (!bActive) return true;
    if (bStagingNativePresentation) { Error=TEXT("Save waits for the current interaction placement to settle."); return false; }
    if (Tick<LastWorldTick) { Error=TEXT("An interaction checkpoint cannot move its canonical clock backward."); return false; }
    bool HandedOff=false;
    if (!ReconcileCurrentCombat(Tick,HandedOff,Error)) return false;
    if (HandedOff) return true;
    return CommitEvent(TEXT("interaction.checkpointed"),TEXT("save_boundary"),Tick,nullptr,Error);
}
bool FOGSystemicInteractionRuntime::Suspend(FName Reason,int64 Tick,FString& Error)
{
    if (!bActive) return true;
    if (bStagingNativePresentation) { Error=TEXT("Suspension waits for the current interaction placement to settle."); return false; }
    bool HandedOff=false;
    if (!ReconcileCurrentCombat(Tick,HandedOff,Error)) return false;
    if (HandedOff) return true;
    if (Tick<LastWorldTick) { Error=TEXT("Interaction suspension cannot move its canonical clock backward."); return false; }
    if (!CommitEvent(TEXT("interaction.suspended"),Reason,Tick,nullptr,Error)) return false;
    FString Warning; RestoreGameplay(Tick,Warning);
    if (!Warning.IsEmpty()) Error+=(Error.IsEmpty()?FString():TEXT(" "))+Warning;
    return Warning.IsEmpty();
}
bool FOGSystemicInteractionRuntime::InterruptCurrentAction(FName Reason,int64 Tick,FString& Error)
{
    if (CurrentNode.IsNone()) return true;
    if (!CommitEvent(TEXT("interaction.action_interrupted"),Reason,Tick,nullptr,Error)) return false;
    StopActionPresentation(); CurrentNode=NAME_None; Elapsed=0; Sequence.Reset();
    for (auto& Participant:Participants)
    { Participant.OriginalMotion={}; Participant.bRetargetOriginal=false; Participant.VerifiedVersionTransition={}; }
    return true;
}

bool FOGSystemicInteractionRuntime::AbandonSavedSession(const FOGEntityId& Saved,int64 Tick,FString& Error)
{
    if (!IsInGameThread() || bActive || bCommittingEvent || Store.IsWriteTransactionActive())
    { Error=TEXT("Saved interaction abandonment requires its own settled canonical transaction."); return false; }
    if (const auto* Sessions=LiveSessions.Find(&Store); Sessions && Sessions->Contains(Saved))
    { Error=TEXT("Exit this interaction through its actual live coordinator."); return false; }
    if (!Store.BeginTransaction(Error)) return false;
    auto Abort=[&](){FString Ignored; Store.RollbackTransaction(Ignored); return false;};
    TSharedPtr<FJsonObject> Record;
    if (!ReadSavedSession(Saved,Tick,Record,Error)) return Abort();
    FString Phase;
    if (!Record->TryGetStringField(TEXT("phase"),Phase)) return Abort();
    if (Phase==TEXT("closed")) { if (!Store.CommitTransaction(Error)) return Abort(); return true; }
    int64 Sequence=-1;
    if ((Phase!=TEXT("active") && Phase!=TEXT("suspended")) ||
        !ExactInteger(*Record,TEXT("journal_sequence_exact"),Sequence) || Sequence==MAX_int64)
    { Error=TEXT("The saved interaction is not an open canonical session."); return Abort(); }
    const TArray<TSharedPtr<FJsonValue>>* ParticipantsJson=nullptr;
    if (!Record->TryGetArrayField(TEXT("participants"),ParticipantsJson)) return Abort();
    FOGWorldEvent Event; Event.EventId=SessionEventId(Saved,Sequence+1); Event.EventType=TEXT("interaction.exited");
    Event.WorldTick=Tick; Event.PrimaryEntity=RulerId;
    auto Payload=MakeShared<FJsonObject>(); Payload->SetStringField(TEXT("session_id"),Saved.ToString());
    Payload->SetStringField(TEXT("reason"),TEXT("saved_session_abandoned"));
    Payload->SetStringField(TEXT("journal_sequence_exact"),LexToString(Sequence+1));
    Payload->SetArrayField(TEXT("participants"),*ParticipantsJson);
    FString Graph; Record->TryGetStringField(TEXT("graph_id"),Graph); Payload->SetStringField(TEXT("graph_id"),Graph);
    for (const TCHAR* Key:{TEXT("source_contract_hash"),TEXT("context"),TEXT("context_event_id"),TEXT("location_id")})
    { FString Value; Record->TryGetStringField(Key,Value); Payload->SetStringField(Key,Value); }
    if (!FJsonSerializer::Serialize(Payload,TJsonWriterFactory<>::Create(&Event.PayloadJson))) return Abort();
    for (const auto& Value:*ParticipantsJson)
    {
        FOGEntityId Entity;
        if (!Value || Value->Type!=EJson::Object || !ExactId(*Value->AsObject(),TEXT("entity_id"),Entity)) return Abort();
        Event.RelatedEntities.AddUnique(Entity);
        const auto Claim=StableInteractionId(TEXT("interaction.participant|")+Entity.ToString());
        bool Found=false; FName Kind; FString Json; int64 Revision=0; TSharedPtr<FJsonObject> State;
        if (!Store.TryReadEntity(Claim,Found,Kind,Json,Revision,Error)) return Abort();
        if (!Found) continue;
        if (Kind!=ClaimKind || !ParseState(Json,State,Error)) return Abort();
        if (!SameText(*State,TEXT("session_id"),Saved.ToString())) continue;
        State->SetBoolField(TEXT("active"),false); State->SetStringField(TEXT("receipt_id"),Event.EventId.ToString());
        if (!WriteState(Store,Claim,ClaimKind,Tick,State,Error)) return Abort();
    }
    Record->SetStringField(TEXT("phase"),TEXT("closed")); Record->SetStringField(TEXT("current_node"),FString());
    Record->RemoveField(TEXT("motion_cursor"));
    Record->SetNumberField(TEXT("elapsed_seconds"),0); Record->SetArrayField(TEXT("queue"),{});
    Record->SetStringField(TEXT("frontier_event_id"),Event.EventId.ToString());
    Record->SetStringField(TEXT("journal_sequence_exact"),LexToString(Sequence+1));
    Record->SetStringField(TEXT("updated_tick_exact"),LexToString(Tick));
    if (!Store.AppendWorldEvent(Event,Error) || !WriteState(Store,Saved,SessionKind,Tick,Record,Error) ||
        !FOGIndividualAutonomyService(Store).ObserveReceipt(Event.EventId,Tick,Error,BoundPackageHost) ||
        !Store.CommitTransaction(Error)) return Abort();
    return true;
}
