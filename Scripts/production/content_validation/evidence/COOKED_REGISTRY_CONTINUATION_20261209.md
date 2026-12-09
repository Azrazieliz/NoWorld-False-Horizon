# Cooked registry and source reconciliation continuation — 2026-12-09

Tested committed source: 87588a547e735d6df5fe5db85840e8b1abbf0212
Tested source tree: 8e02f7fad12be79f52f40383f0cfde02e8e56eec

Recovered the reconciled 80-member archive from the owner's file library. The seven pre-change Python file Git blob identities matched the baseline at e2186873e0a2466a2aed2bbbf3e17f41cedc3738. Reapplied the repository's exact changes locally, retaining original fixture files. All nine changed executable/test Git blob identities independently matched the current source.

| Relative path | Git blob |
|---|---|
| scripts/validate.py | ce98164a9d0fb3b2508c9bbe5350c074c5c450a8 |
| scripts/package_cooked.py | 073a4033dfb468d92a7e47c7bc84c1b61639e637 |
| scripts/cooked_inventory.py | 5bf69d3a9562f32ed50adc5650d900efddeeefe4 |
| scripts/seal_artifact_plan.py | a2c32c080c30e1db7b20230e4d3f58244b1afa3d |
| scripts/source_verify.py | c0e8045a1bdc2aea382b533f673686e4fad9f9aa |
| scripts/native_tests.py | c0656e63abde2c2a50914ec84ac361a7bc3a1cee |
| tests/test_kit.py | ac927f43ce8dd19bb966c81fea6c8e4d544358f5 |
| scripts/cooked_registry_contract.py | b5783c6971ff96390ac861694f51520948ea693d |
| scripts/test_cooked_registry_contract.py | e03bd798bed595a72bdf0cb4b5720b0b25530ec6 |

Executed locally on the exact matched bytes:

- python -B -m unittest discover -s tests -q: 56 tests, OK. Original 54 tests rerun on unchanged archive first, all passed.
- python -B -m unittest discover -s scripts -p test_cooked_registry_contract.py -q: 9 tests, OK.
- Independent character and territory revision comparisons both INDEPENDENT_UPDATE_PLAN_PASS, native_verified=false.
- All seven fixture plans covered by the first suite.
- Native runner: 29 named test commands, DRY_RUN_ONLY, zero native executions.

No Unreal checkout, precompiled editor, hydrated native cooked artifacts or Android toolchain was available. No build, cook, deployment, device operation or final integration authorized or initiated. These are offline synthetic reference-model and byte-evidence checks, not proof of actual native reference admission, dynamic import completeness, authored asset behavior or physical save preservation.
