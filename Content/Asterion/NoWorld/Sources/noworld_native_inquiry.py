"""NoWorld-owned executable native qualification inquiry construction.

These are native.program terms. Python authors the original executable source;
the actual SDK executes it, and canonical NoWorld services perform inquiries.
No learned language model, remote prompt or invented gameplay result appears
in this method. Candidate exploration does not select a canonical outcome.
"""
from __future__ import annotations

from asterion.owned.resolver_native import (
    const, var, record, array, get, at, bind, call, compare, branch,
    map_, filter_, concat, merge, unique, require, function,
)
from asterion.owned.construction_native import fold, flat, and_, or_, all_, range_
from asterion.owned.production_native import integer, length


KINDS = {"power_development": "development", "domain_construction": "domain",
         "dispatch_composition": "dispatch", "ruler_strategy": "dispatch"}


def keys(value):
    return {"op": "keys", "value": value}


def not_(value):
    return {"op": "not", "value": value}


def inquiry_functions():
    f = {}
    context, kind = var("context"), var("kind")
    contracts = record(development=get(context, "/development_inquiry_contract", {}),
        domain=get(context, "/domain_inquiry_contract", {}), dispatch=get(context, "/dispatch_inquiry_contract", {}))
    schemas = const({name: "noworld.intelligence-" + name + "-feedback.v1" for name in ("development", "domain", "dispatch")})
    f["nw.current-inquiries"] = function(["context"], filter_(unique(concat(
        get(context, "/inquiry_evidence", []), array(get(context, "/last_development_inquiry", {}),
            get(context, "/last_domain_inquiry", {}), get(context, "/last_dispatch_inquiry", {}),
            get(context, "/last_combat_inquiry", {})))), "inquiry", and_(
                compare("eq", get(var("inquiry"), "/grounding_stamp", ""), get(context, "/grounding_stamp", "missing")),
                compare("eq", get(var("inquiry"), "/job_id", ""), get(context, "/job_id")),
                not_(get(var("inquiry"), "/gameplay_applied", True)))))
    f["nw.inquiry-history"] = function(["context", "kind"], filter_(call("nw.current-inquiries", context), "item",
        compare("eq", get(var("item"), "/schema", ""), at(schemas, kind))))
    # Strip only causal ordering. Each candidate is an independent current
    # qualification, not an instruction to acquire or execute its output.
    f["nw.inquiry-node"] = function(["node"], record(**{
        name: get(var("node"), "/" + name, {}) for name in
        ("id", "operator", "bindings", "party_bindings", "content_bindings", "technique_bindings", "concept_bindings")}))
    # Dynamic input groups can carry source-fixed primitive selections.
    # Charge them to the same aggregate native allowance as the host does.
    recipe = filter_(get(context, "/operators"), "op", and_(
        compare("eq", get(var("op"), "/id"), get(var("node"), "/operator", "")),
        compare("eq", get(var("op"), "/construction_admission_id", ""),
            get(var("node"), "/content_bindings/grammar", "missing"))))
    fixed = branch(compare("eq", length(recipe), const(1)), get(at(recipe, const(0)), "/fixed_input_count"),
                   length(keys(get(var("node"), "/bindings", {}))))
    f["nw.selected-input-count"] = function(["node", "kind", "context"], branch(compare("eq", kind, const("dispatch")),
        length(get(var("node"), "/participant_ids", [])),
        fold(keys(get(var("node"), "/concept_bindings", {})), "role",
            fold(keys(get(var("node"), "/technique_bindings", {})), "role",
                branch(compare("eq", kind, const("development")), fixed, const(0)),
                integer("add", var("acc"), length(at(get(var("node"), "/technique_bindings"), var("role"))))),
            integer("add", var("acc"), length(at(get(var("node"), "/concept_bindings"), var("role")))))))
    f["nw.inquiry-budget"] = function(["candidates", "contract", "kind", "context"], bind([
        ("maximum_inputs", branch(compare("eq", kind, const("dispatch")), get(var("contract"), "/maximum_participant_selections"),
            get(var("contract"), "/maximum_selected_inputs"))),
        ("picked", fold(var("candidates"), "candidate", record(values=const([]), input_count=const(0)), bind([
            ("prior", var("acc")), ("inputs", call("nw.selected-input-count", var("candidate"), kind, context)),
        ], branch(and_(compare("lt", length(get(var("prior"), "/values")), get(var("contract"), "/maximum_candidates")),
            compare("le", integer("add", get(var("prior"), "/input_count"), var("inputs")), var("maximum_inputs"))),
            record(values=concat(get(var("prior"), "/values"), array(var("candidate"))),
                input_count=integer("add", get(var("prior"), "/input_count"), var("inputs"))), var("prior"))))),
    ], get(var("picked"), "/values")))
    f["nw.development-candidates"] = function(["context", "operation"], bind([
        ("wiring", get(var("operation"), "/inquiry_bindings/development")),
        ("content_role", get(var("wiring"), "/content_slot")),
        ("admitted", flat(map_(filter_(get(var("operation"), "/content_slots"), "slot",
            compare("eq", get(var("slot"), "/name"), var("content_role"))), "slot",
            get(var("slot"), "/development_inquiry_candidates", [])))),
    ], map_(filter_(call("nw.operator-candidates", var("operation")), "node", and_(
        compare("eq", at(get(var("node"), "/bindings"), get(var("wiring"), "/subject_slot")), get(context, "/perspective_id")),
        compare("in", at(get(var("node"), "/content_bindings"), var("content_role")), var("admitted")))),
        "node", call("nw.inquiry-node", var("node")))))
    f["nw.dispatch-candidates"] = function(["operation"], bind([
        ("wiring", get(var("operation"), "/inquiry_bindings/dispatch")),
    ], map_(filter_(call("nw.operator-candidates", var("operation")), "node", compare("gt", length(
        at(get(var("node"), "/party_bindings"), get(var("wiring"), "/party_slot"))), const(0))), "node", record(
        id=get(var("node"), "/id"),
        plan_node=call("nw.inquiry-node", var("node")),
        content_admission_id=at(get(var("node"), "/content_bindings"), get(var("wiring"), "/content_slot")),
        territory_id=at(get(var("node"), "/bindings"), get(var("wiring"), "/territory_slot")),
        participant_ids=at(get(var("node"), "/party_bindings"), get(var("wiring"), "/party_slot"))))))
    f["nw.inquiry-frontier"] = function(["context", "kind"], bind([
        ("compatible", filter_(get(context, "/operators"), "operation", branch(compare("eq", kind, const("domain")),
            and_(compare("eq", get(var("operation"), "/effect_kinds", []), const(["domain_operation"])),
                compare("gt", length(get(var("operation"), "/concept_slots", [])), const(0))),
            compare("in", kind, keys(get(var("operation"), "/inquiry_bindings", {})))))),
        ("states", map_(var("compatible"), "operation", bind([
            ("frontier", call("nw.operator-frontier", var("operation"))),
        ], record(complete=get(var("frontier"), "/complete"), values=branch(compare("eq", kind, const("development")),
            call("nw.development-candidates", context, var("operation")), branch(compare("eq", kind, const("dispatch")),
                call("nw.dispatch-candidates", var("operation")), map_(get(var("frontier"), "/values"), "node", call("nw.inquiry-node", var("node"))))))))),
    ], record(values=flat(map_(var("states"), "state", get(var("state"), "/values"))),
        complete=all_(var("states"), "state", get(var("state"), "/complete")))))
    f["nw.inquiry"] = function(["context", "kind"], bind([
        ("contract", at(contracts, kind)),
    ], branch(compare("eq", length(keys(var("contract"))), const(0)), record(available=const(False),
        reason=const("This source has no actual current qualification authority.")), bind([
            ("history", call("nw.inquiry-history", context, kind)),
            ("count", fold(var("history"), "entry", const(0), branch(
                compare("gt", get(var("entry"), "/inquiry_index", 0), var("acc")), get(var("entry"), "/inquiry_index"), var("acc")))),
            ("legacy", filter_(var("history"), "entry", not_(compare("in", const("inquiry_index"), keys(var("entry")))))),
            ("frontier", call("nw.inquiry-frontier", context, kind)),
            ("evaluated", unique(flat(map_(var("history"), "entry", map_(get(var("entry"), "/request/candidates", []), "candidate", get(var("candidate"), "/id")))))),
            ("pending", filter_(get(var("frontier"), "/values"), "candidate", not_(compare("in", get(var("candidate"), "/id"), var("evaluated"))))),
            ("picked", call("nw.inquiry-budget", var("pending"), var("contract"), kind, context)),
            ("available", and_(compare("eq", length(var("legacy")), const(0)),
                compare("lt", var("count"), get(var("contract"), "/maximum_inquiries_per_context")),
                compare("gt", length(var("picked")), const(0)))),
        ], record(available=var("available"), current_evidence=var("history"),
            complete_frontier_examined=and_(get(var("frontier"), "/complete"), compare("eq", length(var("pending")), const(0))),
            unexamined_frontier_candidates=length(var("pending")), frontier_complete=get(var("frontier"), "/complete"),
            canonical_execution_performed=const(False), future_prediction=const(False),
            request=record(schema=get(var("contract"), "/schema"), job_id=get(context, "/job_id"),
                context_stamp=get(context, "/context_stamp"), candidates=var("picked")))))))
    # Bind the native qualification to its exact *ordered* input roles. A
    # creative producer may choose an examined construction or decline it;
    # swapping one ingredient invalidates the choice, even at the same cost.
    proposal, trial, item = var("proposal"), var("trial"), var("item")
    recipe_ops = filter_(get(context, "/operators"), "op",
        compare("ne", get(var("op"), "/construction_admission_id", ""), const("")))
    request_rows = filter_(get(trial, "/request/candidates", []), "candidate", and_(
        compare("eq", get(item, "/id"), get(var("candidate"), "/id")),
        compare("in", get(var("candidate"), "/operator", ""), var("operator_ids"))))
    joined = map_(request_rows, "candidate", record(
        node=merge(var("candidate"), record(after=const([]))),
        qualification=item, inquiry_stamp=get(trial, "/context_stamp"),
        inquiry_index_exact=get(trial, "/inquiry_index_exact")))
    f["nw.mechanical-trials"] = function(["context"], bind([
        ("operator_ids", unique(map_(recipe_ops, "op", get(var("op"), "/id")))),
        ("history", concat(call("nw.inquiry-history", context, const("development")),
                           call("nw.inquiry-history", context, const("domain")))),
        ("trials", flat(map_(var("history"), "trial", flat(map_(
            get(trial, "/construction_evidence/candidates", []), "item", joined))))),
    ], record(operators=var("operator_ids"), trials=var("trials"),
        qualified=filter_(var("trials"), "row", get(var("row"), "/qualification/qualified_now", False)),
        acquisition_granted=const(False), prediction=const(False))))
    mechanical = get(var("analysis"), "/mechanical_inventions", {})
    chosen = filter_(get(proposal, "/nodes", []), "node",
        compare("in", get(var("node"), "/operator"), get(mechanical, "/operators", [])))
    match = filter_(get(mechanical, "/qualified", []), "candidate",
        compare("eq", array(get(var("candidate"), "/node")), get(proposal, "/nodes")))
    f["nw.mechanical-choice"] = function(["proposal", "analysis"], branch(
        compare("eq", length(chosen), const(0)), const({}),
        require(and_(compare("eq", length(match), const(1)),
                     not_(compare("in", const("construction_review"), keys(proposal)))),
            at(match, const(0)), "noworld-mechanical-choice-needs-exact-current-qualification")))
    # Exact constraint satisfaction over real current native qualification.
    # The source owns its priorities; this introduces no numerical utility,
    # price, damage weight, success probability or semantic competence claim.
    f["nw.formal-criterion"] = function(["evidence", "criterion"], branch(
        compare("in", get(var("criterion"), "/field"), keys(var("evidence"))),
        branch(compare("eq", get(var("criterion"), "/comparison"), const("equals")),
            compare("eq", at(var("evidence"), get(var("criterion"), "/field")), get(var("criterion"), "/value")),
            compare("in", get(var("criterion"), "/value"), at(var("evidence"), get(var("criterion"), "/field")))), const(False)))
    f["nw.formal-better"] = function(["left", "right"], get(fold(range_(length(var("left"))), "index",
        record(decided=const(False), better=const(False)), branch(get(var("acc"), "/decided"), var("acc"),
            branch(compare("eq", at(var("left"), var("index")), at(var("right"), var("index"))), var("acc"),
                record(decided=const(True), better=at(var("left"), var("index")))))), "/better"))
    outcome_id = branch(compare("eq", kind, const("dispatch")),
        get(var("result"), "/candidate_id"), get(var("result"), "/id"))
    original_inputs = filter_(get(var("feedback"), "/request/candidates", []), "input",
        compare("eq", get(var("input"), "/id"), outcome_id))
    original_node = merge(branch(compare("eq", kind, const("dispatch")),
        get(var("input"), "/plan_node", {}), var("input")), record(after=const([])))
    observation_rows = map_(original_inputs, "input", record(node=original_node,
        evidence=var("result"), inquiry_index=get(var("feedback"), "/inquiry_index")))
    result_rows = branch(compare("eq", kind, const("dispatch")),
        get(var("feedback"), "/command_admission_evidence/alternatives", []),
        get(var("feedback"), "/construction_evidence/candidates", []))
    observed = flat(map_(call("nw.inquiry-history", context, kind), "feedback",
        flat(map_(result_rows, "result", observation_rows))))
    evidence = get(var("observation"), "/evidence")
    alternatives = map_(filter_(var("observed"), "observation", compare("in",
        get(var("observation"), "/node/operator", ""), get(var("policy"), "/operator_ids"))), "observation",
        record(node=get(var("observation"), "/node"), observation=var("observation"),
            qualified=branch(compare("eq", kind, const("dispatch")),
                and_(get(evidence, "/can_start_now", False), get(evidence, "/complete_launch_admission", False)),
                get(evidence, "/qualified_now", False)),
            satisfies=all_(get(var("policy"), "/requirements"), "criterion",
                call("nw.formal-criterion", evidence, var("criterion"))),
            preferences=map_(get(var("policy"), "/preferences"), "criterion",
                call("nw.formal-criterion", evidence, var("criterion")))))
    best = filter_(var("qualified"), "candidate", compare("eq",
        length(filter_(var("qualified"), "other", call("nw.formal-better",
            get(var("other"), "/preferences"), get(var("candidate"), "/preferences")))), const(0)))
    available = and_(compare("gt", length(var("best")), const(0)),
        or_(get(var("policy"), "/allow_equal_alternatives"), compare("eq", length(var("best")), const(1))),
        or_(not_(get(var("policy"), "/require_complete_frontier")),
            get(var("inquiry"), "/complete_frontier_examined", False)))
    proposal = bind([("selected", at(var("best"), const(0)))], record(
        schema=const("noworld.intelligence-proposal.v1"), job_id=get(context, "/job_id"),
        context_stamp=get(context, "/context_stamp"), nodes=array(get(var("selected"), "/node")),
        reason=const("The current native qualification satisfies the source-owned formal goal and ordered preferences."),
        uncertainties=branch(get(var("inquiry"), "/complete_frontier_examined", False), const([]),
            const(["The examined alternatives are a partial search frontier; no global optimum or future outcome is claimed."])),
        formal_evidence=record(schema=const("noworld.formal-decision-evidence.v1"), inquiry_kind=kind,
            selected_candidate_id=get(var("selected"), "/node/id"),
            examined_candidate_ids=map_(var("alternatives"), "alternative", get(var("alternative"), "/node/id")),
            preference_signature=get(var("selected"), "/preferences"),
            complete_frontier_examined=get(var("inquiry"), "/complete_frontier_examined", False),
            native_outcome_prediction=const(False), literary_competence_claimed=const(False))))
    decision = bind([
        ("observed", observed), ("alternatives", alternatives),
        ("qualified", filter_(var("alternatives"), "alternative",
            and_(get(var("alternative"), "/qualified"), get(var("alternative"), "/satisfies"),
                not_(compare("in", get(var("alternative"), "/node/id"),
                    get(context, "/declined_formal_candidates", [])))))),
        ("best", best), ("available", available),
    ], record(configured=const(True), available=var("available"), alternatives=var("alternatives"),
        frontier_complete=get(var("inquiry"), "/frontier_complete", False),
        complete_frontier_examined=get(var("inquiry"), "/complete_frontier_examined", False),
        proposal=branch(var("available"), proposal, const({}))))
    f["nw.formal-choice"] = function(["context", "kind", "inquiry"], bind([
        ("policy", get(context, "/formal_decision", {})),
    ], branch(and_(compare("eq", get(var("policy"), "/schema", ""), const("noworld.formal-decision.v1")),
        compare("eq", get(var("policy"), "/inquiry_kind", ""), kind)), decision,
        record(configured=const(False), available=const(False)))))
    return f
