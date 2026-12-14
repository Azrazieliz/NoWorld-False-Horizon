"""NoWorld-owned executable methods for the pinned native.program interpreter.

This is compiler input, not a Python game runtime. The authoring entry point
lowers these terms into independently owned K02 sources and real Wasm export
bodies. Native invocation executes the terms in the unchanged Asterion SDK.
Natural-language realization and semantic criticism are separately acquired
competences; an absent role produces an explicit resumable unavailable result.
"""
from __future__ import annotations

from asterion.owned.resolver_native import (
    const, var, record, array, get, get_or, at, bind, call, compare, branch,
    map_, filter_, concat, merge, unique, require, function, schema_object,
)
from asterion.owned.construction_native import fold, range_, flat, and_, or_, all_
from asterion.owned.production_native import integer, length


UPSTREAM_COMMIT = "0fdb60ae13975f1c1f4b2d9d5e711a82123082fe"
UPSTREAM_TREE = "90f6bac78deae1861d5e96d285b9cf596e1a073e"
AUTHORITY = "FINAL_OWNER_DESIGN_CLARIFICATIONS_20261212"

# These are operational constraints of the game, not generated story content.
# Every item participates in the retained reasoning input and named evaluation
# obligations. Canonical services enforce the actual irreversible mechanics.
LAWS = {
    "canonical_causality": {
        "require": ["actual_receipt", "exact_source", "current_preconditions", "atomic_effects"],
        "forbid": ["invented_past_receipt", "prediction_as_occurrence", "unpaid_acquisition"],
        "distinguish": ["established_truth", "constructed_truth", "individual_belief", "genuine_ambiguity"],
    },
    "perspective": {
        "individual": "own verified facts, memories, observations and admitted operands",
        "author": "private global causality; disclosure is a distinct source-owned action",
        "player_only": "does not teach the protagonist or another character",
        "speaker": "speech about concealed truth needs actual knowledge witnesses",
        "diegetic_discovery": "only an actual source-authorized presented line teaches its observing individual; skipped/player-only passages never teach",
    },
    "literary_authorship": {
        "require": ["original_literal_language", "causal_continuity", "character_specific_intent",
                    "perspective_consistency", "semantic_parse_back", "independent_criticism"],
        "forbid": ["stock_plot_selection", "template_prose", "guaranteed_reveal", "owner_approval_queue",
                   "author_secrets_in_player_interface", "automatic_protagonist_amnesia",
                   "invented_player_biography", "compulsory_tutorial", "forced_starting_route"],
        "initial_origin": "The real local player is themself. Only the player creation receipt establishes this; later returns are not another origin.",
        "delivery": "A stage, subject, transcript or voice is available only through the actual matched sources. Missing performance remains optional, not fictional evidence.",
        "unresolved": "The World may retain unanswered questions and genuinely ambiguous metaphysics.",
        "player_agency": "original choice language may bind an exact currently offered canonical command; continue, skip and dismiss never choose its consequences",
    },
    "cosmology": {
        "foundation": "source-owned fixed foundations are immutable",
        "construction": "new compatible truths become persistent history on actual admission",
        "epistemology": "a character's confident account is not proof of metaphysical truth",
        "mystery": "independent discoverable paths may become unavailable without replacement",
        "personal_leads": "A previously disclosed premise, present site record or personally acquired record may support further inquiry, not its conclusion. A reported premise is still testimony.",
        "lost_opportunity": "An absent participant is not proven lost. A replacement needs the exact previous route, intervening loss and subsequent observation. Retain all three; never restore a missed scene by fiat.",
    },
    "continuity": {
        "normal": "one continuous authoritative World, with durable historical consequences",
        "death": "actual canonical death and continuation rules; descriptive text cannot reverse death",
        "regression": "only the source-owned Regression executor changes the run and its preserved state",
        "replay": "replay observes retained history; it does not mint a second canonical outcome",
        "opening": "authoring discourse does not create mechanical history, erase memory or grant knowledge",
        "mechanism": "a continuation binds the actual qualifying subject, owned/equipped item or related World source; the same selected mechanism must execute its effects",
    },
    "sovereignty": {
        "grand": "one authoritative seat per Class, settled from actual qualified competition outcomes",
        "incumbency": "an authored claim cannot award or duplicate a Grand seat",
        "mandate": "actual competition definition and current eligibility, never a caller-selected winner",
        "absence": "respect source-owned irreversible-loss budgets and causally locked outcomes",
    },
    "power": {
        "rank": "use native exact Rank/capability rules without lexical or float shortcuts",
        "skills": "earned own techniques and actual source-owned synthesis qualification",
        "domain": "controlled Core, owned Concepts, actual construction and paid reserve costs",
        "nonfactorization": "a joint Concept mechanism needs actual coupled structure, not adjective fusion",
        "acquisition": "source admission and actual earning costs precede use",
    },
    "production": {
        "identity": "independent file identities and exact source revisions are retained",
        "originals": "native source bytes, skeletons, physical geometry and materials are actual inputs",
        "representation": "metadata and a label are not an image, model, animation, voice or learned author",
        "independent_assets": "equipment/clothing remain usable independent assets with explicit dependencies",
        "creative_authority": "autonomous production has no per-development owner approval queue",
        "qualification": "unperformed physical or empirical qualification is never reported complete",
    },
}

# Independent source files may acquire different competent producers. They do
# not share a mandatory model or fixed capacity. All names are application
# responsibilities inside the fixed K/E taxonomy, not new Asterion profiles.
RESPONSIBILITIES = {
    "literary_author": ("WorldAuthor", "character", "literary_author", "literary_critic",
        ["literary_authorship", "canonical_causality", "perspective", "continuity"],
        ["narrative.authored", "narrative.choice_selected", "intelligence.node_applied", "world_strategic.phase_completed"],
        ["narrative_presentation", "dialogue", "quest"]),
    "cosmology_author": ("WorldAuthor", "character", "cosmology_author", "cosmology_critic",
        ["cosmology", "canonical_causality", "perspective", "continuity"],
        ["narrative.assertion_established", "knowledge.belief_resolved", "world_strategic.phase_completed"],
        ["narrative_presentation", "world_construction"]),
    "opening_author": ("WorldAuthor", "character", "literary_author", "literary_critic",
        ["literary_authorship", "perspective", "continuity", "cosmology"],
        ["run.started", "continuity.run_started", "regression.completed"], ["narrative_presentation"]),
    "character_psychology": ("Individual", "character", "psychology_author", "psychology_critic",
        ["perspective", "canonical_causality", "literary_authorship"],
        ["knowledge.belief_resolved", "character.relationship_changed", "character.memory_retained", "narrative.choice_selected"],
        ["dialogue", "narrative_presentation"]),
    "ruler_strategy": ("Individual", "ruler", "strategic_reasoner", "strategic_critic",
        ["sovereignty", "perspective", "canonical_causality", "power"],
        ["dispatch.completed", "territory.control_changed", "project.completed", "knowledge.belief_resolved"],
        ["gathering_dispatch", "territory_project", "grand_competition"]),
    "faction_strategy": ("WorldAuthor", "faction", "strategic_reasoner", "strategic_critic",
        ["sovereignty", "canonical_causality", "continuity"],
        ["territory.control_changed", "world_strategic.phase_completed", "dispatch.completed"],
        ["territory_project", "world_director_event"]),
    "grand_succession": ("WorldAuthor", "ruler", "strategic_reasoner", "strategic_critic",
        ["sovereignty", "canonical_causality", "power"],
        ["grand.succession_settled", "grand.competition_resolved", "encounter.completed"],
        ["grand_competition", "encounter"]),
    "dispatch_composition": ("Individual", "ruler", "command_reasoner", "strategic_critic",
        ["perspective", "power", "canonical_causality"],
        ["dispatch.completed", "dispatch.failed", "knowledge.belief_resolved"], ["gathering_dispatch"]),
    "combat_tactics": ("Individual", "character", "tactical_reasoner", "tactical_critic",
        ["perspective", "power", "canonical_causality"],
        ["encounter.round_completed", "combat.action_resolved"], ["skill", "equipment"]),
    "power_development": ("Individual", "character", "construction_reasoner", "construction_critic",
        ["power", "canonical_causality", "perspective"],
        ["skill.learned", "progression.advanced", "proficiency.changed"],
        ["character_advancement", "skill", "skill_synthesis", "class", "factor"]),
    "domain_construction": ("Individual", "ruler", "construction_reasoner", "construction_critic",
        ["power", "sovereignty", "canonical_causality"],
        ["domain.operation_applied", "domain.concept_acquired", "core.created"], ["domain_profile", "domain_concept"]),
    "world_construction": ("WorldAuthor", "location", "world_architect", "world_critic",
        ["production", "canonical_causality", "cosmology"],
        ["world.construction_requested", "world.structure_created", "world_strategic.phase_completed"],
        ["world_construction", "world_surface_alteration", "world_population"]),
    "world_ecology": ("WorldAuthor", "location", "ecology_reasoner", "world_critic",
        ["canonical_causality", "production", "continuity"],
        ["ecology.observed", "world_strategic.phase_completed", "territory.control_changed"],
        ["world_population", "living_world", "territory_project"]),
    "environment_art": ("WorldAuthor", "location", "environment_producer", "visual_critic",
        ["production", "cosmology", "canonical_causality"],
        ["world.structure_created", "world.surface_created", "content.production_requested"],
        ["world_surface_alteration", "world_construction"]),
    "character_art": ("WorldAuthor", "character", "character_producer", "visual_critic",
        ["production", "perspective", "canonical_causality"],
        ["character.created", "character.form_changed", "content.production_requested"],
        ["character_appearance", "equipment", "form"]),
    "motion_animation": ("WorldAuthor", "character", "motion_producer", "motion_critic",
        ["production", "power", "perspective"],
        ["content.production_requested", "skill.learned", "interaction.started"],
        ["motion", "animation", "narrative_presentation"]),
    "sound_voice": ("WorldAuthor", "character", "sound_voice_producer", "sound_voice_critic",
        ["production", "perspective", "literary_authorship"],
        ["narrative.authored", "content.production_requested"], ["semantic_audio", "narrative_presentation"]),
    "interface_art": ("WorldAuthor", "character", "interface_producer", "visual_critic",
        ["production", "perspective"], ["content.production_requested"], ["ui_style", "ui_artwork"]),
    "independent_content": ("WorldAuthor", "character", "independent_file_creator", "construction_critic",
        ["production", "canonical_causality", "power"],
        ["content.production_requested", "content.source_admitted"],
        ["character_appearance", "equipment", "world_construction", "narrative_presentation"]),
}

# The original operational source and actual native definition emitter share
# the real observed event vocabulary rather than retaining hypothetical hooks.
from noworld_runtime_definitions import SUBSCRIPTIONS
RESPONSIBILITIES = {name: value[:5] + (SUBSCRIPTIONS[name],) + value[6:]
                    for name, value in RESPONSIBILITIES.items()}

LIMITS = {"frontier": 256, "sequence_length": 16, "graph_nodes": 512,
          "text_bytes": 262144, "world_cells": 4096, "inquiry_candidates": 8}


def keys(value):
    return {"op": "keys", "value": value}


def obj(entries):
    return {"op": "object", "entries": entries}


def one(key, value):
    return obj(array(array(key, value)))


def not_(value):
    return {"op": "not", "value": value}


def digest(domain, value):
    return {"op": "digest", "domain": domain, "value": value}


def bounded(values, maximum, code):
    return require(compare("le", length(values), maximum), values, code)


def empty_result(ctx, reason, missing, analysis):
    return record(schema=const("noworld.intelligence-unavailable.v1"),
        job_id=get(ctx, "/job_id"), context_stamp=get(ctx, "/context_stamp"),
        reason=reason, missing_roles=missing, retained_analysis=analysis)


def native_role(ctx, role, inputs):
    selected = at(get(ctx, "/operative_roles"), const(role))
    return get({"op": "native.invoke", "request": record(
        namespace=get(selected, "/namespace"), revision=get(selected, "/revision"),
        operation=get(selected, "/operation"), inputs=inputs)}, "/result")


def course_functions():
    """Lowering terms for retaining, reconsidering and releasing real intentions.

    The native program only proposes. Its results cannot assign past receipt
    ids, elevate a belief or make an accepted order count as a realized goal.
    """
    f = {}
    ctx, note, stage, plan = var("context"), var("note"), var("stage"), var("plan")
    prior, actions, entries = var("prior"), var("actions"), var("entries")
    pending = get(stage, "/eligible_to_propose", False)
    accepted = compare("in", const("node_receipt_id"), keys(stage))
    def ids(values):
        return map_(values, "item", get(var("item"), "/id"))
    def member(values, value):
        return compare("in", value, values)
    def present(key, source):
        return member(keys(source), const(key))
    def distinct(values):
        return compare("eq", length(values), length(unique(values)))
    def any_item(values):
        return compare("gt", length(values), const(0))
    def stage_set(predicate):
        return ids(filter_(get(plan, "/stages"), "stage", predicate))

    # Group action *references* once. An actor can have several intentions
    # sharing a native operator; do not duplicate the entire action frontier
    # in every intention, or commit a single result twice.
    f["nw.course-options"] = function(["context", "frontier"], bind([
        ("notes", filter_(get(ctx, "/continuity_memory/notes", []), "note",
            compare("eq", get(note, "/course/disposition", ""), const("active")))),
        ("ready", flat(map_(var("notes"), "note", filter_(get(note, "/course/stages"), "stage", pending)))),
        ("by_operation", map_(unique(map_(var("ready"), "stage", get(stage, "/operator"))), "operator",
            record(operator=var("operator"), alternatives=ids(filter_(get(var("frontier"), "/values"), "candidate",
                compare("eq", get(var("candidate"), "/operator"), var("operator"))))))),
    ], record(operator_alternatives=var("by_operation"),
        alternative_coverage_complete=get(var("frontier"), "/complete"),
        intention_coverage_complete=get(ctx, "/continuity_memory/complete", False),
        active=map_(var("notes"), "note", bind([("plan", get(note, "/course"))], record(
            key=get(note, "/key"), goal=get(plan, "/goal"), revision=get(note, "/revision_id"),
            can_reconsider=stage_set(pending), observed_gate=stage_set(get(stage, "/gate_met", False)),
            realized_shortfall=stage_set(get(stage, "/observed_shortfall", False)),
            dependencies_outstanding=stage_set(and_(not_(accepted), not_(pending))),
            accepted_awaiting_result=stage_set(and_(accepted, not_(get(stage, "/gate_met", False)),
                not_(get(stage, "/observed_shortfall", False)))),
            intention_is_execution=const(False), alternatives_are_estimates=const(True)))),
        new_authority=const(False))))

    # Re-opened stages are not copied as new actions. A commitment in this
    # proposal can only rely on predecessors observed *before* this proposal.
    old, candidate, entry = var("old"), var("candidate"), var("entry")
    immutable = all_(const(["id", "meaning", "operator", "gate", "after", "after_shortfall"]), "field",
        compare("eq", at(old, var("field")), at(candidate, var("field"))))
    unchanged = all_(filter_(get(prior, "/course/stages", []), "old", present("node_receipt_id", old)), "old",
        any_item(filter_(get(plan, "/stages"), "candidate", and_(immutable, not_(present("commit_node", candidate))))))
    retained = and_(compare("eq", get(prior, "/course/disposition", ""), const("active")),
        compare("eq", get(prior, "/course/goal", ""), get(plan, "/goal")),
        compare("eq", get(prior, "/rule_id", ""), get(entry, "/rule_id")),
        compare("eq", get(prior, "/subject_id", ""), get_or(entry, "/subject_id", get(ctx, "/perspective_id"))),
        compare("eq", get(prior, "/target_id", ""), get(entry, "/target_id", "")), unchanged)
    previous = get(prior, "/course/stages", [])
    met = ids(filter_(previous, "old", get(old, "/gate_met", False)))
    missed = ids(filter_(previous, "old", get(old, "/observed_shortfall", False)))
    commit_id = get(stage, "/commit_node", "")
    matches = and_(compare("eq", get(var("action"), "/operator"), get(stage, "/operator")),
                   compare("eq", get(var("action"), "/id"), commit_id))
    actually_ordered = and_(compare("eq", get(plan, "/disposition"), const("active")),
        member(get(entry, "/evidence_nodes", []), commit_id),
        any_item(filter_(actions, "action", matches)),
        all_(get(stage, "/after"), "parent", member(var("met"), var("parent"))),
        all_(get(stage, "/after_shortfall"), "parent", member(var("missed"), var("parent"))))
    parents = concat(get(stage, "/after"), get(stage, "/after_shortfall"))
    dag = map_(get(plan, "/stages"), "stage", record(id=get(stage, "/id"), after=parents))
    check_stage = and_(member(ids(get(ctx, "/operators")), get(stage, "/operator")),
        member(const(["accepted", "terminal", "fully_succeeded"]), get(stage, "/gate")),
        distinct(parents), not_(present("origin_job_id", stage)), not_(present("node_receipt_id", stage)),
        all_(get(stage, "/after_shortfall"), "parent", member(var("must_succeed"), var("parent"))),
        branch(present("commit_node", stage), actually_ordered, const(True)))
    f["nw.course-admitted"] = function(["context", "entry", "prior", "actions"], bind([
        ("plan", get(entry, "/course")),
        ("ordered", call("nw.graph-order", dag)),
        ("met", met), ("missed", missed),
        ("must_succeed", stage_set(compare("eq", get(stage, "/gate"), const("fully_succeeded")))),
    ], and_(compare("eq", get(plan, "/schema"), const("noworld.causal-course.v1")),
        any_item(var("ordered")), member(const(["active", "released"]), get(plan, "/disposition")),
        branch(present("revision_id", prior), retained, compare("eq", get(plan, "/disposition"), const("active"))),
        all_(get(plan, "/stages"), "stage", check_stage))))

    stages = flat(map_(entries, "entry", get(entry, "/course/stages", [])))
    claimed = map_(filter_(var("stages"), "stage", present("commit_node", stage)), "stage", commit_id)
    rule = var("rule")
    eligible_rule = and_(compare("eq", get(rule, "/id"), get(entry, "/rule_id")),
        compare("eq", compare("eq", get(rule, "/kind"), const("causal_course")), present("course", entry)))
    sources = get(entry, "/evidence_event_ids", [])
    nodes = get(entry, "/evidence_nodes", [])
    acceptable = bind([
        ("matches", filter_(get(ctx, "/continuity_memory/notes", []), "note",
            compare("eq", get(note, "/key"), get(entry, "/key")))),
        ("prior", branch(any_item(var("matches")), at(var("matches"), const(0)), const({}))),
    ], and_(any_item(filter_(get(ctx, "/continuity_memory/rules", []), "rule", eligible_rule)),
        compare("eq", get(prior, "/revision_id", ""), get(entry, "/replaces_revision", "")),
        or_(any_item(sources), any_item(nodes)),
        all_(sources, "event", member(var("events"), var("event"))),
        all_(nodes, "node", member(ids(actions), var("node"))),
        branch(present("course", entry), call("nw.course-admitted", ctx, entry, prior, actions),
            not_(or_(present("course", prior), present("course_projection_deferred", prior))))))
    f["nw.continuity-admitted"] = function(["context", "entries", "actions", "events"], bind([
        ("stages", bounded(stages, get(ctx, "/work_envelope/maximum_plan_nodes"), "noworld-course-stage-grant")),
        ("claimed", claimed),
    ], and_(distinct(map_(entries, "entry", get(entry, "/key"))), distinct(var("claimed")),
        all_(entries, "entry", acceptable))))
    return f


CHARACTER_AUTHORS = (
    "literary_author", "cosmology_author", "opening_author", "independent_content",
    "character_art", "motion_animation", "sound_voice",
)


def character_functions():
    """Join only exact authority addresses. An identity cluster is not a
    character's memory or a claim that two appearances are the same life."""
    f = {}
    here = var("context")
    item = var("coordinate")
    reference = get(item, "/authority/character_reference", {})
    current = compare("eq", get(item, "/authority/state", ""), const("current"))
    key = record(namespace=get(item, "/authority/authority_namespace"),
                 canonical_namespace=get(item, "/authority/canonical_namespace"),
                 canonical_id=get(item, "/authority/canonical_id"))
    f["nw.identity-group"] = function(["address", "members"], bind([
        ("matching", filter_(var("members"), "coordinate", compare("eq", key, var("address")))),
        ("live", filter_(var("matching"), "coordinate", current)),
        ("receipts", unique(map_(var("live"), "coordinate", get(item, "/authority/mapping_receipt_id")))),
        ("unambiguous", compare("eq", length(var("receipts")), const(1))),
    ], record(address=var("address"), coordinates=var("matching"),
        current_mapping_receipts=var("receipts"),
        competing_current_mappings=compare("gt", length(var("receipts")), const(1)),
        current_character_references=branch(var("unambiguous"), unique(map_(
            filter_(var("live"), "coordinate", and_(
                compare("eq", get(item, "/authority/lifecycle"), const("active")),
                compare("eq", get(item, "/authority/association_status"), const("associated")),
                compare("ne", reference, const({})))), "coordinate", reference)), const([])))))
    # Neither a repeated display name nor a shared body asset is an
    # identity. Collapse only duplicate design statements for the very same
    # typed subject, and retain every admission that contributed a statement.
    row = var("row")
    subject = record(system=get(row, "/definition_system"), id=get(row, "/definition_id"))
    f["nw.read-design"] = function(["subject", "sources", "layers"], bind([
        ("sources_here", filter_(var("sources"), "row", compare("eq", subject, var("subject")))),
        ("declarations", unique(map_(var("sources_here"), "row", get(row, "/design_relationship")))),
        ("identities", unique(map_(var("sources_here"), "row", get(row, "/identity_coordinates/identity_id")))),
        ("consistent", and_(compare("eq", length(var("identities")), const(1)),
            compare("eq", length(var("declarations")), const(1)),
            all_(var("declarations"), "statement", compare("eq", get(var("statement"), "/status"), const("declared_design"))))),
    ], record(subject=var("subject"),
        evidence=map_(var("sources_here"), "row", record(
            admission_id=get(row, "/admission_id"), revision=get(row, "/semantic_revision"),
            available_at=get(row, "/availability_receipt_id"))),
        statements=var("declarations"), competing_or_colliding=not_(var("consistent")),
        supported_design=branch(var("consistent"), at(var("declarations"), const(0)), const({})),
        separate_lives_on_exact_active_version=filter_(var("layers"), "coordinate", and_(
            compare("eq", get(var("subject"), "/system"), const("character_version")),
            compare("eq", get(item, "/layer"), const("manifestation")),
            compare("eq", get(item, "/version_id", ""), get(var("subject"), "/id")))),
        # One historical depiction can have zero or many actual records.
        # Sharing the local identity never proves *which* encounter it depicts.
        distinct_historical_records=filter_(var("layers"), "coordinate", and_(
            compare("eq", get(item, "/layer"), const("heroic_record")),
            compare("in", get(item, "/identity_id", ""), var("identities")))),
        design_does_not_establish_life_or_death=const(True))))
    f["nw.identity-context"] = function(["context"], branch(
        compare("eq", get(here, "/perspective"), const("world_author")),
        bind([
            ("all_layers", unique(filter_(concat(
                array(get(here, "/cause/identity_link", {})),
                map_(concat(get(here, "/participants", []), get(here, "/installed_content", [])), "row",
                     get(var("row"), "/identity_coordinates", {}))),
                "coordinate", compare("eq", get(item, "/schema", ""), const("noworld.character-coordinate.v1"))))),
            ("linked", filter_(var("all_layers"), "coordinate", compare("in",
                get(item, "/authority/state", ""), const(["current", "historical"])))),
            ("addresses", unique(map_(var("linked"), "coordinate", key))),
            ("designs", filter_(get(here, "/installed_content", []), "row", compare("eq",
                get(row, "/design_relationship/schema", ""), const("noworld.design-relationship.v1")))),
            ("subjects", unique(map_(var("designs"), "row", subject))),
        ], record(visible_designs=map_(var("subjects"), "subject",
                call("nw.read-design", var("subject"), var("designs"), var("all_layers"))),
            authority_groups=map_(var("addresses"), "address",
                call("nw.identity-group", var("address"), var("linked"))),
            no_established_authority=filter_(var("all_layers"), "coordinate",
                not_(compare("in", get(item, "/authority/state", ""), const(["current", "historical"])))),
            distinct_lives=filter_(var("all_layers"), "coordinate", compare("in",
                get(item, "/layer"), const(["manifestation", "world_individual"]))),
            death_records=filter_(var("all_layers"), "coordinate", compare("eq",
                get(item, "/layer"), const("heroic_record"))),
            authority_is_not_identity_ownership_memory_revival_or_execution=const(True))),
        const({})))
    return f


def development_functions():
    """Recover thematic addressability without prescribing a story.

    The native source separates what the author planted, what someone saw,
    and what a person can still remember. Only the canonical host can check
    the current receipt order, continued eligibility and later closure.
    """
    ctx, doc, marker = var("context"), var("document"), var("development")
    entry, prior, learned = var("entry"), var("prior"), var("learned")
    documents = get(ctx, "/authorship_memory/documents", [])
    history = flat(map_(documents, "document", get(doc, "/development_history", [])))
    visible = filter_(var("history"), "entry", get(entry, "/open", False))
    by_cause = filter_(var("open"), "entry", and_(
        get(entry, "/matched_cause", False),
        compare("eq", get(entry, "/matched_receipt_id", ""), get(ctx, "/cause/event_id"))))
    recollections = filter_(var("open"), "entry", and_(
        compare("eq", get(entry, "/viewer_id"), get(ctx, "/perspective_id")),
        get(entry, "/presented_before_cause", False)))
    firsthand = filter_(var("shown"), "entry", and_(
        not_(get(entry, "/player_only", False)),
        compare("gt", length(filter_(get(entry, "/personal_observations", []), "learned",
            get(learned, "/available_by_cause", False))), const(0))))
    available = bind([("history", history), ("open", visible), ("shown", recollections)], record(
        unclosed=var("open"), recalled_by_current_cause=by_cause,
        previously_presented=var("shown"), personal_recollections=firsthand,
        settled=filter_(var("history"), "entry", not_(get(entry, "/open", False))),
        observed_event_types=get(ctx, "/authorship_memory/observed_event_types", []),
        open_does_not_require_disclosure=const(True), presentation_is_knowledge=const(False)))

    def has(item, key):
        return compare("in", const(key), keys(item))

    basis = get(marker, "/basis", "")
    change = get(marker, "/change_event_id", "")
    presented = and_(
        compare("eq", get(prior, "/viewer_id"), get(doc, "/viewer_id")),
        has(prior, "presentation_receipt_id"),
        or_(not_(get(prior, "/player_only")), get(doc, "/player_only")),
        or_(compare("ne", change, get(ctx, "/cause/event_id")), get(prior, "/presented_before_cause", False)))
    personally_learned = filter_(get(prior, "/personal_observations", []), "learned", and_(
        compare("eq", get(learned, "/claim_id"), get(marker, "/personal_claim_id", "")),
        or_(compare("ne", change, get(ctx, "/cause/event_id")), get(learned, "/available_by_cause", False))))
    right_basis = branch(compare("eq", basis, const("private")), const(True),
        and_(presented, or_(compare("eq", basis, const("presented")),
            and_(compare("eq", basis, const("personal")), not_(get(doc, "/player_only")),
                 not_(get(prior, "/player_only")), compare("eq", length(personally_learned), const(1))))))
    matching = filter_(get(var("composition"), "/unclosed", []), "prior", and_(
        compare("eq", get(prior, "/key"), get(marker, "/previous_key", "")),
        compare("eq", get(prior, "/document_id"), get(marker, "/previous_document_id", "")),
        compare("eq", get(prior, "/publication_id"), get(marker, "/previous_receipt_id", "")),
        compare("ne", get(prior, "/publication_id"), change),
        compare("in", get(prior, "/publication_id"), get(doc, "/evidence_event_ids", [])),
        compare("in", change, get(doc, "/evidence_event_ids", [])), right_basis))
    predecessor = branch(has(marker, "previous_document_id"), and_(
        has(marker, "close_previous"), compare("eq", length(matching), const(1)),
        compare("eq", has(marker, "personal_claim_id"), compare("eq", basis, const("personal")))),
        all_(const(["previous_key", "previous_receipt_id", "change_event_id", "close_previous",
                    "basis", "personal_claim_id"]), "absent", not_(compare("in", var("absent"), keys(marker)))))
    own_line = filter_(get(doc, "/lines"), "line", compare("eq", get(var("line"), "/key"), get(marker, "/line_key")))
    admitted = all_(var("documents"), "document", all_(get(doc, "/developments", []), "development", and_(
        compare("eq", get(ctx, "/perspective"), const("world_author")),
        compare("eq", length(own_line), const(1)),
        all_(get(marker, "/watch", []), "trigger", and_(get(marker, "/continues", False),
            compare("in", var("trigger"), get(var("composition"), "/observed_event_types", [])))),
        predecessor)))
    return {
        "nw.development-history": function(["context"], available),
        "nw.development-admitted": function(["context", "documents", "composition"], admitted),
    }


def opening_functions():
    """Constrain the initial discourse to the observed local player and actual stage.

    The host independently verifies the exact recording digest, presence,
    current selection and speaker before publication and again at delivery.
    """
    ctx, doc, line, option = var("context"), var("document"), var("line"), var("cue")
    frame = get(ctx, "/authorship_memory/opening_frame", {})
    location = get(doc, "/location_id", "")
    actor = get(line, "/speaker_id", "")
    media = get(line, "/presentation_id", "")
    present = or_(compare("eq", actor, const("")), and_(
        compare("ne", location, const("")), not_(get(doc, "/player_only", False)),
        compare("in", actor, get(frame, "/present_subject_ids", []))))
    source = filter_(get(frame, "/cue_options", []), "cue", and_(
        compare("eq", get(option, "/line_key"), get(line, "/key")),
        compare("eq", get(option, "/presentation_id"), media),
        compare("eq", get_or(option, "/transcript", get(line, "/text")), get(line, "/text")),
        branch(compare("eq", actor, const("")), get(option, "/narrator", False),
               compare("in", actor, get(option, "/speaker_ids", [])))))
    # An unrecorded passage is valid without a claimed media binding.
    supported = and_(present, or_(compare("eq", media, const("")), compare("gt", length(source), const(0))))
    authorized = and_(
        compare("eq", get(ctx, "/responsibility"), const("opening_author")),
        compare("eq", get(ctx, "/perspective"), const("world_author")),
        compare("eq", get(frame, "/identity", ""), const("player_self")),
        compare("eq", get(frame, "/viewer_id", ""), get(doc, "/viewer_id")),
        compare("eq", get(frame, "/viewer_id", ""), get(ctx, "/perspective_id")),
        compare("eq", get(frame, "/origin_event_id", ""), get(ctx, "/cause/event_id")),
        compare("in", get(frame, "/origin_event_id", ""), get(doc, "/evidence_event_ids", [])),
        or_(compare("eq", location, const("")), and_(get(frame, "/placed", False),
            compare("eq", location, get(frame, "/physical_anchor/location_id", "")))),
        all_(get(doc, "/lines"), "line", supported))
    return {"nw.opening-admitted": function(["context", "documents"], all_(var("documents"), "document",
        branch(compare("eq", get(doc, "/kind"), const("opening")), authorized, const(True))))}


def agency_functions():
    """Construct personally conceivable courses, not a view of World gates.

    Reconcile each referenced belief with the actor's current perspective.
    Group only completed, separately witnessed experiences with each option;
    old forecasts and rejected work do not count as observations. Motives,
    counterfactual tradeoffs and actual choices belong to the acquired roles.
    """
    ctx, option, fact = var("context"), var("option"), var("fact")
    source = get(ctx, "/personal_agency", {})
    target = get(option, "/target_id")
    supports = filter_(get(ctx, "/knowledge", []), "fact", and_(
        compare("eq", get(fact, "/subject"), target),
        compare("eq", get(fact, "/key"), get(option, "/fact_key", "")),
        compare("eq", get(fact, "/updated_tick"), get(option, "/fact_updated_tick", "")),
        compare("eq", get(fact, "/source_event"), get(option, "/fact_source_event_id", ""))))
    disclosed = branch(compare("eq", get(option, "/basis"), const("self")),
        compare("eq", target, get(ctx, "/perspective_id")),
        and_(compare("eq", get(option, "/basis"), const("belief")),
             compare("eq", length(supports), const(1))))
    prior = concat(array(get(ctx, "/cause/own_action_result/lived_comparison", {})),
        map_(get(ctx, "/thread_memory/prior_work", []), "work",
            get(var("work"), "/own_action_result/lived_comparison", {})))
    case = var("case")
    outcomes = unique(filter_(prior, "case", and_(
        compare("ne", get(case, "/candidate_id", ""), const("")),
        compare("ne", get(case, "/outcome_event_id", ""), const("")),
        compare("in", get(case, "/actual", ""), const(["success", "failure", "abort"])),
        compare("eq", get(case, "/matched", False),
            compare("eq", get(case, "/actual", ""), get(case, "/forecast", ""))))))
    def evidence(rows):
        return map_(rows, "example", get(var("example"), "/outcome_event_id"))
    considered = bind([
        ("experienced", filter_(var("outcomes"), "case", compare("eq",
            get(case, "/candidate_id"), get(option, "/candidate_id")))),
        ("revised", filter_(var("experienced"), "case", not_(get(case, "/matched")))),
        ("realized", unique(map_(var("experienced"), "case", get(case, "/actual")))),
    ], record(activity=option, experienced_outcomes=var("realized"),
        outcome_receipts=evidence(var("experienced")), counterexamples=evidence(var("revised")),
        observed_variation=compare("gt", length(var("realized")), const(1)),
        no_experience=compare("eq", length(var("experienced")), const(0)),
        requires_reconsideration=compare("gt", length(var("revised")), const(0)),
        causal_effect_established=const(False)))
    eligible = and_(compare("eq", get(ctx, "/responsibility"), const("character_psychology")),
        compare("eq", get(ctx, "/perspective"), const("individual_beliefs")),
        compare("eq", get(source, "/schema", ""), const("noworld.personal-agency.v1")),
        compare("eq", get(source, "/actor_id", ""), get(ctx, "/perspective_id")),
        compare("eq", get(source, "/cause_event_id", ""), get(ctx, "/cause/event_id")),
        not_(get(source, "/execution_qualified", True)), not_(get(source, "/override_permitted", True)))
    possibilities = bind([
        ("outcomes", outcomes),
        ("conceivable", branch(eligible, filter_(get(source, "/activities", []), "option", disclosed), const([]))),
    ], record(basis_id=get(source, "/basis_id", ""), activities=map_(var("conceivable"), "option", considered),
        demonstrated_outcomes=var("outcomes"), gameplay_authority=const(False),
        predictions_are_observations=const(False)))
    proposal = var("proposal")
    intention = get(proposal, "/personal_intent", {})
    selected, alternative = get(intention, "/selected_id", ""), get(intention, "/alternative_id", "")
    options = map_(get(var("analysis"), "/personal_possibilities/activities", []), "entry",
        get(var("entry"), "/activity/candidate_id"))
    admitted = branch(compare("in", const("personal_intent"), keys(proposal)), and_(
        eligible, compare("ne", selected, alternative),
        compare("eq", length(get(proposal, "/nodes")), const(0)),
        not_(compare("in", const("authorship"), keys(proposal))),
        compare("eq", get(intention, "/basis_id", ""), get(source, "/basis_id", "absent")),
        compare("eq", get(intention, "/cause_event_id", ""), get(ctx, "/cause/event_id")),
        compare("in", selected, options), compare("in", alternative, options),
        compare("in", get(intention, "/forecast", ""), const(["success", "failure", "abort"])),
        all_(const(["motivation", "anticipated_change", "tradeoff", "reconsider_if"]), "field",
            compare("ne", at(intention, var("field")), const("")))), const(True))
    return {"nw.personal-possibilities": function(["context"], possibilities),
            "nw.intention-admitted": function(["context", "proposal", "analysis"], admitted)}


def common_functions():
    """Finite compositional reasoning over actual admitted sources and evidence.

    Frontier bounds reject incomplete exhaustive claims. They are resource
    envelopes, not numerical limits on fictional power or population.
    """
    from noworld_native_construction import proof_functions
    from noworld_native_inquiry import inquiry_functions
    f = {**proof_functions(), **inquiry_functions(), **course_functions(), **character_functions(),
         **development_functions(), **opening_functions(), **agency_functions()}
    f["nw.context"] = function(["context"], require(and_(
        compare("eq", get(var("context"), "/schema"), const("noworld.intelligence-context.v1")),
        compare("in", get(var("context"), "/perspective"), const(["world_author", "individual_beliefs"]))), var("context"),
        "noworld-actual-captured-knowledge-required"))
    f["nw.prefix"] = function(["items", "maximum"], map_(
        range_(branch(compare("lt", length(var("items")), var("maximum")), length(var("items")), var("maximum"))),
        "index", at(var("items"), var("index"))))
    f["nw.evidence"] = function(["context"], unique(filter_(concat(
        array(get(var("context"), "/cause/event_id")),
        map_(get(var("context"), "/knowledge"), "fact", get(var("fact"), "/source_event")),
        flat(map_(get(var("context"), "/thread_memory/prior_work", []), "work", concat(
            array(get(var("work"), "/source_event_id", ""), get(var("work"), "/settlement_receipt_id", "")),
            get(var("work"), "/applied_node_receipts", []))))), "id", compare("ne", var("id"), const("")))))
    f["nw.known-conflicts"] = function(["facts"], flat(map_(var("facts"), "left", map_(filter_(var("facts"), "right", and_(
        compare("eq", get(var("left"), "/subject"), get(var("right"), "/subject")),
        compare("eq", get(var("left"), "/key"), get(var("right"), "/key")),
        compare("ne", get(var("left"), "/value_json"), get(var("right"), "/value_json")))), "right",
        record(subject=get(var("left"), "/subject"), predicate=get(var("left"), "/key"),
            alternatives=array(var("left"), var("right")), resolution=const("requires-current-evidence"))))))
    f["nw.sequences"] = function(["slot"], bind([
        ("minimum", get(var("slot"), "/minimum_selections", 1)),
        ("maximum", require(compare("le", get(var("slot"), "/maximum_selections", 1), const(LIMITS["sequence_length"])),
            get(var("slot"), "/maximum_selections", 1), "noworld-selection-work-envelope-requires-continuation")),
        ("candidates", get(var("slot"), "/candidates")),
        ("state", fold(range_(var("maximum")), "depth", record(frontier=const([[]]),
            results=branch(compare("eq", var("minimum"), const(0)), const([[]]), const([]))), bind([
                ("old", var("acc")),
                ("space", require(compare("le", integer("mul", length(get(var("old"), "/frontier")), length(var("candidates"))),
                    const(LIMITS["frontier"])), const(True), "noworld-complete-selection-frontier-exceeds-grant")),
                ("frontier", flat(map_(get(var("old"), "/frontier"), "prior", map_(
                    filter_(var("candidates"), "candidate", or_(get(var("slot"), "/allow_repeated_selections", False),
                        not_(compare("in", var("candidate"), var("prior"))))), "candidate", concat(var("prior"), array(var("candidate"))))))),
                ("results", branch(compare("ge", integer("add", var("depth"), const(1)), var("minimum")),
                    concat(get(var("old"), "/results"), var("frontier")), get(var("old"), "/results"))),
            ], record(frontier=var("frontier"), results=bounded(var("results"), const(LIMITS["frontier"]),
                "noworld-complete-variable-selection-frontier-exceeds-grant"))))),
    ], get(var("state"), "/results")))
    f["nw.product"] = function(["slots"], fold(var("slots"), "slot", const([{}]), bind([
        ("prior", var("acc")), ("choices", get(var("slot"), "/choices")),
        ("space", require(compare("le", integer("mul", length(var("prior")), length(var("choices"))),
            const(LIMITS["frontier"])), const(True), "noworld-complete-operand-product-exceeds-grant")),
    ], flat(map_(var("prior"), "binding", map_(var("choices"), "choice",
        merge(var("binding"), one(get(var("slot"), "/name"), var("choice")))))))))
    f["nw.operand-slots"] = function(["slots", "scalar"], map_(var("slots"), "slot", record(
        name=get(var("slot"), "/name"), choices=branch(and_(var("scalar"),
            compare("eq", get(var("slot"), "/minimum_selections", 1), const(1)),
            compare("eq", get(var("slot"), "/maximum_selections", 1), const(1))),
            get(var("slot"), "/candidates"), call("nw.sequences", var("slot"))))))
    # Bounded search never shortens a selected party or pretends to exhaust a
    # larger space. Every value is a complete candidate; omitted alternatives
    # remain explicitly outside this invocation's examined frontier.
    f["nw.frontier-append"] = function(["state", "values", "complete"], bind([
        ("combined", concat(get(var("state"), "/values"), var("values"))),
    ], record(values=call("nw.prefix", var("combined"), const(LIMITS["frontier"])),
        complete=and_(get(var("state"), "/complete"), var("complete"),
            compare("le", length(var("combined")), const(LIMITS["frontier"]))))))
    f["nw.sequence-frontier"] = function(["slot"], bind([
        ("candidates", get(var("slot"), "/candidates")),
        ("minimum", get(var("slot"), "/minimum_selections", 1)),
        ("authored_maximum", get(var("slot"), "/maximum_selections", 1)),
        ("maximum", branch(get(var("slot"), "/allow_repeated_selections", False), var("authored_maximum"),
            branch(compare("lt", var("authored_maximum"), length(var("candidates"))), var("authored_maximum"), length(var("candidates"))))),
        ("state", fold(range_(var("maximum")), "depth", record(frontier=const([[]]),
            values=branch(compare("eq", var("minimum"), const(0)), const([[]]), const([])), complete=const(True)), bind([
            ("prior", var("acc")),
        ], branch(compare("ge", length(get(var("prior"), "/values")), const(LIMITS["frontier"])),
            merge(var("prior"), record(complete=const(False))), bind([
                ("expanded", fold(get(var("prior"), "/frontier"), "path", record(values=const([]), complete=const(True)),
                    call("nw.frontier-append", var("acc"), map_(filter_(var("candidates"), "candidate",
                        or_(get(var("slot"), "/allow_repeated_selections", False), not_(compare("in", var("candidate"), var("path"))))),
                        "candidate", concat(var("path"), array(var("candidate")))), const(True)))),
                ("next", branch(compare("ge", integer("add", var("depth"), const(1)), var("minimum")),
                    call("nw.frontier-append", var("prior"), get(var("expanded"), "/values"), get(var("expanded"), "/complete")),
                    record(values=get(var("prior"), "/values"), complete=and_(get(var("prior"), "/complete"), get(var("expanded"), "/complete"))))),
            ], merge(var("next"), record(frontier=get(var("expanded"), "/values")))))))),
    ], record(values=get(var("state"), "/values"), complete=get(var("state"), "/complete"))))
    f["nw.operand-frontiers"] = function(["slots", "scalar"], map_(var("slots"), "slot", bind([
        ("choices", branch(and_(var("scalar"), compare("eq", get(var("slot"), "/minimum_selections", 1), const(1)),
            compare("eq", get(var("slot"), "/maximum_selections", 1), const(1))),
            record(values=get(var("slot"), "/candidates"), complete=const(True)), call("nw.sequence-frontier", var("slot")))),
    ], record(name=get(var("slot"), "/name"), choices=get(var("choices"), "/values"), complete=get(var("choices"), "/complete")))))
    f["nw.product-frontier"] = function(["slots"], fold(var("slots"), "slot", record(values=const([{}]), complete=const(True)), bind([
        ("prior", var("acc")),
    ], fold(get(var("prior"), "/values"), "binding", record(values=const([]),
        complete=and_(get(var("prior"), "/complete"), get(var("slot"), "/complete", True))),
        call("nw.frontier-append", var("acc"), map_(get(var("slot"), "/choices"), "choice",
            merge(var("binding"), one(get(var("slot"), "/name"), var("choice")))), const(True))))))
    f["nw.operator-frontier"] = function(["operation"], bind([
        ("roles", map_(const([["bindings", "slots", True], ["party_bindings", "party_slots", False],
            ["content_bindings", "content_slots", True], ["technique_bindings", "technique_slots", False]]), "role", bind([
                ("frontier", call("nw.product-frontier", call("nw.operand-frontiers",
                    at(var("operation"), at(var("role"), const(1))), at(var("role"), const(2))))),
            ], record(name=at(var("role"), const(0)), choices=get(var("frontier"), "/values"), complete=get(var("frontier"), "/complete"))))),
        ("combinations", call("nw.product-frontier", var("roles"))),
    ], fold(get(var("combinations"), "/values"), "selection", record(values=const([]), complete=get(var("combinations"), "/complete")), bind([
        ("prior", var("acc")),
        ("concepts", call("nw.product-frontier", call("nw.operand-frontiers", map_(get(var("operation"), "/concept_slots"), "slot", merge(var("slot"),
            record(candidates=at(get(var("slot"), "/candidates_by_core"),
                at(get(var("selection"), "/bindings"), get(var("slot"), "/core_slot")))))), const(False)))),
        ("nodes", map_(get(var("concepts"), "/values"), "concepts", bind([
            ("body", merge(var("selection"), record(operator=get(var("operation"), "/id"), concept_bindings=var("concepts")))),
        ], merge(var("body"), record(id=digest("noworld-composed-native-candidate", var("body")), after=const([]))))))
    ], call("nw.frontier-append", var("prior"), var("nodes"), get(var("concepts"), "/complete"))))))
    f["nw.operator-candidates"] = function(["operation"], get(call("nw.operator-frontier", var("operation")), "/values"))
    f["nw.action-frontier"] = function(["context"], fold(get(var("context"), "/operators"), "operation",
        record(values=const([]), complete=const(True)), bind([
            ("prior", var("acc")), ("frontier", call("nw.operator-frontier", var("operation"))),
        ], call("nw.frontier-append", var("prior"), get(var("frontier"), "/values"), get(var("frontier"), "/complete")))))
    f["nw.candidates"] = function(["context"], get(call("nw.action-frontier", var("context")), "/values"))
    f["nw.bindings-admitted"] = function(["slots", "bindings", "scalar", "core_bindings"], and_(
        compare("eq", length(keys(var("bindings"))), length(var("slots"))),
        all_(var("slots"), "slot", bind([
            ("selected", at(var("bindings"), get(var("slot"), "/name"))),
            ("choices", branch(compare("in", const("candidates_by_core"), keys(var("slot"))),
                at(get(var("slot"), "/candidates_by_core"), at(var("core_bindings"), get(var("slot"), "/core_slot"))),
                get(var("slot"), "/candidates", []))),
        ], branch(and_(var("scalar"), compare("eq", get(var("slot"), "/minimum_selections", 1), const(1)),
            compare("eq", get(var("slot"), "/maximum_selections", 1), const(1))), compare("in", var("selected"), var("choices")),
            and_(compare("ge", length(var("selected")), get(var("slot"), "/minimum_selections", 1)),
                compare("le", length(var("selected")), get(var("slot"), "/maximum_selections", 1)),
                or_(get(var("slot"), "/allow_repeated_selections", False), compare("eq", length(var("selected")), length(unique(var("selected"))))),
                all_(var("selected"), "member", compare("in", var("member"), var("choices")))))))))
    f["nw.node-admitted"] = function(["context", "node"], compare("gt", length(filter_(
        get(var("context"), "/operators"), "operation", branch(and_(
            compare("eq", get(var("operation"), "/id"), get(var("node"), "/operator")),
            or_(compare("eq", get(var("operation"), "/construction_admission_id", ""), const("")),
                compare("eq", get(var("operation"), "/construction_admission_id", ""),
                    get(var("node"), "/content_bindings/grammar", "missing")))),
            all_(const([["slots", "bindings", True], ["party_slots", "party_bindings", False],
                ["content_slots", "content_bindings", True], ["technique_slots", "technique_bindings", False],
                ["concept_slots", "concept_bindings", False]]), "role", call("nw.bindings-admitted",
                    at(var("operation"), at(var("role"), const(0))),
                    at(merge(const({"bindings": {}, "party_bindings": {}, "content_bindings": {}, "technique_bindings": {}, "concept_bindings": {}}),
                        var("node")), at(var("role"), const(1))),
                    at(var("role"), const(2)), get(var("node"), "/bindings"))), const(False)))), const(0)))
    f["nw.graph-order"] = function(["nodes"], bind([
        ("nodes", bounded(var("nodes"), const(LIMITS["graph_nodes"]), "noworld-bounded-causal-graph")),
        ("ids", map_(var("nodes"), "node", get(var("node"), "/id"))),
        ("unique", require(compare("eq", length(var("ids")), length(unique(var("ids")))), const(True), "noworld-distinct-causal-node-identities")),
        ("edges", require(all_(var("nodes"), "node", all_(get(var("node"), "/after", []), "parent",
            and_(compare("in", var("parent"), var("ids")), compare("ne", var("parent"), get(var("node"), "/id"))))),
            const(True), "noworld-actual-causal-parents")),
        ("state", fold(range_(length(var("nodes"))), "step", record(order=const([]), done=const([])), bind([
            ("prior", var("acc")),
            ("ready", filter_(var("nodes"), "node", and_(not_(compare("in", get(var("node"), "/id"), get(var("prior"), "/done"))),
                all_(get(var("node"), "/after", []), "parent", compare("in", var("parent"), get(var("prior"), "/done")))))),
        ], record(order=concat(get(var("prior"), "/order"), var("ready")),
            done=concat(get(var("prior"), "/done"), map_(var("ready"), "node", get(var("node"), "/id"))))))),
    ], require(compare("eq", length(get(var("state"), "/done")), length(var("nodes"))),
        get(var("state"), "/order"), "noworld-acyclic-causal-plan")))
    f["nw.ancestry"] = function(["nodes", "seed"], fold(range_(length(var("nodes"))), "iteration", var("seed"), bind([
        ("prior", var("acc")),
    ], unique(concat(var("prior"), flat(map_(filter_(var("nodes"), "node", compare("in", get(var("node"), "/id"), var("prior"))),
        "node", get(var("node"), "/after", []))))))))
    f["nw.existing-truth-conflicts"] = function(["existing", "proposed"], flat(map_(var("proposed"), "claim", map_(
        filter_(var("existing"), "old", and_(compare("in", get(var("old"), "/status"), const(["foundation", "constructed"])),
            compare("in", get(var("claim"), "/status"), const(["foundation", "constructed"])),
            compare("eq", get(var("claim"), "/subject_id"), get(var("old"), "/subject_id")),
            compare("eq", get(var("claim"), "/predicate"), get(var("old"), "/predicate")),
            compare("ne", get(var("claim"), "/value"), get(var("old"), "/value")))), "old",
        record(proposed=get(var("claim"), "/key"), established=get(var("old"), "/id"),
            receipt=get(var("old"), "/receipt_id"), reason=const("immutable-established-truth"))))))
    # Project actual routes separately from opportunities. Proposals can
    # select the ordinary operands only. The native transaction must reopen
    # the exact observation and any intervening loss before publishing.
    path = var("path")
    available = get(path, "/currently_available")
    candidate = get(path, "/candidate_only", False)
    paths = get(var("mystery"), "/paths")
    source = branch(compare("in", const("trace_route"), keys(path)),
        get(path, "/trace_route/mode"), const("witness"))
    option = record(
        origin=source, underlying_claim=get(var("mystery"), "/claim_ref"),
        mode=get(var("mystery"), "/mode"),
        operands=record(key=get(path, "/key"), rule_id=get(path, "/rule_id"),
            subject_id=get(path, "/subject_id"), evidence_event_ids=get(path, "/evidence_event_ids")),
        personal_basis=get(path, "/trace_route", {}), witness_basis=get(path, "/witness_route", {}),
        replaces_specific_lost_opportunity=compare("in", const("replacement_for"), keys(path)),
        earlier_loss=get(path, "/replacement_for", {}), establishes_truth=const(False), teaches=const(False))
    f["nw.discovery"] = function(["context"], map_(get(var("context"), "/authorship_memory/mysteries", []), "mystery", record(
        id=get(var("mystery"), "/id"), mode=get(var("mystery"), "/mode"), claim_ref=get(var("mystery"), "/claim_ref"),
        available_paths=filter_(paths, "path", and_(available, not_(candidate))),
        opportunities=map_(filter_(paths, "path", and_(available, candidate)), "path", option),
        closed_paths=filter_(paths, "path", and_(not_(available), not_(candidate))),
        replacement_required=const(False), inevitable_revelation=const(False))))
    f["nw.analysis"] = function(["context"], bind([
        ("action_frontier", call("nw.action-frontier", var("context"))),
    ], record(
        schema=const("noworld.operational-analysis.v1"),
        perspective=get(var("context"), "/perspective"), perspective_id=get(var("context"), "/perspective_id"),
        evidence=call("nw.evidence", var("context")),
        identity_context=call("nw.identity-context", var("context")),
        mechanical_inventions=call("nw.mechanical-trials", var("context")),
        personal_possibilities=call("nw.personal-possibilities", var("context")),
        possible_actions=get(var("action_frontier"), "/values"),
        causal_courses=call("nw.course-options", var("context"), var("action_frontier")),
        action_frontier_complete=get(var("action_frontier"), "/complete"),
        belief_conflicts=call("nw.known-conflicts", get(var("context"), "/knowledge")),
        unresolved_interpretations=filter_(get(var("context"), "/continuity_memory/notes", []), "note",
            not_(get(var("note"), "/current_assessment/resolved", False))),
        established_claims=filter_(get(var("context"), "/authorship_memory/claims", []), "claim",
            compare("in", get(var("claim"), "/status"), const(["foundation", "constructed"]))),
        ambiguity=filter_(get(var("context"), "/authorship_memory/claims", []), "claim", compare("eq", get(var("claim"), "/status"), const("ambiguous"))),
        discovery=call("nw.discovery", var("context")),
        composition=call("nw.development-history", var("context")),
        operational_inference=call("nw.operational-reason", var("context")),
        qualification=call("nw.current-inquiries", var("context")),
        actual_player_commands=get(var("context"), "/authorship_memory/command_options", {"complete": True, "options": []}),
        settled_player_decision=get(var("context"), "/authorship_memory/player_decision", {}),
        personally_witnessed_consequence=get(var("context"), "/cause/own_witnessed_facts", {}),
        last_execution_evaluation=get(var("context"), "/last_evaluation", {}),
        canonical_execution_performed=const(False),
        current_scope_complete=and_(get(var("context"), "/context_complete"), get(var("context"), "/world_context_complete", True)),
        retained_history_complete=and_(get(var("context"), "/authorship_memory/complete", True), get(var("context"), "/continuity_memory/complete", True)),
        absence_is_not_disproof=const(True))))
    return f


def evaluation_functions():
    ctx, proposal, claim, rule = var("context"), var("proposal"), var("claim"), var("rule")
    # Membership is checked against the actual open source role contract. A
    # bounded search frontier never becomes an artificial game-action menu.
    has_native = call("nw.node-admitted", ctx, var("node"))
    status_allowed = branch(compare("eq", get(claim, "/status"), const("foundation")),
        and_(compare("in", const("foundation"), keys(rule)), compare("eq", get(claim, "/value"), get(rule, "/foundation/value", None))),
        branch(compare("eq", get(claim, "/status"), const("constructed")), get(rule, "/constructed_truth"),
            branch(compare("eq", get(claim, "/status"), const("hypothesis")), get(rule, "/hypotheses"),
                and_(compare("eq", get(claim, "/status"), const("ambiguous")), get(rule, "/ambiguity")))))
    allowed_rule = and_(compare("eq", get(rule, "/id"), get(claim, "/rule_id")),
        compare("in", get(claim, "/predicate"), get(rule, "/claim_predicates")), status_allowed)
    authority = all_(var("claims"), "claim", and_(
        or_(compare("eq", get(ctx, "/perspective"), const("world_author")), compare("eq", get(claim, "/status"), const("hypothesis"))),
        compare("gt", length(filter_(get(ctx, "/authorship_memory/rules", []), "rule", allowed_rule)), const(0))))
    text_size = {"op": "text.byte-length", "value": get(var("line"), "/text")}
    literal = all_(get(proposal, "/authorship/documents", []), "document", and_(
        compare("gt", length(get(var("document"), "/lines")), const(0)),
        all_(get(var("document"), "/lines"), "line", and_(compare("gt", text_size, const(0)), compare("le", text_size, const(LIMITS["text_bytes"]))))))
    choices = all_(get(proposal, "/authorship/documents", []), "document", all_(get(var("document"), "/lines"), "line",
        all_(get(var("line"), "/choices", []), "choice", and_(not_(get(var("document"), "/player_only", False)),
            compare("gt", length(filter_(get(ctx, "/authorship_memory/command_options/options", []), "command", and_(
                compare("eq", get(var("command"), "/command_id"), get(var("choice"), "/command_id")),
                compare("eq", get(var("command"), "/ruler_id"), get(var("document"), "/viewer_id")),
                compare("eq", get(var("command"), "/location_id"), get(var("document"), "/location_id", "")),
                compare("gt", length(filter_(get(ctx, "/authorship_memory/rules", []), "rule", and_(
                    compare("eq", get(var("rule"), "/id"), get(var("document"), "/rule_id")),
                    compare("in", get(var("command"), "/command_kind"), get(var("rule"), "/player_choice_commands", []))))), const(0))))), const(0))))))
    # A generated proposal never supplies its own observation/loss proof.
    # Require exact source operands for every previously offered lead it uses;
    # newly composed paths take the existing independent admission route.
    offered = flat(map_(get(var("analysis"), "/discovery", []), "question", get(var("question"), "/opportunities")))
    path = var("path")
    option = var("option")
    exact_offer = and_(
        compare("eq", get(option, "/underlying_claim"), get(var("question"), "/claim_ref")),
        compare("eq", get(option, "/mode"), get(var("question"), "/mode")),
        compare("eq", get(option, "/operands/rule_id"), get(path, "/rule_id")),
        compare("eq", get(option, "/operands/subject_id"), get(path, "/subject_id")),
        compare("eq", get(option, "/operands/evidence_event_ids"), get(path, "/evidence_event_ids", [])),
        compare("eq", length(get(path, "/evidence_nodes", [])), const(0)))
    leads = all_(get(proposal, "/authorship/mysteries", []), "question", all_(get(var("question"), "/paths"), "path",
        all_(filter_(var("offers"), "option", compare("eq", get(option, "/operands/key"), get(path, "/key"))),
            "option", exact_offer)))
    body = bind([
        ("job", require(and_(compare("eq", get(proposal, "/schema"), const("noworld.intelligence-proposal.v1")),
            compare("eq", get(proposal, "/job_id"), get(ctx, "/job_id")),
            compare("eq", get(proposal, "/context_stamp"), get(ctx, "/context_stamp"))), const(True), "noworld-source-bound-creative-result")),
        ("nodes", call("nw.graph-order", bounded(get(proposal, "/nodes"), get(ctx, "/work_envelope/maximum_plan_nodes"), "noworld-admitted-plan-work-envelope"))),
        ("native", require(all_(var("nodes"), "node", has_native), const(True), "noworld-only-actual-native-operands")),
        ("mechanical_choice", call("nw.mechanical-choice", proposal, var("analysis"))),
        ("intentions", bounded(get(proposal, "/continuity/entries", []), get(ctx, "/work_envelope/maximum_continuity_entries", 0),
            "noworld-admitted-private-intentions")),
        ("continuity", require(and_(
            compare("eq", get(proposal, "/continuity/schema", "noworld.intelligence-continuity.v1"),
                const("noworld.intelligence-continuity.v1")),
            call("nw.continuity-admitted", ctx, var("intentions"), var("nodes"), call("nw.evidence", ctx))),
            const(True), "noworld-grounded-revisable-separate-courses")),
        ("claims", get(proposal, "/authorship/claims", [])),
        ("conflicts", call("nw.existing-truth-conflicts", get(ctx, "/authorship_memory/claims", []), var("claims"))),
        ("truth", require(compare("eq", length(var("conflicts")), const(0)), const(True), "noworld-no-retcon-of-established-truth")),
        ("authority", require(authority, const(True), "noworld-explicit-authorship-rule-and-truth-status")),
        ("offers", offered),
        ("leads", require(leads, const(True), "noworld-exact-independent-discovery-basis")),
        ("literal", require(literal, const(True), "noworld-original-literal-document-required")),
        ("opening", require(call("nw.opening-admitted", ctx, get(proposal, "/authorship/documents", [])),
            const(True), "noworld-observed-stage-and-local-player-origin")),
        ("composition", require(call("nw.development-admitted", ctx, get(proposal, "/authorship/documents", []),
            get(var("analysis"), "/composition", {})), const(True), "noworld-exact-thematic-return-and-knowledge-basis")),
        ("choices", require(choices, const(True), "noworld-original-choice-must-bind-actual-authorized-command")),
        ("intention", require(call("nw.intention-admitted", ctx, proposal, var("analysis")),
            const(True), "noworld-private-courses-require-two-personally-grounded-alternatives")),
    ], record(structurally_admissible=const(True), canonical_execution_performed=const(False),
        mechanical_choice=var("mechanical_choice"),
        semantic_acceptance=const("requires-independent-acquired-critic"), ordered_nodes=var("nodes"), truth_conflicts=var("conflicts")))
    return {"nw.evaluate-proposal": function(["context", "proposal", "analysis"], body)}


def proposal_schema(context, responsibility=None):
    """An actual constrained semantic value, not text containing JSON instructions."""
    token = {"type": "string", "minLength": 1, "maxLength": 256}
    text = {"type": "string", "minLength": 1, "maxLength": LIMITS["text_bytes"]}
    ids = {"type": "array", "maxItems": LIMITS["graph_nodes"], "items": token}
    bindings = {"type": "object", "additionalProperties": {"oneOf": [token, ids]}}
    evidence = {"evidence_event_ids": ids, "evidence_nodes": ids}
    claim = {"type": "object", "additionalProperties": False, "required": ["key", "rule_id", "subject_id", "predicate", "value", "status"],
        "properties": {"key": token, "rule_id": token, "subject_id": token, "predicate": token, "value": {},
            "status": {"enum": ["foundation", "constructed", "hypothesis", "ambiguous"]}, "premises": ids, **evidence}}
    line = {"type": "object", "additionalProperties": False, "required": ["key", "text"], "properties": {
        "key": token, "speaker_id": token, "text": text, "claim_refs": ids, "presentation_id": token,
        "choices": {"type": "array", "maxItems": LIMITS["graph_nodes"], "items": {"type": "object", "additionalProperties": False,
            "required": ["key", "text", "command_id"], "properties": {"key": token, "text": text, "command_id": token}}},
        "knowledge_witnesses": {"type": "array", "maxItems": LIMITS["graph_nodes"], "items": {"type": "object", "additionalProperties": False,
            "required": ["claim_ref", "fact_key", "subject_id", "source_event_id"], "properties": {
                "claim_ref": token, "fact_key": token, "subject_id": token, "source_event_id": token}}}}}
    development = {"type": "object", "additionalProperties": False,
        "required": ["key", "line_key", "motif", "meaning", "movement", "scale", "register", "rhythm", "continues"],
        "properties": {"key": token, "line_key": token, "motif": text, "meaning": text, "movement": text,
            "scale": text, "register": text, "rhythm": text, "continues": {"type": "boolean"},
            "watch": ids, "watch_subject_id": token, "subtext_claim_ref": token,
            "previous_document_id": token, "previous_key": token, "previous_receipt_id": token,
            "basis": {"enum": ["private", "presented", "personal"]},
            "personal_claim_id": token, "change_event_id": token, "close_previous": {"type": "boolean"}}}
    document = {"type": "object", "additionalProperties": False, "required": ["key", "rule_id", "kind", "title", "viewer_id", "player_only", "lines"],
        "properties": {"key": token, "rule_id": token, "kind": {"enum": ["opening", "dialogue", "narration", "chronicle"]},
            "title": text, "viewer_id": token, "location_id": token, "player_only": {"type": "boolean"},
            "developments": {"type": "array", "maxItems": LIMITS["graph_nodes"], "items": development},
            "presentation_definition_id": token, "lines": {"type": "array", "minItems": 1, "maxItems": LIMITS["graph_nodes"], "items": line}, **evidence}}
    mystery = {"type": "object", "additionalProperties": False, "required": ["key", "rule_id", "claim_ref", "mode", "paths"],
        "properties": {"key": token, "rule_id": token, "claim_ref": token, "mode": {"enum": ["objective", "ambiguous"]},
            "paths": {"type": "array", "maxItems": LIMITS["graph_nodes"], "items": {"type": "object", "additionalProperties": False,
                "required": ["key", "rule_id", "subject_id"], "properties": {"key": token, "rule_id": token, "subject_id": token, **evidence}}}, **evidence}}
    node = {"type": "object", "additionalProperties": False, "required": ["id", "operator", "bindings", "after"], "properties": {
        "id": token, "operator": token, "bindings": bindings, "party_bindings": bindings, "content_bindings": bindings, "technique_bindings": bindings,
        "concept_bindings": bindings, "after": ids}}
    course_stage = {"type": "object", "additionalProperties": False,
        "required": ["id", "meaning", "operator", "gate", "after", "after_shortfall"], "properties": {
            "id": token, "meaning": text, "operator": token,
            "gate": {"enum": ["accepted", "terminal", "fully_succeeded"]},
            "after": ids, "after_shortfall": ids, "commit_node": token}}
    course = {"type": "object", "additionalProperties": False,
        "required": ["schema", "goal", "disposition", "stages"], "properties": {
            "schema": {"const": "noworld.causal-course.v1"}, "goal": text,
            "disposition": {"enum": ["active", "released"]},
            "stages": {"type": "array", "minItems": 1, "maxItems": LIMITS["graph_nodes"], "items": course_stage}}}
    note = {"type": "object", "additionalProperties": False,
        "required": ["key", "rule_id", "interpretation"], "properties": {
            "key": token, "rule_id": token, "interpretation": text, "subject_id": token,
            "target_id": token, "replaces_revision": token, **evidence, "course": course,
            "links": {"type": "array", "maxItems": LIMITS["graph_nodes"], "items": {
                "type": "object", "additionalProperties": False, "required": ["key", "relationship"],
                "properties": {"key": token, "relationship": token}}}}}
    continuity = schema_object({
        "schema": record(const=const("noworld.intelligence-continuity.v1")),
        "entries": record(type=const("array"),
            maxItems=get(context, "/work_envelope/maximum_continuity_entries", 0), items=const(note))})
    activity = schema_object({
        "basis_id": record(const=get(context, "/personal_agency/basis_id", "")),
        "cause_event_id": record(const=get(context, "/cause/event_id")),
        "selected_id": const(token), "alternative_id": const(token), "motivation": const(text),
        "anticipated_change": const(text), "tradeoff": const(text), "reconsider_if": const(text),
        "forecast": const({"enum": ["success", "failure", "abort"]})})
    # schema_object requires every property by default. Deliberation need
    # not manufacture fiction, nor must an author issue a gameplay intention.
    return merge(schema_object({
        "schema": record(const=const("noworld.intelligence-proposal.v1")),
        "continuity": continuity,
        **({"personal_intent": activity} if responsibility == "character_psychology" else {}),
        "job_id": record(const=get(context, "/job_id")), "context_stamp": record(const=get(context, "/context_stamp")),
        "nodes": record(type=const("array"), maxItems=get(context, "/work_envelope/maximum_plan_nodes"), items=const(node)),
        "reason": const(text), "uncertainties": const({"type": "array", "items": text, "maxItems": LIMITS["graph_nodes"]}),
        "authorship": const({"type": "object", "additionalProperties": False, "required": ["schema", "claims", "documents", "mysteries"], "properties": {
            "schema": {"const": "noworld.intelligence-authorship.v1"}, "claims": {"type": "array", "items": claim, "maxItems": LIMITS["graph_nodes"]},
            "documents": {"type": "array", "items": document, "maxItems": LIMITS["graph_nodes"]},
            "mysteries": {"type": "array", "items": mystery, "maxItems": LIMITS["graph_nodes"]}}}),
    }), record(required=const(["schema", "job_id", "context_stamp", "nodes"])))


def tactical_proposal(inputs, producer, critic, laws):
    """Compile the existing combat_tactics.propose export. Only the acquired
    reasoner supplies goals, alternatives, assumptions and choices. The file
    computes correspondence, admission and criticism; the host executes only
    a detached inquiry and independently preflights any later live intent."""
    ctx, contract, model = var("context"), var("contract"), var("model")
    history, last, choice = var("history"), var("last"), var("choice")
    step, sample, scenario = var("step"), var("sample"), var("scenario")
    participant = get(ctx, "/perspective_id")
    roles = get(ctx, "/operative_roles", {})
    dimensions = ["evidence_custody", "goal_and_mechanics", "cooperation_and_assumptions",
                  "alternative_coverage", "reconsideration", "uncertainty"]
    missing = filter_(const([producer, critic]), "role", not_(compare("in", var("role"), keys(roles))))
    models = filter_(get(ctx, "/knowledge", []), "fact", and_(
        compare("in", get(var("fact"), "/key"), get(contract, "/model_fact_keys", [])),
        compare("eq", get(var("fact"), "/source_event"), get(ctx, "/cause/event_id")),
        compare("ne", get(var("fact"), "/subject", ""), const(""))))
    personal = concat(array(get(ctx, "/cause/personal_combat_outcome", {})),
                      map_(get(ctx, "/thread_memory/prior_work", []), "work",
                           get(var("work"), "/personal_combat_outcome", {})))
    actual = unique(filter_(personal, "outcome", and_(
        get(var("outcome"), "/actual_settlement", False),
        compare("eq", get(var("outcome"), "/participant_id", ""), participant))))
    # Reconsider the actual first action and later effects in their original
    # order of evidence. A succeeded simulation is never counted as a win.
    correlations = map_(var("actual"), "outcome", record(
        cause=get(var("outcome"), "/source_event_id"), battle=get(var("outcome"), "/battle_id"),
        executed_action=get(var("outcome"), "/action_id"),
        conditional_selection=get(var("outcome"), "/conditional_choice", {}),
        personal_comparison=get(var("outcome"), "/personal_comparison", {}),
        changed_state=get(var("outcome"), "/own_change", {}),
        acted=get(var("outcome"), "/acted"), attribution_proven=const(False)))
    tactical_history = filter_(call("nw.current-inquiries", ctx), "trial", and_(
        compare("eq", get(var("trial"), "/schema", ""), const("noworld.intelligence-combat-feedback.v1")),
        compare("eq", get(var("trial"), "/request/battle_id", ""), get(model, "/subject", "missing")),
        compare("eq", get(var("trial"), "/request/model_fact_key", ""), get(model, "/key", "missing")),
        get(var("trial"), "/is_conditional_simulation", False), not_(get(var("trial"), "/canonical_truth", True))))
    # Counterfactual families are formed by the *resolved* first decision,
    # not requested skill labels. Failed, partial and unexamined branches
    # remain distinct. The file does not convert counts into probabilities.
    def intent(row):
        return record(participant_id=get(row, "/participant_id"), skill_id=get(row, "/skill_id"),
                      target_unit_ids=get(row, "/target_unit_ids"))
    frontier = get(last, "/turn_frontier", [])
    groups = map_(unique(map_(frontier, "step", intent(step))), "first", bind([
        ("cases", filter_(frontier, "step", compare("eq", intent(step), var("first")))),
    ], record(intent=var("first"), matched=map_(var("cases"), "step", record(
        scenario=get(step, "/scenario_id"), sample=get(step, "/sample_id"),
        steps=get(step, "/resolved_steps"), complete=get(step, "/whole_plan_resolved"))),
        partial=map_(filter_(var("cases"), "step", not_(get(step, "/whole_plan_resolved"))), "step",
                     get(step, "/sample_id")))))
    rejected = flat(map_(get(last, "/conditional_evidence/scenarios", []), "sample",
        map_(filter_(get(sample, "/considered_alternatives", []), "alternative",
            not_(get(var("alternative"), "/legal_in_conditional_state"))), "alternative",
            record(scenario=get(sample, "/scenario_id"), sample=get(sample, "/sample_id"),
                   considered=var("alternative")))))
    problem = record(schema=const("noworld.tactical-problem.v1"), captured_context=ctx,
        evidence=var("evidence"), laws=const(laws), perspective_id=participant,
        turn_model=model, inquiry_contract=contract, previous_effects=var("actual"),
        reconsideration=correlations, current_trial_count=length(history),
        active_question=get(last, "/request/turn_basis", {}),
        alternatives=var("groups"), rejected_alternatives=rejected,
        permitted_decisions=branch(compare("eq", length(var("models")), const(1)),
            branch(compare("gt", length(frontier), const(0)), const(["inquire", "prefer", "abstain"]),
                   const(["inquire", "abstain"])), const(["abstain"])),
        disclose_hidden_state=const(False), gameplay_applied=const(False))
    trials = get(choice, "/scenarios", [])
    steps = flat(map_(trials, "scenario", get(scenario, "/plan", [])))
    all_intents = flat(map_(steps, "step", get(step, "/alternatives", [])))
    valid_trial = and_(
        compare("lt", length(history), get(contract, "/maximum_inquiries_per_context", 0)),
        compare("gt", length(trials), const(0)),
        compare("le", length(trials), get(contract, "/maximum_scenarios", 0)),
        compare("eq", length(trials), length(unique(map_(trials, "scenario", get(scenario, "/id"))))),
        compare("eq", length(trials), length(unique(map_(trials, "scenario", get(scenario, "/sample_id"))))),
        compare("le", length(all_intents), get(contract, "/maximum_actions", 0)),
        all_(trials, "scenario", and_(
            compare("gt", length(get(scenario, "/plan", [])), const(0)),
            all_(get(scenario, "/plan", []), "step", compare("gt", length(get(step, "/alternatives", [])), const(0))),
            all_(get(at(get(scenario, "/plan"), const(0)), "/alternatives"), "move",
                 compare("eq", get(var("move"), "/source_unit_id"), participant)))),
        all_(all_intents, "move", and_(
            compare("ne", get(var("move"), "/source_unit_id", ""), const("")),
            compare("ne", get(var("move"), "/skill_id", ""), const("")),
            compare("eq", length(get(var("move"), "/target_unit_ids")), length(unique(get(var("move"), "/target_unit_ids")))))),
        not_(compare("in", trials, map_(history, "trial", get(var("trial"), "/request/scenarios", [])))))
    selected = filter_(frontier, "step", and_(
        compare("eq", get(step, "/participant_id"), participant),
        compare("eq", get(step, "/model_observation_receipt_id"), get(model, "/source_event", "missing")),
        compare("eq", get(step, "/scenario_id"), get(choice, "/scenario_id", "")),
        compare("eq", get(step, "/sample_id"), get(choice, "/sample_id", ""))))
    bound = and_(
        compare("eq", get(choice, "/problem_digest", ""), digest("noworld-tactical-problem", var("problem"))),
        compare("in", get(choice, "/kind", ""), get(var("problem"), "/permitted_decisions")),
        compare("ne", get(choice, "/reason", ""), const("")),
        compare("gt", length(get(choice, "/evidence_event_ids", [])), const(0)),
        all_(get(choice, "/evidence_event_ids", []), "id", compare("in", var("id"), var("evidence"))),
        compare("eq", length(unique(get(choice, "/evidence_event_ids", []))), length(get(choice, "/evidence_event_ids", []))),
        branch(compare("eq", get(choice, "/kind"), const("abstain")), const(True),
            and_(compare("in", get(model, "/source_event"), get(choice, "/evidence_event_ids")),
                 compare("ne", get(choice, "/goal", ""), const("")),
                 branch(compare("eq", get(choice, "/kind"), const("inquire")), valid_trial,
                     and_(compare("eq", length(selected), const(1)),
                          compare("eq", get(choice, "/goal"), get(last, "/request/turn_basis/goal", "")),
                          compare("eq", get(last, "/availability", ""), const("conditional_results")),
                          compare("eq", get(choice, "/inquiry_index_exact", ""), get(last, "/inquiry_index_exact", "missing")))))))
    opinion = native_role(ctx, critic, record(schema=const("noworld.tactical-criticism.v1"), problem=var("problem"),
        proposal=choice, required_dimensions=const(dimensions), canonical_write=const(False)))
    accepted = and_(get(var("review"), "/accepted", False),
        compare("eq", get(var("review"), "/problem_digest", ""), digest("noworld-tactical-problem", var("problem"))),
        compare("eq", get(var("review"), "/proposal_digest", ""), digest("noworld-tactical-proposal", choice)),
        all_(const(dimensions), "dimension", compare("eq", at(get(var("review"), "/dimensions", {}), var("dimension")), const("supported"))))
    inquiry = record(schema=const("noworld.intelligence-combat-inquiry.v1"), job_id=get(ctx, "/job_id"),
        context_stamp=get(ctx, "/context_stamp"), battle_id=get(model, "/subject"),
        model_fact_key=get(model, "/key"), scenarios=trials,
        turn_basis=record(goal=get(choice, "/goal"), reason=get(choice, "/reason"),
            model_observation_receipt_id=get(model, "/source_event"), evidence_event_ids=get(choice, "/evidence_event_ids"),
            problem_digest=get(choice, "/problem_digest"), proposal_digest=digest("noworld-tactical-proposal", choice),
            critic_digest=digest("noworld-tactical-criticism", var("review"))))
    abstain = record(schema=const("noworld.intelligence-proposal.v1"), job_id=get(ctx, "/job_id"),
        context_stamp=get(ctx, "/context_stamp"), nodes=const([]),
        reason=get(choice, "/reason"), uncertainties=get(choice, "/uncertainties", []))
    suggestion = merge(abstain, record(turn_preference=record(
        inquiry_index_exact=get(last, "/inquiry_index_exact"), goal=get(choice, "/goal"), scenario_id=get(choice, "/scenario_id"),
        sample_id=get(choice, "/sample_id"), proposal_digest=digest("noworld-tactical-proposal", choice),
        critic_digest=digest("noworld-tactical-criticism", var("review")))))
    reviewed = bind([("review", opinion)], branch(accepted,
        branch(compare("eq", get(choice, "/kind"), const("inquire")), inquiry,
               branch(compare("eq", get(choice, "/kind"), const("prefer")), suggestion, abstain)),
        empty_result(ctx, const("The independent tactical critique did not support this exact proposal."), const([]),
                     record(proposal=choice, assessment=var("review")))))
    deliberate = bind([("problem", problem), ("choice", native_role(ctx, producer, var("problem")))],
        branch(bound, reviewed, empty_result(ctx, const("Tactical evidence, alternatives or decision custody did not match."),
                                            const([]), choice)))
    return bind([("context", call("nw.context", inputs)), ("contract", get(ctx, "/combat_inquiry_contract", {})),
                 ("models", models), ("model", branch(compare("eq", length(var("models")), const(1)),
                    at(var("models"), const(0)), const({}))), ("history", tactical_history),
                 ("last", get(ctx, "/last_combat_inquiry", {})), ("actual", actual),
                 ("groups", groups), ("evidence", call("nw.evidence", ctx)), ("missing", missing)],
        branch(compare("gt", length(var("missing")), const(0)),
            empty_result(ctx, const("The independent tactical sources are not installed."), var("missing"), correlations),
            branch(and_(compare("eq", get(roles, "/tactical_reasoner/interface", ""), const("noworld.tactical-problem.v1")),
                        compare("eq", get(roles, "/tactical_critic/interface", ""), const("noworld.tactical-criticism.v1"))),
                deliberate, empty_result(ctx, const("The installed tactical sources do not implement this exact interface."),
                                         const([]), correlations))))


def creative_program(responsibility, operation="propose"):
    from noworld_native_inquiry import KINDS
    perspective, kind, producer, critic, obligations, events, systems = RESPONSIBILITIES[responsibility]
    f = {**common_functions(), **evaluation_functions()}
    ctx = var("context")
    selected_laws = {name: LAWS[name] for name in obligations}
    inputs = {"op": "input", "path": ""}
    analysis = call("nw.analysis", ctx)
    if operation == "knowledge":
        body = record(authority=const(AUTHORITY), responsibility=const(responsibility),
            laws=const(selected_laws), source_truth=const("operational-methods"),
            learned_competence_claimed=const(False), canonical_write=const(False))
    elif operation == "propose" and responsibility == "combat_tactics":
        body = tactical_proposal(inputs, producer, critic, selected_laws)
    elif operation == "analyze":
        body = bind([("context", call("nw.context", inputs))], analysis)
    elif operation == "construct":
        body = bind([("context", call("nw.context", inputs)), ("frontier", call("nw.action-frontier", ctx))], record(
            schema=const("noworld.composed-frontier.v1"), candidates=get(var("frontier"), "/values"),
            canonical_execution_performed=const(False), complete_within_scope=get(var("frontier"), "/complete")))
    elif operation == "inquire":
        body = bind([("context", call("nw.context", inputs)), ("inquiry", call("nw.inquiry", ctx, const(KINDS[responsibility])))],
            branch(get(var("inquiry"), "/available"), get(var("inquiry"), "/request"), empty_result(ctx,
                const("No further currently authorized native qualification fits this retained inquiry grant."), const([]), var("inquiry"))))
    elif operation == "evaluate":
        body = bind([("context", call("nw.context", get(inputs, "/context"))), ("analysis", analysis)],
            call("nw.evaluate-proposal", ctx, get(inputs, "/proposal"), var("analysis")))
    else:
        missing = filter_(const([producer, critic]), "role", not_(compare("in", var("role"), keys(get(ctx, "/operative_roles", {})))))
        # A file-owned producer receives the complete structured semantic
        # problem: real candidate compositions, evidence and immutable laws.
        # It is free to author new language, causality and character choices.
        # No predetermined story, phrasebook, event list or remote prompt runs.
        produced = native_role(ctx, producer, record(
            schema=const("noworld.creative-problem.v1"), responsibility=const(responsibility),
            captured_context=ctx, analysis=var("analysis"), laws=const(selected_laws),
            value_schema=proposal_schema(ctx, responsibility), original_literal_authorship=const(True),
            canonical_write=const(False)))
        dimensions = ["semantic_entailment", "perspective", "causality", "originality", "character_intent", "source_fidelity"]
        if responsibility in ("ruler_strategy", "faction_strategy", "grand_succession", "dispatch_composition",
                              "power_development", "domain_construction", "world_ecology", "character_psychology"):
            dimensions.extend(["objective_evidence", "counterfactual_alternatives", "delayed_consequences", "decision_reconsideration"])
        accepted_proposal = var("proposal")
        if responsibility == "character_psychology":
            dimensions.extend(["private_endorsed_motivation", "personal_evidence_not_world_truth",
                "meaningful_alternative_and_tradeoff", "reconsider_lived_counterexamples", "no_player_override"])
            # The producer cannot mint review digests. Append them only on
            # the branch accepted by an independently addressed critic.
            accepted_proposal = branch(compare("in", const("personal_intent"), keys(var("proposal"))),
                merge(var("proposal"), record(personal_intent=merge(get(var("proposal"), "/personal_intent"), record(
                    proposal_digest=digest("noworld-original-proposal", var("proposal")),
                    critic_digest=digest("noworld-psychology-critical-response", var("criticism")))))),
                var("proposal"))
        if responsibility in ("literary_author", "cosmology_author", "opening_author"):
            dimensions.extend(["evidence_not_disclosure", "loss_and_replacement_lineage", "reinterpretation_not_retcon",
                               "preserve_ambiguity", "unforced_discovery",
                               "thematic_change_and_cadence", "scale_and_interwoven_history",
                               "independent_agendas", "earned_return_and_audience_memory",
                               "subtext_without_unearned_disclosure"])
        if responsibility == "opening_author":
            dimensions.extend(["player_self_not_imposed_history", "agency_without_compulsion",
                               "actual_stage_and_delivery", "no_automatic_amnesia_or_tutorial"])
        if responsibility in CHARACTER_AUTHORS:
            dimensions.extend(["identity_lineage", "distinct_individual_history", "version_and_reference_fidelity"])
        review_dimensions = const(dimensions)
        if responsibility in ("power_development", "domain_construction"):
            choice = get(var("evaluation"), "/mechanical_choice", {})
            invention = compare("ne", choice, const({}))
            review_dimensions = branch(invention, const(dimensions + [
                "native_compilation_evidence", "actual_earned_inputs_and_lineage", "cost_and_loss",
                "separate_qualification_from_acquisition", "no_player_override"]), review_dimensions)
            accepted_proposal = branch(invention, merge(var("proposal"), record(construction_review=record(
                schema=const("noworld.construction-review.v1"),
                candidate_id=get(choice, "/node/id"), inquiry_stamp=get(choice, "/inquiry_stamp"),
                inquiry_index_exact=get(choice, "/inquiry_index_exact"),
                proposal_digest=digest("noworld-original-proposal", var("proposal")),
                critic_digest=digest("noworld-construction-critical-response", var("criticism"))))), accepted_proposal)
        if responsibility in CHARACTER_AUTHORS:
            review_dimensions = branch(any_item(get(var("analysis"), "/identity_context/visible_designs", [])),
                const(dimensions + ["declared_not_historical", "counterpart_not_alias", "conflicting_references_unresolved"]),
                review_dimensions)
        reviewed = native_role(ctx, critic, record(
            schema=const("noworld.creative-criticism.v1"), responsibility=const(responsibility),
            captured_context=ctx, analysis=var("analysis"), laws=const(selected_laws), proposal=var("proposal"),
            structural_evaluation=var("evaluation"),
            required_dimensions=review_dimensions,
            canonical_write=const(False)))
        inquiry = call("nw.inquiry", ctx, const(KINDS[responsibility])) if responsibility in KINDS else record(available=const(False))
        formal = call("nw.formal-choice", ctx, const(KINDS[responsibility]), var("inquiry")) if responsibility in KINDS else record(configured=const(False))
        body = bind([("context", call("nw.context", inputs)), ("analysis", analysis), ("missing", missing), ("inquiry", inquiry), ("formal", formal)],
            branch(get(var("inquiry"), "/available"), get(var("inquiry"), "/request"),
            branch(get(var("formal"), "/configured"),
                branch(get(var("formal"), "/available"), get(var("formal"), "/proposal"), empty_result(ctx,
                    const("The actual examined alternatives do not yet establish a decision under the installed formal goal, completeness and ambiguity policy."),
                    const([]), var("formal"))),
            branch(compare("gt", length(var("missing")), const(0)), empty_result(ctx,
                const("Actual acquired semantic production and criticism sources are not installed for this responsibility."), var("missing"), var("analysis")),
                bind([("proposal", produced), ("evaluation", call("nw.evaluate-proposal", ctx, var("proposal"), var("analysis"))),
                      ("criticism", reviewed)],
                    branch(and_(get(var("criticism"), "/accepted", False),
                        compare("eq", get(var("criticism"), "/proposal_digest", ""), digest("noworld-original-proposal", var("proposal"))),
                        all_(review_dimensions, "dimension",
                            compare("eq", at(get(var("criticism"), "/dimensions", {}), var("dimension")), const("supported")))),
                        accepted_proposal, empty_result(ctx,
                            const("Original semantic development remains unresolved after actual independent criticism."), const([]),
                            record(analysis=var("analysis"), proposal=var("proposal"), criticism=var("criticism")))))))))
    return {"schema": "asterion.program/1", "numericPolicy": "strict-reference-v1", "functions": f, "body": body}


def exported_programs(responsibility):
    from noworld_native_construction import domain_program, operations_for
    from noworld_native_inquiry import KINDS
    result = {"noworld." + responsibility + "." + operation: creative_program(responsibility, operation)
              for operation in ("knowledge", "analyze", "construct", "evaluate", "propose")}
    result.update({"noworld." + responsibility + "." + operation: domain_program(operation)
                   for operation in operations_for(responsibility)})
    if responsibility in KINDS:
        result["noworld." + responsibility + ".inquire"] = creative_program(responsibility, "inquire")
    return result
