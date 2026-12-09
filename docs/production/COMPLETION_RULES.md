# NoWorld — evidence and implementation status

Current authority: [project README](../../README.md), [7★ canon](NOWORLD_7STAR_AUTHORITY.md), and [architectural reconciliation](ARCHITECTURAL_RECONCILIATION_20261209.md). The former Gate organization is retired. No separate Gate authority, owning-Gate approval or Gate assignment is required to implement the game. Do not narrow the approved game to the historic milestone register.

## Distinguish evidence levels

- Source present: code/assets/definitions exist; not a claim of integration.
- Source implemented or source linked: specific behavior and actual source paths/commit identified; native execution may still be unverified.
- Native compiled: actual toolchain/build output at the exact source revision.
- Runtime verified: a named test or observed execution actually ran; this establishes only its tested behavior.
- Android packaged and delivered: actual signed, usable APK exists and was handed to the owner, with revision and artifact identity.
- Device verified: actual physical target execution with observed results.
- Owner accepted: explicit owner verdict on real gameplay tested on their phone.
- Blocked/open: concrete unmet requirement, affected ownership and required correction.

Preserve original approved requirements, genuine design decisions, and original evidence. Never fabricate source, animation contacts, acceptance, build delivery or device results. The owner previously tested Foundation; subsequent integrated gameplay was not tested by the owner because the usable application was not delivered.

## Historic evidence integrity

`ACCEPTANCE_LEDGER.json`, `ADVANCEMENT_PROGRESS.json`, archived issue IDs and the existing verification scripts retain original records. Their historic Gate-qualified IDs, evidence formats, hashes and prior acceptance requirements remain interpretable as provenance. The existing CI checks validate that historic record, not a current approval process or an exhaustive definition of the game. Do not promote legacy statuses or create artificial Gate approvals. Record current implementation against actual system ownership, approved requirements, exact source revision and evidence in the reconciliation register.

## Frozen Gate 10 exact reference hashes (SHA256)

Supplied original `Gate10_FINAL_Gate00_Handoff_2026-10-13.zip` SHA256: `b92074ca762d4db3228ef237747e664ea3abc9c2da48941a20716ae84c2e7f49`. The references below are **visual targets only**, never screenshots pasted as interactive game UI.

- Opening direction 04 `variants/04_vacant_throne.png`: `63b824ccb8740983961d79f59bb7809fa1565ad8e22b0f7d9f4ffaa273594d71`.
- World HUD `01_FROZEN/WorldHUD/world_hud_freeze.png`: `6d7691507ce3792e8e75289496d20c946c148ee83a188d720960a876bab2616e`.
- Ruler Home `01_FROZEN/RulerHome/approved_visual.png`: `ad44793fbb1e9edcc09a03249cc213b3d9c6df000957dbdb2388754c3ecc4d1e`.
- Records `01_FROZEN/Records/approved_visual_with_placeholder_text.png`: `4fb28851a622ad8cad93f63232cfa9c43b41dbcfb49bae2f80edf95ad783115b` (displayed content is NOT canonical).
- Gacha `01_FROZEN/Gacha/user_approved_reference.png`: `a8978a82348d9c719d2bde754564bded7959b38fc6ba6226c3b8507881baeeb6`.
- Territory `noctis_basin_astral_territory_map.png`: `68b49c6ff05b489c668420dda2121ff0c46531ecb4883e7102010b5c12b4ada2`.
- Territory `gothic_territory_map_of_astral_prime.png`: `ab30192affaac97b3684303b14fedb3352dfcc0be032acf758c7c7080ae4e0bd`.
- Territory `gothic_celestial_territory_map.png`: `8b6a669b64f89f8f94b103571d1ac01a712161bfd241a02c0572abfe0d8eaf8a`.

User supersedes older documentation that proposed **character chips**: no chips; a repeat acquisition represents an independently owned Manifestation. Keep frozen Identity/Version/Manifestation, Privacy rendering vs actual state, six thin-line rarity frames and character-specific Absolute. **Sword/melee** is the required World combat visual, never firearm character default. Gate09 actual sword animations/rig, Gate01 authentic character visuals, Gate02 world, Gate07 item equip, Gate11 provenance, Gate10 visual targets, Gate12 runtime integration remain distinct. Foundation frozen, PR#16 unmerged.

## Historical status at the former production checkpoint

Full game release: BLOCKED. Gate10 art-direction match: BLOCKED. Gate12 native Ruler/World round-trip: RUNTIME_VERIFIED, not final visual. Gate12 isolated genuine 45-piece Luminous viewer: RUNTIME_VERIFIED, not accepted P0 fidelity. Android: not newly cooked or installed (explicit stop). These are archived status descriptions, not present-day authority or an acceptance certificate.
