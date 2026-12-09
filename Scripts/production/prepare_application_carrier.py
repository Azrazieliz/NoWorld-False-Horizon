"""Prepare only the neutral native application carrier in an isolated Unreal editor checkout.

This is source tooling, not an authored World or physical runtime qualification.
Execute only on the authorized native Unreal host, with the current project
compiled. Commit the generated native map and configured carrier together.
Do not overwrite historical maps or authored World content.
"""
import hashlib
import json
from pathlib import Path
import unreal

CARRIER = "/Game/Maps/ApplicationCarrier"
MODE = "/Script/OfflineGame.OGWorldPresentationGameMode"
root = Path(unreal.Paths.project_dir())
native_file = root / "Content/Maps/ApplicationCarrier.umap"
receipt = root / "Saved/Automation/application_carrier_preparation.json"

def inspect():
    world = unreal.EditorLevelLibrary.get_editor_world()
    if not world:
        raise RuntimeError("No current editor World")
    mode = world.get_world_settings().get_editor_property("default_game_mode")
    if not mode or mode.get_path_name() != MODE:
        raise RuntimeError("Carrier has no exact compiled native presentation GameMode")
    names = [a.get_class().get_name() for a in unreal.EditorLevelLibrary.get_all_level_actors()]
    allowed = {"WorldSettings", "LevelScriptActor", "Brush", "PlayerStart"}
    if any(name not in allowed for name in names) or names.count("PlayerStart") != 1:
        raise RuntimeError("Non-neutral carrier actor inventory: " + repr(names))
    return names

def prepare():
    mode = unreal.load_class(None, MODE)
    if not mode:
        raise RuntimeError("Current native GameMode must be compiled first")
    levels = unreal.get_editor_subsystem(unreal.LevelEditorSubsystem)
    if native_file.exists() or unreal.EditorAssetLibrary.does_asset_exist(CARRIER):
        if not levels.load_level(CARRIER):
            raise RuntimeError("Existing carrier cannot be loaded; will not overwrite")
        names = inspect()
        created = False
    else:
        if not levels.new_level(CARRIER):
            raise RuntimeError("Cannot create neutral application carrier")
        unreal.EditorLevelLibrary.get_editor_world().get_world_settings().set_editor_property("default_game_mode", mode)
        actors = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
        start = actors.spawn_actor_from_class(unreal.PlayerStart, unreal.Vector(0, 0, 0), unreal.Rotator(0, 0, 0))
        if not start:
            raise RuntimeError("Cannot create neutral local controller spawn")
        inspect()
        if not levels.save_current_level() or not levels.load_level(CARRIER):
            raise RuntimeError("Carrier could not be saved and reloaded")
        names = inspect()
        created = True
    if not native_file.is_file():
        raise RuntimeError("Native map was not materialized")
    result = {
        "schema": "noworld.application_carrier_preparation.v1",
        "carrier": CARRIER,
        "native_sha256": hashlib.sha256(native_file.read_bytes()).hexdigest(),
        "native_game_mode": MODE,
        "editor_actor_classes": names,
        "created": created,
        "runtime_verified": False,
        "configuration_changed": False,
    }
    receipt.parent.mkdir(parents=True, exist_ok=True)
    receipt.write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
    unreal.log("Neutral application carrier prepared; select it in GameDefaultMap and EditorStartupMap in the same source commit as the genuine map. Native Android execution remains unverified.")

prepare()
