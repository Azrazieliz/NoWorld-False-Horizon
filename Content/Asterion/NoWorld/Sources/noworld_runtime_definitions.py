"""Compile the actual authored operational sources into native game definitions.

No individual character, hidden cosmology or manual story is authored here.
Only real ast_construct receipts can fill source pins. A downstream existing
native-definition compiler owns UDataAsset materialization and package closure.
"""
from __future__ import annotations

import json
from pathlib import Path
import hashlib


TRUE = '{"constant":true}'
FALSE = '{"constant":false}'
CHARACTERS = ["protagonist", "ruler", "npc", "character_manifestation"]
SUBSCRIPTIONS = {
    "literary_author": ["world.strategic_resolved", "narrative.quest_opportunity_observed", "knowledge.communication_received", "individual.action_resolved", "narrative.claim_disclosed", "narrative.authored_choice_selected",
                        "noworld.narrative.command_applied", "world.exploration_resolved", "ecology.source_surveyed"],
    "cosmology_author": ["knowledge.belief_resolved", "world.exploration_resolved", "narrative.assertion_established",
                         "noworld.narrative.command_applied", "narrative.claim_disclosed", "ecology.source_surveyed"],
    "opening_author": ["ruler.created", "individual.regressed", "individual.reincarnated"],
    "character_psychology": ["individual.objectives_admitted", "combat.turn_action_resolved", "combat.world_impact_resolved", "combat.world_projectile_contact",
                             "knowledge.belief_resolved", "memory.operation_resolved", "individual.action_resolved", "knowledge.communication_received", "narrative.claim_disclosed", "noworld.narrative.command_applied"],
    "ruler_strategy": ["world.strategic_resolved", "dispatch.authored_resolved", "dispatch.gathering_resolved",
                       "project.phase_resolved", "foundation.strategy.project_started", "foundation.strategy.project_refreshed",
                       "logistics.resolved", "knowledge.belief_resolved"],
    "faction_strategy": ["world.strategic_resolved", "war.front_opened", "dispatch.authored_resolved"],
    "grand_succession": ["class.grand_competition_resolved", "class.grand_vacated", "class.grand_mandate_updated", "encounter.completed"],
    "dispatch_composition": ["dispatch.authored_resolved", "dispatch.gathering_resolved", "dispatch.participants_recovered", "knowledge.belief_resolved"],
    "combat_tactics": ["knowledge.belief_resolved", "combat.encounter_started", "combat.turn_action_resolved", "combat.world_impact_resolved",
                       "combat.world_projectile_contact", "combat.canonical_operation", "encounter.completed"],
    "power_development": ["character.advancement_applied", "character.version_transition", "progression.transcended", "equipment.practice_applied"],
    "domain_construction": ["world.strategic_resolved", "knowledge.belief_resolved"],
    "world_construction": ["world.site_ground_changed", "world.site_environment_changed",
                           "world.settlement_site_built", "civilization.settlement_admitted", "civilization.workforce_changed",
                           "world.construction_completed", "world.exploration_resolved", "world.strategic_resolved"],
    "world_ecology": ["world.site_ground_changed", "world.site_environment_changed",
                      "world.settlement_site_built", "civilization.settlement_admitted", "civilization.workforce_changed", "ecology.source_harvested",
                      "ecology.source_reintroduced", "ecology.source_surveyed", "ecology.source_extracted",
                      "ecology.source_migrated", "ecology.source_predated", "ecology.population_changed",
                      "ecology.source_established", "ecology.source_vacancy_created", "ecology.source_recovered",
                      "world.strategic_resolved"],
    "environment_art": ["world.construction_completed", "world.surface_altered"],
    "character_art": ["character.version_transition", "equipment.transferred", "character.advancement_applied"],
    "motion_animation": ["character.advancement_applied", "interaction.action_completed"],
    "sound_voice": ["narrative.authored"],
    "interface_art": ["content.semantic_available"],
    "independent_content": ["content.semantic_available", "gacha.acquisition_committed", "world.construction_completed"],
}


def participant(name, kind, self_allowed=False):
    return {"Name": name, "EntityKind": kind, "KnowledgeFactKeys": ["identity", "location", "narrative.assertion"],
            "bAllowPerspective": self_allowed}


def content(name, system):
    return {"Name": name, "DefinitionSystem": system, "MinimumSelections": 1, "MaximumSelections": 1,
            "bProspectiveIntroduction": True}


def operator(identifier, meaning, kind, payload, people, source, parties=None):
    return {"OperatorId": identifier, "Meaning": meaning, "Slots": people, "PartySlots": parties or [], "ContentSlots": source,
            "TechniqueSlots": [], "ConceptSlots": [], "RequirementsJson": TRUE, "PostconditionsJson": TRUE,
            "Effects": [{"Kind": kind, "PayloadJson": json.dumps(payload, separators=(",", ":"))}], "bRepeatable": True}


def actual_operators(responsibility, entity_kind):
    """Existing concrete effect consumers, preserving their costs/eligibility.

    Native services resolve genuine definitions and actual receipts. There is
    no generic grant-resource/write-JSON operation in this operational source.
    More elaborate acquired constructors can select their installed typed
    operation contracts through additional explicit source-owned definitions.
    """
    values = []
    if responsibility in ("ruler_strategy", "dispatch_composition"):
        values.append(operator("issue_owned_dispatch", "Compose an eligible owned dispatch at a known territory.", "dispatch",
            {"definition_id": "$content.mission", "territory_id": "$binding.territory", "participants": "$party.party"},
            [participant("territory", "territory")], [content("mission", "gathering_dispatch")],
            [{"Name": "party", "EntityKind": "character_manifestation", "KnowledgeFactKeys": [],
              "bAllowOwnedManifestation": True, "MinimumSelections": 1, "MaximumSelections": 128}]))
    if responsibility in ("ruler_strategy", "faction_strategy", "world_ecology"):
        values.append(operator("start_territory_project", "Start a source-owned project with its actual territory authority and costs.", "project",
            {"definition_id": "$content.project", "territory_id": "$binding.territory"},
            [participant("territory", "territory")], [content("project", "territory_project")]))
    # The marker is resolved only by the actual discovered grammar. Not a
    # literal effect, a choice of hidden rule or permission to mint skills.
    if responsibility == "power_development" and entity_kind != "protagonist":
        values.append({**operator("invent_from_earned_techniques",
            "Develop one independently reviewed invention from the actual personal grammar and ordered learned inputs.",
            "character_advancement", {"input_groups": "$discovery.inputs"},
            [{"Name": "subject", "EntityKind": entity_kind, "KnowledgeFactKeys": [], "bAllowPerspective": True}],
            [content("grammar", "character_advancement")]), "bRepeatable": False})
    if responsibility == "domain_construction":
        values.append({**operator("invent_from_controlled_concepts",
            "Submit an independently reviewed, paid Concept construction from an actual controlled Core and its discovered profile.",
            "domain_operation", {"input_groups": "$discovery.inputs"},
            [{"Name": "core", "EntityKind": "domain_core", "KnowledgeFactKeys": [], "bAllowControlledCore": True}],
            [content("grammar", "domain_profile")]), "bRepeatable": False})
    if responsibility == "power_development":
        values.append(operator("qualify_earned_advancement", "Execute an actually qualified source-owned advancement for this individual.", "character_advancement",
            {"definition_id": "$content.advancement", "subject_id": "$binding.subject", "source_event_id": "$binding.cause"},
            [participant("subject", entity_kind, True)], [content("advancement", "character_advancement")]))
        select = operator("select_earned_techniques", "Integrate an ordered selection of this individual's actually earned techniques.",
            "character_skill_selection", {"subject_id": "$binding.subject", "selected_skill_ids": "$techniques.learned"},
            [participant("subject", entity_kind, True)], [])
        select["TechniqueSlots"] = [{"Name": "learned", "NativeRoles": [], "AllowedSkills": [],
            "MinimumSelections": 1, "MaximumSelections": 128, "bAllowRepeatedSelections": False}]
        values.append(select)
    if responsibility in ("domain_construction", "ruler_strategy"):
        values.append(operator("crystallize_owned_domain", "Crystallize a Domain through the actual sovereign genesis law and paid native service.",
            "domain_crystallize", {"territory_id": "$binding.territory", "definition_id": "$content.profile"},
            [participant("territory", "territory")], [content("profile", "domain_profile")]))
        core = {**participant("core", "domain_core"), "bAllowControlledCore": True}
        target = {**participant("target", "domain_core"), "bAllowControlledCore": True}
        values.append(operator("fuse_controlled_cores", "Resolve a source-owned directional Core fusion with actual costs and retained Concept lineage.",
            "domain_fusion", {"core_id": "$binding.core", "target_id": "$binding.target", "definition_id": "$content.fusion"},
            [core, target], [content("fusion", "domain_fusion_rule")]))
    if responsibility == "ruler_strategy":
        commanded = {"Name": "forces", "EntityKind": "army", "KnowledgeFactKeys": [],
                     "bAllowCommandedArmy": True, "MinimumSelections": 1, "MaximumSelections": 32}
        values.append(operator("command_actual_military_operation",
            "Issue a source-defined military order with exact current commanded forces and known opposing participants.",
            "military_operation", {"definition_id": "$content.operation", "war_id": "$binding.war",
                "front_id": "$binding.front", "territory_id": "$binding.territory", "location_id": "$binding.location",
                "army_ids": "$party.forces", "opposing_army_ids": "$party.opposition", "facility_ids": "$party.facilities"},
            [participant("war", "war"), participant("front", "war_front"), participant("territory", "territory"),
             participant("location", "location")], [content("operation", "world.military_operation")],
            [commanded, {**participant("opposition", "army"), "MinimumSelections": 0, "MaximumSelections": 32},
             {**participant("facilities", "production_facility"), "MinimumSelections": 0, "MaximumSelections": 32}]))
        values.append(operator("relocate_commanded_army",
            "Move an actual commanded army through a continuous known route using the native transport service.",
            "shipment", {"provider_id": "$binding.provider", "source_owner_id": "$binding.source",
                "destination_owner_id": "$binding.destination", "moving_army_id": "$binding.army",
                "route_ids": "$party.routes", "cargo": [], "physical_cargo": []},
            [{"Name": "army", "EntityKind": "army", "KnowledgeFactKeys": [], "bAllowCommandedArmy": True},
             participant("provider", "production_facility"), participant("source", "territory"), participant("destination", "territory")],
            [], [{**participant("routes", "logistics_route"), "MinimumSelections": 1, "MaximumSelections": 32}]))
        values.append(operator("designate_main_holding", "Designate a genuinely controlled holding through current sovereign authority.",
            "sovereign_main_territory", {"territory_id": "$binding.territory"}, [participant("territory", "territory")], []))
        values.append(operator("delegate_domain_authority", "Delegate Domain authority under the actual superior and subordinate relationship.",
            "sovereign_delegation", {"subordinate_id": "$binding.subordinate", "territory_ids": ["$binding.territory"],
                "permissions": ["domain"]}, [participant("subordinate", "ruler"), participant("territory", "territory")], []))
    if responsibility in ("character_psychology", "independent_content") and entity_kind in CHARACTERS:
        values.append(operator("begin_individual_intentions", "Begin an actual installed autonomous behavior profile for this individual.",
            "individual_autonomy", {"individual_id": "$binding.individual", "definition_id": "$content.autonomy"},
            [participant("individual", entity_kind, True)], [content("autonomy", "living_world.autonomy")]))
    if responsibility == "character_psychology":
        values.append(operator("apply_own_lifecycle_development",
            "Apply an installed lifecycle transition to this individual only under the actual causal rule.",
            "individual_rule", {"entity_id": "$binding.actor", "rule_id": "$content.rule"}, [],
            [{**content("rule", "individual_lifecycle_rule"), "bProspectiveIntroduction": False}]))
        for recipient_kind in CHARACTERS:
            values.append(operator("communicate_identity_to_" + recipient_kind,
                "Communicate an actually known identity through an installed epistemic communication channel.",
                "knowledge_communicate", {"definition_id": "$content.channel", "fact_key": "identity",
                    "sender_id": "$binding.actor", "recipient_id": "$binding.recipient", "subject_id": "$binding.subject"},
                [participant("recipient", recipient_kind),
                 {"Name": "subject", "EntityKind": entity_kind, "KnowledgeFactKeys": ["identity"]}],
                [{**content("channel", "knowledge_communication"), "bProspectiveIntroduction": False}]))
        values.append(operator("integrate_accessible_memories", "Apply an installed semantic memory operation to this individual's exact accessible experiences.",
            "memory_operation", {"owner_id": "$binding.actor", "definition_id": "$content.memory_rule",
                "source_event_id": "$binding.cause", "memory_ids": "$party.memories"}, [],
            [{**content("memory_rule", "semantic_memory_operation"), "bProspectiveIntroduction": False}],
            [{"Name": "memories", "EntityKind": "semantic_memory", "KnowledgeFactKeys": [],
              "bAllowOwnMemory": True, "MinimumSelections": 1, "MaximumSelections": 32}]))
        values.append(operator("begin_knowledge_profile", "Start the installed epistemic development mechanism for this individual.",
            "knowledge_profile", {"owner_id": "$binding.actor", "definition_id": "$content.profile"},
            [], [content("profile", "knowledge_profile")]))
    if responsibility in ("character_psychology", "literary_author", "cosmology_author"):
        values.append(operator("observe_actual_cause", "Observe an actual causal receipt through installed epistemic authority.",
            "knowledge_observe", {"observer_id": "$binding.observer", "source_event_id": "$binding.cause",
                "definition_id": "$content.observation"}, [participant("observer", entity_kind, True)],
            [content("observation", "knowledge_observation")]))
    if responsibility == "ruler_strategy":
        values.append(operator("undertake_known_exploration", "Begin a source-defined exploration or ecological action at a known actual location.",
            "exploration_action", {"target_id": "$binding.location", "definition_id": "$content.action"},
            [participant("location", "location", entity_kind == "location")], [content("action", "world.exploration_action")]))
    if responsibility in ("world_construction", "environment_art"):
        values.append(operator("construct_native_geography", "Construct native geography from an admitted source at an actual parent location.", "world_construction",
            {"definition_id": "$content.construction", "parent_location_id": "$binding.parent_location", "seed": "0"},
            [participant("parent_location", "location", entity_kind == "location")], [content("construction", "world_construction")]))
        values.append(operator("alter_actual_terrain", "Apply a source-owned physical alteration to an existing construction and location.", "world_surface_alteration",
            {"definition_id": "$content.alteration", "construction_id": "$binding.construction", "location_id": "$binding.location"},
            [participant("construction", "world_construction"), participant("location", "location", entity_kind == "location")],
            [content("alteration", "world_surface_alteration")]))
    return values


def authorship_rules(perspective, responsibility):
    world = perspective == "WorldAuthor"
    predicate = ["cosmology.cause", "cosmology.history", "cosmology.beyond", "narrative.origin", "narrative.place",
                 "narrative.event_reason", "character.interpretation", "character.intention"]
    return [{"RuleId": "original_semantic_development", "Meaning": "Original compatible narrative knowledge with explicit epistemic status.",
             "ClaimPredicates": predicate, "SubjectKinds": CHARACTERS + ["location", "territory", "faction", "domain_core"],
             "DocumentKinds": (["opening"] if world and responsibility == "opening_author" else []) +
                              ["dialogue", "narration", "chronicle"],
             "bAllowConstructedTruth": world, "bAllowHypotheses": True, "bAllowMetaphysicalAmbiguity": world,
             "bAllowMysteries": world, "bAllowPlayerOnlyPerspective": world, "FoundationValueJson": "",
             "AdmissionJson": TRUE, "DisclosureJson": TRUE,
             # Explicit source authority. The native receipt consumer still
             # rejects external-player perspective, skips and dismissals. A
             # disclosed hypothesis remains uncertain in the character mind.
             "bTeachPresentedClaims": True, "PresentedKnowledgeJson": TRUE,
             "PlayerChoiceCommands": ["start_dialogue", "choose_dialogue", "accept_quest", "complete_quest",
                "resolve_quest_outcome", "abandon_quest"] if responsibility in
                ("literary_author", "opening_author", "character_psychology") else []}]


def continuity_rules(responsibility, operators):
    """Private working interpretations; no new truth, command or reveal authority."""
    if responsibility == "combat_tactics":
        # Battle decisions are separately bound to a single live observation.
        return []
    def rule(key, kind, meaning):
        return {"RuleId": key, "Kind": kind, "Meaning": meaning, "SupportedJson": FALSE,
                "ContradictedJson": FALSE, "ResolvedJson": FALSE}
    rules = [rule("revisable_interpretation", "interpretation",
                  "An interpretation of observed evidence, revisable without rewriting the previous account.")]
    if operators:
        rules.append(rule("prospective_course", "causal_course",
                          "An intention with revisable subgoals, real operation receipts and conditional alternatives."))
    return rules


def definition_properties(methods, responsibility, entity_kind):
    perspective = methods.RESPONSIBILITIES[responsibility][0]
    operators = actual_operators(responsibility, entity_kind)
    systems = set(methods.RESPONSIBILITIES[responsibility][-1])
    systems.update(slot["DefinitionSystem"] for op in operators for slot in op["ContentSlots"])
    systems.add("narrative_presentation")
    if perspective == "WorldAuthor" and responsibility in methods.CHARACTER_AUTHORS:
        systems.update(("character_identity", "character_version"))
    properties = {
        "Responsibility": responsibility, "Objective": "Continuously reason, construct, evaluate and author " + responsibility.replace("_", " ") +
            " from actual NoWorld history, original operational law, current evidence and native source authority.",
        "Perspective": perspective, "PerspectiveEntityKind": entity_kind, "ObservedEventTypes": SUBSCRIPTIONS[responsibility],
        "EligibilityJson": TRUE, "GoalSatisfiedJson": FALSE, "PerspectiveEntities": [],
        "ContextFactKeys": ["identity", "location", "relationship", "narrative.assertion", "narrative.testimony",
                            "narrative.report", "intention", "capability", "territory.control"],
        "OwnStateFields": ["name", "identity", "origin", "life_state", "relationships", "goals", "personality", "rank", "class", "current_form"],
        "ContextContentSystems": sorted(systems), "Operators": operators, "DeterministicFallback": [],
        "ContinuityRules": continuity_rules(responsibility, operators),
        "AuthorshipScope": "noworld.continuous_world", "AuthorshipRules": authorship_rules(perspective, responsibility),
        "MaximumAuthorshipRecords": 256, "MaximumAuthorshipBytes": 2097152,
        "MaximumPlanNodes": 128, "MaximumMemoryJobs": 64, "MaximumContextFacts": 512, "MaximumContextContent": 256,
        "ExecutionWork": "64000000", "ExecutionReadBytes": "268435456", "ExecutionOutputBytes": "16777216",
        "ExecutionMemoryBytes": "268435456", "ExecutionDepth": 128, "ExecutionBranches": "1000000",
        "ExportedOperation": "noworld." + responsibility + ".propose",
    }
    if responsibility == "character_psychology":
        properties.update(bIncludeOwnSemanticMemories=True)
    if responsibility == "ruler_strategy":
        properties.update(bIncludeOwnMilitaryContext=True)
    if responsibility == "combat_tactics":
        properties.update(CombatModelFactKeys=["combat.model"])
        properties["ContextFactKeys"].extend(["combat.model", "combat.report"])
    if responsibility == "power_development":
        properties.update(bIncludeOwnLearnedTechniques=True, bAllowDevelopmentInquiries=True)
        # The host watches only an exact personal discovery receipt in
        # this family, not unrelated beliefs or a player's chosen body.
        if entity_kind != "protagonist":
            properties["ObservedEventTypes"] = SUBSCRIPTIONS[responsibility] + ["knowledge.belief_resolved"]
    if responsibility in ("dispatch_composition", "ruler_strategy"):
        properties.update(bIncludeOwnedDispatchContext=True, bAllowDispatchInquiries=True)
    if responsibility in ("domain_construction", "ruler_strategy"):
        properties.update(bIncludeOwnedDomainConcepts=True)
    if responsibility == "domain_construction":
        properties.update(bAllowDomainInquiries=True)
    return properties


def compilation_plan(methods, materialized, configuration):
    root = Path(configuration["project_content_root"]).resolve(strict=True)
    definitions, sources = [], []
    for item in materialized:
        responsibility, result = item["responsibility"], item["result"]
        source = Path(result["path"]).resolve(strict=True)
        relative = source.relative_to(root).as_posix()
        if hashlib.sha256(source.read_bytes()).hexdigest() != result["sha256"]:
            raise ValueError("Materialized native bytes changed before definition authorship")
        sources.append({"path": str(source), "sha256": result["sha256"]})
        configured = configuration.get("responsibilities", {}).get(responsibility, {})
        default_kind = methods.RESPONSIBILITIES[responsibility][1]
        default_kinds = CHARACTERS if default_kind == "character" else [default_kind]
        if responsibility == "independent_content":
            default_kinds = [*default_kinds, "intelligence_content_admission", "canonical_identity_link"]
        kinds = configured.get("perspective_kinds", default_kinds)
        for kind in kinds:
            properties = definition_properties(methods, responsibility, kind)
            if responsibility == "independent_content" and kind == "intelligence_content_admission":
                properties["ObservedEventTypes"] = ["content.semantic_available"]
                # This source-specific author is not a character. It receives
                # only the actual newly available source and current author
                # context. It may decline or await a later causal opportunity.
                properties["OwnStateFields"] = ["definition_system", "definition_id", "semantic_revision",
                                                "availability_receipt_id", "available", "first_available_tick"]
            # Additional exact sources and actual acquired application export
            # roles are supplied by their real production receipts. An empty
            # list deliberately preserves the honest unavailable result.
            properties.update(AsterionSource={"ContentRelativePath": relative, "Namespace": result["namespace"],
                "Revision": result["revision"], "Sha256": result["sha256"]},
                TrustedKeysJson=json.dumps(item["publication"]["trustedKeys"], separators=(",", ":")),
                KnowledgeSources=configured.get("knowledge_sources", []), OperativeRoles=configured.get("operative_roles", []))
            for name in ("PerspectiveEntities", "WorldContextScopes", "ContextFactKeys", "ContinuityRules", "Operators",
                         "FormalDecisionJson", "ContextContentSystems", "CombatModelFactKeys"):
                if name in configured:
                    properties[name] = configured[name]
            if responsibility == "independent_content" and kind == "canonical_identity_link":
                # Mapping evidence is not a body, a newly acquired character,
                # a licence, or permission to write a biography. An isolated
                # reference-only interpretation has no gameplay operators.
                properties.update(ObservedEventTypes=["content.canonical_identity_linked"],
                    OwnStateFields=[], ContextContentSystems=["character_identity"], ContextFactKeys=[],
                    WorldContextScopes=[], Operators=[], AuthorshipRules=[], AuthorshipScope="",
                    ContinuityRules=continuity_rules(responsibility, []), FormalDecisionJson="")
            if "ContinuityRules" not in configured:
                properties["ContinuityRules"] = continuity_rules(responsibility, properties["Operators"])
            # Configured source-owned operators must be visible to the same actual admission service.
            systems = set(properties["ContextContentSystems"])
            systems.update(slot["DefinitionSystem"] for op in properties["Operators"] for slot in op.get("ContentSlots", []))
            properties["ContextContentSystems"] = sorted(systems)
            producer, critic = methods.RESPONSIBILITIES[responsibility][2:4]
            roles = {role["Role"]: role for role in properties["OperativeRoles"]}
            if producer in roles and critic in roles:
                fields = ("Namespace", "Revision", "Operation")
                if all(roles[producer].get(field) == roles[critic].get(field) for field in fields):
                    raise ValueError("Producer and critic must not be the same exact operative export: " + responsibility)
            definitions.append({"asset_name": "AI_" + responsibility + "_" + kind,
                "native_class": "/Script/OfflineGame.OGIntelligenceDefinition", "system": "game.intelligence",
                "definition_id": "noworld:intelligence." + responsibility + "." + kind, "version": 1, "properties": properties})
    return {"schema": "noworld.native-definitions/1", "output_root": configuration["output_root"],
        "package_id": configuration["package_id"], "bundle_id": configuration["bundle_id"],
        "bundle_name": configuration["bundle_name"], "version": configuration["version"],
        "sources": sources + configuration.get("sources", []), "external_bundles": configuration.get("external_bundles", []),
        "definitions": definitions}
