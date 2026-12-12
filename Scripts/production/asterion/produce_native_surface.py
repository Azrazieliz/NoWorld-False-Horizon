#!/usr/bin/env python3
"""Run an actual NoWorld Asterion geometry or motion export into a native source plan.

This production adapter consumes real signed operational files and their
unchanged native host. It does not accept a fabricated invocation receipt,
create a new runtime, build software, cook, install a package or mutate a save.
The output is the existing native definition compiler's exact source contract.
"""
from __future__ import annotations

import argparse
from copy import deepcopy
import hashlib
import json
from pathlib import Path
import shutil
import sys
import tempfile

sys.dont_write_bytecode = True
ROOT = Path(__file__).resolve().parents[3]
PIN = "0fdb60ae13975f1c1f4b2d9d5e711a82123082fe"


def encoded(value):
    return json.dumps(value, ensure_ascii=False, sort_keys=True, separators=(",", ":"), allow_nan=False).encode("utf-8")


def read(path):
    def unique(rows):
        value = {}
        for key, item in rows:
            if key in value:
                raise ValueError("Duplicate original source field: " + key)
            value[key] = item
        return value

    def reject(value):
        raise ValueError("Nonfinite original source value: " + value)

    return json.loads(Path(path).read_text(encoding="utf-8"), object_pairs_hook=unique, parse_constant=reject)


def sha(path):
    fingerprint = hashlib.sha256()
    with Path(path).open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            fingerprint.update(block)
    return fingerprint.hexdigest()


def pinned(row):
    path = Path(row["path"])
    if not path.is_absolute():
        raise ValueError("Production requires an explicit absolute original-source path")
    path = path.resolve(strict=True)
    if not path.is_file() or sha(path) != row["sha256"]:
        raise ValueError("Production source bytes changed")
    return path


def publish_new(path, value):
    path = Path(path).resolve()
    path.parent.mkdir(parents=True, exist_ok=True)
    with path.open("xb") as stream:
        stream.write(encoded(value) + b"\n")
        stream.flush()


def derive(configuration_path, expected_hash, accumulated_plan=None):
    configuration_path = Path(configuration_path).resolve(strict=True)
    config_hash = sha(configuration_path)
    if config_hash != expected_hash:
        raise ValueError("The Asterion invocation differs from its pinned source")
    configuration = read(configuration_path)
    motion = configuration.get("schema") == "noworld.operational-morph-production.v1"
    if not motion and configuration.get("schema") != "noworld.operational-surface-production.v1":
        raise ValueError("Expected an actual operational-surface source production request")
    runtime = configuration["native_library"]
    if runtime.get("source_commit") != PIN:
        raise ValueError("The installed native library must retain the exact approved SDK source pin")
    native_binary = pinned(runtime)
    trust_path, input_path, source_plan_path = (pinned(configuration[field]) for field in ("trusted_keys", "inputs", "native_source_plan"))
    trust, inputs, source_plan = read(trust_path), read(input_path), read(source_plan_path)
    if not trust or source_plan.get("schema") != "noworld.native-definitions/1":
        raise ValueError("Actual public trust and an existing authored native source plan are required")
    operation = configuration["operation"]
    if motion:
        if operation not in ("noworld.motion_animation.motion", "noworld.independent_content.motion"):
            raise ValueError("Only a NoWorld motion construction operation can supply native morph tracks")
    elif operation not in {"noworld." + family + ".surface" for family in
                         ("world_construction", "world_ecology", "environment_art", "independent_content")}:
        raise ValueError("Only the actual NoWorld metric surface exports implement this adapter")
    pins = [configuration["source"], *configuration.get("dependencies", [])]
    originals = [pinned(source) for source in pins]
    if accumulated_plan is not None:
        source_plan = accumulated_plan
    definitions = [definition for definition in source_plan["definitions"]
        if definition["definition_id"] == configuration["definition_id"]]
    if len(definitions) != 1:
        raise ValueError("The selected source must identify one exact definition")
    plan = deepcopy(source_plan)
    selected = next(row for row in plan["definitions"] if row["definition_id"] == configuration["definition_id"])
    if motion:
        from native_morph_curves import route, compile_tracks
        target = route(selected, configuration)
        binding = {"motion_id": target["MotionId"], "source_clip_id": target["SourceClipId"],
                   "native_sequence": target["NativeSequence"]}
    else:
        if selected["native_class"] != "/Script/OfflineGame.OGWorldConstructionDefinition":
            raise ValueError("The selected source must be a native World construction definition")
        archetypes = [row for row in selected["properties"]["Archetypes"] if row["Key"] == configuration["archetype"]]
        if len(archetypes) != 1:
            raise ValueError("The generated topology needs its exact existing reusable archetype")
        target = archetypes[0]
        binding = {"archetype": configuration["archetype"]}
    sdk = str(ROOT / "ThirdParty/AsterionFiles")
    if sdk not in sys.path:
        sys.path.insert(0, sdk)
    from asterion.native_host import NativeLibrary
    library = NativeLibrary(native_binary)
    with tempfile.TemporaryDirectory(prefix="noworld_native_surface_") as temporary:
        snapshots = []
        for index, (source, original) in enumerate(zip(pins, originals)):
            copied = Path(temporary) / (str(index) + ".asterion")
            shutil.copyfile(original, copied)
            if sha(copied) != source["sha256"]:
                raise ValueError("An original signed source changed before native invocation")
            snapshots.append(copied)
        source = pins[0]
        options = dict(revision=source["revision"], preservedBaselineSha256=source["sha256"],
            trustedKeys=trust, compute=True, edit=False, construct=False, inspectUntrusted=False,
            presentation=False, caller="noworld:operational-source-production", budget=configuration["budget"],
            dependencies=[{"path": str(path), "revision": pin["revision"]} for path, pin in zip(snapshots[1:], pins[1:])])
        with library.open(snapshots[0], **options) as session:
            capabilities = session.request({"method": "capabilities"})
            if (capabilities.get("protocol") != "asterion.native/1" or capabilities.get("authority") != "Authorized" or
                capabilities.get("namespace") != source["namespace"] or capabilities.get("revision") != source["revision"] or
                capabilities.get("compute") is not True or capabilities.get("edit") is not False):
                raise ValueError("The native host did not retain the exact trusted computation scope")
            reply = session.request({"method": "nativeInvoke", "operation": operation,
                "namespace": source["namespace"], "revision": source["revision"], "inputs": inputs,
                "seed": configuration["seed"], "budget": configuration["budget"]})
    if (reply.get("namespace") != source["namespace"] or reply.get("revision") != source["revision"] or
        reply.get("validatedPure") is not True or reply.get("acquisitionGranted") is not False or
        not isinstance(reply.get("receipt"), dict)):
        raise ValueError("No actual pure native invocation receipt was produced")
    result = reply.get("result", {})
    if motion:
        compile_tracks(target, inputs, result)
    elif (result.get("schema") != "noworld.native-world-surface.v1" or result.get("geometry_constructed") is not True or
        result.get("canonical_world_instantiated") is not False or not isinstance(result.get("Surface"), dict)):
        raise ValueError("The actual export did not produce the native surface contract")
    # Check source pins again before retaining the output. These are execution
    # provenance checks, not tests or unperformed artistic/physical acceptance.
    for row in [runtime, configuration["trusted_keys"], configuration["inputs"], configuration["native_source_plan"], *pins]:
        pinned(row)
    if sha(configuration_path) != config_hash:
        raise ValueError("The original invocation configuration changed")
    if not motion:
        target["Surface"] = result["Surface"]
        selected["properties"]["OriginalSourceReference"] = "asterion:" + source["namespace"] + "@" + source["revision"] + "#" + operation
    for path in [*originals, input_path, source_plan_path, configuration_path]:
        row = {"path": str(path), "sha256": sha(path)}
        if row not in plan["sources"]:
            plan["sources"].append(row)
    receipt = {"schema": "noworld.operational-morph-receipt.v1" if motion else "noworld.operational-surface-receipt.v1", "source": source,
        "dependencies": pins[1:], "native_library": runtime, "original_plan": configuration["native_source_plan"],
        "original_inputs": configuration["inputs"], "configuration_sha256": sha(configuration_path),
        "operation": operation, "invocation": reply, "capabilities": capabilities,
        "definition_id": configuration["definition_id"], **binding,
        "canonical_world_instantiated": False, "native_assets_compiled": False, "physical_qualification_performed": False}
    return plan, receipt


def produce(configuration_path):
    stamp = sha(configuration_path)
    configuration = read(configuration_path)
    output_plan, receipt_path = Path(configuration["output_plan"]).resolve(), Path(configuration["receipt"]).resolve()
    if output_plan == receipt_path or output_plan.exists() or receipt_path.exists():
        raise ValueError("Original native production requires distinct new output and receipt destinations")
    plan, receipt = derive(configuration_path, stamp)
    publish_new(receipt_path, receipt)
    plan["sources"].append({"path": str(receipt_path), "sha256": sha(receipt_path)})
    publish_new(output_plan, plan)
    return {"source_plan": str(output_plan), "source_plan_sha256": sha(output_plan), "invocation_receipt": str(receipt_path)}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("configuration", type=Path)
    arguments = parser.parse_args()
    print(json.dumps(produce(arguments.configuration)))


if __name__ == "__main__":
    main()
