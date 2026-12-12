# General native definition compilation

## Executable source and production boundary

`UOGNativeDefinitionCompiler::CompileCollection` compiles explicit source plans into real `UDataAsset` packages and a real `UOGDefinitionBundle`. It uses existing native classes and the same class, catalog, dependency, cycle, resolved-reference and mechanics contracts as runtime admission. It does not publish definitions into a running game or create owned gameplay instances. This fills the general definition-serialization gap beyond the earlier character-specific import adapter.

The entry point requires an explicitly launched, precompiled Unreal editor commandlet on the game thread. `Scripts/production/content_validation/scripts/compile_definitions.py` launches that worker with exact editor, project, compiled module and module-manifest byte pins. The module manifest must identify the supplied OfflineGame binary. `native/compile_definition_collection.py` calls the native compiler and requires a completed receipt. These are production programs, not evidence that an editor invocation has happened. No compiler, editor, cook or device operation was run during this implementation campaign.

This compiles definitions and their existing native asset references. It does not synthesize missing art, meshes, recordings, animations, shader implementations or native executable primitives. Those remain explicit conversion/import inputs or application changes as appropriate. An Asterion export must retain its authoritative source identities and produce this contract through a supported adapter; the compiler does not infer a novel source schema or invent missing content.

## Source plan

The immutable UTF-8 JSON plan has schema `noworld.native-definitions/1`. It contains:

| Field | Contract |
|---|---|
| `output_root` | An isolated `/Game/NoWorld/Packages/...` revision root in a disposable matching editor project. No existing package or object is replaced. |
| `package_id`, `bundle_id`, `bundle_name`, `version` | Existing-authority stable content IDs, actual native object name, and positive revision. The compiler does not issue canonical character IDs. |
| `sources` | Nonempty array of `{path, sha256}` for exact absolute original and native input files. Every supplied pin is checked before work and before receipt publication. |
| `external_bundles` | Explicit dependencies with `asset`, `package_id`, `version`, and optional declared package `dependencies`. The root bundle and every referenced definition member must have matching source-file pins and clean loaded source objects. An empty owner identifies an explicitly supplied base bundle. |
| `definitions` | Array of `asset_name`, existing `native_class` under `/Script/OfflineGame.`, `system`, `definition_id`, positive `version`, `properties`, and optional semantic `dependencies`. |
| Definition dependency | `system`, `definition_id`, `minimum_version`; resolved through the same actual native collection used for admission. |
| `catalogs` | Optional existing registered catalog fragments with exact `system` and original `json` text. The actual catalog adapters validate these fragments. |

No individual content plan is included in this campaign. The contract accepts all existing admitted native definition families; a new runtime type or mechanic still requires an appropriate compiled class and consumer.

`properties` uses exact native UPROPERTY spelling. Unknown, differently cased, transient, deprecated, instanced and non-authorable top-level properties are rejected. Nested structs use explicit native fields; arrays, sets and maps preserve their declared property shapes. Enums use actual enumerator names. Finite ordinary numeric properties are range checked. All `int64` and `uint64` values use canonical decimal **strings**, preserving exact resource amounts, ticks and other large values. `FOGContentId` and `FOGEntityId` accept their exact string forms; unavailable optional values may be empty only where the actual native definition contract permits them.

Object properties use explicit native object paths or null. Inline UObject creation and delegate/interface state are not source contracts. Referenced `/Game` assets must exist, match an input pin, have the required native type, and have no dirty editor state. Existing `/Script` native types are allowed. Forward references to other definitions in the same collection resolve because all objects are allocated at their final paths before properties are imported. Live game package activation and authentication are not implied by these production references.

All bundle and definition dependencies are resolved together. The library's new `ValidateProductionBundles` entry point borrows actual source objects and calls the existing candidate construction; it does not install bundles, publish catalogs, acquire a runtime lease or mutate WorldStore. Class-specific mechanics, motion composition, identity consistency and resolved-reference checks remain authoritative.

## Output, recovery and continuation

The compiler saves definitions before their bundle at new `.uasset` paths. Its completed receipt has schema `noworld.native-definitions-receipt/1` and retains the exact plan-byte hash, engine version, package and bundle revision, all input pins, actual output paths/byte counts/SHA256s, observed native references and library source descriptors. The receipt is written to a unique temporary file, flushed and then published without replacement. Failed work may leave new unreceipted assets; it cannot overwrite an accepted revision or advertise partial work as complete.

The Python driver records its actual command, source plan, runner and tool hashes in an immutable command record and retains editor output in a separate log. A repeated request with a completed receipt reuses it only after matching the source plan and every actual input/output byte pin. A failed attempt without a completed receipt requires a fresh isolated output root and receipt path; it is not silently repaired or treated as complete. This is collection-level incremental reuse. Per-asset deterministic binary reproduction and arbitrary partial collection repair are not claimed.

Native compilation precedes the existing content-only cook worker. Its exact output hashes can become the worker's `cook_inputs`; its bundle path becomes the owning source manifest's bundle path. Existing exact provenance, full native dependency graph, definition descriptors, matching base-release inputs, Android cook output and cooked-registry evidence are still required by `cook_package_collection.py`. The compiler receipt is not a substitute for any of those artifacts. Catalog fragment bytes stay original; authenticated package delivery and native activation continue through the existing optional package host, installer and provider.

The compiler pins explicitly referenced native inputs and every external bundle's definition members. The complete transitive native asset closure, bulk companions, dynamic loads, shader coverage and actual cooked imports remain the responsibility of the existing native inventory/registry and package-production contracts. Definition source validation is not visual acceptance, Android load proof, package authentication or owner acceptance.

## Source API references

The reflection bridge follows Epic's Unreal 5.8 [`FJsonObjectConverter`](https://dev.epicgames.com/documentation/en-us/unreal-engine/API/Runtime/JsonUtilities/FJsonObjectConverter) and [`FPackageName`](https://dev.epicgames.com/documentation/en-us/unreal-engine/API/Runtime/CoreUObject/FPackageName) APIs. Their use here remains source implementation pending the separately authorized compilation and native-production execution.
