> **Historical baseline with current reconciliation overlay.** Read `docs/RECONCILIATION_20261209.md` at the kit root (or `RECONCILIATION_20261209.md` in docs) first. Its trusted manifest, lifecycle, revision and provenance instructions supersede all conflicting operations below. The original evidence remains tied to bdfe426b6b8852dbc6dd7ca033cc11f9b501ea12.

# NoWorld: False Horizon — content-only update validation kit

**Source baseline:** `Azrazieliz/NoWorld-False-Horizon`, `work/noworld-architecture-reconciliation-20261209` at `bdfe426b6b8852dbc6dd7ca033cc11f9b501ea12` (read on 2026-12-09). The [December 9 reconciliation](https://github.com/Azrazieliz/NoWorld-False-Horizon/blob/bdfe426b6b8852dbc6dd7ca033cc11f9b501ea12/docs/production/ARCHITECTURAL_RECONCILIATION_20261209.md) is the controlling source interpretation, not a physical acceptance report.

## What this kit is

A standalone, local-first set of validation tools, two-revision synthetic character and territory package fixtures, source-linked contracts, and a native qualification procedure. It uses standard-library Python 3.10+ and requires no network, editor, SDK, or device for its offline tests. No installer is implemented by Python; no receipt is forged and no test fixture is masquerading as a cooked asset. The native integration test is supplied as optional C++ source; it requires a **one-time authorized test build**, not a rebuild for each character or territory revision. The existing native suite can be run on an already compiled test-capable editor.

**Status:** offline regression tests pass. NoWorld native compilation, actual Pak cooking, Android execution, real in-game character/territory admission, owner acceptance, and the complete Asterion pipeline are unverified. No repository write, remote build, or phone operation was performed.

## Run immediately after extracting

From the kit root (Windows `py -3` can replace `python`):

```sh
python -B -m unittest discover -s tests -v
python -B scripts/validate.py fixtures/character_only.json
python -B scripts/validate.py fixtures/territory_only.json
python -B scripts/validate.py fixtures/both_v2.json
python -B scripts/compare_revisions.py fixtures/both_v1.json fixtures/character_v2.json kit:package.orion
python -B scripts/compare_revisions.py fixtures/both_v1.json fixtures/territory_v2.json kit:package.terrace
```

Regenerate deterministic synthetic fixture data if needed: `python -B scripts/generate_fixtures.py`. The `mock_payload.bin` files are intentionally plain text and cannot be mounted. The three native manifest keys in each `manifest.json` are the current branch keys; `definitions.json`, `asset_graph.json`, `asterion_provenance.json` and plan JSON are **kit sidecars**, not engine-native serialized assets or trusted install receipts. Native `.uasset` and `.umap` creation must occur on the actual Unreal host.

## Files and workflow

| Path | Function |
|---|---|
| `docs/CONTRACTS.md` | Exact branch contracts, citations and source gaps |
| `docs/COOK_AND_PACKAGE.md` | Repeatable Android_ASTC cook and independent Pak production procedure |
| `docs/ANDROID_ACCEPTANCE.md` | Explicitly deferred device test sequence and pass criteria, rollback, save and Asterion boundaries |
| `evidence/source_provenance.json` | Pinned Git commit and inspected blob identities |
| `evidence/LOCAL_REPORT.md`, `local_tests.log` | Executed evidence and limitations |
| `fixtures/` | Seven valid combinations, five synthetic revision descriptors, canonical location seed specification |
| `scripts/validate.py` | Manifest, hash, package/bundle/definition closure, native inventory, graph and Asterion provenance preflight |
| `scripts/compare_revisions.py` | Prove planned package independence, stable IDs and exact base release identity |
| `scripts/save_check.py` | Read-only SQLite backup/snapshot/compare and whole-file hash equality |
| `scripts/source_verify.py` | Verify inspected Git objects against a local clone, without writes |
| `scripts/cooked_inventory.py`, `package_cooked.py` | Enumerate explicit cooked payload; dry-run by default; optional authorized local UnrealPak create/list/test |
| `scripts/seal_artifact_plan.py` | Fill real artifact hashes and validate kit plan; no authentication or installation |
| `scripts/native_tests.py` | Dry-run or authorized execution of the actual branch regression suite; missing test evidence fails |
| `scripts/make_native_scenario.py` | Generate isolated real-Pak test inputs from three validated actual artifact plans |
| `native/NoWorldContentUpdateRealPakTests.cpp` | Real native installer/registry/lease/update/rollback test source; no physical streaming claim |
| `native/export_asset_graph.py` | Optional unexecuted Unreal Python graph exporter; requires actual editor and native audit |
| `tests/test_kit.py`, `scripts/lifecycle_model.py` | Offline regression suite and explicitly synthetic SQLite lifecycle reference model |

## Evidence levels — never collapse these

1. Source recovered: pinned file content and branch head confirmed via read-only GitHub connector.
2. Offline validation: supplied fixtures and reference model tested locally.
3. Native tests: run on a matching compiled Unreal host; current state NOT RUN.
4. Real artifact: cook actual Android assets, list/test Pak, and independently verify release build and contents; NOT PRODUCED.
5. Runtime/device: one unchanged APK, actual optional package add/update/rollback, gameplay/streaming, state preservation and restart; NOT RUN.
6. Owner verdict: separate and not inferred.

The kit intentionally fails closed if its stricter portability policy cannot verify an artifact. Its optional namespace, explicit asset inventory, one-shared-dependency integration scenario, and invariant update checks are **test scope**, not newly imposed gameplay/content limits. Larger graphs and richer content may need a corresponding qualification extension. No new Asterion derivative, combat balance rule, world design or gameplay restriction is introduced.


### Cooked registry continuation

For current real-artifact preparation see COOK_AND_PACKAGE.md section F. Run the nine focused offline registry byte-binding regressions separately with `python -B -m unittest discover -s scripts -p test_cooked_registry_contract.py`. They cover exact registry provenance, unsafe paths, absent evidence, mismatched base/artifact digests, case aliases, duplicate registry input and input receipt coverage/size/hash. They are synthetic tests, not native registry parsing results. The historical 54-test suite and its source pin remain preserved; rerun it in the actual checkout. Native runner adds the cooked-registry coverage, published definition consumer and mixed mechanism tests.
