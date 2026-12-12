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

The Python driver records its actual command, source plan, runner and tool hashes in an immutable command record and retains editor output in separate attempt logs. A repeated request reuses a completed receipt after matching the source plan, the native root inventory and every input/output byte pin. If an attempt stops before saving any planned asset, the same native command can run again under the same package-root lock. Unreceipted saved assets require a fresh isolated workspace and remain available for diagnosis.

Native compilation precedes the existing content-only cook worker. Its exact output hashes can become the worker's `cook_inputs`; its bundle path becomes the owning source manifest's bundle path. Existing exact provenance, full native dependency graph, definition descriptors, matching base-release inputs, Android cook output and cooked-registry evidence are still required by `cook_package_collection.py`. The compiler receipt is not a substitute for any of those artifacts. Catalog fragment bytes stay original; authenticated package delivery and native activation continue through the existing optional package host, installer and provider.

The compiler pins explicitly referenced native inputs and every external bundle's definition members. The complete transitive native asset closure, bulk companions, dynamic loads, shader coverage and actual cooked imports remain the responsibility of the existing native inventory/registry and package-production contracts. Definition source validation is not visual acceptance, Android load proof, package authentication or owner acceptance.

## Native evidence and collection orchestration continuation

The native receipt exports actual validated bundle objects in the existing packaging descriptor contract, including resolved construction dependencies and separate observed field dependencies. Visual and appearance descriptors read typed identity, wardrobe, privacy, rig, part, bone and morph assertions. Other families use the runtime definition validators and source descriptors. External base bundle and definition paths are resolved through the pinned release inventory. The packaging validator checks observed references for availability, version and package ownership while keeping them outside construction cycle ordering.

After saving, the compiler scans each real `.uasset` and `.umap` under the owning native source root through Unreal's on-disk AssetRegistry. Every package matches a declared original input or a just-produced output. Original bulk sidecars join the same exact ownership check and are carried forward into dependent jobs. `source_asset_graph` contains runtime package edges in `/Game`. The receipt records runtime imports outside `/Game` and editor-only edges in separate audit files. Recovery rechecks the complete package/sidecar coverage and all related hashes. The cooker and native provider continue to require their independent Android inventory and cooked registry.

`Scripts/production/content_validation/scripts/produce_native_collection.py` connects this output to the existing collection cooker in one explicit production invocation. Its three positional paths are the original source recipe, the retained resolved recipe, and the final collection, all beside each other in one evidence directory. `--execute-local` is required to launch native production. Without it, the program describes ordering; neither mode was run in this campaign.

Start from the existing `cook_package_collection.py` recipe. A newly compiled package adds this `definition_compilation` object:

| Field | Required source |
|---|---|
| `plan` | `{path, sha256}` for the immutable authored `noworld.native-definitions/1` source plan. Its package ID/version must match the owning package recipe. |
| `module_manifest`, `module` | `{path, sha256}` for that source project's actual precompiled UnrealEditor manifest and OfflineGame binary. |
| `compile_dependencies` | Optional package IDs already declared in the real package dependency closure and compiled earlier in this same exact source project. Their actual produced source-package pins are added to the retained resolved native plan. |
| `timeout_seconds` | Optional finite positive worker execution bound. |

The package keeps its existing owning `manifest`, actual `provenance`, `dependencies`, `fixture: false` and pinned `evidence_inputs`. Its `cook` retains the exact project, immutable original `cook_inputs`, and the one declared owning root matching the definition plan. Generated `definitions` and `asset_graph` files need not be hand-authored: the bridge publishes them from the real compiler receipt and adds their exact pins. The owning source manifest must already declare the actual planned bundle path. Existing imported maps/meshes/media under the root remain explicit immutable inputs. Separate independently imported roots use their existing ordinary jobs.

The bridge retains the original recipe and authored plan hashes, writes a separate resolved native plan, reuses only complete source-matching receipts, carries shared produced inputs through declared dependencies, and retains exact source descriptors/graphs/imports. It passes the resulting source pins directly to `produce_collection`, the same collection path as the ordinary cooker. Existing matching completed cooks, Paks and whole collections can be reused after their byte evidence is rechecked. A changed input under an already accepted package revision is refused. No accepted output is overwritten.

Native source reuse across separate editor projects must be explicitly hydrated and pinned in each project; the bridge does not silently copy arbitrary source trees. Retained Paks alone are not editable native source assets. Original Asterion provenance and signed delivery authority are still required. New source schemas, asset synthesis/conversion, missing native mechanics, shader coverage, and device-specific format qualification do not become supported merely because a definition can be serialized. A successfully produced collection is not automatically signed, installed, activated or accepted on a device.

## Reusable definition families

New compiled `UOGReusableDefinition` types use the same path without a second class registry. The exact `/Script/OfflineGame.*` class must already exist in the pinned native module, its reflected properties must import, and its own definition/resolved-reference validators and dependency collector must pass. Generic native descriptors retain those actual references and versions. This does not allow content to introduce new C++ behavior into an older APK.

The Domain constructor uses native class `/Script/OfflineGame.OGDomainConceptSynthesisDefinition` with system `domain_concept_synthesis`. Its source-owned envelope, variable input groups, qualification and work grants are ordinary validated native properties. Future constructor content still needs real original source and actual declared envelope/dependency assets; this campaign includes no individual Concept recipe or production fixture. The owning Core operation declares the constructor through its actual required definition reference, so normal collection closure covers it.

## Source API references

The reflection bridge follows Epic's Unreal 5.8 [`FJsonObjectConverter`](https://dev.epicgames.com/documentation/en-us/unreal-engine/API/Runtime/JsonUtilities/FJsonObjectConverter) and [`FPackageName`](https://dev.epicgames.com/documentation/en-us/unreal-engine/API/Runtime/CoreUObject/FPackageName) APIs. Their use here remains source implementation pending the separately authorized compilation and native-production execution.
