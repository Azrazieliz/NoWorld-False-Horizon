#include "Runtime/OGGameCoreSubsystem.h"
#include "Combat/OGCanonicalCombatActorBindingComponent.h"
#include "Combat/OGCombatActionJournal.h"
#include "Combat/OGNativeBattlefieldSubsystem.h"
#include "Combat/OGWorldAbilityExecutionComponent.h"
#include "Combat/OGNativeWorldProjectileSubsystem.h"
#include "World/OGStartingRegionPresentation.h"
#include "Engine/World.h"
#include "Interaction/OGSystemicInteractionRuntime.h"
#include "Dom/JsonObject.h"
#include "Misc/LexFromString.h"
#include "Misc/LexToString.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

bool UOGGameCoreSubsystem::RequireNativeCombatHandoffReady(FString& Error) const
{
    if (IsNativeCombatHandoffPending())
    {
        Error=NativeCombatHandoffStatus.IsEmpty()
            ? TEXT("Committed combat waits for its existing interaction to release the actual participants.")
            : NativeCombatHandoffStatus;
        return false;
    }
    if (!bSettlingNativeProjectile)
        if (const auto* Projectiles=GetWorld()?GetWorld()->GetSubsystem<UOGNativeWorldProjectileSubsystem>():nullptr;
            Projectiles && Projectiles->HasPendingPhysicalSettlement())
        {
            Error=TEXT("Native combat waits for its already observed projectile contact or range boundary to settle before later actions and clock advancement.");
            return false;
        }
    return true;
}

void UOGGameCoreSubsystem::QueueNativeCombatPublication(const FOGWorldEvent& Event,
    TArray<FOGResolvedCombatAction> Actions,FOGNativeBattlefieldTransaction* Fields,bool ReleaseDefinitions,
    const TMap<FOGEntityId,TWeakObjectPtr<AOGWorldPrototypeCharacter>>* PerfectDodgeBodies)
{
    // Gameplay has already committed. Failure here retains its exact receipt;
    // it never reports an uncommitted action or reruns costs and consequences.
    if (PendingNativeCombatPublication.IsSet() || !OwnedLuminousTurnBattle || !WorldStore ||
        !LastNativeBattleReceipt.IsValid() || !Event.EventId.IsValid())
    {
        NativeCombatHandoffStatus=TEXT("Native publication cannot replace an unresolved committed handoff.");
        return;
    }
    FPendingNativeCombatPublication Pending;
    Pending.Store=WorldStore.Get(); Pending.FrontierReceipt=LastNativeBattleReceipt;
    Pending.Ruler=ActiveCombatRulerId; Pending.State=OwnedLuminousTurnBattle->GetState();
    Pending.Event=Event; Pending.Actions=MoveTemp(Actions); Pending.bReleaseCompletedDefinitions=ReleaseDefinitions;
    if (PerfectDodgeBodies) Pending.PerfectDodgeBodies=*PerfectDodgeBodies;
    if (Fields) Pending.Fields=MakeShared<FOGNativeBattlefieldTransaction>(MoveTemp(*Fields));
    PendingNativeCombatPublication=MoveTemp(Pending);
    FString Error;
    if (!CompletePendingNativeCombatHandoff(Error))
        UE_LOG(LogTemp,Warning,TEXT("Committed combat presentation awaits interaction handoff: %s"),*Error);
}

bool UOGGameCoreSubsystem::CompletePendingNativeCombatHandoff(FString& Error)
{
    Error.Reset();
    if (!PendingNativeCombatPublication.IsSet()) return true;
    if (!IsInGameThread() || !bCoreReady || bReleasingCanonicalRuntime || bEvaluatingCanonicalCombatTransaction ||
        !WorldStore || !WorldStore->IsOpen() || WorldStore->IsWriteTransactionActive())
    { Error=TEXT("Committed combat handoff waits for the owning idle World store."); NativeCombatHandoffStatus=Error; return false; }
    const auto IsCurrent=[&]()
    {
        if (!PendingNativeCombatPublication.IsSet() || !OwnedLuminousTurnBattle) return false;
        const auto& Pending=PendingNativeCombatPublication.GetValue();
        return WorldStore.Get()==Pending.Store && LastNativeBattleReceipt==Pending.FrontierReceipt &&
            ActiveCombatRulerId==Pending.Ruler &&
            FOGTurnBattleState::StaticStruct()->CompareScriptStruct(&OwnedLuminousTurnBattle->GetState(),&Pending.State,0);
    };
    TWeakObjectPtr<UOGWorldAbilityExecutionComponent> DeferredRunner;
    FOGEntityId DeferredCast,DeferredBattle;
    {
        TGuardValue<bool> Publishing(bSubmittingNativeAction,true);
        if (!IsCurrent())
        { Error=TEXT("Pending combat handoff no longer matches its exact committed state and receipt."); NativeCombatHandoffStatus=Error; return false; }
        auto& Pending=PendingNativeCombatPublication.GetValue();
        bool Released=false;
        const bool HandedOff=FOGSystemicInteractionRuntime::HandoffActiveSessionsForCombat(*WorldStore,Pending.State,
            Pending.FrontierReceipt,GetCanonicalWorldTick(),Error,&Released);
        Pending.bRecoveryRefreshRequired|=Released;
        if (!HandedOff)
        { if (Error.IsEmpty()) Error=TEXT("An affected interaction has not released its committed participants."); NativeCombatHandoffStatus=Error; return false; }
        if (!IsCurrent())
        { Error=TEXT("The owning encounter changed during interaction suspension."); NativeCombatHandoffStatus=Error; return false; }
        bool RetainedRefresh=false;
        const bool RetainedSettled=SettleRetainedNativeCombatHandoff(RetainedRefresh,Error);
        Pending.bRecoveryRefreshRequired|=RetainedRefresh;
        if (!RetainedSettled)
        { NativeCombatHandoffStatus=Error; return false; }
        if (Pending.bRecoveryRefreshRequired && !RefreshNativeCombatHandoffCheckpoint(Error))
        { NativeCombatHandoffStatus=Error; return false; }
        if (!IsCurrent())
        { Error=TEXT("Combat publication lost its original released-body checkpoint boundary."); NativeCombatHandoffStatus=Error; return false; }
        auto Publication=MoveTemp(PendingNativeCombatPublication.GetValue());
        PendingNativeCombatPublication.Reset(); NativeCombatHandoffStatus.Reset();
        DeferredRunner=Publication.DeferredRunner; DeferredCast=Publication.DeferredCast;
        DeferredBattle=Publication.State.BattleId;
        // Retained staged actors have remained hidden. Their native projection
        // and all body/motion notifications follow the successful handoff.
        if (Publication.Fields) Publication.Fields->Commit(*OwnedLuminousTurnBattle);
        OnNativeBattleStateCommitted.Broadcast(Publication.State,Publication.Event.EventId);
        for (const auto& Action:Publication.Actions)
            PublishNativeAction(Action,Publication.Event,Publication.State);
        for (const auto& Witness:Publication.PerfectDodgeBodies)
            if (auto* Body=Witness.Value.Get(); Body &&
                UOGCanonicalCombatActorBindingComponent::FindActualWorldActor(GetWorld(),Publication.State.BattleId,Witness.Key)==Body)
                Body->NotifyPerfectDodge();
        // All canonical consumers have seen the full root, including its
        // reactions. Never truncate a staged, failed or replaced publication.
        if (OwnedLuminousTurnBattle && LastNativeBattleReceipt==Publication.FrontierReceipt &&
            OwnedLuminousTurnBattle->GetState().BattleId==Publication.State.BattleId)
            OwnedLuminousTurnBattle->CompactSettledHistory(false);
        if (Publication.bReleaseCompletedDefinitions) ReleaseCompletedEncounterDefinitions();
    }
    // A deferred start is already accepted. Only attach its original physical
    // runner after publication; do not replay BeginWorldAbility or any costs.
    if (auto* Runner=DeferredRunner.Get(); Runner && DeferredCast.IsValid())
    {
        FString AdoptionError;
        if (!Runner->AdoptCommittedNativeStart(DeferredBattle,DeferredCast,AdoptionError))
            Runner->Status=AdoptionError;
    }
    return true;
}

bool UOGGameCoreSubsystem::RefreshNativeCombatHandoffCheckpoint(FString& Error)
{
    if (!PendingNativeCombatPublication.IsSet() || !bSubmittingNativeAction || !OwnedLuminousTurnBattle ||
        !WorldStore || !WorldStore->IsOpen() || WorldStore->IsWriteTransactionActive())
    { Error=TEXT("Interaction handoff recovery refresh requires its owning committed boundary."); return false; }
    auto& Pending=PendingNativeCombatPublication.GetValue();
    auto* Store=WorldStore.Get();
    const auto* Battle=OwnedLuminousTurnBattle.Get();
    const int64 Tick=GetCanonicalWorldTick();
    if (Pending.Store!=Store || Pending.FrontierReceipt!=LastNativeBattleReceipt || Pending.Ruler!=ActiveCombatRulerId ||
        !FOGTurnBattleState::StaticStruct()->CompareScriptStruct(&Battle->GetState(),&Pending.State,0))
    { Error=TEXT("Interaction handoff lost the exact combat state awaiting its released body checkpoint."); return false; }
    if (!Store->BeginTransaction(Error)) return false;
    const auto Fail=[&]() { FString Ignored; Store->RollbackTransaction(Ignored); return false; };
    FOGCanonicalTransactionFrame Frame;
    if (!Store->TryGetActiveTransactionFrame(Frame))
    { Error=TEXT("Cannot establish the released-body checkpoint transaction."); return Fail(); }
    bool Found=false; FName Kind; FString Json; int64 Revision=0;
    if (!Store->TryReadEntity(FOGCombatActionJournal::EncounterRecoveryRecordId(Pending.Ruler),
        Found,Kind,Json,Revision,Error)) return Fail();
    TSharedPtr<FJsonObject> Record; FString Schema,Ruler,BattleId,ReceiptId,ExactTick; int64 SavedTick=-1;
    if (!Found || Kind!=TEXT("native_encounter_recovery") ||
        !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json),Record) || !Record ||
        !Record->TryGetStringField(TEXT("schema"),Schema) || Schema!=TEXT("noworld.native_encounter_recovery.v1") ||
        !Record->TryGetStringField(TEXT("ruler_id"),Ruler) || Ruler!=Pending.Ruler.ToString() ||
        !Record->TryGetStringField(TEXT("battle_id"),BattleId) || BattleId!=Pending.State.BattleId.ToString() ||
        !Record->TryGetStringField(TEXT("receipt_id"),ReceiptId) || ReceiptId!=Pending.FrontierReceipt.ToString() ||
        !Record->TryGetStringField(TEXT("world_tick_exact"),ExactTick) || !LexTryParseString(SavedTick,*ExactTick) ||
        ExactTick!=LexToString(SavedTick) || SavedTick<0 || SavedTick>Tick)
    { Error=TEXT("The released-body checkpoint no longer owns the original recovery receipt."); return Fail(); }
    FOGWorldEvent Receipt; Receipt.EventId=Pending.FrontierReceipt; Receipt.WorldTick=Tick;
    // Capture only presentation under the existing combat receipt. The owned
    // battle, clocks, costs, action IDs, rewards and root event remain unchanged.
    {
        TGuardValue<bool> Settled(bInteractionHandoffSettledForCheckpoint,true);
        if (!PersistNativeEncounter(*Battle,Pending.Ruler,Receipt,nullptr,false,Error)) return Fail();
    }
    FOGCanonicalTransactionFrame After;
    if (WorldStore.Get()!=Store || OwnedLuminousTurnBattle.Get()!=Battle || LastNativeBattleReceipt!=Pending.FrontierReceipt ||
        GetCanonicalWorldTick()!=Tick || !Store->TryGetActiveTransactionFrame(After) || After!=Frame)
    { Error=TEXT("The released-body checkpoint changed its canonical boundary before commit."); return Fail(); }
    if (!Store->CommitTransaction(Error)) return Fail();
    Pending.bRecoveryRefreshRequired=false;
    return true;
}

bool UOGGameCoreSubsystem::DeferCommittedWorldStart(UOGWorldAbilityExecutionComponent& Runner,
    const FOGEntityId& Cast,FString& Error)
{
    if (!PendingNativeCombatPublication.IsSet() || !OwnedLuminousTurnBattle)
    { Error=TEXT("The committed World start has no pending native handoff."); return false; }
    auto& Pending=PendingNativeCombatPublication.GetValue();
    const auto* Request=NativeWorldCastRequests.Find(Cast);
    if (Pending.Store!=WorldStore.Get() || Pending.FrontierReceipt!=LastNativeBattleReceipt ||
        Pending.Event.EventType!=TEXT("combat.world_cast_started") || !Request || Request->ActionId!=Cast ||
        Pending.State.BattleId!=OwnedLuminousTurnBattle->GetState().BattleId ||
        Runner.Core.Get()!=this || Runner.GetWorld()!=GetWorld() ||
        UOGCanonicalCombatActorBindingComponent::FindActualWorldActor(GetWorld(),Pending.State.BattleId,Request->SourceUnitId)!=Runner.GetOwner() ||
        !Runner.PendingStart || !Runner.PendingStart->Action ||
        !Runner.OwnsPendingStart(*OwnedLuminousTurnBattle,*Runner.PendingStart->Action) ||
        Runner.PendingStart->Action->ActionId!=Cast || Pending.DeferredCast.IsValid())
    { Error=TEXT("The deferred World start lost its exact committed request or original physical runner."); return false; }
    Pending.DeferredRunner=&Runner; Pending.DeferredCast=Cast;
    return true;
}
