#!/usr/bin/env python3
"""Author real NoWorld native-program/Wasm sources; optionally materialize K02.

No compiler build, model training, mock native library, private-key generation,
game activation, cook, test or device qualification is performed here. The
default command emits actual source records and the pinned SDK's real Wasm
closures. --materialize requires an already supplied native library and an
explicit source-owned host publication envelope. Only ast_construct writes an
.asterion file. Native definition plans contain actual resulting revision/hash
pins, never fictional ones.
"""
from __future__ import annotations

import argparse
import hashlib
import importlib.util
import json
from pathlib import Path
import subprocess
import sys
import uuid

sys.dont_write_bytecode = True


ROOT = Path(__file__).resolve().parents[3]
SOURCE_ROOT = ROOT / "Content/Asterion/NoWorld/Sources"
OUTPUT_ROOT = ROOT / "Content/Asterion/NoWorld/OperationalSources"
SDK = ROOT / "ThirdParty/AsterionFiles"
PIN = "0fdb60ae13975f1c1f4b2d9d5e711a82123082fe"


def encoded(value):
    return json.dumps(value, sort_keys=True, ensure_ascii=False, separators=(",", ":")).encode("utf-8")


def write_json(path, value, compact=False):
    path.parent.mkdir(parents=True, exist_ok=True)
    text = encoded(value).decode("utf-8") if compact else json.dumps(value, sort_keys=True, ensure_ascii=False, indent=2)
    path.write_text(text + "\n", encoding="utf-8")


def lower_reachable(program):
    """Retain the actual transitive named-function closure of this entry."""
    functions, pending, selected = program["functions"], [], {}

    def calls(value):
        if isinstance(value, dict):
            if value.get("op") == "call":
                pending.append(value["name"])
            for child in value.values():
                calls(child)
        elif isinstance(value, list):
            for child in value:
                calls(child)

    calls(program["body"])
    while pending:
        name = pending.pop()
        if name in selected:
            continue
        selected[name] = functions[name]
        calls(functions[name])
    return {**program, "functions": selected}


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def load_methods():
    observed = subprocess.run(["git", "-C", str(SDK), "rev-parse", "HEAD"], check=True, text=True, capture_output=True).stdout.strip()
    if observed != PIN:
        raise ValueError("The operative emitter requires the exact unchanged Asterion commit " + PIN)
    sys.path.insert(0, str(SDK))
    sys.path.insert(0, str(SOURCE_ROOT))
    spec = importlib.util.spec_from_file_location("noworld_operational", SOURCE_ROOT / "noworld_operational.py")
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def source_ids(responsibilities):
    from noworld_native_construction import operations_for
    from noworld_native_inquiry import KINDS
    path = SOURCE_ROOT / "identities.json"
    value = json.loads(path.read_text(encoding="utf-8")) if path.exists() else {"schema": "noworld.operational-source-identities.v1", "sources": {}}
    for responsibility in responsibilities:
        source = value["sources"].setdefault(responsibility, {"namespace": str(uuid.uuid4()), "objects": {}, "mechanisms": {}})
        entries = ["knowledge", "analyze", "construct", "evaluate", "propose"] + operations_for(responsibility)
        if responsibility in KINDS:
            entries.append("inquire")
        for kind, names in {"objects": ["profile", "purpose", "controls", "taxonomy", "laboratory", "source", "construction_source", "inquiry_source", "runtime_definition_source"] + entries,
                            "mechanisms": entries}.items():
            for name in names:
                source[kind].setdefault(name, source["namespace"] + ":" + str(uuid.uuid4()))
        if uuid.UUID(source["namespace"]).version != 4:
            raise ValueError("Existing authored namespace is not UUIDv4")
    write_json(path, value)
    return value["sources"]


def contract(operation):
    from asterion.owned.resolver_native import native_role
    return {"id": operation + "/1", "version": 1, "owner_revision": "self",
            "inputs": {"context": native_role("noworld:captured-operational-context", "native:record")},
            "outputs": {"result": native_role("noworld:operative-result", "native:record")},
            "effects": [], "preconditions": [], "postconditions": [], "numeric_policy": "strict-reference-v1",
            "fidelity": {}, "reference_checks": ["exact-captured-context", "canonical-evidence", "native-operand-authority",
                "immutable-foundations", "original-discourse", "no-canonical-write"], "applicability": "noworld-owned-operational-method"}


def emit_source(methods, responsibility, identities):
    from asterion.owned.package import native_dispatch_body, construct_digest
    folder = OUTPUT_ROOT / responsibility
    folder.mkdir(parents=True, exist_ok=True)
    namespace = identities["namespace"]
    records = {name: {} for name in ("objects", "assertions", "relations", "mechanisms")}
    exports, operations, chunks, roots, inventory = {}, {}, [], [], []

    def object_(name, type_, payload):
        identifier = identities["objects"][name]
        records["objects"][identifier] = {"id": identifier, "kind": "Object", "type": type_, "authority": namespace, "payload": payload}
        return identifier

    def resource(name, path, mime):
        raw = path.read_bytes()
        fingerprint = construct_digest(6, raw)
        chunks.append({"kind": 6, "path": path.relative_to(ROOT).as_posix(), "length": len(raw), "expectedSha256": hashlib.sha256(raw).hexdigest(), "expectedDigest": fingerprint})
        roots.append(fingerprint)
        return object_(name, "owned:source", {"mime": mime, "size": len(raw), "sha256": hashlib.sha256(raw).hexdigest(),
            "chunks": [{"chunk": fingerprint, "kind": 6, "bytes": len(raw)}]})

    source = resource("source", SOURCE_ROOT / "noworld_operational.py", "text/x-python")
    construction_source = resource("construction_source", SOURCE_ROOT / "noworld_native_construction.py", "text/x-python")
    inquiry_source = resource("inquiry_source", SOURCE_ROOT / "noworld_native_inquiry.py", "text/x-python")
    runtime_definition_source = resource("runtime_definition_source", SOURCE_ROOT / "noworld_runtime_definitions.py", "text/x-python")
    for operation, program in methods.exported_programs(responsibility).items():
        program = lower_reachable(program)
        name = operation.rsplit(".", 1)[1]
        program_id = object_(name, "owned:native-program", program)
        ir_path, body_path = folder / (name + ".native.json"), folder / (name + ".wasm")
        write_json(ir_path, program, compact=True)
        body = native_dispatch_body(program_id, max_input_bytes=16 << 20, kernel="native.program")
        body_path.write_bytes(body)
        chunk = construct_digest(6, body)
        chunks.append({"kind": 6, "path": body_path.relative_to(ROOT).as_posix(), "length": len(body), "expectedSha256": hashlib.sha256(body).hexdigest(), "expectedDigest": chunk})
        roots.append(chunk)
        mechanism = identities["mechanisms"][name]
        signature = contract(operation)
        records["mechanisms"][mechanism] = {"id": mechanism, "kind": "Mechanism", "type": "owned:program-closure", "authority": namespace,
            "payload": {"contract": signature, "entry": "run", "body": {"chunk": chunk, "kind": 6, "bytes": len(body)},
                "bodySha256": hashlib.sha256(body).hexdigest(), "abi": "asterion.native/1",
                "imports": ["length", "read", "allocate", "write", "request"], "program": program_id,
                "numericalPolicy": "strict-reference-v1", "mode": "deterministic", "origin": "noworld-authored", "effects": []}}
        operations[operation] = mechanism
        exports[operation] = {"object": mechanism, "contract": signature, "policy": {},
            "closureRoots": [{"table": "mechanisms", "id": mechanism}, {"table": "objects", "id": source},
                             {"table": "objects", "id": construction_source}, {"table": "objects", "id": inquiry_source},
                             {"table": "objects", "id": runtime_definition_source}]}
        inventory.append({"operation": operation, "program": program_id, "mechanism": mechanism,
            "ir": ir_path.relative_to(ROOT).as_posix(), "ir_sha256": sha(ir_path),
            "wasm": body_path.relative_to(ROOT).as_posix(), "wasm_sha256": sha(body_path), "wasm_bytes": len(body)})
    actions = {"Inspect operational law": "noworld." + responsibility + ".knowledge",
               "Analyze actual context": "noworld." + responsibility + ".analyze",
               "Construct actual operand frontier": "noworld." + responsibility + ".construct",
               "Evaluate original proposal": "noworld." + responsibility + ".evaluate",
               "Author original development": "noworld." + responsibility + ".propose"}
    if "noworld." + responsibility + ".inquire" in operations:
        actions["Construct actual qualification inquiry"] = "noworld." + responsibility + ".inquire"
    perspective, kind, producer, critic, obligations, events, systems = methods.RESPONSIBILITIES[responsibility]
    purpose = object_("purpose", "methodology:purpose", {"title": "NoWorld " + responsibility.replace("_", " "),
        "authority": methods.AUTHORITY, "responsibility": responsibility, "laws": {name: methods.LAWS[name] for name in obligations},
        "actions": actions, "learnedCompetenceClaimed": False})
    controls = object_("controls", "methodology:controls", {"workEnvelope": methods.LIMITS,
        "meaning": "Execution work limits require continuation; they do not cap fictional power.",
        "perspective": perspective, "producerRole": producer, "criticRole": critic,
        "creativeAuthority": "autonomous source-owned development; no owner approval queue", "actions": {"Analyze": actions["Analyze actual context"]}})
    taxonomy = object_("taxonomy", "methodology:taxonomy", {"responsibility": responsibility,
        "epistemicStates": ["foundation", "constructed", "hypothesis", "ambiguous"],
        "nativeOperandFamilies": ["participant", "ordered_distinct_party", "installed_content", "earned_technique", "owned_core_concept"],
        "literaryForms": ["opening", "dialogue", "narration", "chronicle"],
        "actualCanonicalSystems": systems, "actions": {"Inspect": actions["Inspect operational law"]}})
    laboratory = object_("laboratory", "methodology:laboratory", {"input": "noworld.intelligence-context.v1",
        "output": ["noworld.intelligence-proposal.v1", "noworld.intelligence-unavailable.v1"],
        "execution": "unchanged Asterion native.program via actual Wasm Core closure", "source": source, "constructionSource": construction_source,
        "inquirySource": inquiry_source, "runtimeDefinitionSource": runtime_definition_source,
        "actions": actions, "canonicalWrite": False, "empiricalReleaseVerified": False})
    content = {"methodology.purpose": purpose, "methodology.rules": list(identities["mechanisms"].values()),
        "methodology.controls": controls, "methodology.taxonomy": taxonomy, "methodology.laboratory": laboratory}
    # Methodology role references are actual objects. Each rule points to its
    # exact native mechanism, so profile admission does not mistake a label for
    # executable construction/evaluation.
    rules = []
    for name in identities["mechanisms"]:
        rule_id = identities["objects"][name]
        # owned:native-program is itself actual structural content; its payload
        # retains the typed executable body. The mechanism also binds that ID.
        rules.append(rule_id)
    content["methodology.rules"] = rules
    profile = object_("profile", "asterion:profile", {"content": content,
        "data": {"authority": methods.AUTHORITY, "sourceCommit": PIN, "sourceTree": methods.UPSTREAM_TREE,
                 "operationalResponsibility": responsibility, "learnedCompetenceClaimed": False}, "operations": operations})
    exports["asterion.profile"] = {"object": profile, "contract": contract("noworld." + responsibility + ".profile"),
        "policy": {}, "closureRoots": [{"table": "objects", "id": profile}] +
            [{"table": "mechanisms", "id": mechanism} for mechanism in operations.values()]}
    descriptor = {"schema": "noworld.asterion-construction-source.v1", "namespace": namespace, "profile": "K02",
        "records": records, "chunks": chunks, "exports": exports, "ownedRoots": sorted(set(roots)),
        "evidenceRoots": [], "validationReceipts": [], "dependencies": [],
        "discovery": {"responsibility": responsibility, "authority": methods.AUTHORITY, "sourceLanguage": "asterion.program/1"}}
    write_json(folder / "construction.source.json", descriptor, compact=True)
    return {"responsibility": responsibility, "namespace": namespace, "profile": "K02", "exports": inventory,
            "construction_source": (folder / "construction.source.json").relative_to(ROOT).as_posix(),
            "construction_source_sha256": sha(folder / "construction.source.json"),
            "native_file_materialized": False, "required_acquired_roles": [producer, critic]}


def materialize(args, methods, sources):
    from asterion.native_host import NativeLibrary
    configuration = json.loads(args.materialize.read_text(encoding="utf-8"))
    if configuration.get("schema") != "noworld.operational-publication.v1":
        raise ValueError("Actual host publication configuration is required")
    library = Path(configuration["native_library"]["path"]).resolve(strict=True)
    if sha(library) != configuration["native_library"]["sha256"] or configuration["native_library"].get("source_commit") != PIN:
        raise ValueError("The actual installed native library does not match the retained host pin")
    native = NativeLibrary(library)
    results = []
    for source in sources:
        responsibility = source["responsibility"]
        publication = dict(configuration["publications"][responsibility])
        if publication.get("construct") is not True or publication.get("edit") is not True or publication.get("namespace") != source["namespace"]:
            raise ValueError("The source identity lacks its actual construction/edit publication grant")
        target = Path(publication["path"]).resolve()
        if target.suffix != ".asterion" or target.exists():
            raise ValueError("Materialization requires an explicit new independent .asterion destination")
        descriptor = json.loads((ROOT / source["construction_source"]).read_text(encoding="utf-8"))
        descriptor.pop("schema")
        for chunk in descriptor["chunks"]:
            original = (ROOT / chunk["path"]).resolve(strict=True)
            original.relative_to(ROOT)
            if sha(original) != chunk["expectedSha256"]:
                raise ValueError("An actual construction source changed after authoring")
            chunk["path"] = str(original)
        result = native.construct({**publication, **descriptor})
        if result.get("closureVerified") is not True or result.get("nativeProfileValid") is not True:
            raise ValueError("Native writer returned no complete real profile/closure")
        if result.get("namespace") != source["namespace"] or not result.get("revision") or not target.is_file():
            raise ValueError("Native writer returned no actual new independent source")
        result["sha256"] = sha(target)
        result["source_descriptor_sha256"] = source["construction_source_sha256"]
        result["native_library_sha256"] = sha(library)
        result["learned_competence_claimed"] = False
        write_json(target.with_suffix(".materialization.json"), result)
        results.append({"responsibility": responsibility, "result": result, "publication": publication})
    # Definitions may be authored only with actual source revisions, public
    # trust and package paths. The downstream existing native compiler remains
    # the single producer of real UDataAsset/Bundle assets.
    if configuration.get("native_definitions"):
        sys.path.insert(0, str(SOURCE_ROOT))
        from noworld_runtime_definitions import compilation_plan
        plan = compilation_plan(methods, results, configuration["native_definitions"])
        output = Path(configuration["native_definitions"]["output_plan"]).resolve()
        if output.exists():
            raise ValueError("Refusing to overwrite an existing pinned native definition plan")
        write_json(output, plan)
    return [{"responsibility": item["responsibility"], "namespace": item["result"]["namespace"],
             "revision": item["result"]["revision"], "path": item["result"]["path"], "sha256": item["result"]["sha256"]} for item in results]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--responsibility", action="append", help="Author only the selected real source families; default all.")
    parser.add_argument("--materialize", type=Path, help="Actual pinned installed host/publication configuration. No build fallback.")
    args = parser.parse_args()
    methods = load_methods()
    selected = args.responsibility or list(methods.RESPONSIBILITIES)
    if len(set(selected)) != len(selected) or any(name not in methods.RESPONSIBILITIES for name in selected):
        raise ValueError("Unknown or duplicated responsibility")
    identities = source_ids(methods.RESPONSIBILITIES)
    sources = [emit_source(methods, name, identities[name]) for name in selected]
    manifest = {"schema": "noworld.operational-source-collection.v1", "authority": methods.AUTHORITY,
        "upstream_commit": PIN, "upstream_tree": methods.UPSTREAM_TREE, "source_language": "asterion.program/1",
        "wasm_emitter": "asterion.owned.package.native_dispatch_body", "sources": sources,
        "source_input_sha256": sha(SOURCE_ROOT / "noworld_operational.py"),
        "materialization": "not-executed", "learned_competence_claimed": False}
    if args.materialize:
        manifest["materialized_sources"] = materialize(args, methods, sources)
        manifest["materialization"] = "actual-native-writer-completed"
    write_json(OUTPUT_ROOT / "collection.json", manifest)
    print(json.dumps({"authored_sources": len(sources), "native_programs": sum(len(s["exports"]) for s in sources),
                      "actual_wasm_bodies": sum(len(s["exports"]) for s in sources), "materialization": manifest["materialization"]}))


if __name__ == "__main__":
    main()
