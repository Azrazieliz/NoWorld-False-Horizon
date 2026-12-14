#include "OGIndividualObservation.h"
#include "Intelligence/OGNarrativeBelief.h"
#include "Combat/OGCombatIntentKnowledge.h"
#include "Core/OGEntityId.h"

namespace OGIndividualObservation
{
namespace
{
bool Is(const TSharedPtr<FJsonObject>& Object,const TCHAR* Key,const FOGEntityId& Observer)
{
    FString Text; FGuid Id;
    return Object && Object->TryGetStringField(Key,Text) && FGuid::Parse(Text,Id) && FOGEntityId(Id)==Observer;
}
}
bool CanChangeDecision(FName Type)
{
    return Type==TEXT("knowledge.belief_resolved") || Type==TEXT("knowledge.assertion_resolved") ||
        Type==TEXT("memory.operation_resolved") || Type==TEXT("relationship.resolved") ||
        Type==TEXT("interaction.action_completed") || Type==TEXT("knowledge.communication_received") ||
        Type==TEXT("narrative.claim_disclosed");
}

bool Project(const FOGWorldEvent& Event,const FOGEntityId& Observer,const TSharedPtr<FJsonObject>& Raw,
    TSharedPtr<FJsonObject>& Visible)
{
    Visible.Reset();
    if (!Raw || !Observer.IsValid()) return false;
    const auto Type=Event.EventType;
    if (Type==TEXT("world_director.scheduled") || Type==TEXT("world_director.delayed") ||
        Type==TEXT("world_director.offline_catchup_governed") || Type==TEXT("world_strategic.timer_issued")) return false;
    const bool Principal=Event.PrimaryEntity==Observer;
    // Private work records and detached trial evidence are not in-world
    // broadcasts, including to a subject named by the author's plan.
    // Internal enquiries, author drafts, catalogue changes and client
    // presentation reports are never direct character perceptions. A real
    // action or a witnessed disclosure has its own receipt below.
    if (Type.ToString().StartsWith(TEXT("intelligence.")) ||
        Type==TEXT("world.site_ground_changed") || Type==TEXT("world.site_environment_changed") ||
        Type==TEXT("world.settlement_site_built") || Type==TEXT("civilization.settlement_admitted") ||
        Type==TEXT("civilization.workforce_changed") || Type==TEXT("ecology.population_changed") ||
        Type==TEXT("content.canonical_identity_linked") || Type==TEXT("content.semantic_available") ||
        Type==TEXT("content.semantic_withdrawn") || Type==TEXT("content.source_admitted") ||
        Type==TEXT("narrative.assertion_established") || Type==TEXT("narrative.authored") ||
        Type==TEXT("narrative.mystery_constructed") || Type==TEXT("narrative.presentation.advanced") ||
        Type==TEXT("narrative.authored_choice_selected") || Type==TEXT("narrative.quest_opportunity_observed")) return false;
    if (Type==TEXT("combat.turn_action_resolved") || Type==TEXT("combat.world_impact_resolved") ||
        Type==TEXT("combat.world_projectile_contact") || Type==TEXT("combat.encounter_started") ||
        Type==TEXT("combat.ruler_command") || Type==TEXT("combat.earned_kits_admitted") ||
        Type==TEXT("combat.native_fields_observed") || Type.ToString().StartsWith(TEXT("combat.world_")))
    {
        if (OGCombatIntentKnowledge::ProjectParticipant(Event,Raw,Observer,Visible)) return true;
        if (!Principal && !Event.RelatedEntities.Contains(Observer)) return false;
        // A real availability change can still wake the individual. Ownership
        // or being mentioned does not expose a combat log, setup or opponent.
        Visible=MakeShared<FJsonObject>();
        if (const auto* Battle=Raw->Values.Find(TEXT("battle_id"))) Visible->SetField(TEXT("battle_id"),*Battle);
        return true;
    }
    const bool Knowledge=Type==TEXT("knowledge.belief_resolved") || Type==TEXT("knowledge.assertion_resolved");
    const bool Memory=Type==TEXT("memory.operation_resolved");
    const bool Relationship=Type==TEXT("relationship.resolved");
    const bool Communication=Type==TEXT("knowledge.communication_started") || Type==TEXT("knowledge.communication_interrupted") ||
        Type==TEXT("knowledge.communication_uncomprehended") || Type==TEXT("knowledge.communication_received");
    const bool PersonalAction=Type==TEXT("individual.action_resolved") || Type==TEXT("individual.action_blocked") ||
        Type==TEXT("individual.objective_changed");
    if (Knowledge || Memory || Type==TEXT("knowledge.reviewed") || Type==TEXT("knowledge.profile_started") ||
        Type==TEXT("knowledge.communication_started") || Type==TEXT("narrative.claim_disclosed"))
    { if (!Principal) return false; }
    if (Communication && !Principal && !Is(Raw,TEXT("sender_id"),Observer) && !Is(Raw,TEXT("recipient_id"),Observer)) return false;
    if (Relationship && !Principal)
    {
        bool Symmetric=false;
        if (!Is(Raw,TEXT("second_id"),Observer) || !Raw->TryGetBoolField(TEXT("symmetric"),Symmetric) || !Symmetric) return false;
    }
    if (Type==TEXT("individual.objective_changed") && !Is(Raw,TEXT("individual_id"),Observer)) return false;
    Visible=MakeShared<FJsonObject>(); Visible->Values=Raw->Values;
    if (Type==TEXT("narrative.claim_disclosed"))
    {
        // The authorized meaning is in the viewer's live knowledge record;
        // never reconstruct expired testimony or expose author predicates.
        Visible->Values.Reset();
        for (const TCHAR* Field:{TEXT("viewer_id"),TEXT("claim_id"),TEXT("document_id"),TEXT("line_id"),TEXT("knowledge_key")})
            if (const auto* Value=Raw->Values.Find(Field)) Visible->SetField(Field,*Value);
        return true;
    }
    if (Type==TEXT("world_director.activated") || Type==TEXT("world_director.completed"))
    {
        // A release can be observed through an admitted perception rule;
        // the scheduler's concealed composition and later phases cannot.
        Visible->Values.Reset();
        FString Content;
        if (!Raw->TryGetStringField(TEXT("content"),Content) || Content.StartsWith(TEXT("world_runtime:")))
        { Visible.Reset(); return false; }
        Visible->SetStringField(TEXT("content"),Content);
    }
    if (Type==TEXT("world.strategic_resolved") || Type==TEXT("world.strategic_blocked") ||
        Type==TEXT("world.strategic_failed") || Type==TEXT("world.strategic_participants_unavailable"))
    {
        if (!Principal && !Event.RelatedEntities.Contains(Observer)) Visible->RemoveField(TEXT("participants"));
        for (const TCHAR* Field:{TEXT("world_state_inputs"),TEXT("definition_provenance"),TEXT("authored_summary"),
            TEXT("context_stamp"),TEXT("content_operands"),TEXT("party_operands"),TEXT("technique_operands"),TEXT("concept_operands")})
            Visible->RemoveField(Field);
    }
    if (Type==TEXT("knowledge.communication_received"))
    {
        Visible->RemoveField(TEXT("provenance"));
        const TSharedPtr<FJsonObject>* Statement=nullptr;
        FString Key;
        if (Raw->TryGetStringField(TEXT("fact_key"),Key) && !Key.IsEmpty() && Key.Len()<NAME_SIZE &&
            OGNarrativeBelief::Statement(FName(*Key)) && Raw->TryGetObjectField(TEXT("assertion"),Statement))
        {
            auto Sanitized=MakeShared<FJsonObject>(); Sanitized->Values=(*Statement)->Values;
            OGNarrativeBelief::HideEditorialStatus(FName(*Key),Sanitized);
            Visible->SetObjectField(TEXT("assertion"),Sanitized);
        }
    }
    if (Communication && Type!=TEXT("knowledge.communication_received"))
    {
        // Older start/interruption receipts contain the private in-transit
        // state. An untranslated message is not a second route to its text.
        Visible->Values.Reset();
        for (const TCHAR* Field:{TEXT("transmission_id"),TEXT("sender_id"),TEXT("recipient_id"),TEXT("channel"),
            TEXT("status"),TEXT("delivered"),TEXT("understood"),TEXT("deadline_missed"),TEXT("resolved_tick")})
            if (const auto* Value=Raw->Values.Find(Field)) Visible->SetField(Field,*Value);
    }
    if (Memory)
    {
        Visible->RemoveField(TEXT("input_memories"));
        Visible->RemoveField(TEXT("semantic_result"));
    }
    if (Knowledge)
    {
        // Re-read through the current owner/subject/key when deciding. A
        // cached observation must not resurrect a revoked value next turn.
        Visible->RemoveField(TEXT("knowledge_fact"));
        Visible->RemoveField(TEXT("evidence_claims"));
    }
    if (Relationship) Visible->RemoveField(TEXT("world_state_inputs"));
    if (PersonalAction)
    {
        Visible->RemoveField(TEXT("actual_context"));
        Visible->RemoveField(TEXT("resolution_evidence"));
        Visible->RemoveField(TEXT("failure_reason"));
        if (!Is(Raw,TEXT("individual_id"),Observer)) Visible->RemoveField(TEXT("objective_id"));
    }
    if (Raw->HasField(TEXT("knowledge_facts")))
    {
        const TArray<TSharedPtr<FJsonValue>>* Rows=nullptr;
        if (!Raw->TryGetArrayField(TEXT("knowledge_facts"),Rows)) return false;
        TArray<TSharedPtr<FJsonValue>> Owned;
        for (const auto& Row:*Rows)
            if (Row && Row->Type==EJson::Object && Is(Row->AsObject(),TEXT("owner_id"),Observer)) Owned.Add(Row);
        if (Owned.IsEmpty()) Visible->RemoveField(TEXT("knowledge_facts"));
        else Visible->SetArrayField(TEXT("knowledge_facts"),Owned);
    }
    return true;
}
}
