#include "Runtime/OGWorldStrategicRuntime.h"
#include "World/OGCharacterWorldStateService.h"
#include "World/OGIndividualAutonomyService.h"
#include "World/OGWorldExplorationService.h"
#include "Narrative/OGNarrativeService.h"
#include "Objects/OGObjectActionService.h"
#include "Progression/OGCharacterAdvancementService.h"
#include "Dom/JsonObject.h"
#include "Misc/SecureHash.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"

namespace
{
FOGEntityId LivingId(const FString& Text)
{ FGuid G; FGuid::ParseExact(FMD5::HashAnsiString(*Text),EGuidFormats::Digits,G); return FOGEntityId(G); }
FString LivingJson(const TSharedPtr<FJsonObject>& Object)
{ FString Text; FJsonSerializer::Serialize(Object.ToSharedRef(),TJsonWriterFactory<>::Create(&Text)); return Text; }
bool LivingParse(const FString& Text,TSharedPtr<FJsonObject>& Out,FString& Error)
{
    if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text),Out) || !Out)
    { Error=TEXT("Canonical Living World observation state must remain an object."); return false; }
    return true;
}
FOGEntityId LivingField(const TSharedPtr<FJsonObject>& O,const TCHAR* K)
{ FString S; FGuid G; return O->TryGetStringField(K,S) && FGuid::Parse(S,G)?FOGEntityId(G):FOGEntityId(); }
}

bool FOGWorldStrategicRuntime::IngestCanonicalReceipts(int64 Tick,FString& Error)
{
    const auto CursorId=LivingId(TEXT("noworld:living_world_receipt_cursor:v1"));
    bool Found=false; FName Kind; FString Text; int64 Revision=0;
    if (!Store.TryReadEntity(CursorId,Found,Kind,Text,Revision,Error)) return false;
    TSharedPtr<FJsonObject> Cursor=MakeShared<FJsonObject>();
    if (Found && (Kind!=TEXT("canonical_receipt_cursor") || !LivingParse(Text,Cursor,Error))) return false;
    if (!Found)
    {
        Cursor->SetStringField(TEXT("consumer"),TEXT("world.strategic_execution.v1"));
        if (!Store.UpsertEntity(CursorId,TEXT("canonical_receipt_cursor"),Tick,LivingJson(Cursor),Error)) return false;
    }
    auto After=LivingField(Cursor,TEXT("after_event_id"));
    const int32 BatchSize=Clock.GetPolicy().MaxDueActionsPerPump;
    if (BatchSize<=0) { Error=TEXT("Canonical receipt ingestion requires the existing clock's configured work budget."); return false; }
    FOGCharacterWorldStateService Individuals(Store); FOGIndividualAutonomyService Autonomy(Store);
    TMap<FName,bool> WatchedTypes;
    TMap<FName,bool> AdvancementTypes;
    for (;;)
    {
        TArray<FOGWorldEvent> Events;
        if (!Store.ListWorldEventsAfterEvent(After,BatchSize,Events,Error)) return false;
        if (Events.IsEmpty()) break;
        for (const auto& Event:Events)
        {
            bool Advancement=false;
            if (const bool* Cached=AdvancementTypes.Find(Event.EventType)) Advancement=*Cached;
            else
            {
                if (!FOGCharacterAdvancementService::WatchesEventType(Event.EventType,Advancement,Error)) return false;
                AdvancementTypes.Add(Event.EventType,Advancement);
            }
            if (Advancement && Event.WorldTick>=0)
            {
                // Independent due phase: its actual qualification and loss
                // envelope are assessed after earlier same-tick lifecycle work.
                FOGStrategicScheduleSpec S; S.SubjectId=Event.EventId;
                S.OwnerId=Event.PrimaryEntity.IsValid()?Event.PrimaryEntity:CursorId;
                S.Kind=TEXT("character_advancement_receipt"); S.Tick=Tick;
                S.Earliest=S.Latest=S.PreferredStart=S.PreferredEnd=FMath::Max(Tick,Event.WorldTick);
                S.ContentId=FOGContentId(TEXT("world_runtime:advancement_receipt/")+Event.EventId.ToString());
                auto P=MakeShared<FJsonObject>(); P->SetStringField(TEXT("source_event_id"),Event.EventId.ToString());
                P->SetStringField(TEXT("source_event_type"),Event.EventType.ToString());
                P->SetStringField(TEXT("source_world_tick_exact"),LexToString(Event.WorldTick));
                P->SetStringField(TEXT("audit_reason"),TEXT("Resolve authored character development from the actual canonical receipt."));
                S.ProvenanceJson=LivingJson(P); FOGWorldDirectorScheduleRecord Scheduled;
                if (!Schedule(S,Scheduled,Error)) return false;
            }
            bool Watches=false;
            if (const bool* Cached=WatchedTypes.Find(Event.EventType)) Watches=*Cached;
            else
            {
                bool Life=false,Knowledge=false,Action=false,Narrative=false;
                if (!FOGCharacterWorldStateService::WatchesIndividualEventType(Event.EventType,Life,Error,Host) ||
                    !Individuals.WatchesKnowledgeEventType(Event.EventType,Knowledge,Error) ||
                    !Autonomy.WatchesEventType(Event.EventType,Action,Error) ||
                    !FOGNarrativeService::WatchesEventType(Event.EventType,Narrative,Error)) return false;
                Watches=Life || Knowledge || Action || Narrative || FOGWorldExplorationService::WatchesEcologyEventType(Event.EventType) ||
                    FOGObjectActionService::WatchesEventType(Event.EventType);
                // Scheduler bookkeeping is never itself a witnessed physical or social act.
                if (Event.EventType==TEXT("world_strategic.timer_issued") ||
                    Event.EventType==TEXT("living_world.observation_completed") ||
                    Event.EventType==TEXT("world_director.offline_catchup_governed")) Watches=false;
                WatchedTypes.Add(Event.EventType,Watches);
            }
            if (Watches && (Event.EventType==TEXT("world_director.scheduled") || Event.EventType==TEXT("world_director.delayed") ||
                Event.EventType==TEXT("world_director.activated") || Event.EventType==TEXT("world_director.completed")))
            {
                bool HasSchedule=false; FOGWorldDirectorScheduleRecord RelatedSchedule;
                if (!Store.TryReadWorldDirectorSchedule(Event.PrimaryEntity,HasSchedule,RelatedSchedule,Error)) return false;
                if (HasSchedule)
                {
                    TSharedPtr<FJsonObject> Provenance;
                    if (!LivingParse(RelatedSchedule.DecisionProvenanceJson,Provenance,Error)) return false;
                    FString ScheduledKind; Provenance->TryGetStringField(TEXT("action_kind"),ScheduledKind);
                    if (ScheduledKind==TEXT("living_world_receipt")) Watches=false;
                }
            }
            if (Watches && Event.WorldTick>=0)
            {
                FOGStrategicScheduleSpec S; S.SubjectId=Event.EventId;
                S.OwnerId=Event.PrimaryEntity.IsValid()?Event.PrimaryEntity:CursorId;
                S.Kind=TEXT("living_world_receipt"); S.Tick=Tick;
                S.Earliest=S.Latest=S.PreferredStart=S.PreferredEnd=FMath::Max(Tick,Event.WorldTick);
                S.ContentId=FOGContentId(TEXT("world_runtime:receipt/")+Event.EventId.ToString());
                auto Provenance=MakeShared<FJsonObject>();
                Provenance->SetStringField(TEXT("source_event_id"),Event.EventId.ToString());
                Provenance->SetStringField(TEXT("source_event_type"),Event.EventType.ToString());
                Provenance->SetStringField(TEXT("source_world_tick_exact"),LexToString(Event.WorldTick));
                Provenance->SetStringField(TEXT("audit_reason"),TEXT("Observe a real canonical receipt through the existing Living World execution consumers."));
                S.ProvenanceJson=LivingJson(Provenance);
                FOGWorldDirectorScheduleRecord Scheduled;
                if (!Schedule(S,Scheduled,Error)) return false;
            }
            After=Event.EventId;
        }
        Cursor->SetStringField(TEXT("after_event_id"),After.ToString());
        Cursor->SetStringField(TEXT("updated_world_tick_exact"),LexToString(Tick));
        if (!Store.UpsertEntity(CursorId,TEXT("canonical_receipt_cursor"),Tick,LivingJson(Cursor),Error)) return false;
        if (Events.Num()<BatchSize) break;
    }
    return true;
}

bool FOGWorldStrategicRuntime::ObserveCharacterAdvancement(const FOGEntityId& SourceId,int64 Tick,
    FString& Outcome,FString& Error)
{
    const auto Completion=LivingId(TEXT("character_advancement_observed:")+SourceId.ToString());
    bool Found=false; FOGWorldEvent Previous,Source;
    if (!Store.TryReadWorldEvent(Completion,Found,Previous,Error)) return false;
    if (Found) { Outcome=Previous.PayloadJson; return true; }
    if (!Store.TryReadWorldEvent(SourceId,Found,Source,Error) || !Found || Source.WorldTick>Tick) return false;
    const FOGWorldStrategicEffectExecutor Effects=
        [this](const auto& Batch,const auto& Context,const auto& Cause,bool& Succeeded,FString& Reason,FString& E)
        { return ApplyEffects(Batch,Context,Cause,Succeeded,Reason,E); };
    bool Applied=false; TSharedPtr<FJsonObject> Consequences;
    if (!FOGCharacterAdvancementService(Store,Host,KitBoundary).ObserveCanonicalEvent(SourceId,Tick,Effects,Error,&Applied,&Consequences)) return false;
    bool Deferred=false;
    if (Consequences && Consequences->HasField(TEXT("has_deferred_opportunities")) &&
        !Consequences->TryGetBoolField(TEXT("has_deferred_opportunities"),Deferred))
    { Error=TEXT("Character observation lost its retained opportunity outcome."); return false; }
    auto Result=MakeShared<FJsonObject>(); Result->SetStringField(TEXT("source_event_id"),SourceId.ToString());
    Result->SetBoolField(TEXT("effects_applied"),Applied); Result->SetStringField(TEXT("status"),Deferred?TEXT("deferred"):TEXT("observed"));
    const TArray<TSharedPtr<FJsonValue>>* Scopes=nullptr;
    if (Consequences && Consequences->TryGetArrayField(TEXT("consequence_scopes"),Scopes))
        Result->SetArrayField(TEXT("applied_consequence_scopes"),*Scopes);
    // This due attempt completes normally, but the original source observation
    // is final only after its retained opportunities have actually settled.
    if (Deferred) { Outcome=LivingJson(Result); return true; }
    FOGWorldEvent Receipt; Receipt.EventId=Completion; Receipt.EventType=TEXT("character.advancement_observation_completed");
    Receipt.PrimaryEntity=Source.PrimaryEntity; Receipt.WorldTick=Tick; Receipt.RelatedEntities={SourceId};
    Receipt.PayloadJson=LivingJson(Result); if (!Store.AppendWorldEvent(Receipt,Error)) return false;
    Outcome=Receipt.PayloadJson; return true;
}

bool FOGWorldStrategicRuntime::ObserveCanonicalReceipt(const FOGEntityId& SourceId,int64 Tick,FString& Outcome,FString& Error)
{
    const auto CompletionId=LivingId(TEXT("living_world_observed:")+SourceId.ToString());
    bool Found=false; FOGWorldEvent Previous,Source;
    if (!Store.TryReadWorldEvent(CompletionId,Found,Previous,Error)) return false;
    if (Found) { Outcome=TEXT("{\"status\":\"already_observed\",\"effects_applied\":false}"); return true; }
    if (!Store.TryReadWorldEvent(SourceId,Found,Source,Error) || !Found || Source.WorldTick>Tick)
    { if (Error.IsEmpty()) Error=TEXT("Living World observation needs its actual nonfuture canonical receipt."); return false; }
    const FOGWorldStrategicEffectExecutor Effects=
        [this](const auto& Batch,const auto& Context,const auto& Cause,bool& Succeeded,FString& Reason,FString& E)
        { return ApplyEffects(Batch,Context,Cause,Succeeded,Reason,E); };
    bool LifeApplied=false; TSharedPtr<FJsonObject> Applied; FOGCharacterWorldStateService Individuals(Store);
    if (!Individuals.ObserveCanonicalEvent(SourceId,Tick,Effects,Error,Host,&LifeApplied,&Applied) ||
        !Individuals.ObserveKnowledgeEvent(SourceId,Tick,Error,Host) ||
        !FOGIndividualAutonomyService(Store).ObserveReceipt(SourceId,Tick,Error,Host) ||
        !FOGWorldExplorationService(Store).ObserveEcologyReceipt(SourceId,Tick,Error,Host) ||
        !FOGObjectActionService(Store).ObserveReceipt(SourceId,Tick,Error) ||
        !FOGNarrativeService(Store).ObserveReceipt(SourceId,Tick,Error)) return false;
    auto Result=MakeShared<FJsonObject>(); Result->SetStringField(TEXT("source_event_id"),SourceId.ToString());
    Result->SetStringField(TEXT("source_event_type"),Source.EventType.ToString());
    Result->SetStringField(TEXT("source_world_tick_exact"),LexToString(Source.WorldTick));
    Result->SetStringField(TEXT("observed_world_tick_exact"),LexToString(Tick));
    Result->SetBoolField(TEXT("effects_applied"),LifeApplied); Result->SetStringField(TEXT("status"),TEXT("observed"));
    const TArray<TSharedPtr<FJsonValue>>* Scopes=nullptr;
    if (Applied && Applied->TryGetArrayField(TEXT("consequence_scopes"),Scopes))
        Result->SetArrayField(TEXT("applied_consequence_scopes"),*Scopes);
    FOGWorldEvent Receipt; Receipt.EventId=CompletionId; Receipt.EventType=TEXT("living_world.observation_completed");
    Receipt.PrimaryEntity=Source.PrimaryEntity; Receipt.RelatedEntities=Source.RelatedEntities;
    Receipt.RelatedEntities.AddUnique(SourceId); Receipt.WorldTick=Tick; Receipt.PayloadJson=LivingJson(Result);
    if (!Store.AppendWorldEvent(Receipt,Error)) return false;
    Outcome=Receipt.PayloadJson; return true;
}
