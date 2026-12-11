#include "Runtime/OGGameCoreSubsystem.h"
#include "Async/Async.h"
#include "World/OGFactionWarService.h"

void UOGGameCoreSubsystem::BindWorldEventFeed()
{
    if (!bCoreReady || bReleasingCanonicalRuntime || !WorldStore || !WorldStore->IsOpen()) return;
    const auto Feed=WorldStore->GetCommittedEventFeed();
    if (Feed==ObservedWorldEventFeed) return;
    if (ObservedWorldEventFeed) ObservedWorldEventFeed->Remove(WorldEventFeedHandle);
    QueuedCommittedWorldEvents.Reset(); ObservedWorldEventFeed=Feed; ++WorldEventFeedGeneration;
    if (Feed) WorldEventFeedHandle=Feed->AddUObject(this,&ThisClass::QueueCommittedWorldEvents,WorldEventFeedGeneration);
}
void UOGGameCoreSubsystem::ReleaseWorldEventFeed()
{
    ++WorldEventFeedGeneration;
    if (ObservedWorldEventFeed) ObservedWorldEventFeed->Remove(WorldEventFeedHandle);
    ObservedWorldEventFeed.Reset(); WorldEventFeedHandle.Reset(); QueuedCommittedWorldEvents.Reset();
    EntityEventFeeds.Reset();
}
void UOGGameCoreSubsystem::QueueCommittedWorldEvents(const TArray<FOGWorldEvent>& Events,uint64 Generation)
{
    if (!IsInGameThread())
    {
        TWeakObjectPtr<UOGGameCoreSubsystem> Weak(this);
        AsyncTask(ENamedThreads::GameThread,[Weak,Batch=Events,Generation]()
        { if (auto* Core=Weak.Get()) Core->QueueCommittedWorldEvents(Batch,Generation); });
        return;
    }
    if (Generation==WorldEventFeedGeneration && bCoreReady && !bReleasingCanonicalRuntime)
    {
        QueuedCommittedWorldEvents.Append(Events);
        // Only committed release events request publication. The actual
        // native host and exact release witness are checked outside this callback.
        if (Events.ContainsByPredicate([](const FOGWorldEvent& Event)
            { return Event.EventType==TEXT("world_director.activated"); }))
            bReleasedDefinitionPublicationPending=true;
    }
}
TSharedPtr<FOGWorldStoreCommittedEvents> UOGGameCoreSubsystem::GetEntityEventFeed(const FOGEntityId& Entity)
{
    if (!Entity.IsValid()) return nullptr;
    BindWorldEventFeed();
    auto& Feed=EntityEventFeeds.FindOrAdd(Entity);
    if (!Feed) Feed=MakeShared<FOGWorldStoreCommittedEvents>();
    return Feed;
}
void UOGGameCoreSubsystem::FlushCommittedWorldEvents()
{
    if (bFlushingCommittedWorldEvents || bSubmittingNativeAction || IsNativeCombatHandoffPending() || !bCoreReady || bReleasingCanonicalRuntime ||
        !WorldStore || WorldStore->IsWriteTransactionActive() || QueuedCommittedWorldEvents.IsEmpty()) return;
    TGuardValue<bool> Guard(bFlushingCommittedWorldEvents,true);
    const uint64 Generation=WorldEventFeedGeneration;
    auto Batch=MoveTemp(QueuedCommittedWorldEvents); QueuedCommittedWorldEvents.Reset();
    TMap<FOGEntityId,TArray<FOGWorldEvent>> ByEntity;
    bool StrategicPhysicalBoundary=false;
    for (const auto& Event:Batch)
    {
        if (WorldStrategicRuntime && (Event.EventType==TEXT("combat.turn_action_resolved") ||
            Event.EventType==TEXT("combat.ruler_command") || Event.EventType==TEXT("combat.world_impact_resolved") ||
            Event.EventType==TEXT("combat.native_fields_observed") || Event.EventType==TEXT("combat.earned_kits_admitted") ||
            Event.EventType==TEXT("combat.world_projectile_launched") || Event.EventType==TEXT("combat.world_projectile_contact") ||
            Event.EventType==TEXT("combat.world_projectile_retired") ||
            (Event.EventType==TEXT("combat.world_clock_advanced") || Event.EventType==TEXT("combat.world_party_configured") || Event.EventType==TEXT("combat.world_party_switched") || Event.EventType==TEXT("combat.world_withdrawal_changed"))))
        {
            FString Error;
            if (!FOGFactionWarService(*WorldStore).ObservePhysicalCombatReceipt(Event.EventId,Event.WorldTick,Error))
                UE_LOG(LogTemp,Warning,TEXT("Military physical consequence remains unresolved: %s"),*Error);
            else StrategicPhysicalBoundary=true;
        }
        if (OwnedLuminousTurnBattle && Event.EventType==TEXT("object_action_applied") && Event.PrimaryEntity==ActiveCombatRulerId)
        {
            bool HealthChanged=false; FString Error;
            if (!OwnedLuminousTurnBattle->ReconcileCommittedHealth(*WorldStore,ActiveCombatRulerId,Event.WorldTick,
                GetCanonicalWorldTick(),HealthChanged,Error,&Event))
                UE_LOG(LogTemp,Warning,TEXT("Encounter health reconciliation: %s"),*Error);
            if (HealthChanged)
            {
                QueueNativeCombatPublication(Event,{},nullptr,false);
                if (IsNativeCombatHandoffPending())
                {
                    // No general event consumers have seen this batch yet.
                    // Reconciliation is idempotent; preserve delivery while
                    // the exact native health notification waits for handoff.
                    QueuedCommittedWorldEvents.Insert(Batch,0);
                    return;
                }
                if (!bCoreReady || bReleasingCanonicalRuntime || Generation!=WorldEventFeedGeneration) return;
            }
        }
        TSet<FOGEntityId> Subjects; if (Event.PrimaryEntity.IsValid()) Subjects.Add(Event.PrimaryEntity);
        for (const auto& Id:Event.RelatedEntities) if (Id.IsValid()) Subjects.Add(Id);
        for (const auto& Id:Subjects)
            if (const auto* Feed=EntityEventFeeds.Find(Id); Feed && (*Feed)->IsBound()) ByEntity.FindOrAdd(Id).Add(Event);
    }
    if (StrategicPhysicalBoundary && WorldStrategicRuntime)
    {
        FString Error;
        if (!WorldStrategicRuntime->Refresh(Error))
            UE_LOG(LogTemp,Warning,TEXT("Strategic deadline recovery remains pending: %s"),*Error);
    }
    // Readers see the committed Store and the caller's completed in-memory state, outside its submission guard.
    OnCanonicalWorldEventsCommitted.Broadcast(Batch);
    if (!bCoreReady || bReleasingCanonicalRuntime || Generation!=WorldEventFeedGeneration) return;
    TArray<FOGEntityId> Ordered; ByEntity.GetKeys(Ordered);
    Ordered.Sort([](const auto& A,const auto& B){return A.ToString()<B.ToString();});
    for (const auto& Id:Ordered)
    {
        const auto* Current=EntityEventFeeds.Find(Id); TSharedPtr<FOGWorldStoreCommittedEvents> Feed;
        if (Current) Feed=*Current;
        if (Feed) Feed->Broadcast(ByEntity.FindChecked(Id));
        if (!bCoreReady || bReleasingCanonicalRuntime || Generation!=WorldEventFeedGeneration) return;
    }
    for (auto It=EntityEventFeeds.CreateIterator();It;++It) if (!It.Value()->IsBound()) It.RemoveCurrent();
}
