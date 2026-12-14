#include "Runtime/OGGameCoreSubsystem.h"
#include "Combat/OGNativeBattlefieldSubsystem.h"
#include "Combat/OGNativeWorldProjectileSubsystem.h"
#include "Combat/OGNativeCombatMechanism.h"
#include "Combat/OGCombatActionJournal.h"
#include "Combat/OGCanonicalRecurrenceEvidence.h"
#include "Progression/OGGrandCompetition.h"
#include "../Progression/OGPreparedVersionTransition.h"
#include "Runtime/OGGate12RulerSessionSubsystem.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "Combat/OGNativeEncounterDefinition.h"
#include "Combat/OGCanonicalCombatOperations.h"
#include "Combat/OGNativeTurnAgentComponent.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "Combat/OGCanonicalCombatActorBindingComponent.h"
#include "Combat/OGWorldAbilityExecutionComponent.h"
#include "Characters/OGCharacterGameplayDefinition.h"
#include "Characters/OGCharacterEffectiveKit.h"
#include "Dom/JsonObject.h"
#include "Misc/Base64.h"
#include "Misc/LexFromString.h"
#include "Misc/SecureHash.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "Serialization/MemoryReader.h"
#include "Serialization/MemoryWriter.h"
#include "Serialization/ObjectAndNameAsStringProxyArchive.h"
#include "UObject/SoftObjectPath.h"
#include "World/OGDomainPowerExecution.h"
#include "Interaction/OGSystemicInteractionRuntime.h"

namespace
{
bool ReadEncounterRecoveryId(const FJsonObject& O,const TCHAR* Key,FOGEntityId& Out)
{
    FString S; FGuid Id;
    if (!O.TryGetStringField(Key,S) || !FGuid::Parse(S,Id) || !Id.IsValid()) return false;
    Out=FOGEntityId(Id); return true;
}

bool ReceiptDeclaresCombatRoot(FName EventType)
{
    return EventType==TEXT("combat.turn_action_resolved") || EventType==TEXT("combat.ruler_command") ||
        EventType==TEXT("combat.world_cast_started");
}

bool IsEncounterCombatReceipt(FName EventType)
{
    return ReceiptDeclaresCombatRoot(EventType) || EventType==TEXT("combat.encounter_started") || EventType==TEXT("combat.native_fields_observed") ||
        EventType==TEXT("combat.earned_kits_admitted") ||
        EventType==TEXT("combat.world_projectile_launched") || EventType==TEXT("combat.world_projectile_contact") || EventType==TEXT("combat.world_projectile_retired") ||
        EventType==TEXT("combat.world_mode_changed") || EventType==TEXT("combat.world_impact_resolved") ||
        EventType==TEXT("combat.world_cast_cancelled") || (EventType==TEXT("combat.world_clock_advanced") || EventType==TEXT("combat.world_party_configured") || EventType==TEXT("combat.world_party_switched") || EventType==TEXT("combat.world_withdrawal_changed"));
}

bool ReadVerifiedEncounterCheckpointReceipt(IOGWorldStore& Store,const FOGEntityId& Ruler,
    const FOGEntityId& BattleId,const FOGEntityId& Receipt,int64 CheckpointTick,
    EOGTurnBattleStatus ExpectedStatus,FOGWorldEvent& Committed,FString& Error)
{
    bool Found=false;
    if (!Store.TryReadWorldEvent(Receipt,Found,Committed,Error)) return false;
    TSharedPtr<FJsonObject> ActionPayload; FOGEntityId ReceiptBattle;
    if (!Found || !IsEncounterCombatReceipt(Committed.EventType) || Committed.PrimaryEntity!=Ruler || !Committed.RelatedEntities.Contains(BattleId) ||
        Committed.WorldTick<0 || Committed.WorldTick>CheckpointTick ||
        !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Committed.PayloadJson),ActionPayload) ||
        !ActionPayload || !ReadEncounterRecoveryId(*ActionPayload,TEXT("battle_id"),ReceiptBattle) || ReceiptBattle!=BattleId)
    { Error=TEXT("Encounter checkpoint no longer matches its committed combat event."); return false; }
    double CommittedStatus=0;
    if (!ActionPayload->TryGetNumberField(TEXT("battle_status_after"),CommittedStatus) ||
        CommittedStatus!=static_cast<uint8>(ExpectedStatus))
    { Error=TEXT("Encounter recovery status contradicts the committed battle outcome."); return false; }
    return true;
}

bool VerifyCommittedWorldCastProjection(const FOGTurnBattle& Battle,const FOGWorldEvent& Committed,FString& Error)
{
    const auto Invalid=[&](){Error=TEXT("Recovered World casts differ from the committed encounter receipt."); return false;};
    TSharedPtr<FJsonObject> Payload;
    if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Committed.PayloadJson),Payload) || !Payload) return Invalid();
    // Independent deliveries can remain paused during Turn actions. Their
    // current projection belongs to every latest combat receipt, not only a
    // receipt that advances or changes the World cast runtime.
    TArray<FOGWorldProjectileView> Projectiles; Battle.GetWorldProjectiles(Projectiles);
    const auto InvalidProjectile=[&](){Error=TEXT("Recovered independent projectiles differ from the exact committed encounter projection."); return false;};
    if (!Payload->HasField(TEXT("active_world_projectiles")))
    { if (!Projectiles.IsEmpty()) return InvalidProjectile(); }
    else
    {
        const TArray<TSharedPtr<FJsonValue>>* Flights=nullptr; TSet<FOGEntityId> SeenFlights;
        if (!Payload->TryGetArrayField(TEXT("active_world_projectiles"),Flights) || !Flights || Flights->Num()!=Projectiles.Num()) return InvalidProjectile();
        const auto VectorMatches=[](const FJsonObject& Row,const TCHAR* Key,const FVector& Vector)
        {
            const TArray<TSharedPtr<FJsonValue>>* Values=nullptr;
            if (!Row.TryGetArrayField(Key,Values) || !Values || Values->Num()!=3) return false;
            double Axis[3];
            for (int32 I=0;I<3;++I)
                if (!(*Values)[I] || !(*Values)[I]->TryGetNumber(Axis[I]) || !FMath::IsFinite(Axis[I])) return false;
            return FVector(Axis[0],Axis[1],Axis[2])==Vector;
        };
        for (const auto& Value:*Flights)
        {
            const auto Row=Value && Value->Type==EJson::Object?Value->AsObject():TSharedPtr<FJsonObject>();
            FOGEntityId Id,Cast,Source; FOGWorldProjectileView P;
            FString Skill,Version,Key,Launched,Expires,Sequence; double Step=-1;
            if (!Row || !ReadEncounterRecoveryId(*Row,TEXT("projectile_id"),Id) || SeenFlights.Contains(Id) ||
                !Battle.ReadWorldProjectile(Id,P) || !ReadEncounterRecoveryId(*Row,TEXT("cast_id"),Cast) || Cast!=P.CastId ||
                !ReadEncounterRecoveryId(*Row,TEXT("source_unit_id"),Source) || Source!=P.SourceUnitId ||
                !Row->TryGetStringField(TEXT("skill_id"),Skill) || Skill!=P.SkillId.ToString() ||
                !Row->TryGetStringField(TEXT("accepted_version_id"),Version) || Version!=P.AcceptedVersion.ToString() ||
                !Row->TryGetStringField(TEXT("accepted_native_ability_key"),Key) || Key!=P.AcceptedAbilityKey ||
                !Row->TryGetNumberField(TEXT("step_index"),Step) || Step!=P.StepIndex ||
                !Row->TryGetStringField(TEXT("launched_at_ms_exact"),Launched) || Launched!=LexToString(P.LaunchedAtMilliseconds) ||
                !Row->TryGetStringField(TEXT("expires_at_ms_exact"),Expires) || Expires!=LexToString(P.ExpiresAtMilliseconds) ||
                !Row->TryGetStringField(TEXT("launch_sequence_exact"),Sequence) || Sequence!=LexToString(P.LaunchSequence) ||
                !VectorMatches(*Row,TEXT("launch_origin"),P.LaunchOrigin) || !VectorMatches(*Row,TEXT("launch_direction"),P.LaunchDirection))
                return InvalidProjectile();
            SeenFlights.Add(Id);
        }
    }
    if (!Committed.EventType.ToString().StartsWith(TEXT("combat.world_")) && Committed.EventType!=TEXT("combat.native_fields_observed") &&
        Committed.EventType!=TEXT("combat.earned_kits_admitted")) return true;
    if (!Payload->HasField(TEXT("active_world_casts"))) return true;
    TArray<FOGWorldAbilityCastView> Active;
    Battle.GetWorldCasts(Active);
    const TArray<TSharedPtr<FJsonValue>>* Rows=nullptr;
    if (!Payload->TryGetArrayField(TEXT("active_world_casts"),Rows) || !Rows || Rows->Num()!=Active.Num()) return Invalid();
    TSet<FOGEntityId> Seen;
    for (const auto& Value:*Rows)
    {
        const auto Row=Value && Value->Type==EJson::Object?Value->AsObject():TSharedPtr<FJsonObject>();
        FOGEntityId CastId,Source;
        FString Skill,Started,Ends;
        double Steps=-1;
        bool Paid=false;
        FOGWorldAbilityCastView View;
        if (!Row || !ReadEncounterRecoveryId(*Row,TEXT("cast_id"),CastId) || Seen.Contains(CastId) ||
            !Battle.ReadWorldCast(CastId,View) || !ReadEncounterRecoveryId(*Row,TEXT("source_unit_id"),Source) ||
            Source!=View.SourceUnitId || !Row->TryGetStringField(TEXT("skill_id"),Skill) || Skill!=View.SkillId.ToString() ||
            !Row->TryGetStringField(TEXT("started_ms_exact"),Started) || Started!=LexToString(View.StartedAtMilliseconds) ||
            !Row->TryGetStringField(TEXT("ends_ms_exact"),Ends) || Ends!=LexToString(View.EndsAtMilliseconds) ||
            !Row->HasTypedField<EJson::Number>(TEXT("completed_steps")) ||
            !Row->TryGetNumberField(TEXT("completed_steps"),Steps) || Steps!=View.CompletedSteps ||
            !Row->HasTypedField<EJson::Boolean>(TEXT("costs_paid")) ||
            !Row->TryGetBoolField(TEXT("costs_paid"),Paid) || Paid!=View.bCostsPaid) return Invalid();
        Seen.Add(CastId);
    }
    return true;
}

bool ValidateCommittedActionHistory(IOGWorldStore& Store,const FOGEntityId& Ruler,
    const FOGEntityId& Battle,const FOGWorldEvent& Latest,const TSet<FOGEntityId>& Saved,
    const FOGTurnBattle& Candidate,TMap<FOGEntityId,int32>& VersionHistory,FString& Error)
{
    const auto Opening=FOGCombatActionJournal::EncounterOpeningReceiptId(Battle);
    auto Invalid=[&]()
    { Error=TEXT("Encounter replay guard contradicts its committed battle action receipts."); return false; };
    TSet<FOGEntityId> LedgerActions;
    const auto AddAction=[&](const FJsonObject& Payload)
    {
        FOGEntityId Action;
        if (!ReadEncounterRecoveryId(Payload,TEXT("action_id"),Action) || LedgerActions.Contains(Action))
            return false;
        LedgerActions.Add(Action);
        return true;
    };
    const auto AddReceiptActions=[&](const FOGWorldEvent& Event,const FJsonObject& Payload)
    {
        // Impact/cancel receipts may echo the original cast ID. Only
        // declarations and executed reactions accept new action IDs.
        if (ReceiptDeclaresCombatRoot(Event.EventType) && !AddAction(Payload)) return false;
        if (!Payload.HasField(TEXT("native_reactions"))) return true;
        const TArray<TSharedPtr<FJsonValue>>* Rows=nullptr;
        if (!Payload.TryGetArrayField(TEXT("native_reactions"),Rows) || !Rows) return false;
        for (const auto& Value:*Rows)
        {
            const auto Row=Value && Value->Type==EJson::Object?Value->AsObject():TSharedPtr<FJsonObject>();
            bool Executed=false;
            if (!Row || !Row->HasTypedField<EJson::Boolean>(TEXT("executed")) ||
                !Row->TryGetBoolField(TEXT("executed"),Executed) || (Executed && !AddAction(*Row))) return false;
        }
        return true;
    };
    const auto SameActions=[&]()
    {
        if (LedgerActions.Num()!=Saved.Num()) return Invalid();
        for (const auto& Id:Saved) if (!LedgerActions.Contains(Id)) return Invalid();
        return true;
    };
    FOGWorldEvent Root; bool bFound=false;
    if (!Store.TryReadWorldEvent(Opening,bFound,Root,Error)) return false;
    TSharedPtr<FJsonObject> OpeningPayload;
    if (!bFound || Root.EventId!=Opening || Root.EventType!=TEXT("combat.encounter_started") ||
        !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Root.PayloadJson),OpeningPayload) ||
        !OpeningPayload.IsValid()) return Invalid();

    if (OpeningPayload->HasField(TEXT("combat_receipt_chain_version")))
    {
        struct FTerminalSource { FOGEntityId Source; FOGContentId Skill; };
        TMap<FOGEntityId,FTerminalSource> UnmatchedTerminals;
        TSet<FOGEntityId> TerminalIds;
        const auto ReadTerminals=[&](const FOGWorldEvent& Event,const FJsonObject& Payload)
        {
            if (!Payload.HasField(TEXT("world_cast_terminals"))) return true;
            const TArray<TSharedPtr<FJsonValue>>* Rows=nullptr;
            if (!Event.EventType.ToString().StartsWith(TEXT("combat.world_")) ||
                !Payload.TryGetArrayField(TEXT("world_cast_terminals"),Rows) || !Rows || Rows->IsEmpty()) return false;
            int64 PreviousSequence=-1;
            for (const auto& Value:*Rows)
            {
                const auto Row=Value && Value->Type==EJson::Object?Value->AsObject():TSharedPtr<FJsonObject>();
                FOGEntityId Cast,Source; FString SkillText,SequenceText; int64 Sequence=-1;
                bool Completed=false,Cancelled=false;
                if (!Row || !ReadEncounterRecoveryId(*Row,TEXT("world_terminal_cast_id"),Cast) ||
                    !ReadEncounterRecoveryId(*Row,TEXT("source_id"),Source) || !Event.RelatedEntities.Contains(Source) ||
                    !Row->TryGetStringField(TEXT("skill_id"),SkillText) ||
                    !Row->TryGetStringField(TEXT("sequence_exact"),SequenceText) ||
                    !LexTryParseString(Sequence,*SequenceText) || SequenceText!=LexToString(Sequence) ||
                    Sequence<=PreviousSequence || TerminalIds.Contains(Cast)) return false;
                Row->TryGetBoolField(TEXT("world_action_complete"),Completed);
                Row->TryGetBoolField(TEXT("world_cast_cancelled"),Cancelled);
                const FOGContentId Skill(SkillText);
                if (Completed==Cancelled || !Skill.IsValid()) return false;
                TerminalIds.Add(Cast);
                UnmatchedTerminals.Add(Cast,FTerminalSource{Source,Skill});
                PreviousSequence=Sequence;
            }
            return true;
        };
        FOGWorldEvent Current=Latest;
        TSet<FOGEntityId> Visited;
        for (;;)
        {
            double Version=0;
            FOGEntityId CurrentBattle;
            TSharedPtr<FJsonObject> Payload;
            if (!Current.EventId.IsValid() || Visited.Contains(Current.EventId) || Current.WorldTick<0 ||
                !IsEncounterCombatReceipt(Current.EventType) || Current.PrimaryEntity!=Ruler ||
                !Current.RelatedEntities.Contains(Battle) ||
                !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Current.PayloadJson),Payload) ||
                !Payload.IsValid() || !ReadEncounterRecoveryId(*Payload,TEXT("battle_id"),CurrentBattle) ||
                CurrentBattle!=Battle || !Payload->HasTypedField<EJson::Number>(TEXT("combat_receipt_chain_version")) ||
                !Payload->TryGetNumberField(TEXT("combat_receipt_chain_version"),Version) || Version!=1 ||
                !AddReceiptActions(Current,*Payload) || !ReadTerminals(Current,*Payload)) return Invalid();
            if (Payload->HasField(TEXT("version_transition")) &&
                !FOGPreparedVersionTransition::VerifyHistoricalEdge(Store,Candidate,Current,*Payload,VersionHistory,Error))
                return false;
            if (Current.EventType==TEXT("combat.world_cast_started"))
            {
                FOGEntityId Cast;
                if (!ReadEncounterRecoveryId(*Payload,TEXT("action_id"),Cast)) return Invalid();
                if (const auto* Expected=UnmatchedTerminals.Find(Cast))
                {
                    FOGEntityId Source; FString SkillText;
                    if (!ReadEncounterRecoveryId(*Payload,TEXT("source_unit_id"),Source) || Expected->Source!=Source ||
                        !Payload->TryGetStringField(TEXT("skill_id"),SkillText) || Expected->Skill!=FOGContentId(SkillText))
                        return Invalid();
                    UnmatchedTerminals.Remove(Cast);
                }
            }
            Visited.Add(Current.EventId);
            if (Current.EventId==Opening)
            {
                if (Current.EventType!=TEXT("combat.encounter_started") ||
                    Payload->HasField(TEXT("previous_combat_receipt_id"))) return Invalid();
                if (!UnmatchedTerminals.IsEmpty() || !VersionHistory.IsEmpty()) return Invalid();
                return SameActions();
            }
            FOGEntityId PreviousId;
            FOGWorldEvent Previous;
            if (Current.EventType==TEXT("combat.encounter_started") ||
                !ReadEncounterRecoveryId(*Payload,TEXT("previous_combat_receipt_id"),PreviousId)) return Invalid();
            if (!Store.TryReadWorldEvent(PreviousId,bFound,Previous,Error)) return false;
            if (!bFound || Previous.EventId!=PreviousId || Previous.WorldTick>Current.WorldTick) return Invalid();
            Current=MoveTemp(Previous);
        }
    }

    // Old openings have no exact sequence links; retain the earlier compatible
    // audit, but do not claim a same-tick predecessor proof for those saves.
    if (!VersionHistory.IsEmpty()) return Invalid();
    bool HasOpening=false,HasLatest=false;
    FOGWorldEventCursor Cursor;
    do
    {
        TArray<FOGWorldEvent> Page; FOGWorldEventCursor Next;
        if (!Store.ListWorldEventsPage(Battle,NAME_None,false,128,Cursor,Page,Next,Error)) return false;
        for (const auto& Event:Page)
        {
            if (!IsEncounterCombatReceipt(Event.EventType) || Event.PrimaryEntity!=Ruler ||
                !Event.RelatedEntities.Contains(Battle)) continue;
            TSharedPtr<FJsonObject> Payload; FOGEntityId EventBattle;
            if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Event.PayloadJson),Payload) ||
                !Payload || !ReadEncounterRecoveryId(*Payload,TEXT("battle_id"),EventBattle)) return Invalid();
            if (EventBattle!=Battle) continue;
            if (Event.WorldTick<0 || Event.WorldTick>Latest.WorldTick) return Invalid();
            HasOpening|=Event.EventId==Opening; HasLatest|=Event.EventId==Latest.EventId;
            if (!AddReceiptActions(Event,*Payload)) return Invalid();
        }
        if (Next.EventId.IsValid() && Cursor.EventId.IsValid() &&
            (Next.WorldTick>Cursor.WorldTick ||
             (Next.WorldTick==Cursor.WorldTick && !(Next.EventId.ToString()<Cursor.EventId.ToString())))) return Invalid();
        Cursor=Next;
    } while (Cursor.EventId.IsValid());
    return HasOpening && HasLatest ? SameActions() : Invalid();
}

constexpr int32 MaximumRecoveryRuntimeCharacters=24*1024*1024;
constexpr int32 MaximumRecoveryRankCharacters=1024*1024;
constexpr int32 MaximumRecoveryPhysicalCharacters=8*1024*1024;

bool EncodeRecoveryBase64(const TArray<uint8>& Bytes,int32 MaximumCharacters,FString& Out)
{
    const int64 EncodedLength=4*((static_cast<int64>(Bytes.Num())+2)/3);
    if (EncodedLength>MaximumCharacters) return false;
    Out=FBase64::Encode(Bytes);
    return Out.Len()==EncodedLength;
}

bool MatchesSavedPhysicalBodySource(const AActor& Actor,const FOGCombatBodyCheckpoint& Body)
{
    const auto* Character=Cast<ACharacter>(&Actor);
    const bool bHasCharacterMovement=Character && Character->GetCharacterMovement()!=nullptr;
    return Body.bCharacterMovement==bHasCharacterMovement &&
        (Body.SourceActorClassPath.IsEmpty() || Body.SourceActorClassPath==Actor.GetClass()->GetPathName());
}
bool VerifyPhysicalRecoveryCheckpoint(const FOGTurnBattle& Candidate,
    const FOGWorldEncounterPresentationCheckpoint& Physical,bool bRequiresSources,FString& Error)
{
    TSet<FOGEntityId> Bodies,PhysicalCasts,CastIds;
    for (const auto& Body:Physical.Bodies)
    {
        if (!Candidate.GetState().Units.ContainsByPredicate([&](const auto& U){return U.UnitEntityId==Body.UnitId;}) ||
            (bRequiresSources && Body.SourceActorClassPath.IsEmpty()) ||
            Bodies.Contains(Body.UnitId) || Body.Transform.ContainsNaN() || !Body.Transform.GetRotation().IsNormalized() ||
            Body.Velocity.ContainsNaN() || (Body.bCharacterMovement && Body.MovementMode>=MOVE_MAX))
        { Error=TEXT("Encounter physical body checkpoint is inconsistent."); return false; }
        Bodies.Add(Body.UnitId);
    }
    TArray<FOGWorldAbilityCastView> Casts;
    Candidate.GetWorldCasts(Casts);
    for (const auto& Cast:Casts) CastIds.Add(Cast.CastId);
    for (const auto& Cast:Physical.Casts)
    {
        if (PhysicalCasts.Contains(Cast.CastId) || !CastIds.Contains(Cast.CastId))
        { Error=TEXT("Encounter physical cast checkpoint is inconsistent."); return false; }
        PhysicalCasts.Add(Cast.CastId);
    }
    if (PhysicalCasts.Num()!=CastIds.Num())
    { Error=TEXT("Accepted cast physical checkpoint is missing."); return false; }
    TArray<FOGWorldProjectileView> Projectiles; Candidate.GetWorldProjectiles(Projectiles);
    if (Projectiles.Num()!=Physical.IndependentProjectiles.Num())
    { Error=TEXT("Every accepted independent projectile requires its exact retained physical checkpoint."); return false; }
    TSet<FOGEntityId> ProjectileIds; TSet<int64> ObservationOrders;
    for (const auto& Saved:Physical.IndependentProjectiles)
    {
        if (ProjectileIds.Contains(Saved.Projectile.ProjectileId) ||
            !UOGNativeWorldProjectileSubsystem::ValidateCheckpoint(Candidate,Saved,Error) ||
            (Saved.ObservationOrdinal>=0 && ObservationOrders.Contains(Saved.ObservationOrdinal)))
        { if (Error.IsEmpty()) Error=TEXT("Independent projectile recovery repeats or contradicts its actual flight/contact evidence."); return false; }
        ProjectileIds.Add(Saved.Projectile.ProjectileId);
        if (Saved.ObservationOrdinal>=0) ObservationOrders.Add(Saved.ObservationOrdinal);
        const auto* Cast=Physical.Casts.FindByPredicate([&](const auto& Row){return Row.CastId==Saved.Projectile.CastId;});
        if (Cast && Cast->Projectiles.ContainsByPredicate([&](const auto& Row){return Row.StepIndex==Saved.Projectile.StepIndex;}))
        { Error=TEXT("An independent flight cannot also recover as a cast-bound projectile."); return false; }
    }
    return true;
}

bool ReadCanonicalEncounterOpening(IOGWorldStore& Store,const FOGEntityId& Ruler,
    const FOGEntityId& Battle,const FOGEntityId& OpeningId,int64 LatestTick,
    FOGContentId& Definition,FString& Error)
{
    Definition=FOGContentId();
    bool Found=false; FOGWorldEvent Opening; FOGEntityId OpeningBattle;
    TSharedPtr<FJsonObject> Payload;
    if (OpeningId!=FOGCombatActionJournal::EncounterOpeningReceiptId(Battle))
    { Error=TEXT("Encounter recovery points to another battle's opening."); return false; }
    if (!Store.TryReadWorldEvent(OpeningId,Found,Opening,Error)) return false;
    if (!Found || Opening.EventType!=TEXT("combat.encounter_started") ||
        Opening.PrimaryEntity!=Ruler || !Opening.RelatedEntities.Contains(Battle) ||
        Opening.WorldTick<0 || Opening.WorldTick>LatestTick ||
        !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Opening.PayloadJson),Payload) ||
        !Payload || !ReadEncounterRecoveryId(*Payload,TEXT("battle_id"),OpeningBattle) || OpeningBattle!=Battle)
    { Error=TEXT("Encounter recovery has no matching earlier canonical opening."); return false; }
    if (!OGCanonicalRecurrence::VerifyOpening(Store,Opening,Payload,Battle,Error)) return false;
    if (Payload->HasField(TEXT("encounter_definition_id")))
    {
        FString Id;
        if (!Payload->TryGetStringField(TEXT("encounter_definition_id"),Id) || !FOGContentId(Id).IsValid())
        { Error=TEXT("Canonical opening contains an invalid encounter definition."); return false; }
        Definition=FOGContentId(Id);
    }
    return true;
}
}
bool UOGGameCoreSubsystem::VerifyAuthoredPhaseSponsorFrontier(const FAuthoredPhaseRequest& Request,FString& Error) const
{
    if (!WorldStore || !WorldStore->IsWriteTransactionActive() || !ActiveCombatRulerId.IsValid())
    { Error=TEXT("Authored phase sponsorship requires the canonical write frontier."); return false; }
    bool Found=false;
    FName Kind;
    FString Json;
    int64 Revision=0;
    if (!WorldStore->TryReadEntity(FOGCombatActionJournal::EncounterRecoveryRecordId(ActiveCombatRulerId),
        Found,Kind,Json,Revision,Error)) return false;
    TSharedPtr<FJsonObject> Record;
    FString Schema,State;
    FOGEntityId Owner,Battle,Receipt;
    // Both supported and provider-required live encounters have the same
    // canonical frontier record. A stale local subsystem cannot claim or
    // commit a phase over a newer encounter receipt, even with its old image.
    if (!Found || Kind!=TEXT("native_encounter_recovery") ||
        !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json),Record) || !Record ||
        !Record->TryGetStringField(TEXT("schema"),Schema) || Schema!=TEXT("noworld.native_encounter_recovery.v1") ||
        !Record->TryGetStringField(TEXT("state"),State) || (State!=TEXT("available") && State!=TEXT("provider_required")) ||
        !ReadEncounterRecoveryId(*Record,TEXT("ruler_id"),Owner) || Owner!=ActiveCombatRulerId ||
        !ReadEncounterRecoveryId(*Record,TEXT("battle_id"),Battle) || Battle!=Request.Battle ||
        !ReadEncounterRecoveryId(*Record,TEXT("receipt_id"),Receipt) || Receipt!=LastNativeBattleReceipt ||
        !IsNativeBoundaryReceiptSuccessor(ActiveCombatRulerId,Request.Battle,Request.Receipt,Receipt,Error))
    { Error=TEXT("Canonical encounter advanced past the authored phase sponsor."); return false; }
    return true;
}

namespace
{
struct FRetainedInteractionBodyControl
{
    FOGEntityId Session;
    FOGEntityId Participant;
    FString ActorClass;
    bool bMovement=false;
    uint8 Movement=0;
    uint8 CustomMovement=0;
    bool bHidden=false;
    bool Hidden=false;
};
struct FRetainedInteractionHandoff
{
    FOGTurnBattleState State;
    TArray<FOGEntityId> Sessions;
    TArray<FRetainedInteractionBodyControl> Bodies;
};

bool ReadInteractionHandoff(const FJsonObject& Marker,const FOGEntityId& Ruler,
    const FOGEntityId& Battle,const FOGEntityId& Receipt,int64 ReceiptTick,EOGTurnBattleStatus Status,
    const FOGTurnBattleState* Expected,FRetainedInteractionHandoff& Out,FString& Error)
{
    Out={}; FString Schema,Tick,Runtime; FOGEntityId SavedRuler,SavedBattle,SavedReceipt; int64 At=-1;
    const TArray<TSharedPtr<FJsonValue>>* Sessions=nullptr;
    const TArray<TSharedPtr<FJsonValue>>* Bodies=nullptr;
    if (!Marker.TryGetStringField(TEXT("schema"),Schema) || Schema!=TEXT("noworld.interaction_combat_handoff.v1") ||
        !ReadEncounterRecoveryId(Marker,TEXT("ruler_id"),SavedRuler) || SavedRuler!=Ruler ||
        !ReadEncounterRecoveryId(Marker,TEXT("battle_id"),SavedBattle) || SavedBattle!=Battle ||
        !ReadEncounterRecoveryId(Marker,TEXT("receipt_id"),SavedReceipt) || SavedReceipt!=Receipt ||
        !Marker.TryGetStringField(TEXT("world_tick_exact"),Tick) || !LexTryParseString(At,*Tick) ||
        At<0 || Tick!=LexToString(At) || At!=ReceiptTick ||
        !Marker.TryGetArrayField(TEXT("session_ids"),Sessions) || !Sessions || Sessions->IsEmpty() ||
        !Marker.TryGetArrayField(TEXT("body_controls"),Bodies) || !Bodies ||
        !Marker.TryGetStringField(TEXT("battle_state_base64"),Runtime) || Runtime.IsEmpty() ||
        Runtime.Len()>MaximumRecoveryRuntimeCharacters)
    { Error=TEXT("The pending interaction handoff lacks its exact canonical battle, receipt and source sessions."); return false; }
    TArray<uint8> Bytes;
    if (!FBase64::Decode(Runtime,Bytes))
    { Error=TEXT("The pending interaction handoff has no readable admitted battle snapshot."); return false; }
    FMemoryReader Memory(Bytes,true); FObjectAndNameAsStringProxyArchive Archive(Memory,false);
    FOGTurnBattleState::StaticStruct()->SerializeItem(Archive,&Out.State,nullptr);
    if (Archive.IsError() || Memory.Tell()!=Memory.TotalSize() || Out.State.BattleId!=Battle || Out.State.Status!=Status ||
        (Expected && !FOGTurnBattleState::StaticStruct()->CompareScriptStruct(&Out.State,Expected,0)))
    { Error=TEXT("The pending interaction handoff differs from its original accepted battle state."); return false; }
    TSet<FOGEntityId> Participants,SeenSessions,SeenBodies;
    for (const auto& Unit:Out.State.Units)
    {
        if (!Unit.UnitEntityId.IsValid() || Participants.Contains(Unit.UnitEntityId))
        { Error=TEXT("The handoff battle snapshot has invalid or duplicate participants."); return false; }
        Participants.Add(Unit.UnitEntityId);
    }
    for (const auto& Value:*Sessions)
    {
        FString Text; FGuid Id;
        if (!Value || !Value->TryGetString(Text) || !FGuid::ParseExact(Text,EGuidFormats::DigitsWithHyphensLower,Id) ||
            !Id.IsValid() || SeenSessions.Contains(FOGEntityId(Id)))
        { Error=TEXT("The handoff's retained session list is invalid or duplicated."); return false; }
        SeenSessions.Add(FOGEntityId(Id)); Out.Sessions.Add(FOGEntityId(Id));
    }
    for (const auto& Value:*Bodies)
    {
        const TSharedPtr<FJsonObject>* Row=nullptr; FRetainedInteractionBodyControl Body;
        double Movement=-1,Custom=-1;
        if (!Value || !Value->TryGetObject(Row) || !Row || !Row->IsValid() ||
            !ReadEncounterRecoveryId(**Row,TEXT("session_id"),Body.Session) || !SeenSessions.Contains(Body.Session) ||
            !ReadEncounterRecoveryId(**Row,TEXT("participant_id"),Body.Participant) || SeenBodies.Contains(Body.Participant) ||
            !(*Row)->TryGetStringField(TEXT("source_actor_class"),Body.ActorClass) || !FSoftObjectPath(Body.ActorClass).IsValid() ||
            !(*Row)->TryGetBoolField(TEXT("restore_movement"),Body.bMovement) ||
            !(*Row)->TryGetNumberField(TEXT("movement_mode"),Movement) || !FMath::IsFinite(Movement) ||
            Movement<0 || Movement>=MOVE_MAX || FMath::TruncToDouble(Movement)!=Movement ||
            !(*Row)->TryGetNumberField(TEXT("custom_movement_mode"),Custom) || !FMath::IsFinite(Custom) ||
            Custom<0 || Custom>MAX_uint8 || FMath::TruncToDouble(Custom)!=Custom ||
            !(*Row)->TryGetBoolField(TEXT("restore_hidden"),Body.bHidden) ||
            !(*Row)->TryGetBoolField(TEXT("hidden"),Body.Hidden) || (!Body.bMovement && !Body.bHidden))
        { Error=TEXT("The handoff's actual body-control restoration witness is inconsistent."); return false; }
        const auto* Unit=Out.State.Units.FindByPredicate([&](const auto& Candidate){return Candidate.UnitEntityId==Body.Participant;});
        if (!Unit || Unit->Presence==EOGCombatPresence::Removed)
        { Error=TEXT("A handoff control witness must belong to an actual remaining combat participant."); return false; }
        Body.Movement=static_cast<uint8>(Movement); Body.CustomMovement=static_cast<uint8>(Custom);
        SeenBodies.Add(Body.Participant); Out.Bodies.Add(MoveTemp(Body));
    }
    return true;
}

bool CaptureInteractionHandoff(IOGWorldStore& Store,const FOGTurnBattleState& State,
    const FOGEntityId& Ruler,const FOGWorldEvent& Receipt,TSharedPtr<FJsonObject>& Marker,FString& Error)
{
    Marker.Reset(); FOGInteractionCombatRecoveryWitness Witness;
    if (!FOGSystemicInteractionRuntime::CaptureCombatHandoffRecovery(Store,State,Witness,Error)) return false;
    if (Witness.SessionIds.IsEmpty()) return true;
    auto Result=MakeShared<FJsonObject>();
    Result->SetStringField(TEXT("schema"),TEXT("noworld.interaction_combat_handoff.v1"));
    Result->SetStringField(TEXT("ruler_id"),Ruler.ToString()); Result->SetStringField(TEXT("battle_id"),State.BattleId.ToString());
    Result->SetStringField(TEXT("receipt_id"),Receipt.EventId.ToString());
    Result->SetStringField(TEXT("world_tick_exact"),LexToString(Receipt.WorldTick));
    TArray<uint8> Bytes; FMemoryWriter Memory(Bytes,true); FObjectAndNameAsStringProxyArchive Archive(Memory,false);
    FOGTurnBattleState Snapshot=State; FOGTurnBattleState::StaticStruct()->SerializeItem(Archive,&Snapshot,nullptr);
    FString Encoded;
    if (Archive.IsError() || !EncodeRecoveryBase64(Bytes,MaximumRecoveryRuntimeCharacters,Encoded))
    { Error=TEXT("Cannot preserve the exact interaction takeover state within the existing recovery budget."); return false; }
    Result->SetStringField(TEXT("battle_state_base64"),Encoded);
    Witness.SessionIds.Sort([](const auto& A,const auto& B){return A.ToString()<B.ToString();});
    TArray<TSharedPtr<FJsonValue>> Sessions,Bodies;
    for (const auto& Session:Witness.SessionIds) Sessions.Add(MakeShared<FJsonValueString>(Session.ToString()));
    for (const auto& Control:Witness.Bodies)
    {
        const auto* Actor=Control.Actor.Get();
        if (!Actor || Actor->IsActorBeingDestroyed())
        { Error=TEXT("The original interaction body disappeared before its takeover witness could be retained."); return false; }
        auto Row=MakeShared<FJsonObject>();
        Row->SetStringField(TEXT("session_id"),Control.SessionId.ToString());
        Row->SetStringField(TEXT("participant_id"),Control.ParticipantId.ToString());
        Row->SetStringField(TEXT("source_actor_class"),Actor->GetClass()->GetPathName());
        Row->SetBoolField(TEXT("restore_movement"),Control.bRestoreMovement);
        Row->SetNumberField(TEXT("movement_mode"),Control.MovementMode);
        Row->SetNumberField(TEXT("custom_movement_mode"),Control.CustomMovementMode);
        Row->SetBoolField(TEXT("restore_hidden"),Control.bRestoreHidden);
        Row->SetBoolField(TEXT("hidden"),Control.bHidden);
        Bodies.Add(MakeShared<FJsonValueObject>(Row));
    }
    Result->SetArrayField(TEXT("session_ids"),MoveTemp(Sessions));
    Result->SetArrayField(TEXT("body_controls"),MoveTemp(Bodies));
    FRetainedInteractionHandoff Exact;
    if (!ReadInteractionHandoff(*Result,Ruler,State.BattleId,Receipt.EventId,Receipt.WorldTick,State.Status,&State,Exact,Error)) return false;
    Marker=MoveTemp(Result); return true;
}

bool OverlayInteractionControls(const FRetainedInteractionHandoff& Handoff,
    FOGWorldEncounterPresentationCheckpoint& Physical,FString& Error)
{
    for (const auto& Control:Handoff.Bodies)
    {
        auto* Body=Physical.Bodies.FindByPredicate([&](const auto& Row){return Row.UnitId==Control.Participant;});
        // A legitimately nonembodied Turn participant has no saved body to
        // repair. Never synthesize geometry from an interaction participant ID.
        if (!Body) continue;
        if (Body->SourceActorClassPath!=Control.ActorClass || (Control.bMovement && !Body->bCharacterMovement))
        { Error=TEXT("The retained interaction control belongs to a different original native body."); return false; }
        if (Control.bMovement)
        { Body->MovementMode=Control.Movement; Body->CustomMovementMode=Control.CustomMovement; }
        if (Control.bHidden) { Body->bHasActorHiddenState=true; Body->bActorHidden=Control.Hidden; }
    }
    return true;
}
}

bool UOGGameCoreSubsystem::PersistNativeEncounter(const FOGTurnBattle& Candidate,const FOGEntityId& Ruler,
    const FOGWorldEvent& Receipt,const FOGResolvedCombatAction* Root,bool Opening,FString& Error,
    const TArray<TUniquePtr<FOGDefinitionConsumerLease>>* PreparedConsumers,
    const FOGPreparedVersionTransition* VersionChange)
{
    const bool Supported=Opening?bPendingNativeRecovery:bActiveNativeRecovery;
    if (VersionChange && (!Supported || Opening || Root || bNativeRecoveryAwaitingWorld ||
        Receipt.EventType!=TEXT("combat.earned_kits_admitted") ||
        Candidate.GetState().Status!=EOGTurnBattleStatus::Running || !PreparedConsumers))
    { Error=TEXT("A form checkpoint requires the supported running encounter and its owning preparation."); return false; }
    if (!WorldStore || !WorldStore->IsWriteTransactionActive() || !Ruler.IsValid() ||
        !Receipt.EventId.IsValid() || Receipt.WorldTick<0)
    { Error=TEXT("Encounter recovery requires its exact committed owner and receipt."); return false; }
    if (Opening)
    {
        bool Found=false; FName Kind; FString Json; int64 Revision=0;
        if (!WorldStore->TryReadEntity(FOGCombatActionJournal::EncounterRecoveryRecordId(Ruler),Found,Kind,Json,Revision,Error)) return false;
        if (Found)
        {
            TSharedPtr<FJsonObject> Previous; FString State,Schema,Tick;
            FOGEntityId Owner,PreviousBattle,PreviousReceipt,PreviousControlled;
            int64 PreviousTick=0;
            if (Kind!=TEXT("native_encounter_recovery") ||
                !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json),Previous) || !Previous ||
                !Previous->TryGetStringField(TEXT("schema"),Schema) || Schema!=TEXT("noworld.native_encounter_recovery.v1") ||
                !ReadEncounterRecoveryId(*Previous,TEXT("ruler_id"),Owner) || Owner!=Ruler ||
                !Previous->TryGetStringField(TEXT("state"),State) ||
                (State!=TEXT("completed") && State!=TEXT("provider_required")))
            { Error=TEXT("A saved encounter must be recovered before opening another battle."); return false; }
            // A replaceable label is not sufficient authority to discard saved state.
            // Verify the exact previous owner/receipt/tick under this same root transaction.
            if (!ReadEncounterRecoveryId(*Previous,TEXT("battle_id"),PreviousBattle) ||
                !ReadEncounterRecoveryId(*Previous,TEXT("receipt_id"),PreviousReceipt) ||
                !ReadEncounterRecoveryId(*Previous,TEXT("controlled_entity_id"),PreviousControlled) ||
                !Previous->TryGetStringField(TEXT("world_tick_exact"),Tick) ||
                !LexTryParseString(PreviousTick,*Tick) || Tick!=LexToString(PreviousTick) ||
                PreviousTick<0 || PreviousTick>Receipt.WorldTick)
            { Error=TEXT("The previous encounter has an invalid recovery envelope; original bytes preserved."); return false; }
            const auto ExpectedStatus=State==TEXT("completed")?EOGTurnBattleStatus::Completed:EOGTurnBattleStatus::Running;
            FOGWorldEvent PreviousCommitted;
            if (!ReadVerifiedEncounterCheckpointReceipt(*WorldStore,Ruler,
                PreviousBattle,PreviousReceipt,PreviousTick,ExpectedStatus,PreviousCommitted,Error)) return false;
            if (Previous->HasField(TEXT("opening_receipt_id")))
            {
                FOGEntityId PreviousOpening; FOGContentId PreviousDefinition;
                if (!ReadEncounterRecoveryId(*Previous,TEXT("opening_receipt_id"),PreviousOpening))
                { Error=TEXT("The previous encounter has an invalid opening reference; original bytes preserved."); return false; }
                if (!ReadCanonicalEncounterOpening(*WorldStore,Ruler,PreviousBattle,PreviousOpening,
                    PreviousCommitted.WorldTick,PreviousDefinition,Error)) return false;
            }
        }
    }
    const auto& BattleState=Candidate.GetState();
    FOGWorldEvent Committed;
    if (!ReadVerifiedEncounterCheckpointReceipt(*WorldStore,Ruler,BattleState.BattleId,Receipt.EventId,
        Receipt.WorldTick,BattleState.Status,Committed,Error)) return false;
    // A lifecycle checkpoint supplies an ID and current checkpoint tick only.
    // Action paths supply the complete event they just appended.
    if (!Receipt.EventType.IsNone() && (Receipt.EventType!=Committed.EventType ||
        Receipt.WorldTick!=Committed.WorldTick || Receipt.PayloadJson!=Committed.PayloadJson))
    { Error=TEXT("Encounter checkpoint event differs from the event in its transaction."); return false; }
    const auto OpeningReceiptId=FOGCombatActionJournal::EncounterOpeningReceiptId(BattleState.BattleId);
    FOGContentId OpeningDefinition;
    if (!ReadCanonicalEncounterOpening(*WorldStore,Ruler,BattleState.BattleId,OpeningReceiptId,
        Committed.WorldTick,OpeningDefinition,Error)) return false;
    if (OpeningDefinition.IsValid() && OpeningDefinition!=BattleState.EncounterDefinitionId)
    { Error=TEXT("Encounter recovery definition differs from its canonical opening."); return false; }
    if (!FOGGrandCompetitionService(*WorldStore).ObserveCommittedBattle(Candidate,Ruler,Committed,Opening,OptionalPackageHost.Get(),Error)) return false;
    if (!FOGCombatHistoryService(*WorldStore).RecordCompletion(Candidate,Ruler,Committed,Error)) return false;
    auto Record=MakeShared<FJsonObject>();
    Record->SetStringField(TEXT("schema"),TEXT("noworld.native_encounter_recovery.v1"));
    Record->SetStringField(TEXT("opening_receipt_id"),OpeningReceiptId.ToString());
    Record->SetStringField(TEXT("ruler_id"),Ruler.ToString());
    Record->SetStringField(TEXT("battle_id"),Candidate.GetState().BattleId.ToString());
    Record->SetStringField(TEXT("receipt_id"),Receipt.EventId.ToString());
    Record->SetStringField(TEXT("world_tick_exact"),LexToString(Receipt.WorldTick));
    FOGEntityId Controlled=Ruler;
    if (const auto* Session=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
        Session && Session->BoundRulerId==Ruler && Session->SelectedManifestationId.IsValid())
        Controlled=Session->SelectedManifestationId;
    Record->SetStringField(TEXT("controlled_entity_id"),Controlled.ToString());
    const bool Complete=Candidate.GetState().Status==EOGTurnBattleStatus::Completed;
    Record->SetStringField(TEXT("state"),Complete?TEXT("completed"):(Supported?TEXT("available"):TEXT("provider_required")));
    TSharedPtr<FJsonObject> HandoffMarker; FRetainedInteractionHandoff Handoff;
    if (!bInteractionHandoffSettledForCheckpoint)
    {
        bool Found=false; FName Kind; FString PreviousJson; int64 Revision=0;
        if (!WorldStore->TryReadEntity(FOGCombatActionJournal::EncounterRecoveryRecordId(Ruler),Found,Kind,PreviousJson,Revision,Error)) return false;
        TSharedPtr<FJsonObject> Previous;
        if (Found)
        {
            if (Kind!=TEXT("native_encounter_recovery") ||
                !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(PreviousJson),Previous) || !Previous)
            { Error=TEXT("Cannot preserve the previous native recovery handoff authority."); return false; }
            if (Previous->HasField(TEXT("interaction_handoff")))
            {
                const TSharedPtr<FJsonObject>* Existing=nullptr;
                if (!Previous->TryGetObjectField(TEXT("interaction_handoff"),Existing) || !Existing || !Existing->IsValid())
                { Error=TEXT("The preceding interaction handoff marker is malformed; it cannot be discarded."); return false; }
                HandoffMarker=*Existing;
            }
        }
        if (!HandoffMarker && !CaptureInteractionHandoff(*WorldStore,BattleState,Ruler,Committed,HandoffMarker,Error)) return false;
        if (HandoffMarker)
        {
            if (!ReadInteractionHandoff(*HandoffMarker,Ruler,BattleState.BattleId,Receipt.EventId,Committed.WorldTick,
                BattleState.Status,&BattleState,Handoff,Error)) return false;
            Record->SetObjectField(TEXT("interaction_handoff"),HandoffMarker);
        }
    }
    if (Supported && !Complete)
    {
        FString DefinitionClosure,DefinitionSources;
        const auto& Consumers=PreparedConsumers?*PreparedConsumers:ActiveEncounterDefinitionConsumers;
        if (!EncodeEncounterDefinitionClosure(Consumers,DefinitionClosure,Error) ||
            !EncodeEncounterDefinitionSources(Consumers,DefinitionSources,Error)) return false;
        Record->SetStringField(TEXT("definition_package_closure"),DefinitionClosure);
        Record->SetStringField(TEXT("definition_source_closure"),DefinitionSources);
        const FName Provider=Opening?PendingNativeRecoveryProvider:ActiveNativeRecoveryProvider;
        int32 ProviderVersion=0; FString ProviderPayload;
        if (!CaptureCombatRecoveryProvider(Provider,Candidate,Ruler,ProviderVersion,ProviderPayload,Error)) return false;
        Record->SetStringField(TEXT("recovery_provider"),Provider.ToString());
        Record->SetNumberField(TEXT("provider_version"),ProviderVersion);
        Record->SetStringField(TEXT("provider_payload"),ProviderPayload);
        TArray<uint8> Bytes; if (!Candidate.ExportNativeCheckpoint(Bytes,Error)) return false;
        FString EncodedRuntime;
        const FString& Rank=Opening?PendingNativeRankRecovery:ActiveNativeRankRecovery;
        if (!EncodeRecoveryBase64(Bytes,MaximumRecoveryRuntimeCharacters,EncodedRuntime) ||
            Rank.Len()>MaximumRecoveryRankCharacters)
        { Error=TEXT("Encounter runtime or rank checkpoint exceeds its existing recovery encoding budget."); return false; }
        Record->SetStringField(TEXT("runtime_base64"),EncodedRuntime);
        Record->SetStringField(TEXT("rank_base64"),Rank);
        TSet<FOGEntityId> Seen=Opening?TSet<FOGEntityId>():CommittedNativeActionIds;
        if (Root && Root->ActionId.IsValid()) Seen.Add(Root->ActionId);
        for (const auto& R:Candidate.GetLastNativeReactions()) if (R.bExecuted) Seen.Add(R.Action.ActionId);
        TArray<FString> Sorted; for (const auto& Id:Seen) Sorted.Add(Id.ToString()); Sorted.Sort();
        TArray<TSharedPtr<FJsonValue>> Ids; for (const auto& Id:Sorted) Ids.Add(MakeShared<FJsonValueString>(Id));
        Record->SetArrayField(TEXT("committed_action_ids"),MoveTemp(Ids));
        FOGWorldEncounterPresentationCheckpoint Physical;
        if (!Opening && bNativeRecoveryAwaitingWorld)
        {
            Physical=NativeWorldRecoveryPresentation;
            // A canonical reconciliation may have cancelled accepted casts
            // while their World bodies are not yet reattached. Keep only the
            // still-accepted casts; never synthesize missing physical evidence.
            Physical.Casts.RemoveAll([&](const auto& Saved)
            {
                FOGWorldAbilityCastView Live;
                return !Candidate.ReadWorldCast(Saved.CastId,Live);
            });
            Physical.IndependentProjectiles.RemoveAll([&](const auto& Saved)
            {
                FOGWorldProjectileView Live;
                return !Candidate.ReadWorldProjectile(Saved.Projectile.ProjectileId,Live);
            });
        }
        else
        {
            for (const auto& Unit:Candidate.GetState().Units)
            {
                if (VersionChange && Unit.UnitEntityId==VersionChange->Subject)
                {
                    if (!VersionChange->AppendPlacement(Candidate,Receipt,Physical,Error)) return false;
                    continue;
                }
                if (const auto* Actor=UOGCanonicalCombatActorBindingComponent::FindActualWorldActor(
                    GetWorld(),Candidate.GetState().BattleId,Unit.UnitEntityId))
                {
                    FOGCombatBodyCheckpoint Body; Body.UnitId=Unit.UnitEntityId; Body.Transform=Actor->GetActorTransform();
                    Body.SourceActorClassPath=Actor->GetClass()->GetPathName();
                    Body.bHasActorHiddenState=true; Body.bActorHidden=Actor->IsHidden();
                    if (const auto* Character=Cast<ACharacter>(Actor))
                        if (const auto* Movement=Character->GetCharacterMovement())
                        {
                            Body.bCharacterMovement=true;
                            Body.Velocity=Movement->Velocity; Body.MovementMode=Movement->MovementMode; Body.CustomMovementMode=Movement->CustomMovementMode;
                        }
                    Physical.Bodies.Add(Body);
                }
            }
            TArray<FOGWorldAbilityCastView> Casts; Candidate.GetWorldCasts(Casts);
            for (const auto& Cast:Casts)
            {
                FOGWorldCastPresentationCheckpoint Saved; Saved.CastId=Cast.CastId;
                const auto* Actor=UOGCanonicalCombatActorBindingComponent::FindActualWorldActor(
                    GetWorld(),Candidate.GetState().BattleId,Cast.SourceUnitId);
                const auto* Runner=Actor?Actor->FindComponentByClass<UOGWorldAbilityExecutionComponent>():nullptr;
                if (Runner && Runner->GetActiveCastId()==Cast.CastId) Runner->CapturePresentationCheckpoint(Saved);
                Physical.Casts.Add(MoveTemp(Saved));
            }
            if (const auto* Projectiles=GetWorld()?GetWorld()->GetSubsystem<UOGNativeWorldProjectileSubsystem>():nullptr)
            {
                if (!Projectiles->CaptureCheckpoint(Candidate,Physical.IndependentProjectiles,Error)) return false;
            }
            else if (Candidate.HasIndependentWorldProjectiles())
            { Error=TEXT("Accepted independent flights have no actual native custody for their physical checkpoint."); return false; }
        }
        // Contact commits before its live collision callback returns, so a
        // live runner snapshot can still include the projectile being consumed.
        // Persist its launch history, but only recoverable physical geometry.
        for (auto& Saved:Physical.Casts)
        {
            FOGResolvedCombatAction Root; FOGWorldAbilitySpecification Spec; TSet<int32> Settled; int64 Started=0;
            if (!Candidate.ReadWorldCastRecovery(Saved.CastId,Root,Spec,Settled,Started))
            { Error=TEXT("Cannot match physical cast state to the accepted gameplay candidate."); return false; }
            Saved.Projectiles.RemoveAll([&](const auto& Projectile)
            { return Settled.Contains(Projectile.StepIndex); });
        }
        if (HandoffMarker && !OverlayInteractionControls(Handoff,Physical,Error)) return false;
        // A paused legacy image can be re-saved without inventing class provenance.
        const bool bRequiresSources=Opening || !bNativeRecoveryAwaitingWorld ||
            !Physical.Bodies.ContainsByPredicate([](const auto& Body){return Body.SourceActorClassPath.IsEmpty();});
        if (!VerifyPhysicalRecoveryCheckpoint(Candidate,Physical,bRequiresSources,Error)) return false;
        if (bRequiresSources) Record->SetNumberField(TEXT("physical_body_source_version"),1);
        TArray<uint8> Geometry; FMemoryWriter Memory(Geometry,true); FObjectAndNameAsStringProxyArchive Archive(Memory,false);
        FOGWorldEncounterPresentationCheckpoint::StaticStruct()->SerializeItem(Archive,&Physical,nullptr);
        FString EncodedPhysical;
        if (Archive.IsError() || !EncodeRecoveryBase64(Geometry,MaximumRecoveryPhysicalCharacters,EncodedPhysical))
        { Error=TEXT("Cannot retain native encounter physical state within its existing recovery encoding budget."); return false; }
        Record->SetStringField(TEXT("presentation_base64"),EncodedPhysical);
    }
    FString Json;
    if (!FJsonSerializer::Serialize(Record,TJsonWriterFactory<>::Create(&Json)))
    { Error=TEXT("Cannot encode native encounter recovery record."); return false; }
    return WorldStore->UpsertEntity(FOGCombatActionJournal::EncounterRecoveryRecordId(Ruler),TEXT("native_encounter_recovery"),Receipt.WorldTick,Json,Error);
}
bool UOGGameCoreSubsystem::SettleRetainedNativeCombatHandoff(bool& RequiresCheckpoint,FString& Error)
{
    RequiresCheckpoint=false;
    if (!IsInGameThread() || !WorldStore || !WorldStore->IsOpen() || WorldStore->IsWriteTransactionActive() ||
        !OwnedLuminousTurnBattle || !ActiveCombatRulerId.IsValid() || !LastNativeBattleReceipt.IsValid())
    { Error=TEXT("Retained interaction handoff requires its current committed native encounter."); return false; }
    const auto& Current=OwnedLuminousTurnBattle->GetState();
    bool Found=false; FName Kind; FString Json,Schema,SavedState,Tick; int64 Revision=0,CheckpointTick=-1;
    if (!WorldStore->TryReadEntity(FOGCombatActionJournal::EncounterRecoveryRecordId(ActiveCombatRulerId),
        Found,Kind,Json,Revision,Error)) return false;
    TSharedPtr<FJsonObject> Record; FOGEntityId Ruler,Battle,Receipt;
    if (!Found || Kind!=TEXT("native_encounter_recovery") ||
        !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json),Record) || !Record ||
        !Record->TryGetStringField(TEXT("schema"),Schema) || Schema!=TEXT("noworld.native_encounter_recovery.v1") ||
        !ReadEncounterRecoveryId(*Record,TEXT("ruler_id"),Ruler) || Ruler!=ActiveCombatRulerId ||
        !ReadEncounterRecoveryId(*Record,TEXT("battle_id"),Battle) || Battle!=Current.BattleId ||
        !ReadEncounterRecoveryId(*Record,TEXT("receipt_id"),Receipt) || Receipt!=LastNativeBattleReceipt ||
        !Record->TryGetStringField(TEXT("state"),SavedState) ||
        (SavedState!=TEXT("available") && SavedState!=TEXT("provider_required") && SavedState!=TEXT("completed")) ||
        ((SavedState==TEXT("completed"))!=(Current.Status==EOGTurnBattleStatus::Completed)) ||
        !Record->TryGetStringField(TEXT("world_tick_exact"),Tick) || !LexTryParseString(CheckpointTick,*Tick) ||
        CheckpointTick<0 || CheckpointTick>GetCanonicalWorldTick() || Tick!=LexToString(CheckpointTick))
    { Error=TEXT("The retained interaction handoff no longer matches its exact saved combat frontier."); return false; }
    if (!Record->HasField(TEXT("interaction_handoff"))) return true;
    const TSharedPtr<FJsonObject>* Marker=nullptr; FOGWorldEvent Committed; FRetainedInteractionHandoff Handoff;
    if (!Record->TryGetObjectField(TEXT("interaction_handoff"),Marker) || !Marker || !Marker->IsValid() ||
        !ReadVerifiedEncounterCheckpointReceipt(*WorldStore,Ruler,Battle,Receipt,CheckpointTick,Current.Status,Committed,Error) ||
        !ReadInteractionHandoff(**Marker,Ruler,Battle,Receipt,Committed.WorldTick,Current.Status,nullptr,Handoff,Error))
    { if (Error.IsEmpty()) Error=TEXT("The saved combat interaction handoff is malformed."); return false; }
    // Recovery may have refreshed derived Domain stats. The retained marker is
    // the original receipt's exact participant snapshot, not a new stat source.
    if (Handoff.State.Units.Num()!=Current.Units.Num())
    { Error=TEXT("The pending handoff's original participant roster changed."); return false; }
    for (const auto& Unit:Handoff.State.Units)
    {
        const auto* Actual=Current.Units.FindByPredicate([&](const auto& Row){return Row.UnitEntityId==Unit.UnitEntityId;});
        if (!Actual || Actual->IdentityId!=Unit.IdentityId || Actual->SkillSet.CurrentForm!=Unit.SkillSet.CurrentForm)
        { Error=TEXT("The pending handoff no longer has its original participant identities and Versions."); return false; }
    }
    RequiresCheckpoint=true;
    return FOGSystemicInteractionRuntime::SuspendSavedSessionsForCombat(*WorldStore,Handoff.State,
        Receipt,GetCanonicalWorldTick(),Handoff.Sessions,Error);
}
bool UOGGameCoreSubsystem::CheckpointOwnedNativeEncounter(FString& Error)
{
    Error.Reset();
    // A same-receipt checkpoint can preserve an already issued native hit.
    // It does not advance the World clock or bypass a pending committed
    // interaction handoff. All physical/source validation below still runs.
    const auto* Projectiles=GetWorld()?GetWorld()->GetSubsystem<UOGNativeWorldProjectileSubsystem>():nullptr;
    TGuardValue<bool> PendingCapture(bSettlingNativeProjectile,bSettlingNativeProjectile ||
        (Projectiles && Projectiles->HasPendingPhysicalSettlement() && !IsNativeCombatHandoffPending()));
    if (!RequireNativeCombatHandoffReady(Error)) return false;
    if (!OwnedLuminousTurnBattle) return true;
    if (bSubmittingNativeAction) { Error=TEXT("Encounter checkpoint waits for the current action transaction."); return false; }
    if (!IsInGameThread() || !WorldStore || !WorldStore->IsOpen() || WorldStore->IsWriteTransactionActive() ||
        !LastNativeBattleReceipt.IsValid())
    { Error=TEXT("No committed native receipt or available checkpoint transaction."); return false; }
    if (!bNativeRecoveryAwaitingWorld && !ObserveOwnedNativeFields(Error)) return false;
    if (!RequireNativeCombatHandoffReady(Error)) return false;
    FOGWorldEvent Receipt; Receipt.EventId=LastNativeBattleReceipt;
    Receipt.WorldTick=CanonicalClock?CanonicalClock->GetCanonicalWorldTick():-1;
    FOGTurnBattle Candidate=*OwnedLuminousTurnBattle;
    TGuardValue<bool> Checkpointing(bSubmittingNativeAction,true);
    FOGNativeBattlefieldTransaction NativeFields;
    // A saved encounter still waiting for its original physical World keeps
    // that exact image. It cannot witness new geometry through absent bodies.
    const bool VerifyFields=!bNativeRecoveryAwaitingWorld;
    if (VerifyFields && !NativeFields.Begin(*this,Candidate,Error)) return false;
    if (!WorldStore->BeginTransaction(Error)) return false;
    auto Fail=[&](){FString Ignored; WorldStore->RollbackTransaction(Ignored); return false;};
    if (Candidate.GetState().Status==EOGTurnBattleStatus::Running && !ReconcileOwnedActionBaseline(Candidate,Error)) return Fail();
    if (VerifyFields)
    {
        TGuardValue<bool> Evaluation(bEvaluatingCanonicalCombatTransaction,true);
        // Saving is not a new action. Membership or anchor changes must first
        // be observed and settled by the real canonical combat runtime.
        if (!Candidate.RefreshNativeFields(Error,true) || !NativeFields.Prepare(Candidate,Error)) return Fail();
    }
    if (!PersistNativeEncounter(Candidate,ActiveCombatRulerId,Receipt,nullptr,false,Error) ||
        !WorldStore->CommitTransaction(Error))
        return Fail();
    *OwnedLuminousTurnBattle=MoveTemp(Candidate);
    if (VerifyFields) NativeFields.Commit(*OwnedLuminousTurnBattle);
    return true;
}
bool UOGGameCoreSubsystem::RestoreOwnedNativeEncounter(const FOGEntityId& Ruler,bool& Restored,FString& Error)
{
    return RestoreOwnedNativeEncounterForReceipt(Ruler,{},Restored,Error);
}
bool UOGGameCoreSubsystem::RestoreOwnedNativeEncounterForReceipt(const FOGEntityId& Ruler,
    const FOGEntityId& ExpectedReceipt,bool& Restored,FString& Error)
{
    Restored=false; Error.Reset();
    if (!RequireNativeCombatHandoffReady(Error)) return false;
    if (!IsInGameThread() || bSubmittingNativeAction || !bCoreReady || bReleasingCanonicalRuntime ||
        !WorldStore || !WorldStore->IsOpen() || !Ruler.IsValid())
    { Error=TEXT("Encounter restore requires the live canonical World and stored Ruler."); return false; }
    if (OwnedLuminousTurnBattle)
    {
        if (ActiveCombatRulerId!=Ruler) { Error=TEXT("Another Ruler owns the current native encounter."); return false; }
        return true;
    }
    TGuardValue<bool> Guard(bSubmittingNativeAction,true);
    const IOGWorldStore* AdmissionStore=WorldStore.Get();
    FOGCanonicalReadStamp AdmissionStamp;
    const int64 AdmissionWorldTick=GetCanonicalWorldTick();
    if (AdmissionWorldTick<0 || !AdmissionStore->TryGetCanonicalReadStamp(AdmissionStamp))
    { Error=TEXT("Native recovery requires a settled committed World snapshot."); return false; }
    const auto SameAdmission=[&]()
    {
        FOGCanonicalReadStamp Current;
        return bCoreReady && !bReleasingCanonicalRuntime && WorldStore.Get()==AdmissionStore &&
            AdmissionStore->TryGetCanonicalReadStamp(Current) && Current==AdmissionStamp &&
            GetCanonicalWorldTick()==AdmissionWorldTick;
    };
    PendingNativeRecoveryRetry={};
    bool Found=false; FName Kind; FString Json; int64 Revision=0;
    if (!WorldStore->TryReadEntity(Ruler,Found,Kind,Json,Revision,Error)) return false;
    if (!Found || Kind!=TEXT("ruler")) { Error=TEXT("Recovery owner is not an existing canonical Ruler."); return false; }
    if (!WorldStore->TryReadEntity(FOGCombatActionJournal::EncounterRecoveryRecordId(Ruler),Found,Kind,Json,Revision,Error)) return false;
    if (!Found) return true;
    TSharedPtr<FJsonObject> Record; FString Schema,State,Runtime,Rank,Tick;
    FOGEntityId Owner,BattleId,Receipt,Controlled;
    int64 CheckpointTick=0;
    if (Kind!=TEXT("native_encounter_recovery") || !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json),Record) ||
        !Record || !Record->TryGetStringField(TEXT("schema"),Schema) || Schema!=TEXT("noworld.native_encounter_recovery.v1") ||
        !ReadEncounterRecoveryId(*Record,TEXT("ruler_id"),Owner) || Owner!=Ruler || !ReadEncounterRecoveryId(*Record,TEXT("battle_id"),BattleId) ||
        !ReadEncounterRecoveryId(*Record,TEXT("receipt_id"),Receipt) || !ReadEncounterRecoveryId(*Record,TEXT("controlled_entity_id"),Controlled) ||
        !Record->TryGetStringField(TEXT("state"),State) ||
        !Record->TryGetStringField(TEXT("world_tick_exact"),Tick) || !LexTryParseString(CheckpointTick,*Tick) ||
        Tick!=LexToString(CheckpointTick) || CheckpointTick<0 || CheckpointTick>AdmissionWorldTick)
    { Error=TEXT("Native encounter recovery record is inconsistent; original bytes preserved."); return false; }
    if (ExpectedReceipt.IsValid() && ExpectedReceipt!=Receipt)
    { Error=TEXT("The original pending native checkpoint is no longer selected; original bytes preserved."); return false; }
    // Lifecycle saves may occur later than the last combat command. SQLite entity
    // revisions count writes and have no relationship to either world timestamp.
    const auto ExpectedStatus=State==TEXT("completed")?EOGTurnBattleStatus::Completed:EOGTurnBattleStatus::Running;
    FOGWorldEvent Committed;
    if (!ReadVerifiedEncounterCheckpointReceipt(*WorldStore,Ruler,BattleId,Receipt,
        CheckpointTick,ExpectedStatus,Committed,Error)) return false;
    FOGContentId OpeningDefinition;
    const bool HasOpeningLink=Record->HasField(TEXT("opening_receipt_id"));
    if (HasOpeningLink)
    {
        FOGEntityId OpeningId;
        if (!ReadEncounterRecoveryId(*Record,TEXT("opening_receipt_id"),OpeningId))
        { Error=TEXT("Encounter opening reference is invalid; original bytes preserved."); return false; }
        if (!ReadCanonicalEncounterOpening(*WorldStore,Ruler,BattleId,OpeningId,
            Committed.WorldTick,OpeningDefinition,Error)) return false;
    }
    TOptional<FRetainedInteractionHandoff> RecoveryInteractionHandoff;
    if (Record->HasField(TEXT("interaction_handoff")))
    {
        const TSharedPtr<FJsonObject>* Marker=nullptr; FRetainedInteractionHandoff Handoff;
        if (!Record->TryGetObjectField(TEXT("interaction_handoff"),Marker) || !Marker || !Marker->IsValid() ||
            !ReadInteractionHandoff(**Marker,Ruler,BattleId,Receipt,Committed.WorldTick,ExpectedStatus,nullptr,Handoff,Error))
        { if (Error.IsEmpty()) Error=TEXT("The saved interaction takeover marker is malformed; original bytes preserved."); return false; }
        RecoveryInteractionHandoff=MoveTemp(Handoff);
        if (State==TEXT("completed") || State==TEXT("provider_required"))
        {
            // These records have no running native object to publish. Settle
            // only their named saved sessions before the ordinary early return.
            if (!SameAdmission() || !FOGSystemicInteractionRuntime::SuspendSavedSessionsForCombat(*WorldStore,
                RecoveryInteractionHandoff->State,Receipt,AdmissionWorldTick,RecoveryInteractionHandoff->Sessions,Error)) return false;
            if (WorldStore.Get()!=AdmissionStore || GetCanonicalWorldTick()!=AdmissionWorldTick ||
                !WorldStore->TryGetCanonicalReadStamp(AdmissionStamp))
            { Error=TEXT("Canonical World changed while settling the completed encounter's interaction handoff."); return false; }
            if (!WorldStore->BeginTransaction(Error)) return false;
            const auto FailHandoff=[&](){FString Ignored; WorldStore->RollbackTransaction(Ignored); return false;};
            bool StillFound=false; FName CurrentKind; FString CurrentJson; int64 CurrentRevision=0;
            if (!WorldStore->TryReadEntity(FOGCombatActionJournal::EncounterRecoveryRecordId(Ruler),StillFound,
                CurrentKind,CurrentJson,CurrentRevision,Error) || !StillFound || CurrentKind!=Kind ||
                CurrentJson!=Json || CurrentRevision!=Revision)
            { if (Error.IsEmpty()) Error=TEXT("The exact terminal handoff checkpoint changed before marker settlement."); return FailHandoff(); }
            Record->RemoveField(TEXT("interaction_handoff")); FString SettledJson;
            if (!FJsonSerializer::Serialize(Record.ToSharedRef(),TJsonWriterFactory<>::Create(&SettledJson)) ||
                !WorldStore->UpsertEntity(FOGCombatActionJournal::EncounterRecoveryRecordId(Ruler),Kind,
                    AdmissionWorldTick,SettledJson,Error) || !WorldStore->CommitTransaction(Error)) return FailHandoff();
            Json=MoveTemp(SettledJson);
            if (!WorldStore->TryGetCanonicalReadStamp(AdmissionStamp))
            { Error=TEXT("Cannot establish the settled interaction recovery observation."); return false; }
            // A still-present original body may retain its old interaction
            // freeze. Apply only the recorded controls, never an old pose/velocity.
            for (const auto& Control:RecoveryInteractionHandoff->Bodies)
                if (auto* Body=UOGCanonicalCombatActorBindingComponent::FindActualWorldActor(GetWorld(),BattleId,Control.Participant);
                    Body && Body->GetClass()->GetPathName()==Control.ActorClass)
                {
                    if (Control.bMovement)
                        if (auto* Character=Cast<ACharacter>(Body))
                            if (auto* Movement=Character->GetCharacterMovement())
                                Movement->SetMovementMode(static_cast<EMovementMode>(Control.Movement),Control.CustomMovement);
                    if (Control.bHidden) Body->SetActorHiddenInGame(Control.Hidden);
                }
        }
    }
    if (State==TEXT("completed"))
    {
        // Restore only the context projection for this verified receipt.
        // No live combat action, opening or reward is reconstructed.
        if (HasOpeningLink)
        {
            if (!SameAdmission() || Committed.EventId!=Receipt)
            { Error=TEXT("Canonical World changed before completed combat context could be restored."); return false; }
            LastNativeCombatEvent=FOGNativeCombatEventProvenance();
            LastNativeCombatEvent.EventId=Committed.EventId;
            LastNativeCombatEvent.BattleId=BattleId;
            LastNativeCombatEvent.OwningRulerId=Ruler;
            LastNativeCombatEvent.WorldTick=Committed.WorldTick;
            LastNativeCombatEvent.BattleStatus=EOGTurnBattleStatus::Completed;
        }
        NativeEncounterRecoveryStatus=TEXT("Previous encounter completed; no opening or rewards replayed.");
        return true;
    }
    if (State==TEXT("provider_required"))
    { NativeEncounterRecoveryStatus=TEXT("Previous encounter requires its specialized native recovery provider."); return true; }
    if (State!=TEXT("available") || !Record->TryGetStringField(TEXT("runtime_base64"),Runtime) ||
        Runtime.Len()>MaximumRecoveryRuntimeCharacters || !Record->TryGetStringField(TEXT("rank_base64"),Rank) || Rank.Len()>MaximumRecoveryRankCharacters)
    { Error=TEXT("Native encounter recovery payload is absent or invalid."); return false; }
    FOGRankSuppressionResolver RankResolver;
    if (!Rank.IsEmpty())
    {
        TArray<uint8> Data; if (!FBase64::Decode(Rank,Data)) { Error=TEXT("Encounter rank checkpoint is invalid."); return false; }
        FMemoryReader Memory(Data,true); FObjectAndNameAsStringProxyArchive Archive(Memory,false);
        FOGEncounterRankRules Rules; FOGEncounterRankRules::StaticStruct()->SerializeItem(Archive,&Rules,nullptr);
        if (Archive.IsError() || Memory.Tell()!=Memory.TotalSize() || !Rules.Validate(Error)) return false;
        RankResolver=[Rules](const FOGRankSuppressionQuery& Q,int32& Bps,FString& E){return Rules.Resolve(Q,Bps,E);};
    }
    TArray<uint8> Bytes; if (!FBase64::Decode(Runtime,Bytes)) { Error=TEXT("Encounter runtime checkpoint is invalid."); return false; }
    FString ProviderName=TEXT("core.native"),ProviderPayload; int32 ProviderVersion=1;
    if (Record->HasField(TEXT("recovery_provider")))
    {
        double VersionValue=0;
        if (!Record->TryGetStringField(TEXT("recovery_provider"),ProviderName) || ProviderName.IsEmpty() ||
            !Record->TryGetNumberField(TEXT("provider_version"),VersionValue) || !FMath::IsFinite(VersionValue) ||
            VersionValue<1 || VersionValue>MAX_int32 || FMath::TruncToDouble(VersionValue)!=VersionValue ||
            !Record->TryGetStringField(TEXT("provider_payload"),ProviderPayload))
        { Error=TEXT("Native callback recovery descriptor is invalid."); return false; }
        ProviderVersion=static_cast<int32>(VersionValue);
    }
    const FName Provider(*ProviderName); FOGCombatRecoveryBindings Bindings;
    if (!FOGNativeCombatMechanisms::IsBuiltinRecoveryProvider(Provider) && !Provider.IsNone() && ProviderPayload.Len()<=1024*1024)
    {
        const auto* Registered=CombatRecoveryProviders.Find(Provider);
        if (!Registered || ProviderVersion<Registered->MinimumReadableVersion || ProviderVersion>Registered->Version)
            PendingNativeRecoveryRetry={Ruler,Receipt,Provider,ProviderVersion};
    }
    if (!RestoreCombatRecoveryProvider(Provider,ProviderVersion,ProviderPayload,Ruler,Bindings,Error)) return false;
    if (!SameAdmission())
    { Error=TEXT("Canonical World changed while decoding native recovery callbacks."); return false; }
    Bindings.SourceCapabilities=MakeCanonicalCombatCapabilityResolver();
    Bindings.SkillAuthority=MakeCanonicalCombatSkillResolver();
    Bindings.CanonicalConditions=MakeCanonicalCombatConditionResolver();
    Bindings.SpatialConditions=MakeCanonicalCombatSpatialResolver();
    Bindings.CanonicalOperations=MakeCanonicalCombatOperationExecutor();
    Bindings.FieldWitnesses=MakeCanonicalCombatFieldWitnessResolver();
    if (!Rank.IsEmpty()) Bindings.Rank=MoveTemp(RankResolver); // Keep the original typed profile when one was admitted.
    auto Candidate=MakeUnique<FOGTurnBattle>();
    if (!Candidate->RestoreNativeCheckpointWithBindings(Bytes,MoveTemp(Bindings),Error) ||
        Candidate->GetState().BattleId!=BattleId || Candidate->GetState().Status!=EOGTurnBattleStatus::Running ||
        (HasOpeningLink && OpeningDefinition.IsValid() && Candidate->GetState().EncounterDefinitionId!=OpeningDefinition))
    { if (Error.IsEmpty()) Error=TEXT("Encounter recovery identity differs."); return false; }
    if (RecoveryInteractionHandoff.IsSet() && !FOGTurnBattleState::StaticStruct()->CompareScriptStruct(
        &Candidate->GetState(),&RecoveryInteractionHandoff->State,0))
    { Error=TEXT("The pending interaction handoff does not match the original native checkpoint."); return false; }
    if (!SameAdmission())
    { Error=TEXT("Canonical World changed while rebinding native recovery callbacks."); return false; }
    for (const auto& Log:Candidate->GetLog().GetEvents())
        if (Log.Type==EOGCombatLogEventType::CanonicalOperationApplied)
        {
            FOGWorldEvent Operation;
            if (!FOGCanonicalCombatOperations::ReadVerifiedReceipt(*WorldStore,BattleId,Log,
                Committed.WorldTick,Operation,Error)) return false;
        }
    if (!Candidate->GetLog().VisitEarlierOperationReceipts([&](const FOGCombatLogEvent& Anchor)
        {
            FOGWorldEvent Operation;
            return FOGCanonicalCombatOperations::ReadVerifiedReceipt(*WorldStore,BattleId,Anchor,
                Committed.WorldTick,Operation,Error);
        },Error)) return false;
    if (Committed.EventType==TEXT("combat.world_mode_changed"))
    {
        TSharedPtr<FJsonObject> Payload;
        if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Committed.PayloadJson),Payload) || !Payload)
        { Error=TEXT("Recovered hybrid receipt is malformed."); return false; }
        // Earlier source builds wrote mode projections without a phase witness.
        // Preserve those images, but do not infer an authored edge from them.
        if (Payload->HasField(TEXT("phase_transition")))
        {
            const TSharedPtr<FJsonObject>* Proof=nullptr;
            FString EdgeText,SkillText,CompletionText,PreviousText,NextText;
            int64 Completion=-1,PreviousPhase=-1,NextPhase=-1;
            double BeforeMode=-1,AfterMode=-1;
            FOGEntityId BossId;
            const auto InvalidPhase=[&](){Error=TEXT("Recovered hybrid phase contradicts its accepted source or phase boundary."); return false;};
            if (!Payload->TryGetObjectField(TEXT("phase_transition"),Proof) || !Proof || !Proof->IsValid() ||
                !(*Proof)->TryGetStringField(TEXT("edge_id"),EdgeText) ||
                !(*Proof)->TryGetStringField(TEXT("boss_skill_id"),SkillText) ||
                !ReadEncounterRecoveryId(**Proof,TEXT("boss_unit_id"),BossId) || !Committed.RelatedEntities.Contains(BossId) ||
                !(*Proof)->TryGetStringField(TEXT("boss_completed_skill_sequence_exact"),CompletionText) ||
                !(*Proof)->TryGetStringField(TEXT("previous_phase_start_sequence_exact"),PreviousText) ||
                !(*Proof)->TryGetStringField(TEXT("next_phase_start_sequence_exact"),NextText) ||
                !LexTryParseString(Completion,*CompletionText) || CompletionText!=LexToString(Completion) ||
                !LexTryParseString(PreviousPhase,*PreviousText) || PreviousText!=LexToString(PreviousPhase) ||
                !LexTryParseString(NextPhase,*NextText) || NextText!=LexToString(NextPhase) ||
                !Payload->TryGetNumberField(TEXT("mode_before"),BeforeMode) ||
                !Payload->TryGetNumberField(TEXT("mode_after"),AfterMode) ||
                PreviousPhase<0 || Completion<PreviousPhase || Completion>=NextPhase ||
                Candidate->NativePhaseStartSequence!=NextPhase || Candidate->GetLog().GetNextSequence()!=NextPhase)
                return InvalidPhase();
            const FOGContentId EdgeId(EdgeText),SkillId(SkillText);
            const auto& State=Candidate->GetState();
            auto* Library=UOGDefinitionLibrary::Get();
            const auto* Plan=Library?Cast<UOGNativeEncounterDefinition>(Library->Resolve(TEXT("encounter"),State.EncounterDefinitionId)):nullptr;
            const auto* Edge=Plan?Plan->CombatPhaseEdges.FindByPredicate([&](const auto& Row){return Row.EdgeId==EdgeId;}):nullptr;
            const auto* Boss=State.Units.FindByPredicate([&](const auto& Unit){return Unit.UnitEntityId==BossId;});
            const auto* History=Candidate->NativeCompletedSkills.Find(BossId);
            const auto* Latest=History?History->Find(SkillId):nullptr;
            if (!Plan || !EdgeId.IsValid() || !SkillId.IsValid() || !Edge || !Boss || !Latest || *Latest!=Completion ||
                !(Edge->CompletedSkillId==SkillId) || Edge->BossIdentityId!=Boss->IdentityId ||
                Edge->BossVersionId!=Boss->SkillSet.CurrentForm || Edge->To!=State.ExecutionMode ||
                BeforeMode!=static_cast<uint8>(Edge->From) || AfterMode!=static_cast<uint8>(Edge->To))
                return InvalidPhase();
            // A previously settled legacy transition remains readable, but does not
            // confer new phase authority. Modern witnesses must match the saved completion.
            const auto* AcceptedVersion=Candidate->NativeCompletionVersions.Find(Completion);
            if (AcceptedVersion || (*Proof)->HasField(TEXT("boss_completed_version_id")))
            {
                FString CompletedVersion;
                if (!AcceptedVersion || !(*Proof)->TryGetStringField(TEXT("boss_completed_version_id"),CompletedVersion) ||
                    CompletedVersion!=Edge->BossVersionId.ToString() || CompletedVersion!=AcceptedVersion->ToString())
                    return InvalidPhase();
            }
            if ((*Proof)->HasField(TEXT("requested_by_named_skill_completion")))
            {
                bool Requested=false;
                if (!(*Proof)->HasTypedField<EJson::Boolean>(TEXT("requested_by_named_skill_completion")) ||
                    !(*Proof)->TryGetBoolField(TEXT("requested_by_named_skill_completion"),Requested) ||
                    !Requested || !Edge->bRequestOnNamedSkillCompletion)
                    return InvalidPhase();
                // Earlier opt-in builds wrote only the validated trigger kind.
                if ((*Proof)->HasField(TEXT("request_receipt_id")) || (*Proof)->HasField(TEXT("request_first_sequence_exact")))
                {
                    FOGEntityId RequestedReceipt,PreviousReceipt;
                    FString FirstText; int64 First=-1;
                    FOGWorldEvent Parent;
                    if (!ReadEncounterRecoveryId(**Proof,TEXT("request_receipt_id"),RequestedReceipt) ||
                        !ReadEncounterRecoveryId(*Payload,TEXT("previous_combat_receipt_id"),PreviousReceipt) ||
                        !IsNativeBoundaryReceiptSuccessor(Ruler,BattleId,RequestedReceipt,PreviousReceipt,Error) ||
                        !(*Proof)->TryGetStringField(TEXT("request_first_sequence_exact"),FirstText) ||
                        !LexTryParseString(First,*FirstText) || FirstText!=LexToString(First) ||
                        First<PreviousPhase || First>Completion ||
                        !ReadVerifiedEncounterCheckpointReceipt(*WorldStore,Ruler,BattleId,RequestedReceipt,
                            Committed.WorldTick,EOGTurnBattleStatus::Running,Parent,Error)) return InvalidPhase();
                    TSharedPtr<FJsonObject> ParentPayload;
                    if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Parent.PayloadJson),ParentPayload) ||
                        !ParentPayload) return InvalidPhase();
                    if (ParentPayload->HasField(TEXT("pending_authored_phase_request")))
                    {
                        const TSharedPtr<FJsonObject>* Pending=nullptr;
                        FString PendingEdge,PendingSkill,PendingFirst,PendingCompletion,PendingPhase;
                        FOGEntityId PendingBoss,ClaimSponsor;
                        FOGWorldEvent Claim; bool bClaimFound=false;
                        TSharedPtr<FJsonObject> ClaimPayload;
                        FString ClaimEdge;
                        if (!ParentPayload->TryGetObjectField(TEXT("pending_authored_phase_request"),Pending) || !Pending || !*Pending ||
                            !ReadEncounterRecoveryId(**Pending,TEXT("boss_unit_id"),PendingBoss) || PendingBoss!=BossId ||
                            !(*Pending)->TryGetStringField(TEXT("edge_id"),PendingEdge) || PendingEdge!=EdgeText ||
                            !(*Pending)->TryGetStringField(TEXT("skill_id"),PendingSkill) || PendingSkill!=SkillText ||
                            !(*Pending)->TryGetStringField(TEXT("first_sequence_exact"),PendingFirst) || PendingFirst!=FirstText ||
                            !(*Pending)->TryGetStringField(TEXT("completion_sequence_exact"),PendingCompletion) || PendingCompletion!=CompletionText ||
                            !(*Pending)->TryGetStringField(TEXT("phase_sequence_exact"),PendingPhase) || PendingPhase!=PreviousText ||
                            !WorldStore->TryReadWorldEvent(AuthoredPhaseClaimId(RequestedReceipt),bClaimFound,Claim,Error) || !bClaimFound ||
                            Claim.EventType!=TEXT("combat.authored_phase_request_claimed") || Claim.PrimaryEntity!=Ruler ||
                            !Claim.RelatedEntities.Contains(BattleId) || !Claim.RelatedEntities.Contains(BossId) ||
                            Claim.WorldTick<Parent.WorldTick || Claim.WorldTick>Committed.WorldTick ||
                            !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Claim.PayloadJson),ClaimPayload) || !ClaimPayload ||
                            !ReadEncounterRecoveryId(*ClaimPayload,TEXT("sponsor_receipt_id"),ClaimSponsor) || ClaimSponsor!=RequestedReceipt ||
                            !ClaimPayload->TryGetStringField(TEXT("edge_id"),ClaimEdge) || ClaimEdge!=EdgeText)
                            return InvalidPhase();
                    }
                    if (Edge->From==EOGCombatExecutionMode::Turn)
                    {
                        FOGEntityId Source; FString Skill;
                        if (Parent.EventType!=TEXT("combat.turn_action_resolved") ||
                            !ReadEncounterRecoveryId(*ParentPayload,TEXT("source_unit_id"),Source) ||
                            !ParentPayload->TryGetStringField(TEXT("skill_id"),Skill) || Source!=BossId || Skill!=SkillText)
                            return InvalidPhase();
                    }
                    else
                    {
                        const TArray<TSharedPtr<FJsonValue>>* Rows=nullptr;
                        if ((!Parent.EventType.ToString().StartsWith(TEXT("combat.world_")) && Parent.EventType!=TEXT("combat.native_fields_observed")) ||
                            !ParentPayload->TryGetArrayField(TEXT("world_cast_terminals"),Rows) || !Rows ||
                            !Rows->ContainsByPredicate([&](const auto& Value)
                            {
                                const auto Row=Value && Value->Type==EJson::Object?Value->AsObject():TSharedPtr<FJsonObject>();
                                FOGEntityId Source; FString Skill,Sequence; bool Completed=false;
                                return Row && Row->TryGetBoolField(TEXT("world_action_complete"),Completed) && Completed &&
                                    ReadEncounterRecoveryId(*Row,TEXT("source_id"),Source) &&
                                    Row->TryGetStringField(TEXT("skill_id"),Skill) &&
                                    Row->TryGetStringField(TEXT("sequence_exact"),Sequence) &&
                                    Source==BossId && Skill==SkillText && Sequence==CompletionText;
                            })) return InvalidPhase();
                    }
                }
            }
            // The live edge cannot choose between two copies with the exact
            // authored Identity and Version, even if only one has a receipt.
            if (State.Units.ContainsByPredicate([&](const auto& Other)
                { return Other.UnitEntityId!=BossId && Other.IdentityId==Edge->BossIdentityId &&
                         Other.SkillSet.CurrentForm==Edge->BossVersionId; }))
                return InvalidPhase();
        }
    }
    if (Committed.EventType==TEXT("combat.ruler_command"))
    {
        TSharedPtr<FJsonObject> Payload;
        if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Committed.PayloadJson),Payload) || !Payload)
        { Error=TEXT("Recovered Ruler Command receipt is malformed."); return false; }
        // Earlier receipts do not assert these clock values.
        if (Payload->HasField(TEXT("ruler_command_clock")))
        {
            const TSharedPtr<FJsonObject>* Clock=nullptr;
            FString SkillText;
            int64 Turn=-1, Uses=-1, Deadline=-1;
            const auto InvalidClock=[&](){Error=TEXT("Recovered Ruler Command contradicts its committed Turn clock."); return false;};
            if (!Payload->TryGetObjectField(TEXT("ruler_command_clock"),Clock) || !Clock || !Clock->IsValid() ||
                !Payload->TryGetStringField(TEXT("skill_id"),SkillText)) return InvalidClock();
            const auto ReadExact=[&](const TCHAR* Field,int64& Value)
            {
                FString Text;
                return (*Clock)->TryGetStringField(Field,Text) && LexTryParseString(Value,*Text) && Text==LexToString(Value);
            };
            const FOGContentId CommandId(SkillText);
            const auto& State=Candidate->GetState();
            if (!ReadExact(TEXT("ordinary_turn_exact"),Turn) || !ReadExact(TEXT("uses_exact"),Uses) ||
                !ReadExact(TEXT("ready_at_exact"),Deadline) || Turn<0 || Uses<=0 || Deadline<0 ||
                !CommandId.IsValid() || !State.RulerCommandSlots.Contains(CommandId) ||
                State.RulerCommandUses.FindRef(CommandId)!=Uses ||
                State.RulerCommandReadyAt.FindRef(CommandId)!=Deadline ||
                State.ResolvedOrdinaryTurns!=Turn || State.ExecutionMode!=EOGCombatExecutionMode::Turn)
                return InvalidClock();
        }
    }
    bool HealthChanged=false;
    if (!ValidateCanonicalEncounterParticipants(Candidate->GetState(),Ruler,Committed.WorldTick,Error) ||
        !Candidate->ReconcileCommittedHealth(*WorldStore,Ruler,Committed.WorldTick,AdmissionWorldTick,HealthChanged,Error) ||
        !Candidate->ReconcileCommittedRank(*WorldStore,AdmissionWorldTick,Error))
        return false;
    int32 Ranked=0;
    for (const auto& Unit:Candidate->GetState().Units)
    {
        if (Unit.RankProjection.RankId.IsValid()) ++Ranked;
        if (!WorldStore->TryReadEntity(Unit.UnitEntityId,Found,Kind,Json,Revision,Error)) return false;
        if (!Found || Json.Contains(TEXT("\"diagnosticFixture\"")))
        { Error=TEXT("Recovered encounter participant has no actual canonical entity."); return false; }
        const auto* Mechanism=FOGNativeCombatMechanisms::Find(Unit);
        const UOGCharacterGameplayDefinition* Kit=nullptr;
        if (Mechanism)
        {
            if (!Mechanism->ValidateKit(Unit.SkillSet,Error)) return false;
        }
        auto* InstalledDefinitions=UOGDefinitionLibrary::Get();
        if (!Mechanism || (Mechanism->ClaimsSkill && InstalledDefinitions &&
            InstalledDefinitions->Resolve(TEXT("character"),Unit.SkillSet.CurrentForm)))
        {
            Kit=UOGCharacterGameplayDefinition::Find(Unit.IdentityId,Unit.SkillSet.CurrentForm,Error);
            FOGCharacterEffectiveKitProjection Effective;
            if (!Kit || !FOGCharacterEffectiveKit::ReadRetained(*WorldStore,Unit,AdmissionWorldTick,
                GetOptionalPackageHost(),Effective,Error))
            { if (Error.IsEmpty()) Error=TEXT("Recovered participant's installed kit changed; checkpoint preserved."); return false; }
        }
        bool HasCopy=false; FOGCharacterManifestationRecord Copy;
        if (!WorldStore->TryReadCharacterManifestation(Unit.UnitEntityId,HasCopy,Copy,Error)) return false;
        if (HasCopy && (Copy.IdentityId!=Unit.IdentityId || Copy.ActiveVersionId!=Unit.SkillSet.CurrentForm ||
            !Copy.IsLiveLifecycle()))
        { Error=TEXT("Recovered Manifestation no longer matches its canonical identity/version/lifecycle."); return false; }
        if (!HasCopy && Unit.UnitEntityId!=Ruler)
        {
            auto* Library=UOGDefinitionLibrary::Get();
            const auto* Plan=Library?Cast<UOGNativeEncounterDefinition>(Library->Resolve(TEXT("encounter"),Candidate->GetState().EncounterDefinitionId)):nullptr;
            if (!Plan) { Error=TEXT("Recovered NPC encounter requires its original shared plan."); return false; }
            FName IdentityField=Plan->CanonicalIdentityField,VersionField=Plan->CanonicalVersionField;
            if (Kit && Kit->TurnPolicy.Id.IsValid())
            {
                const auto* Policy=Cast<UOGNativeTurnPolicy>(Library->Resolve(Kit->TurnPolicy.System,Kit->TurnPolicy.Id));
                if (!Policy || !Policy->Validate(Error)) return false;
                IdentityField=Policy->CanonicalIdentityField; VersionField=Policy->CanonicalVersionField;
            }
            TSharedPtr<FJsonObject> Entity; FString Identity,Version;
            if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json),Entity) || !Entity ||
                !Entity->TryGetStringField(IdentityField.ToString(),Identity) || Identity!=Unit.IdentityId.ToString() ||
                !Entity->TryGetStringField(VersionField.ToString(),Version) || Version!=Unit.SkillSet.CurrentForm.ToString())
            { Error=TEXT("Recovered NPC no longer matches its actual canonical identity/version."); return false; }
        }
    }
    if (Ranked>1 && Rank.IsEmpty() && Provider==TEXT("core.native"))
    { Error=TEXT("Ranked encounter recovery has no original suppression profile."); return false; }
    const TArray<TSharedPtr<FJsonValue>>* SavedIds=nullptr; TSet<FOGEntityId> Seen;
    if (!Record->TryGetArrayField(TEXT("committed_action_ids"),SavedIds)) { Error=TEXT("Encounter request receipts are absent."); return false; }
    for (const auto& Value:*SavedIds)
    {
        FGuid Id; FString Text;
        if (!Value || !Value->TryGetString(Text) || !FGuid::Parse(Text,Id) || !Id.IsValid() || Seen.Contains(FOGEntityId(Id)))
        { Error=TEXT("Encounter request receipt is invalid or repeated."); return false; }
        Seen.Add(FOGEntityId(Id));
    }
    TMap<FOGEntityId,int32> VersionHistory;
    FOGPreparedVersionTransition::GatherHistory(*Candidate,VersionHistory);
    if (!HasOpeningLink && !VersionHistory.IsEmpty())
    { Error=TEXT("A retained change of form cannot be recovered without its exact opening receipt."); return false; }
    if (HasOpeningLink && !ValidateCommittedActionHistory(*WorldStore,Ruler,BattleId,Committed,Seen,*Candidate,VersionHistory,Error)) return false;
    if (!VerifyCommittedWorldCastProjection(*Candidate,Committed,Error)) return false;
    if (Candidate->GetState().ExecutionMode==EOGCombatExecutionMode::World &&
        !ValidateOwnedWorldParticipants(Candidate->GetState(),Ruler,Error)) return false;
    FString Presentation; TArray<uint8> Geometry; FOGWorldEncounterPresentationCheckpoint Physical;
    if (!Record->TryGetStringField(TEXT("presentation_base64"),Presentation) || Presentation.Len()>MaximumRecoveryPhysicalCharacters ||
        !FBase64::Decode(Presentation,Geometry))
    { Error=TEXT("Encounter physical checkpoint is absent or invalid."); return false; }
    FMemoryReader GeometryMemory(Geometry,true); FObjectAndNameAsStringProxyArchive GeometryArchive(GeometryMemory,false);
    FOGWorldEncounterPresentationCheckpoint::StaticStruct()->SerializeItem(GeometryArchive,&Physical,nullptr);
    if (GeometryArchive.IsError() || GeometryMemory.Tell()!=GeometryMemory.TotalSize())
    { Error=TEXT("Encounter physical checkpoint could not be restored."); return false; }
    if (RecoveryInteractionHandoff.IsSet() && !OverlayInteractionControls(RecoveryInteractionHandoff.GetValue(),Physical,Error)) return false;
    const bool bRequiresSources=Record->HasField(TEXT("physical_body_source_version"));
    double SourceVersion=0;
    if (bRequiresSources && (!Record->HasTypedField<EJson::Number>(TEXT("physical_body_source_version")) ||
        !Record->TryGetNumberField(TEXT("physical_body_source_version"),SourceVersion) || SourceVersion!=1))
    { Error=TEXT("Encounter physical body source version is unsupported."); return false; }
    if (!VerifyPhysicalRecoveryCheckpoint(*Candidate,Physical,bRequiresSources,Error)) return false;
    TMap<FOGEntityId,FOGResolvedCombatAction> RestoredRequests;
    TArray<FOGWorldAbilityCastView> Casts; Candidate->GetWorldCasts(Casts);
    for (const auto& Cast:Casts)
    {
        FOGResolvedCombatAction Root; FOGWorldAbilitySpecification Spec; TSet<int32> Completed; int64 Started=0;
        if (!Candidate->ReadWorldCastRecovery(Cast.CastId,Root,Spec,Completed,Started)) return false;
        RestoredRequests.Add(Cast.CastId,MoveTemp(Root));
    }
    TArray<TUniquePtr<FOGDefinitionConsumerLease>> RecoveredConsumers;
    if (!PinEncounterDefinitions(*Candidate,RecoveredConsumers,Error)) return false;
    if (Record->HasField(TEXT("definition_package_closure")))
    {
        FString Required,Actual;
        if (!Record->TryGetStringField(TEXT("definition_package_closure"),Required) ||
            !EncodeEncounterDefinitionClosure(RecoveredConsumers,Actual,Error) || Required!=Actual)
        { if (Error.IsEmpty()) Error=TEXT("Recovered encounter requires its exact retained content revisions; checkpoint preserved."); return false; }
    }
    if (Record->HasField(TEXT("definition_source_closure")))
    {
        FString Required,Actual;
        if (!Record->TryGetStringField(TEXT("definition_source_closure"),Required) ||
            !EncodeEncounterDefinitionSources(RecoveredConsumers,Actual,Error) || Required!=Actual)
        { if (Error.IsEmpty()) Error=TEXT("Recovered encounter's exact registered or embedded definition source changed; checkpoint preserved."); return false; }
    }
    TOptional<FAuthoredPhaseRequest> RestoredPhaseRequest;
    if (!ReadAuthoredPhaseRequest(*Candidate,Committed,RestoredPhaseRequest,Error)) return false;
    if (!FOGDomainPowerExecution::ApplyCombatProjection(*WorldStore,*Candidate,AdmissionWorldTick,
        GetOptionalPackageHost(),Error,Ruler)) return false;
    FOGCanonicalReadStamp PublicationStamp;
    if (!bCoreReady || bReleasingCanonicalRuntime || WorldStore.Get()!=AdmissionStore ||
        !AdmissionStore->TryGetCanonicalReadStamp(PublicationStamp) || PublicationStamp!=AdmissionStamp ||
        GetCanonicalWorldTick()!=AdmissionWorldTick)
    { Error=TEXT("Canonical World changed before native recovery publication; checkpoint preserved."); return false; }
    PendingAuthoredPhaseRequest=MoveTemp(RestoredPhaseRequest);
    NativeWorldCastRequests=MoveTemp(RestoredRequests);
    OwnedLuminousTurnBattle=MoveTemp(Candidate);
    ActiveEncounterDefinitionConsumers=MoveTemp(RecoveredConsumers); ActiveCombatRulerId=Ruler;
    LastEarnedKitAttempt.Reset();
    LiveTurnSetupWitness.Reset(); // A recovery is not proof of an uninterrupted live setup.
    CommittedNativeActionIds=MoveTemp(Seen); LastNativeBattleReceipt=Receipt; LastNativeOpeningReceipt=FOGEntityId();
    LastNativeCombatEvent=FOGNativeCombatEventProvenance(); LastNativeBattleOutcome=FOGNativeBattleOutcome();
    bActiveNativeRecovery=true; bNativeEncounterRestored=true; ActiveNativeRecoveryProvider=Provider; ActiveNativeRankRecovery=Rank;
    NativeWorldRecoveryPresentation=MoveTemp(Physical); bNativeRecoveryBodiesRestored=false;
    TArray<FOGNativeFieldInstance> RetainedFields; OwnedLuminousTurnBattle->GetNativeFields(RetainedFields);
    bNativeRecoveryAwaitingWorld=OwnedLuminousTurnBattle->GetState().ExecutionMode==EOGCombatExecutionMode::World ||
        !RetainedFields.IsEmpty() || OwnedLuminousTurnBattle->HasIndependentWorldProjectiles();
    LastWorldCombatSeconds=-1; WorldCombatFractionalMilliseconds=0; WorldCombatClockWorld.Reset();
    NativeEncounterRecoveryStatus=bNativeRecoveryAwaitingWorld
        ? TEXT("Encounter recovered; waiting for its real World bodies, casts and independent flights.")
        : TEXT("Turn encounter recovered at its last committed action.");
    PendingNativeRecoveryRetry={}; Restored=true;
    // Restore is a presentation refresh, not a new combat action or World event.
    QueueNativeCombatPublication(Committed,{},nullptr,false);
    return true;
}
bool UOGGameCoreSubsystem::CompleteNativeWorldRecovery(FString& Error)
{
    Error.Reset();
    if (!RequireNativeCombatHandoffReady(Error)) return false;
    if (!IsInGameThread() || bSubmittingNativeAction || !bCoreReady || bReleasingCanonicalRuntime)
    { Error=TEXT("World recovery waits for the settled native game thread."); return false; }
    if (!bNativeRecoveryAwaitingWorld) return true;
    if (!OwnedLuminousTurnBattle || !GetWorld()) { Error=TEXT("Recovered World is not available."); return false; }
    // Body spawn, placement and motion setup can call back into game code.
    // Do not admit a nested action, checkpoint or World replacement before the group handoff.
    TGuardValue<bool> Activating(bSubmittingNativeAction,true);
    const auto* RecoveryBattle=OwnedLuminousTurnBattle.Get();
    const auto State=OwnedLuminousTurnBattle->GetState();
    const auto Presentation=NativeWorldRecoveryPresentation;
    const TWeakObjectPtr<UWorld> RecoveryWorld(GetWorld());
    const auto IsCurrentRecovery=[&]()
    {
        return bCoreReady && !bReleasingCanonicalRuntime && bNativeRecoveryAwaitingWorld &&
            RecoveryWorld.IsValid() && RecoveryWorld.Get()==GetWorld() && OwnedLuminousTurnBattle.Get()==RecoveryBattle &&
            OwnedLuminousTurnBattle->GetState().BattleId==State.BattleId;
    };
    const auto FindRunner=[&](const FOGEntityId& Cast)
        ->UOGWorldAbilityExecutionComponent*
    {
        if (!IsCurrentRecovery()) return nullptr;
        FOGWorldAbilityCastView View;
        if (!OwnedLuminousTurnBattle->ReadWorldCast(Cast,View)) return nullptr;
        auto* Actor=UOGCanonicalCombatActorBindingComponent::FindActualWorldActor(RecoveryWorld.Get(),State.BattleId,View.SourceUnitId);
        return Actor?Actor->FindComponentByClass<UOGWorldAbilityExecutionComponent>():nullptr;
    };
    if (State.EncounterDefinitionId.IsValid() &&
        UOGNativeEncounterReceiver::ReconnectParticipantBodies(RecoveryWorld.Get(),State)>0)
    { Error=TEXT("Recovered encounter waits for its actual participant bodies."); return false; }
    if (!IsCurrentRecovery()) { Error=TEXT("Original World recovery changed during body reconnection."); return false; }
    for (const auto& Unit:State.Units)
        if (Unit.CanAct() && !UOGCanonicalCombatActorBindingComponent::FindActualWorldActor(
            RecoveryWorld.Get(),State.BattleId,Unit.UnitEntityId))
        { Error=TEXT("Recovered encounter waits for its actual participant bodies."); return false; }

    for (const auto& Body:Presentation.Bodies)
        if (const auto* Actor=UOGCanonicalCombatActorBindingComponent::FindActualWorldActor(
            RecoveryWorld.Get(),State.BattleId,Body.UnitId); Actor && !MatchesSavedPhysicalBodySource(*Actor,Body))
        { Error=TEXT("Recovered body differs from its saved native class or movement representation."); return false; }

    struct FPreparedCast
    {
        FOGEntityId CastId;
        TWeakObjectPtr<UOGWorldAbilityExecutionComponent> Runner;
    };
    TArray<FPreparedCast> PreparedCasts;
    for (const auto& Cast:Presentation.Casts)
    {
        auto* Runner=FindRunner(Cast.CastId);
        if (!Runner) { Error=TEXT("Recovered encounter waits for its native cast runner."); return false; }
        if (!Runner->CanRecoverAcceptedCast(Cast,Error)) return false;
        PreparedCasts.Add(FPreparedCast{Cast.CastId,TWeakObjectPtr<UOGWorldAbilityExecutionComponent>(Runner)});
    }
    for (int32 Index=0;Index<PreparedCasts.Num();++Index)
    {
        const auto& Prepared=PreparedCasts[Index];
        auto* Runner=Prepared.Runner.Get();
        if (!Runner || FindRunner(Prepared.CastId)!=Runner)
        { Error=TEXT("Recovered cast runner changed before native preparation."); return false; }
        if (!Runner->RecoverAcceptedCast(Presentation.Casts[Index],Error))
        { if (Error.IsEmpty()) Error=TEXT("Recovered cast is not physically prepared."); return false; }
    }
    const auto IsRequiredBody=[&](const FOGEntityId& UnitId)
    {
        return State.Units.ContainsByPredicate([&](const auto& Unit){return Unit.UnitEntityId==UnitId && Unit.CanAct();});
    };
    const auto BodyMatchesSavedState=[](const AActor& Actor,const FOGCombatBodyCheckpoint& Body)
    {
        if (!MatchesSavedPhysicalBodySource(Actor,Body) || !Actor.GetActorTransform().Equals(Body.Transform)) return false;
        if (Body.bHasActorHiddenState && Actor.IsHidden()!=Body.bActorHidden) return false;
        if (!Body.bCharacterMovement) return true;
        const auto* Character=Cast<ACharacter>(&Actor);
        const auto* Movement=Character?Character->GetCharacterMovement():nullptr;
        if (!Movement) return false;
        return Movement->MovementMode==static_cast<EMovementMode>(Body.MovementMode) &&
            (Body.MovementMode!=MOVE_Custom || Movement->CustomMovementMode==Body.CustomMovementMode) &&
            Movement->Velocity.Equals(Body.Velocity);
    };
    struct FPlacedBody
    {
        int32 CheckpointIndex;
        TWeakObjectPtr<AActor> Actor;
    };
    TArray<FPlacedBody> PlacedBodies;
    for (int32 BodyIndex=0;BodyIndex<Presentation.Bodies.Num();++BodyIndex)
    {
        const auto& Body=Presentation.Bodies[BodyIndex];
        if (!IsCurrentRecovery()) { Error=TEXT("Original World recovery changed during physical placement."); return false; }
        auto* Actor=UOGCanonicalCombatActorBindingComponent::FindActualWorldActor(RecoveryWorld.Get(),State.BattleId,Body.UnitId);
        if (!Actor)
        {
            if (IsRequiredBody(Body.UnitId)) { Error=TEXT("Recovered encounter lost a required saved body."); return false; }
            continue; // An optional, inactive body may still be unstreamed.
        }
        if (!MatchesSavedPhysicalBodySource(*Actor,Body))
        { Error=TEXT("Recovered body changed its native class or movement representation before placement."); return false; }
        const TWeakObjectPtr<AActor> Placed(Actor);
        const auto StillPlaced=[&]()
        {
            return IsCurrentRecovery() && Placed.IsValid() &&
                UOGCanonicalCombatActorBindingComponent::FindActualWorldActor(RecoveryWorld.Get(),State.BattleId,Body.UnitId)==Placed.Get();
        };
        if (!Actor->GetActorTransform().Equals(Body.Transform))
            Actor->SetActorTransform(Body.Transform,false,nullptr,ETeleportType::TeleportPhysics);
        if (!StillPlaced() || !Placed->GetActorTransform().Equals(Body.Transform))
        { Error=TEXT("Recovered body changed or could not reach its saved physical placement."); return false; }
        if (Body.bCharacterMovement)
        {
            auto* Character=Cast<ACharacter>(Placed.Get());
            auto* Movement=Character?Character->GetCharacterMovement():nullptr;
            if (!Movement) { Error=TEXT("Recovered body lacks its saved native Character movement."); return false; }
            Movement->SetMovementMode(static_cast<EMovementMode>(Body.MovementMode),Body.CustomMovementMode);
            if (!StillPlaced() || Character->GetCharacterMovement()!=Movement)
            { Error=TEXT("Recovered body changed during movement restoration."); return false; }
            Movement->Velocity=Body.Velocity;
        }
        if (Body.bHasActorHiddenState)
        {
            Placed->SetActorHiddenInGame(Body.bActorHidden);
            if (!StillPlaced()) { Error=TEXT("Recovered body changed during exact visibility restoration."); return false; }
        }
        if (!BodyMatchesSavedState(*Placed.Get(),Body))
        { Error=TEXT("Recovered body could not apply its saved movement state."); return false; }
        PlacedBodies.Add(FPlacedBody{BodyIndex,Placed});
    }

    if (!IsCurrentRecovery()) { Error=TEXT("Original World recovery changed before activation."); return false; }
    for (const auto& Unit:State.Units)
        if (Unit.CanAct() && !UOGCanonicalCombatActorBindingComponent::FindActualWorldActor(
            RecoveryWorld.Get(),State.BattleId,Unit.UnitEntityId))
        { Error=TEXT("Recovered encounter lost a required native body before activation."); return false; }
    for (const auto& Prepared:PreparedCasts)
    {
        auto* Runner=Prepared.Runner.Get();
        if (!Runner || FindRunner(Prepared.CastId)!=Runner)
        { Error=TEXT("Recovered cast runner changed during physical placement."); return false; }
    }
    for (const auto& Placed:PlacedBodies)
    {
        const auto& Body=Presentation.Bodies[Placed.CheckpointIndex];
        const auto* Actor=UOGCanonicalCombatActorBindingComponent::FindActualWorldActor(
            RecoveryWorld.Get(),State.BattleId,Body.UnitId);
        if (!Actor && !IsRequiredBody(Body.UnitId)) continue;
        if (!Actor || Actor!=Placed.Actor.Get() || !BodyMatchesSavedState(*Actor,Body))
        { Error=TEXT("A saved native body changed before recovery activation."); return false; }
    }
    // Keep gameplay fenced throughout native activation. If any runner
    // refuses or loses custody, pause the original preparations and retry.
    const auto PausePrepared=[&]()
    {
        for (const auto& Pending:PreparedCasts)
            if (auto* Runner=Pending.Runner.Get(); Runner && Runner->GetActiveCastId()==Pending.CastId)
                Runner->PausePreparedRecoveredCast();
    };
    for (const auto& Prepared:PreparedCasts)
    {
        auto* Runner=Prepared.Runner.Get();
        if (!Runner || FindRunner(Prepared.CastId)!=Runner ||
            !Runner->ResumePreparedRecoveredCast(Prepared.CastId,Error) ||
            FindRunner(Prepared.CastId)!=Runner)
        {
            PausePrepared();
            if (Error.IsEmpty()) Error=TEXT("Recovered cast activation did not retain its original native runner.");
            return false;
        }
    }
    if (!IsCurrentRecovery() || PreparedCasts.ContainsByPredicate([&](const auto& Prepared)
        { return !Prepared.Runner.IsValid() || FindRunner(Prepared.CastId)!=Prepared.Runner.Get(); }))
    {
        PausePrepared();
        Error=TEXT("Original World recovery changed during native activation.");
        return false;
    }
    if (auto* Fields=RecoveryWorld->GetSubsystem<UOGNativeBattlefieldSubsystem>();
        !Fields || !Fields->Recover(*this,*OwnedLuminousTurnBattle,Error))
    { PausePrepared(); return false; }
    if (!IsCurrentRecovery())
    { PausePrepared(); Error=TEXT("Original World recovery changed while its native fields were restored."); return false; }
    UOGNativeWorldProjectileSubsystem* Projectiles=nullptr;
    if (!Presentation.IndependentProjectiles.IsEmpty() || OwnedLuminousTurnBattle->HasIndependentWorldProjectiles())
    {
        Projectiles=RecoveryWorld->GetSubsystem<UOGNativeWorldProjectileSubsystem>();
        if (!Projectiles || !Projectiles->PrepareRecovery(*this,*OwnedLuminousTurnBattle,Presentation.IndependentProjectiles,Error))
        { PausePrepared(); if (Error.IsEmpty()) Error=TEXT("Independent flight recovery waits for its exact saved native projection."); return false; }
    }
    if (!IsCurrentRecovery() || IsNativeCombatHandoffPending() || PreparedCasts.ContainsByPredicate([&](const auto& Prepared)
        {return !Prepared.Runner.IsValid() || FindRunner(Prepared.CastId)!=Prepared.Runner.Get();}))
    { PausePrepared(); Error=TEXT("Original World recovery changed before the complete native flight handoff."); return false; }
    bNativeRecoveryBodiesRestored=true;
    bNativeRecoveryAwaitingWorld=false;
    if (Projectiles && !Projectiles->CommitRecovery(Error))
    {
        if (RecoveryWorld.IsValid() && RecoveryWorld.Get()==GetWorld() && OwnedLuminousTurnBattle.Get()==RecoveryBattle &&
            OwnedLuminousTurnBattle->GetState().BattleId==State.BattleId)
        { bNativeRecoveryAwaitingWorld=true; bNativeRecoveryBodiesRestored=false; }
        PausePrepared(); return false;
    }
    LastWorldCombatSeconds=-1; WorldCombatFractionalMilliseconds=0;
    NativeEncounterRecoveryStatus=TEXT("World encounter recovered; native bodies, casts and independent flights reconnected.");
    return true;
}
