#include "Runtime/OGGameCoreSubsystem.h"
#include "Combat/OGCombatActionJournal.h"
#include "Combat/OGCombatVitalityService.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

namespace
{
bool SameEntity(const FJsonObject& Object,const TCHAR* Field,const FOGEntityId& Expected)
{
    FString Text; FGuid Guid;
    return Expected.IsValid() && Object.TryGetStringField(Field,Text) && FGuid::Parse(Text,Guid) &&
        Guid.IsValid() && FOGEntityId(Guid)==Expected;
}
}

FOGCharacterKitMutationBoundary UOGGameCoreSubsystem::MakeCharacterKitMutationBoundary()
{
    const TWeakObjectPtr<UOGGameCoreSubsystem> Owner(this);
    const IOGWorldStore* Expected=WorldStore.Get();
    return [Owner,Expected](const FOGEntityId& Subject,int64 Tick,FOGCharacterKitBoundaryReadiness& Out,FString& Error)
    {
        Out={}; Error.Reset();
        const auto Wait=[&Out](const FString& Reason) { Out.Reason=Reason; return true; };
        auto* Core=Owner.Get(); auto* Store=Core?Core->GetWorldStore():nullptr;
        if (!IsInGameThread() || !Core || !Store || Store!=Expected || !Store->IsOpen() || !Store->IsWriteTransactionActive() ||
            !Subject.IsValid() || Tick<0 || !Core->CanonicalClock || !Core->CanonicalClock->IsBoundToStore(*Store))
        { Error=TEXT("A skill mutation requires its actual owning canonical runtime and active source transaction."); return false; }
        const auto* Battle=Core->OwnedLuminousTurnBattle.Get();
        const auto* Unit=Battle?Battle->GetState().Units.FindByPredicate([&](const auto& Row)
            {return Row.UnitEntityId==Subject;}):nullptr;
        if (!Battle || Battle->GetState().Status!=EOGTurnBattleStatus::Running || !Unit)
        {
            if (!FOGCombatVitalityService(*Store).IsOutsideCommittedEncounter(Subject,Out.bAvailable,Error)) return false;
            if (!Out.bAvailable)
                Out.Reason=TEXT("This participant belongs to an unsettled canonical encounter; finish or recover it before changing its learned kit.");
            return true;
        }

        if (Tick>Core->GetCanonicalWorldTick())
        { Error=TEXT("An encounter skill mutation cannot claim a future canonical boundary."); return false; }
        if (!Core->bCoreReady || Core->bReleasingCanonicalRuntime || Tick<Core->GetCanonicalWorldTick() || Core->bSubmittingNativeAction ||
            Core->bEvaluatingCanonicalCombatTransaction || Core->bNativeRecoveryAwaitingWorld ||
            Core->PendingNativeRecoveryRetry.Ruler.IsValid())
            return Wait(TEXT("An encounter skill mutation waits for its current canonical action and recovery boundary."));
        if (Core->IsNativeCombatHandoffPending())
            return Wait(Core->NativeCombatHandoffStatus.IsEmpty()?
                TEXT("An encounter skill mutation waits for its durable physical handoff."):Core->NativeCombatHandoffStatus);
        if (!Core->ActiveCombatRulerId.IsValid() || !Core->LastNativeBattleReceipt.IsValid())
        { Error=TEXT("The live encounter has no actual owning Ruler and committed receipt for a skill mutation."); return false; }
        const auto BattleId=Battle->GetState().BattleId;
        const auto ReceiptId=Core->LastNativeBattleReceipt;
        const auto RulerId=Core->ActiveCombatRulerId;
        bool Found=false; FName Kind; FString Json; int64 Revision=0;
        if (!Store->TryReadEntity(FOGCombatActionJournal::EncounterRecoveryRecordId(RulerId),
            Found,Kind,Json,Revision,Error)) return false;
        TSharedPtr<FJsonObject> Record; FString Schema,State,ExactTick; int64 SavedTick=-1;
        if (!Found || Kind!=TEXT("native_encounter_recovery") ||
            !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json),Record) || !Record ||
            !Record->TryGetStringField(TEXT("schema"),Schema) || Schema!=TEXT("noworld.native_encounter_recovery.v1") ||
            !Record->TryGetStringField(TEXT("state"),State) || State!=TEXT("available") ||
            !SameEntity(*Record,TEXT("ruler_id"),RulerId) || !SameEntity(*Record,TEXT("battle_id"),BattleId) ||
            !SameEntity(*Record,TEXT("receipt_id"),ReceiptId) ||
            !Record->TryGetStringField(TEXT("world_tick_exact"),ExactTick) || !LexTryParseString(SavedTick,*ExactTick) ||
            ExactTick!=LexToString(SavedTick) || SavedTick<0 || SavedTick>Tick)
        { Error=TEXT("The local encounter no longer matches its latest canonical recovery receipt."); return false; }
        FOGWorldEvent Receipt;
        if (!Store->TryReadWorldEvent(ReceiptId,Found,Receipt,Error)) return false;
        TSharedPtr<FJsonObject> Payload; double Status=-1;
        if (!Found || Receipt.EventId!=ReceiptId || Receipt.PrimaryEntity!=RulerId ||
            !Receipt.RelatedEntities.Contains(BattleId) || Receipt.WorldTick<0 || Receipt.WorldTick>SavedTick ||
            !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Receipt.PayloadJson),Payload) || !Payload ||
            !SameEntity(*Payload,TEXT("battle_id"),BattleId) ||
            !Payload->TryGetNumberField(TEXT("battle_status_after"),Status) ||
            Status!=static_cast<uint8>(EOGTurnBattleStatus::Running))
        { Error=TEXT("The skill mutation has no matching committed running-encounter event."); return false; }

        // Exhausted/corrupt execution sequences are authority failures. The
        // remaining pure admission checks describe real unsettled runtime work.
        if (!Battle->ValidateCombatSequenceAdmission(Error)) return false;
        FString Borrowed;
        if (!Battle->CanBeginRootCombatMutation(Borrowed)) return Wait(Borrowed);
        const bool Settled=Core->IsOwnedKitBoundarySettled(Subject,Out.Reason);
        if (Core->OwnedLuminousTurnBattle.Get()!=Battle || Core->LastNativeBattleReceipt!=ReceiptId ||
            Core->ActiveCombatRulerId!=RulerId || Core->GetWorldStore()!=Store || Core->GetCanonicalWorldTick()!=Tick)
        { Error=TEXT("The encounter changed while establishing the skill mutation boundary."); return false; }
        Out.bAvailable=Settled;
        return true;
    };
}
