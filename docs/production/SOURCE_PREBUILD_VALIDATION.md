# Permanent source-only prebuild validation

Run on a clean committed NoWorld checkout:

```sh
python3 -B Scripts/run_prebuild_validation.py --portable
```

On Windows without a GNU-compatible C++ compiler, use `python -B Scripts/run_prebuild_validation.py` (or `py -3 -B ...`). This executes the static and Python checks; the portable compilation and numerical execution steps are explicitly NOT_RUN. The hosted source CI requires them. The program writes an exact commit/tree, timestamp, Python/host information, each check's result and diagnostic log SHA-256 to a unique `Saved/Automation/SourcePreflight` directory. CI uploads that evidence. A failed check exits nonzero; the Unreal wrappers stop before invoking Unreal. Do not treat a receipt from a different commit as current evidence.

The source-only suite includes the actual prior UHT failure regression, local reflection and declaration checks, case-sensitive project include and literal automation registration checks, project/module/Android plugin and staged input checks, authority register coverage and blob identity, existing offline content lifecycle, cooked registry fixtures and independent portable arithmetic. The historical completeness verifier is a bounded static assertion set; neither its success nor the inventory check certifies all architecture clauses.

This is the NoWorld-specific equivalent of the separation of source verification from packaging found in Asterion Nexus's source-only workflow. It never invokes UHT, UBT, MSVC, UnrealEditor, cooking, packaging, a device or gameplay. GNU C++ is used only for independent engine-free numerical fixtures when requested. It cannot prove unknown engine macro behavior, native link success, generated or dynamic cooked dependencies, Android runtime compatibility, or exhaustive semantic reconciliation.

The authorized later sequence remains: static checks; native UE 5.8 UHT/UBT/MSVC/link; actual Unreal automation; Android package and device acceptance. Preserve the exact native log when that stage is separately authorized. An UnrealBuildTool exit code 6 is a failure summary, not the underlying cause; inspect actual earlier UHT/compiler/linker diagnostics. Do not infer native success from source evidence or dispatch native builds during semantic reconciliation.

## Executed baseline

The first unified run at `5e6748eea674bcf0fc20f38775015d9b6f693f85`, tree `b0f4765d8ccdc0092fcafc30e99d15d25f7dda53`, [run 48537708124](https://github.com/Azrazieliz/NoWorld-False-Horizon/actions/runs/48537708124), passed all checks and uploaded its per-check diagnostics and receipt. Counts: 23 qualification, 56 lifecycle, 9 cooked-registry regressions (88); 82 SHA256 entries; 567 C++ source/header files, 336 literal test registrations, 67 selected native names (none executed). The architecture-inventory check verifies 15 source documents, 67 detailed references, 704 sections, 1,853 nonblank blocks and reports 699 pending semantic review sections. The exact numerical test counts and existing forward-declaration warnings are retained in the raw logs.

Active native invocation wrappers: `Scripts/windows_unreal_smoke.ps1`, `Scripts/android_unreal_package.ps1`, `Scripts/production/build_noworld_android_test.ps1`, and `Scripts/unreal_container_smoke.sh`. Historical Gate-specific fixture/production scripts remain archival; this does not authorize their execution or require an Unreal build for independent content updates.


### Exact persistent numerical source checkpoint — 2026-12-10

Source-only run [48569993989](https://github.com/Azrazieliz/NoWorld-False-Horizon/actions/runs/48569993989) at `16b8e82fb4efb854d869d286f0ea2646dfab2013` passed (job 149235083459). 97 offline tests, 82 kit checksums, 574 project source/header files, 345 registered native tests, 80 selected names verified, and 2,831,295 clock/arithmetic/oracle assertions and comparisons passed, plus 90 constant checks. Added SQLite storage-class and schema-0015 DDL regression checks. Three new permanent native selections: `OfflineGame.DomainCore.Fusion.WideChronologyAndExhaustionRollback`, `OfflineGame.Persistence.ExactIntegerStorageClasses`, and `OfflineGame.DomainCore.Durability.ExactAccumulationAndRestart`. No Unreal execution occurred. Source-only test guards do not certify runtime migration, native correctness or semantic architecture closure. The intermediate failure 48569704650 detected 11 stale schema assertions and was corrected before this passing checkpoint. The build prohibition remains.
