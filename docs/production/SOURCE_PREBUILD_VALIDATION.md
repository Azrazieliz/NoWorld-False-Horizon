# Permanent source-only prebuild validation

Run on a clean committed NoWorld checkout:

```sh
python3 -B Scripts/run_prebuild_validation.py --portable
```

On Windows without a GNU-compatible C++ compiler, use `python -B Scripts/run_prebuild_validation.py` (or `py -3 -B ...`). This executes the static and Python checks; the portable compilation and numerical execution steps are explicitly NOT_RUN. The hosted source CI requires them. The program writes an exact commit/tree, timestamp, Python/host information, each check's result and diagnostic log SHA-256 to a unique `Saved/Automation/SourcePreflight` directory. CI uploads that evidence. A failed check exits nonzero; the Unreal wrappers stop before invoking Unreal. Do not treat a receipt from a different commit as current evidence.

The source-only suite includes the actual prior UHT failure regression, local reflection and declaration checks, case-sensitive project include and literal automation registration checks, project/module/Android plugin and staged input checks, authority register coverage and blob identity, existing offline content lifecycle, cooked registry fixtures and independent portable arithmetic. The historical completeness verifier is a bounded static assertion set; neither its success nor the inventory check certifies all architecture clauses.

This is the NoWorld-specific equivalent of the separation of source verification from packaging found in Asterion Nexus's source-only workflow. It never invokes UHT, UBT, MSVC, UnrealEditor, cooking, packaging, a device or gameplay. GNU C++ is used only for independent engine-free numerical fixtures when requested. It cannot prove unknown engine macro behavior, native link success, generated or dynamic cooked dependencies, Android runtime compatibility, or exhaustive semantic reconciliation.

The authorized later sequence remains: static checks; native UE 5.8 UHT/UBT/MSVC/link; actual Unreal automation; Android package and device acceptance. Preserve the exact native log when that stage is separately authorized. An UnrealBuildTool exit code 6 is a failure summary, not the underlying cause; inspect actual earlier UHT/compiler/linker diagnostics. Do not infer native success from source evidence or dispatch native builds during semantic reconciliation.
