"""NoWorld-owned executable native qualification inquiry construction.

These are native.program terms. Python authors the original executable source;
the actual SDK executes it, and canonical NoWorld services perform inquiries.
No learned language model, remote prompt or invented gameplay result appears
in this method. Candidate exploration does not select a canonical outcome.
"""
from __future__ import annotations

from asterion.owned.resolver_native import (
    const, var, record, array, get, at, bind, call, compare, branch,
    map_, filter_, concat, merge, unique, function,
)
from asterion.owned.construction_native import fold, flat, and_, or_, all_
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
    f["nw.selected-input-count"] = function(["node", "kind"], branch(compare("eq", kind, const("dispatch")),
        length(get(var("node"), "/participant_ids", [])),
        fold(keys(get(var("node"), "/concept_bindings", {})), "role",
            fold(keys(get(var("node"), "/technique_bindings", {})), "role",
                branch(compare("eq", kind, const("development")), length(keys(get(var("node"), "/bindings", {}))), const(0)),
                integer("add", var("acc"), length(at(get(var("node"), "/technique_bindings"), var("role"))))),
            integer("add", var("acc"), length(at(get(var("node"), "/concept_bindings"), var("role")))))))
    f["nw.inquiry-budget"] = function(["candidates", "contract", "kind"], bind([
        ("maximum_inputs", branch(compare("eq", kind, const("dispatch")), get(var("contract"), "/maximum_participant_selections"),
            get(var("contract"), "/maximum_selected_inputs"))),
        ("picked", fold(var("candidates"), "candidate", record(values=const([]), input_count=const(0)), bind([
            ("prior", var("acc")), ("inputs", call("nw.selected-input-count", var("candidate"), kind)),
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
            ("picked", call("nw.inquiry-budget", var("pending"), var("contract"), kind)),
            ("available", and_(compare("eq", length(var("legacy")), const(0)),
                compare("lt", var("count"), get(var("contract"), "/maximum_inquiries_per_context")),
                compare("gt", length(var("picked")), const(0)))),
        ], record(available=var("available"), current_evidence=var("history"),
            complete_frontier_examined=and_(get(var("frontier"), "/complete"), compare("eq", length(var("pending")), const(0))),
            unexamined_frontier_candidates=length(var("pending")), frontier_complete=get(var("frontier"), "/complete"),
            canonical_execution_performed=const(False), future_prediction=const(False),
            request=record(schema=get(var("contract"), "/schema"), job_id=get(context, "/job_id"),
                context_stamp=get(context, "/context_stamp"), candidates=var("picked")))))))
    return f
