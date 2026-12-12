# Campaign 05 independent production continuation

Scripts/production/asterion/produce_native_surface.py now also accepts noworld.operational-morph-production.v1. Supply the existing signed invocation, trust, dependency and plan pins, operation noworld.motion_animation.motion or noworld.independent_content.motion, and definition_id, motion_id and source_clip_id for one OGSharedMotionLibrary entry. Each input track uses channel morph_weight, target equal to the exact morph name, frame equal to the layer name, and scalar arrays for start, end and both velocities. The native output plan preserves the original sequence and existing layers. Feed it to produce_native_collection.py as definition_compilation.plan. The compiler checks the actual sequence duration and the installed shared motion controller consumes MorphTracks.

No SDK, signing, native import, cook or device run. These channels do not supply skeletal retargeting, inferred lip timing, rig qualification or semantic choreography.
