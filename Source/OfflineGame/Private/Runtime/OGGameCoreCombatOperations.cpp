#include "Runtime/OGGameCoreSubsystem.h"
#include "Combat/OGCanonicalCombatOperations.h"
#include "Persistence/OGWorldStore.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"

FOGCombatCanonicalOperationExecutor UOGGameCoreSubsystem::MakeCanonicalCombatOperationExecutor()
{
    const TWeakObjectPtr<UOGGameCoreSubsystem> Owner(this);
    const IOGWorldStore* Expected=WorldStore.Get();
    return [Owner,Expected](const FOGEntityId& BattleId,const FOGResolvedCombatAction& Action,
        const FOGCombatUnitState& Source,FOGCombatUnitState& Target,const FOGNativeAbilityEffectOperation& Op,
        int32 Index,FOGEntityId& Receipt,FString& Error)
    {
        Receipt=FOGEntityId();
        auto* Core=Owner.Get(); auto* Store=Core?Core->GetWorldStore():nullptr;
        if (!IsInGameThread() || !Core || !Core->IsCoreReady() || !Store || Store!=Expected ||
            !Core->bSubmittingNativeAction || !Core->bEvaluatingCanonicalCombatTransaction ||
            !Store->IsWriteTransactionActive())
        { Error=TEXT("Canonical operation is outside its owning action transaction."); return false; }
        return FOGCanonicalCombatOperations::Execute(*Store,BattleId,Action,Source,Target,Op,Index,
            Core->GetCanonicalWorldTick(),Receipt,Error);
    };
}
bool UOGGameCoreSubsystem::AttachCanonicalOperationReceipts(const FOGTurnBattle& Candidate,int64 FirstSequence,
    FOGWorldEvent& Event,FString& Error) const
{
    if (!WorldStore || !WorldStore->IsWriteTransactionActive() || FirstSequence<0 ||
        FirstSequence>Candidate.GetLog().GetNextSequence())
    { Error=TEXT("Cannot attach operation receipts outside the owning action transaction."); return false; }
    TSet<FOGEntityId> Seen; TArray<TSharedPtr<FJsonValue>> Receipts;
    for (const auto& Log:Candidate.GetLog().GetEvents())
    {
        if (Log.Sequence<FirstSequence || Log.Type!=EOGCombatLogEventType::CanonicalOperationApplied) continue;
        bool Found=false; FOGWorldEvent Child;
        if (!Log.CanonicalReceiptId.IsValid() || Seen.Contains(Log.CanonicalReceiptId))
        { Error=TEXT("Canonical operation receipt is missing or repeated."); return false; }
        if (!WorldStore->TryReadWorldEvent(Log.CanonicalReceiptId,Found,Child,Error)) return false;
        TSharedPtr<FJsonObject> Payload; FString Skill;
        if (!Found || Child.EventType!=TEXT("combat.canonical_operation") || Child.WorldTick!=Event.WorldTick ||
            Child.PrimaryEntity!=Log.TargetUnitId || !Child.RelatedEntities.Contains(Candidate.GetState().BattleId) ||
            !Child.RelatedEntities.Contains(Log.SourceUnitId) ||
            !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Child.PayloadJson),Payload) || !Payload ||
            !Payload->TryGetStringField(TEXT("skill_id"),Skill) || Skill!=Log.SkillId.ToString())
        { Error=TEXT("Canonical operation receipt does not match the accepted action consequence."); return false; }
        Seen.Add(Log.CanonicalReceiptId);
        Receipts.Add(MakeShared<FJsonValueString>(Log.CanonicalReceiptId.ToString()));
        for (const auto& Related:Child.RelatedEntities)
            if (Related!=Candidate.GetState().BattleId) Event.RelatedEntities.AddUnique(Related);
    }
    if (Receipts.IsEmpty()) return true;
    TSharedPtr<FJsonObject> Payload;
    if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Event.PayloadJson),Payload) || !Payload)
    { Error=TEXT("Cannot extend the actual action receipt."); return false; }
    Payload->SetArrayField(TEXT("canonical_operation_receipts"),MoveTemp(Receipts));
    FString Json;
    if (!FJsonSerializer::Serialize(Payload.ToSharedRef(),TJsonWriterFactory<>::Create(&Json)))
    { Error=TEXT("Cannot encode operation receipt linkage."); return false; }
    Event.PayloadJson=MoveTemp(Json); return true;
}
