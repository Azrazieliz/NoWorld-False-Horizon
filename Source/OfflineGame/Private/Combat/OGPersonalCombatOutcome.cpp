#include "Combat/OGCombatIntentKnowledge.h"
#include "Persistence/OGWorldStore.h"
#include "Dom/JsonObject.h"
#include <initializer_list>

// A receipt is addressed to the encounter owner for persistence. That does
// not mean that either side perceived the other side's roster or reactions.
// A participant knows its own executed move and its own changed state. The
// order of effects is not sufficient evidence about *why* something changed.
namespace OGPersonalCombatOutcome
{
using FObject=TSharedPtr<FJsonObject>;
FOGEntityId Id(const FObject& O,const TCHAR* K)
{
    FString Text; FGuid G;
    return O && O->TryGetStringField(K,Text) && FGuid::Parse(Text,G) && G.IsValid()?FOGEntityId(G):FOGEntityId();
}
void Copy(const FObject& From,const FObject& To,std::initializer_list<const TCHAR*> Keys)
{
    for (const TCHAR* Key:Keys) if (const auto* Value=From->Values.Find(Key)) To->SetField(Key,*Value);
}
bool Action(const FOGWorldEvent& Event,const FObject& Payload)
{
    if (!Event.EventId.IsValid() || Event.WorldTick<0 || !Payload ||
        (Event.EventType!=TEXT("combat.turn_action_resolved") && Event.EventType!=TEXT("combat.world_impact_resolved") &&
         Event.EventType!=TEXT("combat.world_projectile_contact"))) return false;
    const auto Battle=Id(Payload,TEXT("battle_id")),Source=Id(Payload,TEXT("source_unit_id"));
    return Battle.IsValid() && Source.IsValid() && Id(Payload,TEXT("action_id")).IsValid() &&
        Event.RelatedEntities.Contains(Battle) && Event.RelatedEntities.Contains(Source);
}
}

void OGCombatIntentKnowledge::CollectParticipants(const FOGWorldEvent& Event,const TSharedPtr<FJsonObject>& Payload,
    TArray<FOGEntityId>& Participants)
{
    using namespace OGPersonalCombatOutcome;
    if (!Action(Event,Payload)) return;
    Participants.AddUnique(Id(Payload,TEXT("source_unit_id")));
    const TArray<TSharedPtr<FJsonValue>>* Deltas=nullptr;
    if (Payload->TryGetArrayField(TEXT("unit_deltas"),Deltas) && Deltas)
        for (const auto& Row:*Deltas)
            if (Row && Row->Type==EJson::Object)
            {
                const auto Person=Id(Row->AsObject(),TEXT("unit_id"));
                if (Person.IsValid() && Event.RelatedEntities.Contains(Person)) Participants.AddUnique(Person);
            }
}

bool OGCombatIntentKnowledge::ProjectParticipant(const FOGWorldEvent& Event,const TSharedPtr<FJsonObject>& Payload,
    const FOGEntityId& Participant,TSharedPtr<FJsonObject>& Out)
{
    using namespace OGPersonalCombatOutcome;
    Out.Reset();
    if (!Participant.IsValid() || !Event.RelatedEntities.Contains(Participant) || !Action(Event,Payload)) return false;
    const bool Acted=Id(Payload,TEXT("source_unit_id"))==Participant;
    FObject OwnDelta;
    const TArray<TSharedPtr<FJsonValue>>* Deltas=nullptr;
    if (Payload->TryGetArrayField(TEXT("unit_deltas"),Deltas) && Deltas)
        for (const auto& Row:*Deltas)
        {
            if (!Row || Row->Type!=EJson::Object) return false;
            if (Id(Row->AsObject(),TEXT("unit_id"))!=Participant) continue;
            if (OwnDelta) return false;
            OwnDelta=MakeShared<FJsonObject>();
            Copy(Row->AsObject(),OwnDelta,{TEXT("unit_id"),TEXT("identity_id"),TEXT("version_before"),TEXT("version_after"),
                TEXT("hp_exact_before"),TEXT("hp_exact_after"),TEXT("max_hp_exact_before"),TEXT("max_hp_exact_after"),
                TEXT("presence_before"),TEXT("presence_after"),TEXT("lane_before"),TEXT("lane_after"),
                TEXT("next_action_before"),TEXT("next_action_after"),TEXT("battle_resources_before"),TEXT("battle_resources_after")});
        }
    if (!Acted && !OwnDelta) return false;
    Out=MakeShared<FJsonObject>();
    Out->SetStringField(TEXT("schema"),TEXT("noworld.personal-combat-outcome.v1"));
    Out->SetStringField(TEXT("source_event_id"),Event.EventId.ToString());
    Out->SetStringField(TEXT("event_type"),Event.EventType.ToString());
    Out->SetStringField(TEXT("world_tick_exact"),LexToString(Event.WorldTick));
    Out->SetStringField(TEXT("participant_id"),Participant.ToString());
    Out->SetBoolField(TEXT("acted"),Acted);
    Out->SetBoolField(TEXT("actual_settlement"),true);
    Out->SetBoolField(TEXT("attribution_inferred"),false);
    Copy(Payload,Out,{TEXT("battle_id"),TEXT("action_id")});
    if (OwnDelta) Out->SetObjectField(TEXT("own_change"),OwnDelta);
    if (!Acted) return true;
    Copy(Payload,Out,{TEXT("source_unit_id"),TEXT("source_identity_id"),TEXT("source_version_id"),TEXT("skill_id"),
        TEXT("action_delay"),TEXT("ordinary_turns_after_exact")});
    const FObject* Selection=nullptr; FString Schema;
    const bool Grounded=Payload->TryGetObjectField(TEXT("grounded_selection_context"),Selection);
    if (!Grounded && !Payload->TryGetObjectField(TEXT("adaptive_selection_context"),Selection)) return true;
    if (!Selection || !*Selection || Event.EventType!=TEXT("combat.turn_action_resolved") ||
        (Grounded && Payload->HasField(TEXT("adaptive_selection_context"))) ||
        !(*Selection)->TryGetStringField(TEXT("schema"),Schema) ||
        Schema!=(Grounded?TEXT("noworld.grounded-turn-preference.v1"):TEXT("noworld.adaptive-turn-selection.v1")) ||
        Id(*Selection,TEXT("participant_id"))!=Participant ||
        Id(*Selection,TEXT("actual_action_id"))!=Id(Payload,TEXT("action_id")) ||
        !Id(*Selection,TEXT("decision_prior_receipt_id")).IsValid() ||
        Id(*Selection,TEXT("decision_prior_receipt_id"))!=Id(Payload,TEXT("previous_turn_receipt_id"))) return true;
    auto Decision=MakeShared<FJsonObject>();
    Copy(*Selection,Decision,{TEXT("schema"),TEXT("job_id"),TEXT("recommendation_receipt_id"),TEXT("decision_prior_receipt_id"),
        TEXT("model_observation_receipt_id"),TEXT("model_fact_key"),TEXT("model_fingerprint"),TEXT("scenario_id"),TEXT("sample_id"),
        TEXT("selected_alternative"),TEXT("decision_sequence_exact"),TEXT("decision_ability_revision_exact")});
    Decision->SetBoolField(TEXT("simulation_is_canonical_outcome"),false);
    Out->SetObjectField(TEXT("conditional_choice"),Decision);
    return true;
}
