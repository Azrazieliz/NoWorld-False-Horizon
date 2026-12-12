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
    },
    "literary_authorship": {
        "require": ["original_literal_language", "causal_continuity", "character_specific_intent",
                    "perspective_consistency", "semantic_parse_back", "independent_criticism"],
        "forbid": ["stock_plot_selection", "template_prose", "guaranteed_reveal", "owner_approval_queue",
                   "author_secrets_in_player_interface", "automatic_protagonist_amnesia"],
        "unresolved": "The World may retain unanswered questions and genuinely ambiguous metaphysics.",
    },
    "cosmology": {
        "foundation": "source-owned fixed foundations are immutable",
        "construction": "new compatible truths become persistent history on actual admission",
        "epistemology": "a character's confident account is not proof of metaphysical truth",
        "mystery": "independent discoverable paths may become unavailable without replacement",
    },
    "continuity": {
        "normal": "one continuous authoritative World, with durable historical consequences",
        "death": "actual canonical death and continuation rules; descriptive text cannot reverse death",
        "regression": "only the source-owned Regression executor changes the run and its preserved state",
        "replay": "replay observes retained history; it does not mint a second canonical outcome",
        "opening": "creative discourse does not create mechanical history, erase memory or grant knowledge",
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
        ["dispatch_mission", "world_project", "grand_competition"]),
    "faction_strategy": ("WorldAuthor", "faction", "strategic_reasoner", "strategic_critic",
        ["sovereignty", "canonical_causality", "continuity"],
        ["territory.control_changed", "world_strategic.phase_completed", "dispatch.completed"],
        ["world_project", "world_director_event"]),
    "grand_succession": ("WorldAuthor", "ruler", "strategic_reasoner", "strategic_critic",
        ["sovereignty", "canonical_causality", "power"],
        ["grand.succession_settled", "grand.competition_resolved", "encounter.completed"],
        ["grand_competition", "encounter"]),
    "dispatch_composition": ("Individual", "ruler", "command_reasoner", "strategic_critic",
        ["perspective", "power", "canonical_causality"],
        ["dispatch.completed", "dispatch.failed", "knowledge.belief_resolved"], ["dispatch_mission"]),
    "combat_tactics": ("Individual", "character", "tactical_reasoner", "tactical_critic",
        ["perspective", "power", "canonical_causality"],
        ["encounter.round_completed", "combat.action_resolved"], ["skill", "equipment"]),
    "power_development": ("Individual", "character", "construction_reasoner", "construction_critic",
        ["power", "canonical_causality", "perspective"],
        ["skill.learned", "progression.advanced", "proficiency.changed"],
        ["skill", "skill_synthesis", "class", "factor"]),
    "domain_construction": ("Individual", "ruler", "construction_reasoner", "construction_critic",
        ["power", "sovereignty", "canonical_causality"],
        ["domain.operation_applied", "domain.concept_acquired", "core.created"], ["domain_profile", "domain_concept"]),
    "world_construction": ("WorldAuthor", "location", "world_architect", "world_critic",
        ["production", "canonical_causality", "cosmology"],
        ["world.construction_requested", "world.structure_created", "world_strategic.phase_completed"],
        ["world_construction", "world_surface", "world_population"]),
    "world_ecology": ("WorldAuthor", "location", "ecology_reasoner", "world_critic",
        ["canonical_causality", "production", "continuity"],
        ["ecology.observed", "world_strategic.phase_completed", "territory.control_changed"],
        ["world_population", "living_world", "world_project"]),
    "environment_art": ("WorldAuthor", "location", "environment_producer", "visual_critic",
        ["production", "cosmology", "canonical_causality"],
        ["world.structure_created", "world.surface_created", "content.production_requested"],
        ["world_surface", "world_construction"]),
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


def common_functions():
    """Finite compositional reasoning over actual admitted sources and evidence.

    Frontier bounds reject incomplete exhaustive claims. They are resource
    envelopes, not numerical limits on fictional power or population.
    """
    from noworld_native_construction import proof_functions
    f = proof_functions()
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
    f["nw.operator-candidates"] = function(["operation"], bind([
        ("people", call("nw.product", map_(get(var("operation"), "/slots"), "slot", record(
            name=get(var("slot"), "/name"), choices=get(var("slot"), "/candidates"))))),
        ("content", call("nw.product", call("nw.operand-slots", get(var("operation"), "/content_slots"), const(True)))),
        ("techniques", call("nw.product", call("nw.operand-slots", get(var("operation"), "/technique_slots"), const(False)))),
        ("combinations", call("nw.product", array(record(name=const("bindings"), choices=var("people")),
            record(name=const("content_bindings"), choices=var("content")),
            record(name=const("technique_bindings"), choices=var("techniques"))))),
    ], bounded(flat(map_(var("combinations"), "selection", bind([
        ("concepts", call("nw.product", call("nw.operand-slots", map_(get(var("operation"), "/concept_slots"), "slot", merge(var("slot"),
            record(candidates=at(get(var("slot"), "/candidates_by_core"),
                at(get(var("selection"), "/bindings"), get(var("slot"), "/core_slot")))))), const(False)))),
    ], map_(var("concepts"), "concepts", bind([
        ("body", merge(var("selection"), record(operator=get(var("operation"), "/id"), concept_bindings=var("concepts")))),
    ], merge(var("body"), record(id=digest("noworld-composed-native-candidate", var("body")), after=const([])))))))),
        const(LIMITS["frontier"]), "noworld-complete-operator-frontier-exceeds-grant")))
    f["nw.candidates"] = function(["context"], bounded(flat(map_(get(var("context"), "/operators"), "operation",
        call("nw.operator-candidates", var("operation")))), const(LIMITS["frontier"]), "noworld-complete-native-action-frontier-exceeds-grant"))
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
    f["nw.discovery"] = function(["context"], map_(get(var("context"), "/authorship_memory/mysteries", []), "mystery", record(
        id=get(var("mystery"), "/id"), mode=get(var("mystery"), "/mode"),
        available_paths=filter_(get(var("mystery"), "/paths"), "path", get(var("path"), "/currently_available")),
        closed_paths=filter_(get(var("mystery"), "/paths"), "path", not_(get(var("path"), "/currently_available"))),
        replacement_required=const(False), inevitable_revelation=const(False))))
    f["nw.analysis"] = function(["context"], record(
        schema=const("noworld.operational-analysis.v1"),
        perspective=get(var("context"), "/perspective"), perspective_id=get(var("context"), "/perspective_id"),
        evidence=call("nw.evidence", var("context")),
        possible_actions=call("nw.candidates", var("context")),
        belief_conflicts=call("nw.known-conflicts", get(var("context"), "/knowledge")),
        unresolved_interpretations=filter_(get(var("context"), "/continuity_memory/notes", []), "note",
            not_(get(var("note"), "/current_assessment/resolved", False))),
        established_claims=filter_(get(var("context"), "/authorship_memory/claims", []), "claim",
            compare("in", get(var("claim"), "/status"), const(["foundation", "constructed"]))),
        ambiguity=filter_(get(var("context"), "/authorship_memory/claims", []), "claim", compare("eq", get(var("claim"), "/status"), const("ambiguous"))),
        discovery=call("nw.discovery", var("context")),
        operational_inference=call("nw.operational-reason", var("context")),
        qualification=get(var("context"), "/evaluation_feedback", {}),
        canonical_execution_performed=const(False),
        current_scope_complete=and_(get(var("context"), "/context_complete"), get(var("context"), "/world_context_complete", True)),
        retained_history_complete=and_(get(var("context"), "/authorship_memory/complete", True), get(var("context"), "/continuity_memory/complete", True)),
        absence_is_not_disproof=const(True)))
    return f


def evaluation_functions():
    ctx, proposal, claim, rule = var("context"), var("proposal"), var("claim"), var("rule")
    actual_candidate = and_(*[
        compare("eq", get(var("candidate"), "/" + name), get(var("node"), "/" + name, {}))
        for name in ("operator", "bindings", "content_bindings", "technique_bindings", "concept_bindings")])
    has_native = compare("gt", length(filter_(get(var("analysis"), "/possible_actions"), "candidate", actual_candidate)), const(0))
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
    body = bind([
        ("job", require(and_(compare("eq", get(proposal, "/schema"), const("noworld.intelligence-proposal.v1")),
            compare("eq", get(proposal, "/job_id"), get(ctx, "/job_id")),
            compare("eq", get(proposal, "/context_stamp"), get(ctx, "/context_stamp"))), const(True), "noworld-source-bound-creative-result")),
        ("nodes", call("nw.graph-order", bounded(get(proposal, "/nodes"), get(ctx, "/work_envelope/maximum_plan_nodes"), "noworld-admitted-plan-work-envelope"))),
        ("native", require(all_(var("nodes"), "node", has_native), const(True), "noworld-only-actual-native-operands")),
        ("claims", get(proposal, "/authorship/claims", [])),
        ("conflicts", call("nw.existing-truth-conflicts", get(ctx, "/authorship_memory/claims", []), var("claims"))),
        ("truth", require(compare("eq", length(var("conflicts")), const(0)), const(True), "noworld-no-retcon-of-established-truth")),
        ("authority", require(authority, const(True), "noworld-explicit-authorship-rule-and-truth-status")),
        ("literal", require(literal, const(True), "noworld-original-literal-document-required")),
    ], record(structurally_admissible=const(True), canonical_execution_performed=const(False),
        semantic_acceptance=const("requires-independent-acquired-critic"), ordered_nodes=var("nodes"), truth_conflicts=var("conflicts")))
    return {"nw.evaluate-proposal": function(["context", "proposal", "analysis"], body)}


def proposal_schema(context):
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
        "knowledge_witnesses": {"type": "array", "maxItems": LIMITS["graph_nodes"], "items": {"type": "object", "additionalProperties": False,
            "required": ["claim_ref", "fact_key", "subject_id", "source_event_id"], "properties": {
                "claim_ref": token, "fact_key": token, "subject_id": token, "source_event_id": token}}}}}
    document = {"type": "object", "additionalProperties": False, "required": ["key", "rule_id", "kind", "title", "viewer_id", "player_only", "lines"],
        "properties": {"key": token, "rule_id": token, "kind": {"enum": ["opening", "dialogue", "narration", "chronicle"]},
            "title": text, "viewer_id": token, "location_id": token, "player_only": {"type": "boolean"},
            "presentation_definition_id": token, "lines": {"type": "array", "minItems": 1, "maxItems": LIMITS["graph_nodes"], "items": line}, **evidence}}
    mystery = {"type": "object", "additionalProperties": False, "required": ["key", "rule_id", "claim_ref", "mode", "paths"],
        "properties": {"key": token, "rule_id": token, "claim_ref": token, "mode": {"enum": ["objective", "ambiguous"]},
            "paths": {"type": "array", "maxItems": LIMITS["graph_nodes"], "items": {"type": "object", "additionalProperties": False,
                "required": ["key", "rule_id", "subject_id"], "properties": {"key": token, "rule_id": token, "subject_id": token, **evidence}}}, **evidence}}
    node = {"type": "object", "additionalProperties": False, "required": ["id", "operator", "bindings", "after"], "properties": {
        "id": token, "operator": token, "bindings": bindings, "content_bindings": bindings, "technique_bindings": bindings,
        "concept_bindings": bindings, "after": ids}}
    return schema_object({
        "schema": record(const=const("noworld.intelligence-proposal.v1")),
        "job_id": record(const=get(context, "/job_id")), "context_stamp": record(const=get(context, "/context_stamp")),
        "nodes": record(type=const("array"), maxItems=get(context, "/work_envelope/maximum_plan_nodes"), items=const(node)),
        "reason": const(text), "uncertainties": const({"type": "array", "items": text, "maxItems": LIMITS["graph_nodes"]}),
        "authorship": const({"type": "object", "additionalProperties": False, "required": ["schema", "claims", "documents", "mysteries"], "properties": {
            "schema": {"const": "noworld.intelligence-authorship.v1"}, "claims": {"type": "array", "items": claim, "maxItems": LIMITS["graph_nodes"]},
            "documents": {"type": "array", "items": document, "maxItems": LIMITS["graph_nodes"]},
            "mysteries": {"type": "array", "items": mystery, "maxItems": LIMITS["graph_nodes"]}}}),
    })


def creative_program(responsibility, operation="propose"):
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
    elif operation == "analyze":
        body = bind([("context", call("nw.context", inputs))], analysis)
    elif operation == "construct":
        body = bind([("context", call("nw.context", inputs))], record(
            schema=const("noworld.composed-frontier.v1"), candidates=call("nw.candidates", ctx),
            canonical_execution_performed=const(False), complete_within_scope=const(True)))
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
            value_schema=proposal_schema(ctx), original_literal_authorship=const(True),
            canonical_write=const(False)))
        reviewed = native_role(ctx, critic, record(
            schema=const("noworld.creative-criticism.v1"), responsibility=const(responsibility),
            captured_context=ctx, analysis=var("analysis"), laws=const(selected_laws), proposal=var("proposal"),
            structural_evaluation=var("evaluation"),
            required_dimensions=const(["semantic_entailment", "perspective", "causality", "originality", "character_intent", "source_fidelity"]),
            canonical_write=const(False)))
        body = bind([("context", call("nw.context", inputs)), ("analysis", analysis), ("missing", missing)],
            branch(compare("gt", length(var("missing")), const(0)), empty_result(ctx,
                const("Actual acquired semantic production and criticism sources are not installed for this responsibility."), var("missing"), var("analysis")),
                bind([("proposal", produced), ("evaluation", call("nw.evaluate-proposal", ctx, var("proposal"), var("analysis"))),
                      ("criticism", reviewed)],
                    branch(and_(get(var("criticism"), "/accepted", False),
                        compare("eq", get(var("criticism"), "/proposal_digest", ""), digest("noworld-original-proposal", var("proposal"))),
                        all_(const(["semantic_entailment", "perspective", "causality", "originality", "character_intent", "source_fidelity"]), "dimension",
                            compare("eq", at(get(var("criticism"), "/dimensions", {}), var("dimension")), const("supported")))),
                        var("proposal"), empty_result(ctx,
                            const("Original semantic development remains unresolved after actual independent criticism."), const([]),
                            record(analysis=var("analysis"), proposal=var("proposal"), criticism=var("criticism")))))))
    return {"schema": "asterion.program/1", "numericPolicy": "strict-reference-v1", "functions": f, "body": body}


def exported_programs(responsibility):
    from noworld_native_construction import domain_program, operations_for
    result = {"noworld." + responsibility + "." + operation: creative_program(responsibility, operation)
              for operation in ("knowledge", "analyze", "construct", "evaluate", "propose")}
    result.update({"noworld." + responsibility + "." + operation: domain_program(operation)
                   for operation in operations_for(responsibility)})
    return result
