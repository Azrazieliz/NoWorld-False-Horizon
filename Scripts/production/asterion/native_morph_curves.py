"""Compile the signed motion export's scalar channels into an existing motion route."""
import math
import struct


def name(value):
    if not isinstance(value, str) or not value.strip() or value.casefold() == "none" or "\0" in value:
        raise ValueError("A real motion, clip, morph and layer identity is required")
    return value.casefold()


def finite(value):
    if type(value) not in (int, float) or not math.isfinite(value) or abs(value) > 3.402823466e38:
        raise ValueError("A finite native motion component is required")
    return value


def scalar(value):
    if not isinstance(value, list) or len(value) != 1:
        raise ValueError("A morph weight channel has one component")
    return finite(value[0])


def route(definition, config):
    if definition["native_class"] != "/Script/OfflineGame.OGSharedMotionLibrary" or definition["system"] != "motion":
        raise ValueError("A shared native motion library is required")
    entries = [entry for entry in definition["properties"]["Motions"]
               if entry["MotionId"] == config["motion_id"] and entry["SourceClipId"] == config["source_clip_id"]]
    if len(entries) != 1 or not entries[0].get("NativeSequence"):
        raise ValueError("Expected one exact source clip and native motion binding")
    return entries[0]


def compile_tracks(entry, problem, result):
    if (result.get("schema") != "noworld.constructed-motion-curves.v1" or not result.get("source_problem") or
            result.get("semantic_choreography_claimed") is not False or
            result.get("collision_or_rig_qualification_claimed") is not False):
        raise ValueError("The signed operation did not return the motion curve contract")
    duration, count = finite(problem["duration_seconds"]), problem["samples"]
    if duration <= 0 or type(count) is not int or count < 2:
        raise ValueError("Invalid source duration or sample count")
    inputs, outputs = problem["tracks"], result["tracks"]
    if not isinstance(inputs, list) or not inputs or not isinstance(outputs, list) or len(inputs) != len(outputs):
        raise ValueError("Motion export did not preserve the source track inventory")
    existing = entry.get("MorphTracks", [])
    used = {(name(track["Layer"]), name(track["Morph"])) for track in existing}
    tracks = []
    for source, output in zip(inputs, outputs):
        if source["channel"] != "morph_weight" or any(source[k] != output[k] for k in ("channel", "target", "frame")):
            raise ValueError("Expected source-ordered scalar morph targets and native layers")
        key = name(source["frame"]), name(source["target"])
        if key in used:
            raise ValueError("A generated track cannot replace an existing layer and morph")
        used.add(key)
        for field in ("start", "end", "start_velocity", "end_velocity"):
            scalar(source[field])
        if not isinstance(output["samples"], list) or len(output["samples"]) != count:
            raise ValueError("The signed source did not return every requested sample")
        keys = []
        previous = -1
        for index, sample in enumerate(output["samples"]):
            seconds, weight = finite(sample["seconds"]), scalar(sample["value"])
            native_time = struct.unpack("f", struct.pack("f", seconds))[0]
            if (not math.isclose(seconds, duration * (index / (count - 1)), rel_tol=1e-10) or
                    native_time <= previous or not -1 <= weight <= 1):
                raise ValueError("Motion sample timing or weight cannot be represented without clipping")
            previous = native_time
            keys.append({"TimeSeconds": seconds, "Weight": weight})
        if keys[0]["Weight"] != scalar(source["start"]) or keys[-1]["Weight"] != scalar(source["end"]):
            raise ValueError("Motion export changed a constrained endpoint")
        tracks.append({"Layer": source["frame"], "Morph": source["target"], "Keys": keys})
    entry["MorphTracks"] = existing + tracks
