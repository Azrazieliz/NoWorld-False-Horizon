"""Direct file-owned NoWorld inference, causal construction and geometry.

Every exported algorithm is executable native.program source. These methods
construct new relational proofs and physical topology, rather than retrieve
prewritten narrative events. Literary realization remains a distinct acquired
competence; symbolic proof or polygon generation does not establish that skill.
"""
from __future__ import annotations

from asterion.owned.resolver_native import (
    const, var, record, array, get, at, bind, call, compare, branch, map_, filter_,
    concat, merge, unique, require, function,
)
from asterion.owned.construction_native import fold, range_, flat, and_, or_, all_
from asterion.owned.production_native import integer, arithmetic, length


def keys(value):
    return {"op": "keys", "value": value}


def one(key, value):
    return {"op": "object", "entries": array(array(key, value))}


def digest(domain, value):
    return {"op": "digest", "domain": domain, "value": value}


def not_(value):
    return {"op": "not", "value": value}


def atom(predicate, subject="subject", value=True):
    return {"subject": {"variable": subject}, "predicate": {"literal": predicate}, "value": {"literal": value}}


def clause(name, before, *after):
    return {"id": name, "when": [atom(before)], "then": [atom(value) for value in after],
            "accepted_states": ["observed", "inferred"], "meaning": "operational obligation; no canonical mutation"}


CLAUSES = [
    clause("earned-technique-authority", "actual.owned_skill", "may.consider_earned_synthesis", "requires.actual_advancement_qualification"),
    clause("controlled-core-authority", "actual.controlled_core", "may.reason_about_domain", "requires.actual_concept_ownership", "requires.actual_reserve_payment"),
    clause("owned-party-authority", "actual.owned_manifestation", "may.consider_dispatch_participant", "requires.current_party_qualification"),
    clause("actual-citation", "actual.knowledge_receipt", "may.cite_actual_evidence"),
    clause("preserve-testimony", "actual.indirect_claim", "requires.corroboration", "forbid.hearsay_as_established_truth"),
    clause("fixed-cosmology", "actual.established_claim", "forbid.retcon", "requires.compatible_new_truth"),
    clause("genuine-ambiguity", "actual.explicit_ambiguity", "forbid.automatic_metaphysical_resolution"),
    clause("external-perspective", "actual.player_only_disclosure", "forbid.character_knowledge_transfer"),
    clause("fallible-discovery", "actual.closed_discovery_path", "forbid.guaranteed_replacement_reveal"),
    clause("competitive-succession", "actual.grand_contest_receipt", "requires.terminal_roster_evidence", "forbid.caller_selected_grand_winner"),
    clause("existential-continuity", "actual.destroyed_state", "requires.source_continuity_assessment", "forbid.implicit_resurrection"),
    clause("native-production", "actual.independent_source", "requires.retained_native_original", "forbid.metadata_as_asset"),
    clause("subjective-discovery", "actual.individual_discovery", "requires.current_evidence", "forbid.belief_as_ownership_or_source"),
    clause("paid-concept-construction", "requires.actual_concept_ownership", "requires.nonfactorized_native_mechanism"),
    clause("continuous-world", "forbid.retcon", "requires.causal_provenance", "requires.separate_disclosure_authority"),
]


def proof_functions():
    """Finite relational joins, unification, proof saturation and causal cuts."""
    f = {}
    term, actual, prior = var("term"), var("actual"), var("prior")
    name = get(term, "/variable", "")
    present = compare("in", name, keys(get(prior, "/bindings")))
    matched_variable = branch(present,
        record(ok=compare("eq", at(get(prior, "/bindings"), name), actual), bindings=get(prior, "/bindings")),
        record(ok=const(True), bindings=merge(get(prior, "/bindings"), one(name, actual))))
    matched_literal = record(ok=compare("eq", get(term, "/literal"), actual), bindings=get(prior, "/bindings"))
    f["nw.unify"] = function(["term", "actual", "prior"], branch(get(prior, "/ok"),
        branch(compare("in", const("variable"), keys(term)), matched_variable, matched_literal), prior))
    f["nw.unify-atom"] = function(["pattern", "fact", "bindings"], fold(const(["subject", "predicate", "value"]), "field",
        record(ok=const(True), bindings=var("bindings")),
        call("nw.unify", at(var("pattern"), var("field")), at(var("fact"), var("field")), var("acc"))))
    f["nw.instantiate"] = function(["pattern", "bindings"], {"op": "object", "entries": map_(const(["subject", "predicate", "value"]), "field",
        bind([("term", at(var("pattern"), var("field")))], array(var("field"),
            branch(compare("in", const("variable"), keys(var("term"))),
                at(var("bindings"), get(var("term"), "/variable")), get(var("term"), "/literal", None)))))})
    # Each positive literal extends all compatible bindings. The proof records
    # which actual facts supported it; unknown or conflicting states never get
    # silently promoted by a default confidence score.
    join_rows = flat(map_(var("prior_rows"), "row", map_(var("facts"), "fact", bind([
        ("matched", call("nw.unify-atom", var("pattern"), var("fact"), get(var("row"), "/bindings"))),
        ("supported", and_(get(var("matched"), "/ok"), compare("in", get(var("fact"), "/status"), get(var("rule"), "/accepted_states")))),
    ], record(ok=var("supported"), bindings=get(var("matched"), "/bindings"),
        premises=concat(get(var("row"), "/premises"), array(get(var("fact"), "/id"))),
        evidence=unique(concat(get(var("row"), "/evidence"), get(var("fact"), "/evidence", []))))))))
    f["nw.rule-bindings"] = function(["rule", "facts"], fold(get(var("rule"), "/when"), "pattern",
        const([{"bindings": {}, "premises": [], "evidence": []}]), bind([
            ("prior_rows", var("acc")),
            ("extent", require(compare("le", integer("mul", length(var("prior_rows")), length(var("facts"))), const(65536)),
                const(True), "noworld-proof-join-needs-work-continuation")),
        ], filter_(join_rows, "row", get(var("row"), "/ok")))))
    conclusions = flat(map_(call("nw.rule-bindings", var("rule"), var("facts")), "binding", map_(get(var("rule"), "/then"), "template", bind([
        ("value", call("nw.instantiate", var("template"), get(var("binding"), "/bindings"))),
    ], merge(var("value"), record(id=digest("noworld-semantic-atom", var("value")), status=const("inferred"),
        rule=get(var("rule"), "/id"), premises=get(var("binding"), "/premises"), evidence=get(var("binding"), "/evidence"),
        canonical_truth=const(False)))))))
    f["nw.unique-facts"] = function(["facts"], fold(var("facts"), "fact", const([]), bind([
        ("prior", var("acc")),
    ], branch(compare("in", get(var("fact"), "/id"), map_(var("prior"), "old", get(var("old"), "/id"))),
        var("prior"), concat(var("prior"), array(var("fact")))))))
    f["nw.infer-step"] = function(["facts", "rules"], call("nw.unique-facts", concat(var("facts"),
        flat(map_(var("rules"), "rule", conclusions)))))
    inference_round = branch(get(var("acc"), "/complete"), var("acc"), bind([
        ("old", get(var("acc"), "/facts")), ("next", call("nw.infer-step", var("old"), var("rules"))),
        ("bounded", require(compare("le", length(var("next")), const(4096)), const(True), "noworld-proof-closure-needs-continuation")),
    ], record(facts=var("next"), complete=compare("eq", length(var("old")), length(var("next"))))))
    f["nw.infer"] = function(["facts", "rules", "rounds"], bind([
        ("rounds", require(and_(compare("gt", var("rounds"), const(0)), compare("le", var("rounds"), const(64))), var("rounds"), "noworld-proof-round-grant")),
        ("initial", call("nw.unique-facts", var("facts"))),
        ("state", fold(range_(var("rounds")), "round", record(facts=var("initial"), complete=const(False)), inference_round)),
    ], merge(var("state"), record(canonical_write=const(False), epistemic=const("derived-operational-obligations")))))
    f["nw.fact"] = function(["subject", "predicate", "value", "evidence"], bind([
        ("atom", record(subject=var("subject"), predicate=var("predicate"), value=var("value"))),
    ], merge(var("atom"), record(id=digest("noworld-semantic-atom", var("atom")), status=const("observed"),
        evidence=var("evidence"), premises=const([]), canonical_truth=const(False)))))
    context = var("context")
    source_event = array(get(context, "/cause/event_id"))
    facts = concat(
        array(call("nw.fact", get(context, "/perspective_id"), const("actual.entity_kind"), get(context, "/perspective_kind"), const([]))),
        map_(get(context, "/own_learned_techniques/entries", []), "skill",
            call("nw.fact", get(var("skill"), "/skill_id"), const("actual.owned_skill"), const(True), const([]))),
        map_(get(context, "/owned_domain_concepts/cores", []), "core",
            call("nw.fact", get(var("core"), "/core_id"), const("actual.controlled_core"), const(True), const([]))),
        map_(get(context, "/owned_dispatch_roster/manifestations", []), "person",
            call("nw.fact", get(var("person"), "/manifestation_id"), const("actual.owned_manifestation"), const(True), const([]))),
        map_(get(context, "/knowledge"), "fact", call("nw.fact", get(var("fact"), "/source_event"),
            const("actual.knowledge_receipt"), const(True), array(get(var("fact"), "/source_event")))),
        map_(filter_(get(context, "/knowledge"), "fact", compare("in", get(var("fact"), "/key"),
            const(["narrative.report", "narrative.testimony"]))), "fact",
            call("nw.fact", get(var("fact"), "/subject"), const("actual.indirect_claim"), const(True),
                array(get(var("fact"), "/source_event")))),
        map_(filter_(get(context, "/authorship_memory/claims", []), "claim",
            compare("in", get(var("claim"), "/status"), const(["foundation", "constructed"]))), "claim",
            call("nw.fact", get(var("claim"), "/id"), const("actual.established_claim"), const(True), array(get(var("claim"), "/receipt_id")))),
        map_(filter_(get(context, "/authorship_memory/claims", []), "claim",
            compare("eq", get(var("claim"), "/status"), const("ambiguous"))), "claim",
            call("nw.fact", get(var("claim"), "/id"), const("actual.explicit_ambiguity"), const(True), array(get(var("claim"), "/receipt_id")))),
        map_(filter_(get(context, "/authorship_memory/documents", []), "document", get(var("document"), "/player_only", False)), "document",
            call("nw.fact", get(var("document"), "/id"), const("actual.player_only_disclosure"), const(True), array(get(var("document"), "/receipt_id")))),
        flat(map_(get(context, "/authorship_memory/mysteries", []), "mystery", map_(
            filter_(get(var("mystery"), "/paths"), "path", not_(get(var("path"), "/currently_available"))), "path",
            call("nw.fact", get(var("path"), "/key"), const("actual.closed_discovery_path"), const(True), get(var("path"), "/evidence_event_ids", []))))),
        branch(compare("eq", get(context, "/cause/event_type"), const("class.grand_competition_resolved")),
            array(call("nw.fact", get(context, "/cause/event_id"), const("actual.grand_contest_receipt"), const(True), source_event)), const([])),
        branch(compare("eq", get(context, "/own_state/life_state", ""), const("destroyed")),
            array(call("nw.fact", get(context, "/perspective_id"), const("actual.destroyed_state"), const(True), const([]))), const([])),
        map_(filter_(get(context, "/installed_content"), "source",
              compare("eq", get(var("source"), "/perspective", ""), const("world_availability"))), "source",
            call("nw.fact", get(var("source"), "/admission_id"),
                 const("actual.independent_source"), const(True), array(get(var("source"), "/availability_receipt_id")))),
        map_(filter_(get(context, "/installed_content"), "source", and_(
              compare("eq", get(var("source"), "/perspective", ""), const("individual_belief")),
              compare("gt", length(get(var("source"), "/discovery_evidence", [])), const(0)))), "source",
            call("nw.fact", get(var("source"), "/admission_id"), const("actual.individual_discovery"), const(True),
                unique(map_(get(var("source"), "/discovery_evidence"), "witness", get(var("witness"), "/source_event_id"))))),
    )
    f["nw.game-facts"] = function(["context"], facts)
    f["nw.operational-reason"] = function(["context"], call("nw.infer", call("nw.game-facts", context), const(CLAUSES), const(16)))
    # Original causal structures are derived from supplied typed semantic laws,
    # never chosen from a stock event catalogue. The retained proof cut names
    # every prerequisite and alternative goal that remains unresolved.
    f["nw.causal-cut"] = function(["facts", "selected"], bind([
        ("selected", fold(range_(length(var("facts"))), "round", var("selected"), bind([
            ("prior", var("acc")),
        ], unique(concat(var("prior"), flat(map_(filter_(var("facts"), "fact",
            compare("in", get(var("fact"), "/id"), var("prior"))), "fact", get(var("fact"), "/premises", [])))))))),
    ], filter_(var("facts"), "fact", compare("in", get(var("fact"), "/id"), var("selected")))))
    f["nw.causal-construction"] = function(["problem"], bind([
        ("closure", call("nw.infer", get(var("problem"), "/facts"), get(var("problem"), "/rules"), get(var("problem"), "/maximum_rounds"))),
        ("goal_rows", map_(get(var("problem"), "/goals"), "goal", record(goal=var("goal"),
            proofs=filter_(get(var("closure"), "/facts"), "fact", get(call("nw.unify-atom", var("goal"), var("fact"), const({})), "/ok"))))),
        ("selected", unique(flat(map_(var("goal_rows"), "goal", map_(get(var("goal"), "/proofs"), "fact", get(var("fact"), "/id")))))),
    ], record(schema=const("noworld.constructed-causal-structure.v1"), complete=get(var("closure"), "/complete"),
        goals=var("goal_rows"), structure=call("nw.causal-cut", get(var("closure"), "/facts"), var("selected")),
        unresolved=map_(filter_(var("goal_rows"), "goal", compare("eq", length(get(var("goal"), "/proofs")), const(0))), "goal", get(var("goal"), "/goal")),
        literal_authorship_performed=const(False), canonical_write=const(False))))
    return f


def geometric_functions():
    """Original finite physical topology with explicit metric constraints."""
    f = {}
    problem = var("problem")
    x, y = var("x"), var("y")
    dx = arithmetic("div", arithmetic("sub", x, at(get(var("feature"), "/center"), const(0))), at(get(var("feature"), "/radius"), const(0)))
    dy = arithmetic("div", arithmetic("sub", y, at(get(var("feature"), "/center"), const(1))), at(get(var("feature"), "/radius"), const(1)))
    support = arithmetic("max", const(0), arithmetic("sub", const(1), arithmetic("add", arithmetic("mul", dx, dx), arithmetic("mul", dy, dy))))
    f["nw.height"] = function(["x", "y", "features", "base"], fold(var("features"), "feature", var("base"),
        arithmetic("add", var("acc"), arithmetic("mul", get(var("feature"), "/amplitude"), support, support))))
    index = var("index")
    width, height = var("columns"), var("rows")
    # The source outputs exact row-major elevations consumed by the existing
    # FOGWorldSurfaceDefinition native heightfield path. It creates no resources,
    # casualties, hydrology or political ownership from a shape alone.
    samples = map_(range_(integer("mul", width, height)), "index", bind([
        ("x", arithmetic("mul", integer("rem", index, width), at(get(problem, "/cell_size_cm"), const(0)))),
        ("y", arithmetic("mul", integer("div", index, width), at(get(problem, "/cell_size_cm"), const(1)))),
    ], call("nw.height", x, y, get(problem, "/features"), get(problem, "/base_height_cm"))))
    f["nw.surface"] = function(["problem"], bind([
        ("columns", get(problem, "/columns")), ("rows", get(problem, "/rows")),
        ("dimensions", require(and_(compare("ge", width, const(2)), compare("ge", height, const(2)),
            compare("le", integer("mul", width, height), const(65536)),
            all_(get(problem, "/cell_size_cm"), "size", compare("gt", var("size"), const(0))),
            all_(get(problem, "/features"), "feature", all_(get(var("feature"), "/radius"), "radius", compare("gt", var("radius"), const(0))))),
            const(True), "noworld-sourced-metric-surface-envelope")),
        ("samples", samples),
        ("slope_constraints", map_(range_(integer("mul", width, height)), "index", bind([
            ("elevation", at(var("samples"), index)),
            ("right", branch(compare("lt", integer("rem", index, width), integer("sub", width, const(1))),
                array(arithmetic("div", arithmetic("abs", arithmetic("sub", at(var("samples"), integer("add", index, const(1))), var("elevation"))),
                    at(get(problem, "/cell_size_cm"), const(0)))), const([]))),
            ("forward", branch(compare("lt", integer("div", index, width), integer("sub", height, const(1))),
                array(arithmetic("div", arithmetic("abs", arithmetic("sub", at(var("samples"), integer("add", index, width)), var("elevation"))),
                    at(get(problem, "/cell_size_cm"), const(1)))), const([]))),
        ], concat(var("right"), var("forward"))))),
        ("maximum_gradient", fold(flat(var("slope_constraints")), "slope", const(0), arithmetic("max", var("acc"), var("slope")))),
        ("constraint", require(compare("le", var("maximum_gradient"), get(problem, "/maximum_gradient")), const(True), "noworld-source-gradient-constraint-unsatisfied")),
    ], record(schema=const("noworld.native-world-surface.v1"), Surface=record(
        Topology=const("HeightField"), Columns=width, Rows=height,
        CellSizeCentimeters=record(X=at(get(problem, "/cell_size_cm"), const(0)), Y=at(get(problem, "/cell_size_cm"), const(1))),
        BaseElevationCentimeters=get(problem, "/base_height_cm"), HeightSamples=var("samples"),
        UVWorldSizeCentimeters=get(problem, "/uv_world_size_cm"), DefaultMaterialSlot=get(problem, "/default_material_slot"),
        QuadsPerNativeSection=get(problem, "/quads_per_section")),
        construction=digest("noworld-original-metric-surface", problem), maximum_gradient=var("maximum_gradient"),
        geometry_constructed=const(True), canonical_world_instantiated=const(False), artwork_or_physical_qualification_claimed=const(False))))
    # Cubic Hermite motion is derived from actual endpoints and velocities in
    # the source joint's frame. It is not placeholder choreography, a stock
    # action selection, or a claim that semantic motion has been acquired.
    time = arithmetic("div", var("frame"), integer("sub", get(problem, "/samples"), const(1)))
    t = var("t")
    t2, t3 = arithmetic("mul", t, t), arithmetic("mul", t, t, t)
    h00 = arithmetic("add", arithmetic("mul", const(2), t3), arithmetic("mul", const(-3), t2), const(1))
    h10 = arithmetic("add", t3, arithmetic("mul", const(-2), t2), t)
    h01 = arithmetic("add", arithmetic("mul", const(-2), t3), arithmetic("mul", const(3), t2))
    h11 = arithmetic("sub", t3, t2)
    component = arithmetic("add", arithmetic("mul", h00, at(get(var("track"), "/start"), var("axis"))),
        arithmetic("mul", h10, get(problem, "/duration_seconds"), at(get(var("track"), "/start_velocity"), var("axis"))),
        arithmetic("mul", h01, at(get(var("track"), "/end"), var("axis"))),
        arithmetic("mul", h11, get(problem, "/duration_seconds"), at(get(var("track"), "/end_velocity"), var("axis"))))
    f["nw.motion-curves"] = function(["problem"], bind([
        ("bounds", require(and_(compare("ge", get(problem, "/samples"), const(2)), compare("le", get(problem, "/samples"), const(8192)),
            compare("gt", get(problem, "/duration_seconds"), const(0)), compare("le", length(get(problem, "/tracks")), const(512))),
            const(True), "noworld-source-motion-curve-work-envelope")),
        ("tracks", map_(get(problem, "/tracks"), "track", record(target=get(var("track"), "/target"), frame=get(var("track"), "/frame"),
            channel=get(var("track"), "/channel"), samples=map_(range_(get(problem, "/samples")), "frame", bind([("t", time)],
                record(seconds=arithmetic("mul", t, get(problem, "/duration_seconds")),
                    value=map_(range_(length(get(var("track"), "/start"))), "axis", component))))))),
    ], record(schema=const("noworld.constructed-motion-curves.v1"), tracks=var("tracks"),
        source_problem=digest("noworld-actual-motion-constraints", problem),
        semantic_choreography_claimed=const(False), collision_or_rig_qualification_claimed=const(False))))
    return f


def causal_evaluation_functions():
    """Difference-constraint scheduling and protected causal interpretation.

    A valid schedule means a typed hypothetical structure is consistent. It
    never serves as a historical receipt or claims that an event occurred.
    """
    f = {}
    ready = filter_(var("events"), "event", and_(
        not_(compare("in", get(var("event"), "/id"), get(var("prior"), "/done"))),
        all_(get(var("event"), "/after"), "parent", compare("in", var("parent"), get(var("prior"), "/done")))))
    order_step = bind([("prior", var("acc")), ("ready", ready)], record(
        done=concat(get(var("prior"), "/done"), map_(var("ready"), "event", get(var("event"), "/id"))),
        events=concat(get(var("prior"), "/events"), var("ready"))))
    f["nw.causal-order"] = function(["events"], bind([
        ("ids", map_(var("events"), "event", get(var("event"), "/id"))),
        ("bound", require(and_(compare("le", length(var("events")), const(512)),
            compare("eq", length(unique(var("ids"))), length(var("ids"))),
            all_(var("events"), "event", all_(get(var("event"), "/after"), "parent", compare("in", var("parent"), var("ids"))))),
            const(True), "noworld-actual-bounded-causal-parents")),
        ("ordered", fold(range_(length(var("events"))), "round", const({"done": [], "events": []}), order_step)),
    ], require(compare("eq", length(get(var("ordered"), "/done")), length(var("events"))),
        get(var("ordered"), "/events"), "noworld-no-circular-hypothetical-cause")))
    edge = var("edge")
    prior = var("prior")
    source_distance = at(get(prior, "/distances"), get(edge, "/from"))
    target_distance = at(get(prior, "/distances"), get(edge, "/to"))
    proposed = arithmetic("add", source_distance, get(edge, "/maximum"))
    relax = bind([("prior", var("acc"))], branch(compare("lt", proposed, target_distance),
        record(distances=merge(get(prior, "/distances"), one(get(edge, "/to"), proposed)), changed=const(True)), prior))
    f["nw.temporal-relax"] = function(["distances", "edges"], fold(var("edges"), "edge",
        record(distances=var("distances"), changed=const(False)), relax))
    f["nw.temporal-closure"] = function(["points", "edges"], bind([
        ("point_count", length(var("points"))),
        ("bounded", require(and_(compare("gt", var("point_count"), const(0)), compare("le", var("point_count"), const(1024)),
            compare("eq", length(unique(var("points"))), var("point_count")),
            all_(var("edges"), "edge", and_(compare("in", get(edge, "/from"), var("points")), compare("in", get(edge, "/to"), var("points"))))),
            const(True), "noworld-temporal-points-and-edge-authority")),
        ("initial", {"op": "object", "entries": map_(var("points"), "point", array(var("point"), const(0)))}),
        ("state", fold(range_(var("point_count")), "iteration", record(distances=var("initial"), changed=const(True)),
            branch(get(var("acc"), "/changed"), call("nw.temporal-relax", get(var("acc"), "/distances"), var("edges")), var("acc")))),
        ("final", call("nw.temporal-relax", get(var("state"), "/distances"), var("edges"))),
        ("consistent", not_(get(var("final"), "/changed"))),
    ], record(consistent=var("consistent"), assignment=branch(var("consistent"), get(var("final"), "/distances"), const(None)),
        violated_edges=filter_(var("edges"), "edge", compare("gt", at(get(var("final"), "/distances"), get(edge, "/to")),
            arithmetic("add", at(get(var("final"), "/distances"), get(edge, "/from")), get(edge, "/maximum")))),
        canonical_timeline_changed=const(False))))
    match_literal = and_(*[compare("eq", get(var("claim"), "/" + name), get(var("requirement"), "/" + name))
                           for name in ("subject", "predicate", "value")])
    effect_rows = flat(map_(var("events"), "event", map_(get(var("event"), "/effects"), "effect",
        merge(var("effect"), record(event_id=get(var("event"), "/id"), after=get(var("event"), "/after"))))))
    proof = bind([
        ("observed", filter_(var("facts"), "claim", and_(match_literal,
            compare("in", get(var("claim"), "/status"), const(["observed", "accepted", "foundation", "constructed"]))))),
        ("causal", filter_(var("effects"), "claim", and_(match_literal,
            compare("in", get(var("claim"), "/event_id"), get(var("event"), "/after"))))),
        ("conflicting_observations", filter_(var("facts"), "claim", and_(
            compare("in", get(var("claim"), "/status"), const(["observed", "accepted", "foundation", "constructed"])),
            compare("eq", get(var("claim"), "/subject"), get(var("requirement"), "/subject")),
            compare("eq", get(var("claim"), "/predicate"), get(var("requirement"), "/predicate")),
            compare("ne", get(var("claim"), "/value"), get(var("requirement"), "/value"))))),
    ], record(event=get(var("event"), "/id"), requirement=var("requirement"), observed=var("observed"), causal=var("causal"),
        conflicting_observations=var("conflicting_observations"),
        supported=and_(compare("eq", length(var("conflicting_observations")), const(0)),
            compare("gt", integer("add", length(var("observed")), length(var("causal"))), const(0)))))
    requirement_rows = flat(map_(var("events"), "event", map_(get(var("event"), "/requires"), "requirement", proof)))
    protected_conflict = and_(
        compare("in", get(var("claim"), "/id"), get(var("problem"), "/protected")),
        compare("eq", get(var("claim"), "/subject"), get(var("effect"), "/subject")),
        compare("eq", get(var("claim"), "/predicate"), get(var("effect"), "/predicate")),
        compare("ne", get(var("claim"), "/value"), get(var("effect"), "/value")))
    conflict_rows = flat(map_(var("effects"), "effect", map_(filter_(var("facts"), "claim", protected_conflict), "claim",
        record(event=get(var("effect"), "/event_id"), immutable_claim=get(var("claim"), "/id")))))
    intent_rows = map_(var("events"), "event", record(event=get(var("event"), "/id"),
        supported=all_(get(var("event"), "/actor_reasons", []), "reason",
            compare("in", var("reason"), at(get(var("problem"), "/actor_knowledge"), get(var("event"), "/actor"))))))
    start = concat(get(var("event"), "/id"), const(":start"))
    end = concat(get(var("event"), "/id"), const(":end"))
    event_points = flat(map_(var("events"), "event", array(start, end)))
    duration_edges = flat(map_(var("events"), "event", concat(
        array(record(**{"from": end, "to": start, "maximum": arithmetic("sub", const(0), get(var("event"), "/minimum_duration", 0))})),
        branch(compare("in", const("maximum_duration"), keys(var("event"))),
            array(record(**{"from": start, "to": end, "maximum": get(var("event"), "/maximum_duration")})), const([])),
        map_(get(var("event"), "/after"), "parent", record(**{
            "from": start, "to": concat(var("parent"), const(":end")), "maximum": const(0)})))))
    f["nw.causal-evaluate"] = function(["problem"], bind([
        ("events", call("nw.causal-order", get(var("problem"), "/events"))),
        ("facts", get(var("problem"), "/facts")),
        ("event_ids", map_(var("events"), "event", get(var("event"), "/id"))),
        ("identity", require(compare("eq", length(unique(var("event_ids"))), length(var("event_ids"))), const(True), "noworld-distinct-hypothetical-event-identities")),
        ("effects", effect_rows),
        ("requirements", requirement_rows),
        ("protected_conflicts", conflict_rows),
        ("intent", intent_rows),
        ("temporal", call("nw.temporal-closure", unique(concat(event_points, get(var("problem"), "/temporal_points", []))),
            concat(duration_edges, get(var("problem"), "/temporal_edges", [])))),
    ], record(schema=const("noworld.causal-criticism.v1"),
        accepted=and_(all_(var("requirements"), "requirement", get(var("requirement"), "/supported")),
            compare("eq", length(var("protected_conflicts")), const(0)), all_(var("intent"), "item", get(var("item"), "/supported")),
            get(var("temporal"), "/consistent")),
        prerequisite_proofs=var("requirements"), protected_conflicts=var("protected_conflicts"),
        actor_intent_evidence=var("intent"), temporal=var("temporal"),
        prose_quality_or_semantic_entailment_claimed=const(False), canonical_write=const(False))))
    return f


def domain_program(operation):
    inputs = {"op": "input", "path": ""}
    functions = proof_functions()
    functions.update(geometric_functions())
    functions.update(causal_evaluation_functions())
    if operation == "reason":
        body = call("nw.operational-reason", inputs)
    elif operation == "causal":
        body = call("nw.causal-construction", inputs)
    elif operation == "surface":
        body = call("nw.surface", inputs)
    elif operation == "motion":
        body = call("nw.motion-curves", inputs)
    elif operation == "causal_evaluate":
        body = call("nw.causal-evaluate", inputs)
    else:
        raise ValueError("Unknown NoWorld native construction method")
    return {"schema": "asterion.program/1", "numericPolicy": "strict-reference-v1", "functions": functions, "body": body}


def operations_for(responsibility):
    operations = ["reason", "causal", "causal_evaluate"]
    if responsibility in ("world_construction", "environment_art", "world_ecology", "independent_content"):
        operations.append("surface")
    if responsibility in ("motion_animation", "independent_content"):
        operations.append("motion")
    return operations
