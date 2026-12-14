#include "Combat/OGGroundedTurnSelection.h"
#include "Combat/OGCombatIntentKnowledge.h"
#include "Combat/OGTurnBattle.h"
#include "Combat/OGTurnContactActionComponent.h"
#include "Content/OGDefinitionLibrary.h"
#include "Dom/JsonObject.h"
#include "GameFramework/Actor.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

bool FOGGroundedTurnSelection::Prioritize(const UOGGameCoreSubsystem& Core,const FOGTurnBattle& Battle,const AActor* SourceBody,
    const FOGEntityId& Participant,const FOGEntityId& PriorReceipt,
    TArray<FOGResolvedCombatAction>& Preflighted,int32 FirstUnprioritized,FString& Error)
{
    *this=FOGGroundedTurnSelection();
    if (FirstUnprioritized==Preflighted.Num()) return true;
    auto* Store=Core.GetWorldStore();
    if (!Preflighted.IsValidIndex(FirstUnprioritized) || !IsValid(SourceBody) || !Store || Store->IsWriteTransactionActive() ||
        Core.GetOwnedNativeEncounter()!=&Battle || Core.GetLastNativeBattleReceipt()!=PriorReceipt)
    { Error=TEXT("The advisory decision lost its current authorized Turn."); return false; }
    if (FirstUnprioritized==Preflighted.Num()-1) return true; // No actual choice to make.
    if (const auto* Contact=SourceBody->FindComponentByClass<UOGTurnContactActionComponent>();
        Contact && Contact->RejectedAdvisoryBoundary==PriorReceipt && Contact->RejectedAdvisor==Participant)
        return true;

    // Keep the entire frontier, including protected orders, in the ambiguity
    // check. A suggestion must identify one genuine preflight, not merely the
    // skill name or a conditional sample's imagined action ID.
    FOGEntityId Preferred;
    const auto* Library=UOGDefinitionLibrary::Get();
    Tick=Core.GetCanonicalWorldTick();
    Prior=PriorReceipt;
    if (!Library || !Store->TryGetCanonicalReadStamp(Stamp)) return true;
    DefinitionRevision=Library->GetRevision();
    if (!OGCombatIntentKnowledge::TryRecommendKnownTurn(*Store,Battle,Participant,PriorReceipt,Tick,
        Preflighted,Preferred,Decision,Error)) return false;
    if (!Preferred.IsValid()) return true;
    const int32 Selected=Preflighted.IndexOfByPredicate([&](const auto& Entry){return Entry.ActionId==Preferred;});
    if (Selected<FirstUnprioritized || Decision.IsEmpty()) return true;
    Chosen=Preflighted[Selected];
    if (Selected!=FirstUnprioritized)
    {
        Preflighted.RemoveAt(Selected,1,EAllowShrinking::No);
        Preflighted.Insert(Chosen,FirstUnprioritized);
    }
    return true;
}

bool FOGGroundedTurnSelection::Capture(const UOGGameCoreSubsystem& Core,const FOGTurnBattle& Battle,
    const FOGResolvedCombatAction& Command,FString& Out,FString& Error) const
{
    const auto* Store=Core.GetWorldStore();
    const auto* Library=UOGDefinitionLibrary::Get();
    FOGCanonicalReadStamp Current;
    if (!Store || !Library || !For(Command) || Decision.IsEmpty() || Core.GetOwnedNativeEncounter()!=&Battle ||
        Core.GetLastNativeBattleReceipt()!=Prior || Core.GetCanonicalWorldTick()!=Tick ||
        Library->GetRevision()!=DefinitionRevision || !Store->TryGetCanonicalReadStamp(Current) || Current!=Stamp ||
        !FOGResolvedCombatAction::StaticStruct()->CompareScriptStruct(&Chosen,&Command,0))
    { Error=TEXT("The authorized tactical suggestion changed before playback."); return false; }
    Out=Decision;
    return true;
}

bool FOGGroundedTurnSelection::Revalidate(const UOGGameCoreSubsystem& Core,const FOGTurnBattle& Battle,
    const FOGResolvedCombatAction& Command,const FString& Staged,FString& Error)
{
    // Playback spans frames. Reopen the ordinary immutable recommendation
    // and its observation, allowing unrelated World changes but not a stale
    // perception, contested vote, different model, source or recipient.
    auto* Store=Core.GetWorldStore();
    FOGEntityId Preferred; FString DecisionJson;
    if (!Store || Staged.IsEmpty() || Core.GetOwnedNativeEncounter()!=&Battle ||
        !OGCombatIntentKnowledge::TryRecommendKnownTurn(*Store,Battle,Command.SourceUnitId,
            Core.GetLastNativeBattleReceipt(),Core.GetCanonicalWorldTick(),{Command},Preferred,DecisionJson,Error) ||
        !Preferred.IsValid() || Preferred!=Command.ActionId || !DecisionJson.Equals(Staged,ESearchCase::CaseSensitive))
    { if (Error.IsEmpty()) Error=TEXT("The observed Turn decision expired before contact."); return false; }
    return true;
}

bool FOGGroundedTurnSelection::Annotate(FOGWorldEvent& Actual,const FString& DecisionJson,FString& Error)
{
    TSharedPtr<FJsonObject> Payload,DecisionObject;
    if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Actual.PayloadJson),Payload) || !Payload ||
        Payload->HasField(TEXT("grounded_selection_context")) ||
        !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(DecisionJson),DecisionObject) || !DecisionObject)
    { Error=TEXT("The actual Turn receipt cannot retain its conditional preference."); return false; }
    Payload->SetObjectField(TEXT("grounded_selection_context"),DecisionObject);
    FString Encoded;
    if (!FJsonSerializer::Serialize(Payload.ToSharedRef(),TJsonWriterFactory<>::Create(&Encoded)))
    { Error=TEXT("Could not retain the actual Turn selection evidence."); return false; }
    Actual.PayloadJson=MoveTemp(Encoded);
    return true;
}
