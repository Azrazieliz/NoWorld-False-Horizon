"""Read-only Asterion native production adapter for the existing NoWorld importer.

An intake is candidate evidence, not an installer decision, acquired competence,
canonical gameplay state, or artistic acceptance. No runtime is built here.
"""
from __future__ import annotations

import argparse
import hashlib
import os
import json
from pathlib import Path
import re
import shutil

SCHEMA = "noworld.asterion.intake/1"
RECEIPT = "noworld.asterion.intake-receipt/1"


def require(condition, message):
    if not condition:
        raise ValueError(message)


def permits_export(tokens):
    return isinstance(tokens,list) and all(isinstance(item,str) for item in tokens) and "export" in tokens


def digest(path):
    h = hashlib.sha256()
    with Path(path).open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            h.update(block)
    return h.hexdigest()


def encode(value):
    return json.dumps(value, ensure_ascii=False, sort_keys=True,
                      separators=(",", ":"), allow_nan=False).encode("utf-8")


def reproducible_bound_input_digest(request, roles):
    """Independently verify the lossless JSON subset of native canonical encoding.

    Rust serde's float formatting and NFC data version are not approximated by
    Python. Those inputs still use the native SHA receipt and exact role checks.
    """
    fills = {role: request.get(role) for role in ("namespace", "revision", "seed", "task", "selection")}
    supplied = request["inputs"]
    bound = {role: (fills.get(role) if supplied.get(role) is None else supplied[role]) for role in roles}

    def lossless(value):
        if type(value) is int:
            return -(1 << 63) <= value < (1 << 64)
        if isinstance(value, str):
            return value.isascii()
        if isinstance(value, list):
            return all(lossless(item) for item in value)
        if isinstance(value, dict):
            return all(isinstance(key, str) and key.isascii() and lossless(item)
                       for key, item in value.items())
        return value is None or type(value) is bool

    if not lossless(bound):
        return None
    data = encode(bound)
    domain = b"derivative-bound-native-input"
    return hashlib.sha256(b"ASTERION/request/v1\0" + len(domain).to_bytes(8, "little") + domain +
                          len(data).to_bytes(8, "little") + data).hexdigest()


def read_json(path):
    def pairs(items):
        value = {}
        for key, item in items:
            require(key not in value, "Duplicate JSON key: " + key)
            value[key] = item
        return value

    def reject(value):
        raise ValueError("Nonfinite JSON: " + value)
    return json.loads(Path(path).read_text("utf-8"), object_pairs_hook=pairs,
                      parse_constant=reject)


def pinned_path(path, sha256):
    require(isinstance(sha256, str) and re.fullmatch("[0-9a-f]{64}", sha256),
            "Expected exact lowercase SHA256")
    p = Path(path)
    require(p.is_absolute(), "Host must select absolute source paths")
    p = p.resolve(strict=True)
    require(p.is_file() and digest(p) == sha256, "Source bytes differ from pin")
    return p


def sync_directory(path):
    # Python's portable Windows file API cannot open directories for fsync.
    if os.name == "posix":
        fd = os.open(path, os.O_RDONLY | os.O_DIRECTORY)
        try:
            os.fsync(fd)
        finally:
            os.close(fd)


def key(row):
    result = (row["namespace"], row["revision"])
    require(all(isinstance(x, str) and x.strip() for x in result), "Missing exact native identity")
    return result


def check_session(session, source, compute):
    observed = session.request({"method": "capabilities"})
    require(observed.get("protocol") == "asterion.native/1" and
            observed.get("authority") == "Authorized" and key(observed) == key(source) and
            observed.get("edit") is False and observed.get("compute") is compute,
            "Native source identity, authority or host grants differ")
    return observed


def stage(plan, library, trust, output, *, chunk_bytes=65536, runtime_identity=None, verify_runtime=None):
    """Use a caller-selected installed native library; tests inject a protocol seam.

    The CLI below pins the library binary and trust file. Never invoke this from
    a downloaded content manifest or during ordinary gameplay.
    """
    require(plan.get("schema") == SCHEMA, "Unsupported NoWorld intake request")
    require(isinstance(trust, dict) and trust, "Explicit trusted native keys required")
    require((runtime_identity is None) == (verify_runtime is None), "Runtime pins require an end-of-operation check")
    require(isinstance(plan.get("inputs"), dict) and isinstance(plan.get("budget"), dict)
            and plan["budget"] and "seed" in plan and plan["seed"] is not None and
            isinstance(plan.get("operation"), str) and plan["operation"].strip(),
            "Operation, typed inputs, explicit seed and native resource budget required")
    require(type(chunk_bytes) is int and 0 < chunk_bytes <= 1 << 20,
            "Chunk size must fit the native resource-read contract")
    encode(plan)  # Reject nonfinite or non-JSON inputs before execution.
    pins = [plan["source"], *plan.get("dependencies", [])]
    selected = {}
    for row in pins:
        identity = key(row)
        require(identity not in selected, "Duplicate exact source pin")
        selected[identity] = pinned_path(row["path"], row["sha256"])
    root = pins[0]

    def options(row, compute):
        return dict(revision=row["revision"], edit=False, compute=compute,
                    trustedKeys=trust, budget=plan["budget"],
                    dependencies=[{"path": str(selected[key(other)]), "revision": other["revision"]}
                                  for other in pins if key(other) != key(row)])

    observations = []
    for row in pins:
        with library.open(selected[key(row)], **options(row, False)) as session:
            caps = check_session(session, row, False)
            observed = session.request({"method": "verifyClosure", "revision": row["revision"],
                                        "semanticTables": True})
            report = observed.get("report", {})
            require(observed.get("complete") is True and observed.get("closure", {}).get("complete") is True
                    and report.get("authority") == "authorized-for-observation"
                    and key(report) == key(row), "Native source closure was not verified")
            observations.append({"namespace": row["namespace"], "revision": row["revision"],
                                 "sha256": row["sha256"], "capabilities": caps, "closure": observed})

    output = Path(output).resolve()
    output.mkdir(parents=False, exist_ok=False)
    artifacts, records, seen, exported = [], [], {}, {}
    try:
        with library.open(selected[key(root)], **options(root, True)) as session:
            check_session(session, root, True)
            request = {"method": "derivativeInvoke", "namespace": root["namespace"],
                       "revision": root["revision"], "operation": plan["operation"],
                       "inputs": plan["inputs"], "seed": plan["seed"], "budget": plan["budget"]}
            reply = session.request(request)
            binding = reply.get("inputBinding", {})
            roles, native_digest = binding.get("roles"), binding.get("inputsDigest")
            # Native binding projects only roles declared in its signed
            # operation contract. Do not silently accept dropped host inputs;
            # optional contract roles may still be injected by native binding.
            require(key(reply) == key(root) and reply.get("published") is False
                    and key(binding) == key(root) and binding.get("seed") == plan["seed"]
                    and isinstance(binding.get("contract"),str) and binding["contract"].strip()
                    and isinstance(roles,list) and all(isinstance(role,str) and role.strip() for role in roles)
                    and len(roles)==len(set(roles)) and set(plan["inputs"])<=set(roles)
                    and isinstance(native_digest,str) and re.fullmatch("[0-9a-f]{64}",native_digest)
                    and isinstance(reply.get("invocation"), dict),
                    "Native invocation did not return exact retained candidate provenance")
            independent_digest = reproducible_bound_input_digest(request, roles)
            require(independent_digest is None or native_digest == independent_digest,
                    "Native invocation bound input digest differs from the exact request")

            def route(handle):
                require(isinstance(handle, dict) and isinstance(handle.get("id"), str)
                        and handle["id"].strip(), "Missing exact retained handle identity")
                identity = key(handle)
                require(identity in selected, "Output producer is not an explicitly verified native source")
                foreign = identity != key(root)
                require(handle.get("outputView", False) is foreign, "Incorrect retained output view")
                return dict(namespace=identity[0], revision=identity[1], outputView=foreign)

            def record(handle):
                scope = route(handle)
                identity = (*key(handle), handle["id"])
                if identity in seen:
                    require("type" not in handle or seen[identity]["type"] == handle["type"],
                            "Conflicting retained object type")
                    return seen[identity]
                result = session.request({"method": "nativeQuery", "operation": "get", "kind": "objects",
                                          "id": handle["id"], **scope})
                require(key(result) == key(handle) and result.get("complete") is True
                        and len(result.get("records", [])) == 1, "Missing exact retained semantic record")
                value = result["records"][0]
                require(value.get("id") == handle["id"] and isinstance(value.get("type"), str)
                        and value["type"].strip() and
                        ("type" not in handle or value["type"] == handle["type"]), "Retained object identity changed")
                payload = value["payload"]
                rights = payload.get("outputRights", {})
                require(permits_export(rights.get("modes")) and rights.get("originRevision") == handle["revision"],
                        "Native semantic record has no export right")
                consumption = payload.get("consumption")
                require(isinstance(consumption, list), "Missing observed native dependency lineage")
                for consumed in consumption:
                    require(key(consumed) in selected and permits_export(consumed.get("retention")),
                            "Consumed dependency is unpinned or denies export")
                seen[identity] = value
                records.append({"namespace": scope["namespace"], "revision": scope["revision"], "record": value})
                return value

            def export(handle):
                scope = route(handle)
                require(handle.get("resource") == handle["id"], "Artifact is not a retained resource")
                proof = session.request({"method": "nativeExport", "format": "retained-artifact",
                                         "object": handle["id"], **scope})
                require(key(proof) == key(handle) and proof.get("published") is False
                        and proof.get("outputView") is scope["outputView"] and
                        all(field in proof and field in handle and proof[field] == handle[field]
                            for field in ("resource", "mime", "size", "sha256", "filename")),
                        "Actual native export descriptor differs")
                size, expected = proof["size"], proof["sha256"]
                require(type(size) is int and size >= 0 and isinstance(expected, str) and
                        re.fullmatch("[0-9a-f]{64}", expected) and isinstance(proof.get("mime"), str)
                        and proof["mime"].strip(), "Invalid native resource extent/digest")
                resource = record(handle)
                metadata = resource["payload"]
                require(resource["type"] == "native:resource" and type(metadata.get("size")) is int and
                        all(field in metadata and metadata[field] == proof[field]
                            for field in ("mime", "size", "sha256", "filename")),
                        "Retained semantic resource descriptor differs from native export")
                identity = (*key(handle), handle["id"])
                if identity in exported:
                    require(exported[identity] == proof, "Conflicting retained resource descriptor")
                    return
                suffix = {"model/gltf-binary": ".glb", "image/png": ".png", "image/jpeg": ".jpg",
                          "audio/wav": ".wav", "audio/flac": ".flac", "video/mp4": ".mp4"}.get(proof["mime"], ".bin")
                name = hashlib.sha256(encode([*key(handle), handle["id"]])).hexdigest() + suffix
                hashed = hashlib.sha256()
                with (output / name).open("xb") as stream:
                    for start in range(0, size, chunk_bytes):
                        end = min(start + chunk_bytes, size)
                        part = session.request({"method": "nativeResourceRead", "retention": "export",
                                                "id": handle["id"], "start": start, "end": end, **scope})
                        require(key(part) == key(handle) and part.get("resource") == handle["id"]
                                and part.get("start") == start and part.get("end") == end
                                and part.get("sha256") == expected and part.get("mime") == proof["mime"],
                                "Native resource read lost its exact identity")
                        octets = part["bytes"]
                        require(isinstance(octets, list) and len(octets) == end-start and
                                all(type(x) is int and 0 <= x <= 255 for x in octets), "Invalid native byte slice")
                        data = bytes(octets)
                        stream.write(data)
                        hashed.update(data)
                    require(hashed.hexdigest() == expected, "Exported bytes differ from native digest")
                    stream.flush()
                    os.fsync(stream.fileno())
                artifacts.append(dict(proof, file=name))
                exported[identity] = proof

            def collect(result):
                require(isinstance(result, dict) and result.get("published") is False,
                        "Unexpected native publication or malformed retained production")
                require(key(result) in selected, "Retained production source is not explicitly verified")
                for field in ("artifacts", "objects", "outputs"):
                    require(isinstance(result.get(field, []), list), "Malformed retained production " + field)
                for handle in result.get("artifacts", []):
                    export(handle)
                for handle in result.get("objects", []):
                    require(isinstance(handle, dict) and handle.get("object") == handle.get("id"),
                            "Native object handle has no exact object reference")
                    record(handle)
                for child in result.get("outputs", []):
                    require(isinstance(child, dict), "Malformed retained output reference")
                    if "production" in child:
                        collect(child["production"])
                    else:
                        # Current native_production.rs returns direct retained
                        # object references here, including earlier objects not
                        # repeated in this production's objects array.
                        require(isinstance(child.get("object"), str) and
                                ("id" not in child or child["id"] == child["object"]),
                                "Missing exact retained output object")
                        record(dict(child, id=child["object"]))

            collect(reply)
            require(records, "Native output must retain exportable typed objects or artifacts")
            check_session(session, root, True)
        for row in pins:
            require(digest(selected[key(row)]) == row["sha256"], "Native source bytes changed during intake")
        receipt = {"schema": RECEIPT, "state": "candidate-needs-independent-review", "published": False,
                   "runtime_verified": False, "sources": observations, "trust_sha256": hashlib.sha256(encode(trust)).hexdigest(),
                   "request": request, "native_result": reply, "semantic_records": records, "artifacts": artifacts}
        if verify_runtime is not None:
            verify_runtime()
            receipt["runtime_identity"] = runtime_identity
        # A complete receipt is the only commit marker. No receipt is an installer grant.
        temporary = output / "receipt.finalizing"
        with temporary.open("xb") as stream:
            stream.write(encode(receipt) + b"\n")
            stream.flush()
            os.fsync(stream.fileno())
        # Do not publish a durable marker before its artifact bytes and names.
        sync_directory(output.parent)
        sync_directory(output)
        temporary.replace(output / "receipt.json")
        sync_directory(output)
        return receipt
    except BaseException:
        shutil.rmtree(output)
        raise


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("plan", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--native-library", required=True)
    parser.add_argument("--native-sha256", required=True)
    parser.add_argument("--trusted-keys", required=True)
    parser.add_argument("--trusted-keys-sha256", required=True)
    parser.add_argument("--execute", action="store_true", help="Explicitly authorize this read-only native production call")
    args = parser.parse_args(argv)
    require(args.execute, "Native production requires explicit execution authorization")
    native = pinned_path(args.native_library, args.native_sha256)
    trust = pinned_path(args.trusted_keys, args.trusted_keys_sha256)
    plan = read_json(args.plan)
    from asterion.native_host import NativeLibrary  # installed SDK, no build fallback
    def verify_runtime():
        require(digest(native) == args.native_sha256 and digest(trust) == args.trusted_keys_sha256,
                "Native library or trust input changed during intake")
    receipt = stage(plan, NativeLibrary(native), read_json(trust), args.output,
                    runtime_identity={"native_library_sha256": args.native_sha256,
                                      "trust_file_sha256": args.trusted_keys_sha256},
                    verify_runtime=verify_runtime)
    print(json.dumps({"receipt": str(args.output / "receipt.json"), "artifacts": len(receipt["artifacts"]),
                      "state": receipt["state"]}))


if __name__ == "__main__":
    main()
