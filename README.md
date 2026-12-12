# NoWorld: False Horizon — current project authority

NoWorld is the full offline Unreal game for **Android**, with Samsung Galaxy S26 Ultra as the owner's physical target. Windows is native development, import, compilation and packaging infrastructure, not a second release product. The existing game and approved design are continued; this is neither a vertical slice nor a replacement project.

**Current condition:** architectural reconciliation remains open. Foundation has historical owner test evidence; later integrated gameplay has not been owner-tested because a usable application was not delivered. Source implementation, native compilation, installation, device execution and owner acceptance are distinct.

## Canon and continuation

The current aggregate implementation continues on work/noworld-complete-runtime-20261212 and draft PR #92. Read the [complete final owner clarifications](docs/production/FINAL_OWNER_DESIGN_CLARIFICATIONS_20261212.md), [41-section final Pro campaign](docs/production/PRO_CAMPAIGN_04_FINAL_COMPLETE_IMPLEMENTATION_20261212.md), and [Campaign 04 implementation handoff](docs/production/PRO_CAMPAIGN_04_IMPLEMENTATION_HANDOFF_20261212.md). The complete 62-section and 36-section assignments remain cumulative. The design questionnaire is concluded; current owner decisions supersede conflicting historical requirements and campaign-specific restrictions.

1. Read the [current architectural reconciliation](docs/production/ARCHITECTURAL_RECONCILIATION_20261209.md), including the exact recorded changes, open dependencies and closure conditions.
2. **7★:** [whole-game authority](docs/production/NOWORLD_7STAR_AUTHORITY.md), all ten original v0.40 source segments, [v0.41 amendment](docs/MATURE_CONTENT_V041_PRODUCTION_FREEZE.md), dedicated system/freeze/migration/tuning contracts, and subsequent explicit owner decisions. Latest owner decisions resolve contradictions. Historical 36 milestones and 111 tasks are evidence, not the complete requirement set.
3. **6★:** [historical advancement](docs/production/ADVANCEMENT_PROGRESS.json), [historical acceptance evidence](docs/production/ACCEPTANCE_LEDGER.json), and the current reconciliation record. Never convert an old label, source change, fixture or test into gameplay acceptance.
4. **5★:** [reusable production adapters](docs/production/CONTENT_BINDING_5STAR.md), existing authored sources and shared motion library. Asterion is the primary creation pipeline; preserve appropriate Unreal, Blender and Koikatsu adapters.
5. [Repository/source map](docs/production/REPO_EXECUTION_MAP.md), [continuation instructions](AGENTS.md), [evidence discipline](docs/production/COMPLETION_RULES.md).

The aggregate branch targets work/noworld-architecture-reconciliation-20261209; resolve the actual aggregate HEAD before each source change. The preceding integration is integration/noworld-continuation-20261201 at 9874b19a9ce759f7f4d8e25c0b9e4129391ac4e5. Do not reset to an older checkpoint, merge the draft without explicit authorization, or delete historical work. Prior Gate branches, issues, task IDs and source paths are provenance, not development organizations.

## Architectural ownership

| Domain | Runtime/source ownership |
| --- | --- |
| Canonical state and recovery | Persistence, Runtime, Events, Core, deterministic Random; one SQLite WorldStore and authoritative journal/clock |
| Character and development | Characters, Progression, Skills, World character state, owned Manifestations, anatomy/capabilities and authored Version/mechanical definitions |
| Mechanical execution | Combat, Effects, Rules, Skills, Math; shared definitions, exact mechanism admission, family state, contacts, combat/interaction executors |
| World and simulation | World, Runtime; independently admitted Worlds, regions, terrain, simulation, traversal, population and ecology |
| Sovereignty and strategy | World; territory, domain, reality graph, civilization, logistics, diplomacy, war, projects and dispatch |
| Acquisition and economy | Gacha, Objects, World inventory/equipment/storage and owned Manifestation services |
| Interaction, knowledge and narrative | Interaction, Narrative, World; causal state, approved systemic interactions, dialogue, records, languages and knowledge |
| Presentation and input | UI, Animation, Runtime, native rendering/audio; projections and commands over canonical gameplay, not separate gameplay authorities |
| Content admission and production | Content, Runtime package manager/host, ContentFactory and reusable adapters; independently versioned definitions and assets |

These are collaborating responsibilities, not separate Gates or prescribed delivery batches. Keep Ruler and World modes on the same persistent state. Preserve full creative scope, including the mature-content pillar, and the original approved mechanics. Do not invent restrictions, substitute assets, narrow the game, or change numerical rules without owner discussion.

Luminous is independent authored content, not the foundation. The historical First World is optional; its artistic result need not be retained in the eventual product. The application must eventually be able to start, load saves, execute generic gameplay and admit valid content without either. Source configuration now selects the neutral engine Entry map, and package-native World entry, independent ecology, shared combat mechanisms and registry-based appearance are implemented in source. Native startup, transitive asset cooking, independent package qualification and legacy presentation/ownership audit remain open; see the reconciliation record.

## Content and delivery

Asterion Checkpoint 19 defines the knowledge/executable architecture; NoWorld retains canonical identity, Manifestations, WorldStore, mechanics, transactions and gameplay authority. Asterion outputs are versioned/provenanced authored definitions, assets or computational content transformed through appropriate adapters. Runtime content admission, native assets, authenticated dependency closure and unload/recovery are distinct from creation. The working source now includes full indexed pak collision checks, dependent-first deactivation, verified storage operations, interrupted relocation recovery and exact retained revision selection. Actual native package cooking, Android execution and compatibility/rollback qualification remain outstanding. Content using supported existing contracts must not require rebuilding the APK merely to add a character, World or territory. Native runtime code/ABI changes can require a new application release. No external Asterion acquisition or model training is a runtime prerequisite.

Keep authored assets, native rigs, verified motion sources, Git LFS, source provenance and protected local workspaces. The original PC inventory is historical, not permission to overwrite the workspace. Native package construction/cooking and Android signing require a suitable authorized Unreal/Android host. [Packaging script](Scripts/android_unreal_package.ps1) and existing technical checks are reusable. Preserve signing continuity, saves and application identity; use an isolated native checkout and explicit authorized compile, cook, sign, artifact delivery, actual device execution and owner review. No build, deployment or installation is authorized by reconciliation alone.

## Current evidence

The [2026-12-11 gameplay execution handoff](docs/production/GAMEPLAY_EXECUTION_IMPLEMENTATION_HANDOFF_20261211.md) records the subsequent reusable character, progression, mechanics, combat, acquisition and physical-continuity source implementation, its GitHub checkpoints and precise remaining runtime/content/qualification responsibilities. Its latest source continuation adds independently retained physical projectiles and recovery, compound field geometry/interception, synthesized passives and same-ItemId equipment model development. The systems-only owner amendment in `AGENTS.md` governs this continuation. Source checkpoints do not establish compilation, device qualification or completion of the full gameplay backlog. The subsequent 2026-12-12 continuation adds World status clock isolation, full-snapshot reauthored effect movement, higher-Authority cleansing, exact historical effect application sources and periodic detonation; the latest native checkpoint codec is version 23.

The [reconciliation record](docs/production/ARCHITECTURAL_RECONCILIATION_20261209.md) is the live source-level implementation and dependency register. Record exact commits and what was actually inspected, changed and executed. Update evidence when a system changes; do not make a new completion claim from code or documentation alone.

The original 3,222-entry shared animation catalog was recovered from the protected PC on 2026-11-01 ([ce190e87](https://github.com/Azrazieliz/NoWorld-False-Horizon/commit/ce190e87b7c9e5d9e7291c253fc975ca95631ab5)); 937 combat entries lacked authored contact markers. Legacy approval booleans were removed, not replaced with fictional owner decisions. Preserve the reusable assets and actual contact/rig/semantic provenance.
