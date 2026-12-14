#include "OGIndividualObservation.h"
#include "Intelligence/OGNarrativeBelief.h"
#include "Combat/OGCombatIntentKnowledge.h"
#include "Core/OGEntityId.h"
#include "Narrative/OGNarrativeChronicle.h"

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
FOGEntityId PerceivedSource(const FOGWorldEvent& Event,const TSharedPtr<FJsonObject>& Visible)
{
    const auto Type=Event.EventType;
    bool Personal=false;
    const bool Crossing=(Type==TEXT("world.exploration_started") || Type==TEXT("world.exploration_resolved") ||
        Type==TEXT("world.exploration_native_handoff") || Type==TEXT("world.exploration_blocked")) && Visible &&
        Visible->TryGetBoolField(TEXT("personal_traversal"),Personal) && Personal;
    if (!Crossing && Type!=OGNarrative::NarrativeReceiptType) return Event.PrimaryEntity;
    FString Text; FGuid Id;
    if (!Visible || !Visible->TryGetStringField(Crossing?TEXT("actor_id"):TEXT("counterpart_id"),Text) ||
        !FGuid::Parse(Text,Id)) return {};
    return FOGEntityId(Id);
}

bool CanChangeDecision(FName Type)
{
    return Type==TEXT("knowledge.belief_resolved") || Type==TEXT("knowledge.assertion_resolved") ||
        Type==TEXT("memory.operation_resolved") || Type==TEXT("relationship.resolved") ||
        Type==TEXT("interaction.action_completed") || Type==TEXT("knowledge.communication_received") ||
        Type==TEXT("narrative.claim_disclosed") || Type==OGNarrative::NarrativeReceiptType;
}

bool IsDevelopmentRecord(FName Type)
{
    return Type==TEXT("character.advancement_qualified") || Type==TEXT("character.advancement_applied") ||
        Type==TEXT("world.strategic_effect_resolved") || Type==TEXT("world.strategic_resolved") ||
        Type==TEXT("domain_core.operation_resolved");
}

bool LimitDevelopment(FName Type,const TSharedPtr<FJsonObject>& Raw,TSharedPtr<FJsonObject>& Out)
{
    Out.Reset();
    if (!Raw || !IsDevelopmentRecord(Type)) return false;
    const bool Advancement=Type==TEXT("character.advancement_qualified") || Type==TEXT("character.advancement_applied");
    FString Kind;
    const bool Effect=Type==TEXT("world.strategic_effect_resolved") &&
        Raw->TryGetStringField(TEXT("effect_kind"),Kind) &&
        (Kind==TEXT("character_advancement") || Kind==TEXT("domain_operation") || Kind==TEXT("character_skill_selection"));
    const bool Constructed=Type==TEXT("domain_core.operation_resolved") &&
        (Raw->HasField(TEXT("construction_request")) || Raw->HasField(TEXT("concept_construction")));
    const bool Reviewed=Type==TEXT("world.strategic_resolved") && Raw->HasField(TEXT("construction_inquiry_id"));
    if (!Advancement && !Effect && !Constructed && !Reviewed) return false;
    Out=MakeShared<FJsonObject>();
    // Never retain an object, embedded JSON, source selection, qualification
    // evidence, receipt linkage, skill inputs or a private progression delta.
    if (Advancement || Reviewed)
    {
        for (const TCHAR* Key:{TEXT("actor_id"),TEXT("subject_id")})
            if (const auto* Value=Raw->Values.Find(Key); Value && *Value && (*Value)->Type==EJson::String)
            {
                FGuid Id;
                if (FGuid::Parse((*Value)->AsString(),Id) && Id.IsValid()) Out->SetStringField(Key,FOGEntityId(Id).ToString());
            }
    }
    if (Effect) Out->SetStringField(TEXT("effect_kind"),Kind);
    if (Constructed)
    {
        FGuid Core; FString Text;
        if (Raw->TryGetStringField(TEXT("core_id"),Text) && FGuid::Parse(Text,Core) && Core.IsValid())
            Out->SetStringField(TEXT("core_id"),FOGEntityId(Core).ToString());
    }
    if (Reviewed)
    {
        bool Applied=false;
        if (Raw->TryGetBoolField(TEXT("effects_applied"),Applied)) Out->SetBoolField(TEXT("effects_applied"),Applied);
    }
    return true;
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
    if (LimitDevelopment(Type,Raw,Visible))
    {
        // Domain effects address the sovereign through their own canonical
        // outcome reader. A named Core is not a human witness.
        if (!Principal || Type==TEXT("domain_core.operation_resolved") ||
            (Type==TEXT("world.strategic_resolved") && !Is(Raw,TEXT("actor_id"),Observer)) ||
            ((Type==TEXT("character.advancement_qualified") || Type==TEXT("character.advancement_applied")) &&
                !Is(Raw,TEXT("subject_id"),Observer)))
        { Visible.Reset(); return false; }
        return true;
    }
    // Private work records and detached trial evidence are not in-world
    // broadcasts, including to a subject named by the author's plan.
    // Internal enquiries, author drafts, catalogue changes and client
    // presentation reports are never direct character perceptions. A real
    // action or a witnessed disclosure has its own receipt below.
    if (Type.ToString().StartsWith(TEXT("intelligence.")) ||
        Type==TEXT("combat.personal_experience") || Type==TEXT("individual.objectives_admitted") ||
        Type==TEXT("dispatch.withdrawal_started") ||
        Type==TEXT("world.site_ground_changed") || Type==TEXT("world.site_environment_changed") ||
        Type==TEXT("world.settlement_site_built") || Type==TEXT("civilization.settlement_admitted") ||
        Type==TEXT("civilization.workforce_changed") || Type==TEXT("ecology.population_changed") ||
        Type==TEXT("content.canonical_identity_linked") || Type==TEXT("content.semantic_available") ||
        Type==TEXT("content.semantic_withdrawn") || Type==TEXT("content.source_admitted") ||
        Type==TEXT("narrative.assertion_established") || Type==TEXT("narrative.authored") ||
        Type==TEXT("narrative.mystery_constructed") || Type==TEXT("narrative.presentation.advanced") ||
        Type==TEXT("narrative.authored_choice_selected") || Type==TEXT("narrative.quest_opportunity_observed")) return false;
    // A journey is made of the traveller's *own* crossings. A dispatch
    // receipt describes an owner's orders, not an instant briefing of the
    // entire party or a witness at either endpoint. The party's discoveries,
    // handoff diagnostics and return status need their own authority.
    if (((Type==TEXT("dispatch.authored_started") || Type==TEXT("dispatch.gathering_started")) &&
            Raw->HasField(TEXT("journey_contract"))) ||
        ((Type==TEXT("dispatch.authored_resolved") || Type==TEXT("dispatch.gathering_resolved")) &&
            Raw->HasField(TEXT("journey_outcomes"))))
    {
        if (!Principal) return false;
        Visible=MakeShared<FJsonObject>(); Visible->Values=Raw->Values;
        for (const TCHAR* Key:{TEXT("journey_contract"),TEXT("journey_outcomes"),TEXT("withdrawal_receipt_id"),
                TEXT("confirmation_token"),TEXT("objective_evidence_before_launch_at_same_tick")})
            Visible->RemoveField(Key);
        return true;
    }
    if (Type==TEXT("world.exploration_blocked") ||
        ((Type==TEXT("world.exploration_started") || Type==TEXT("world.exploration_resolved") ||
          Type==TEXT("world.exploration_native_handoff")) && Raw->HasField(TEXT("dispatch_id"))))
    {
        if (!Is(Raw,TEXT("actor_id"),Observer) || !Event.RelatedEntities.Contains(Observer)) return false;
        Visible=MakeShared<FJsonObject>();
        Visible->SetBoolField(TEXT("personal_traversal"),true);
        for (const TCHAR* Field:{TEXT("actor_id"),TEXT("operation_id"),TEXT("origin_location_id"),TEXT("location_id"),
                TEXT("state"),TEXT("status"),TEXT("effects_applied"),TEXT("moved_to_destination")})
            if (const auto* Value=Raw->Values.Find(Field)) Visible->SetField(Field,*Value);
        bool Moved=false;
        if (Type==TEXT("world.exploration_resolved") && Raw->TryGetBoolField(TEXT("moved_to_destination"),Moved) && Moved)
            if (const auto* Destination=Raw->Values.Find(TEXT("destination_location_id")))
                Visible->SetField(TEXT("destination_location_id"),*Destination);
        return true;
    }
    if (Type==OGNarrative::NarrativeReceiptType)
    {
        // Command approval, a discovery shown in the journal and the application
        // of a World effect are not perceptions. Only the exact subject whose
        // witnessed facts actually changed receives a personal observation.
        const TSharedPtr<FJsonObject>* Context=nullptr;
        const TArray<TSharedPtr<FJsonValue>>* Facts=nullptr;
        FString Schema,Interactor; FGuid CounterpartId; bool Applied=false;
        if (!Event.PrimaryEntity.IsValid() || !Event.RelatedEntities.Contains(Observer) ||
            !Raw->TryGetStringField(TEXT("schema"),Schema) || Schema!=OGNarrative::NarrativeCommandReceiptSchema ||
            !Raw->TryGetBoolField(TEXT("effects_applied"),Applied) || !Applied ||
            !Raw->TryGetObjectField(TEXT("execution_context"),Context) || !Context ||
            !Is(*Context,TEXT("subject_id"),Observer) || !Is(*Context,TEXT("ruler_id"),Event.PrimaryEntity) ||
            !(*Context)->TryGetStringField(TEXT("interactor_id"),Interactor) || !FGuid::Parse(Interactor,CounterpartId) ||
            !Raw->TryGetArrayField(TEXT("witnessed_facts"),Facts) || !Facts || Facts->IsEmpty()) return false;
        const FOGEntityId Counterpart=CounterpartId.IsValid()?FOGEntityId(CounterpartId):Event.PrimaryEntity;
        if (Counterpart!=Event.PrimaryEntity && !Event.RelatedEntities.Contains(Counterpart)) return false;
        TArray<TSharedPtr<FJsonValue>> Owned;
        TSet<FString> Seen;
        for (const auto& Value:*Facts)
        {
            if (!Value || Value->Type!=EJson::Object) return false;
            const auto Fact=Value->AsObject();
            FString Key,Meaning;
            if (!Is(Fact,TEXT("witness_id"),Observer) || !Is(Fact,TEXT("counterpart_id"),Counterpart) ||
                !Fact->TryGetStringField(TEXT("fact_id"),Key) || Key.IsEmpty() || Seen.Contains(Key) ||
                !Fact->TryGetStringField(TEXT("value_id"),Meaning) || Meaning.IsEmpty()) return false;
            Seen.Add(Key);
            auto Own=MakeShared<FJsonObject>();
            Own->SetStringField(TEXT("witness_id"),Observer.ToString());
            Own->SetStringField(TEXT("counterpart_id"),Counterpart.ToString());
            Own->SetStringField(TEXT("fact_id"),Key);
            Own->SetStringField(TEXT("value_id"),Meaning);
            Owned.Add(MakeShared<FJsonValueObject>(Own));
        }
        Visible=MakeShared<FJsonObject>();
        Visible->SetStringField(TEXT("subject_id"),Observer.ToString());
        Visible->SetStringField(TEXT("counterpart_id"),Counterpart.ToString());
        Visible->SetArrayField(TEXT("witnessed_facts"),MoveTemp(Owned));
        return true;
    }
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
    // Private advancement seals authenticate an internal participant record.
    // They are not another encounter observation or a party address book.
    Visible->RemoveField(TEXT("participant_experience_seals"));
    Visible->RemoveField(TEXT("retained_health_share"));
    Visible->RemoveField(TEXT("personal_traversal")); // assigned only by the actor-addressed branch above
    if (Type==TEXT("individual.regressed") || Type==TEXT("individual.reincarnated") ||
        Type==TEXT("individual.revived") || Type==TEXT("individual.state_changed"))
    {
        // RelatedEntities may contain hidden companions and a mechanism,
        // not an audience list. The individual may react to the experienced
        // change; no one acquires its source, rules, costs or a past-life
        // identity from this internal handoff. Other perceptions must be
        // established by a genuinely witnessed world consequence.
        const TSharedPtr<FJsonObject>* Inputs=nullptr;
        if (Raw->HasField(TEXT("continuity_activation_schema")) || Raw->HasField(TEXT("continuity_mechanism_id")) ||
            Raw->HasField(TEXT("continuity_route_id")) || Raw->HasField(TEXT("continuity_roles")) ||
            Raw->HasField(TEXT("continuity_source_bindings")) || (Raw->TryGetObjectField(TEXT("world_state_inputs"),Inputs) &&
            Inputs && *Inputs && (*Inputs)->HasField(TEXT("existential_continuity"))))
        {
            if (!Principal || !Is(Raw,TEXT("entity_id"),Observer)) { Visible.Reset(); return false; }
            Visible->Values.Reset();
            for (const TCHAR* Field:{TEXT("entity_id"),TEXT("after_life_state")})
                if (const auto* Value=Raw->Values.Find(Field)) Visible->SetField(Field,*Value);
            return true;
        }
    }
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
