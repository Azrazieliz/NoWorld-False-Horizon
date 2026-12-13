# Final Pro campaign: gameplay and continuity implementation checkpoint

## Status and scope

This is the incremental handoff for the gameplay workstream on `work/noworld-complete-runtime-20261212`, continuing aggregate draft PR #92 from `c46c8f6a4872a7916e9aea6db01678d593306012`. The final 41-section campaign, complete final owner clarifications, previous 62- and 36-section assignments and latest preceding handoff remain cumulative authority.

The gameplay workstream has returned its completed objectives for aggregate integration and publication at the root coordinator's request. The coordinator explicitly asked workers to stop starting new objectives within the remaining execution budget. The final coherent substantive checkpoint is `fda1b018`; this handoff update changes no gameplay. The authorized backlog is not declared exhausted. The root handoff must state the actual eventual invocation boundary rather than infer a hidden tool or model limit.

No tests, test development, static preflight, general build, Unreal cook, CI campaign, device deployment or physical qualification were performed by this workstream. Those responsibilities remain with the independent qualification conversations under the assignment. Source implementation does not establish compile acceptance, device execution, visual acceptance or full game completion.

No Luminous-specific completion, individual artistic content campaign, predetermined World/plot/roster, hidden-truth disclosure, owner approval queue, foundational numerical redesign or upstream Asterion/Nexus implementation is included.

## Durable implementation sequence

| Commit | Delivered responsibility |
| --- | --- |
| `2eabdbe6` | Durable budgeted bulk and target-directed acquisition plans through actual gacha execution |
| `10172244` | Grand succession determined by committed native combat contests |
| `767585dc` | Sourced existential destruction, Regression, reincarnation and terminal continuity transitions |
| `160b84c2` | Immutable native encounter history and detached historical/current-evolved team replay |
| `170b5f0f` | Native combat-history selection and executable replay commands |
| `b5d603aa` | Current lawful canonical rematch admission through the real native encounter transaction |
| `a673d294` | Exceptional continuity events connected to existing autonomy and World consequence consumers |
| `1fca0d73` | Native Class/Crown/Grand mandate and actual contest-history interface |
| `9aeb037f` | Exact recovery mechanism bound into real effects; equipped-artifact evidence and ongoing recovery |
| `984bb005` | Resumable historical exercises saved separately from canonical World state |
| `fda1b018` | Actual Grand claim qualification, seat-state and terminal-roster evidence; cumulative gameplay handoff |

Shared `OGGameCoreSubsystem.h/.cpp` changes in the replay checkpoint included the root worker's completed terminal lifecycle declarations/clear path by explicit coordination; the root's dedicated terminal/archive/native-title implementation followed separately. Preserve all root and other worker commits in this aggregate history.

## Acquisition

Primary files:

- `Public/Gacha/OGAcquisitionPlan.h`
- `Private/Gacha/OGAcquisitionPlan.cpp`
- Existing `FOGGachaService` pull implementation and `Private/Runtime/OGGameCoreAcquisitionPlans.cpp`
- Root-authored native acquisition panel consuming these Core wrappers

`FOGAcquisitionPlanRequest` carries an idempotent request identity, actual owner/banner, exact maximum pull count, deterministic seed, explicit resource budgets and optional target Identity, Version, minimum rarity, featured requirement and matching-result count. All target conditions must match the same result. A stopping condition does not alter a draw's probability.

`PreviewPlan`, `StartPlan`, `ReadPlan`, `ListPlans`, `AdvancePlan`, `CancelPlan` and `ResumePlan` use the existing gacha/wallet/receipt machinery. Preview confirms the exact reviewed request and current source. An admitted plan retains the banner's exact exported definition and source/package closure. Source replacement or lost availability stops that plan instead of silently adopting new rates or rules.

Each advance performs one genuine existing draw, with payment, pity/guarantee, acquired independent Manifestation, original receipt and plan cursor committed together. The advancing cursor prevents duplicate spending when an earlier request is repeated. The native panel runs incremental advances, shows actual progress and saved plans, and stops advancing on exit/background; a UI pause does not invent a new gacha state.

Actual states are `active`, `quantity_reached`, `target_reached`, `budget_reached`, `unavailable` and `cancelled`. An unavailable plan may resume only after its original source and prerequisites are valid. A completed stopping condition or cancelled request is not silently rewritten into a larger budget. A further plan requires its own real review.

The existing logical ten-draw floor is applied only when its actual group has been completed. An early target stop cannot claim a floor from unperformed draws. Existing rates, pity, eligibility, territory access, ordinary currency and compatible per-draw tickets retain their existing authority. No arbitrary fixed bulk quantity cap or invented exchange rate was added.

Special selector/multi-result ticket actions retain their existing dedicated service path; they are not reinterpreted as ordinary per-draw budget resources in these plans. Native acquisition reveal/media quality remains subject to its own installed content and physical qualification.

## Death, recovery and incarnation continuity

Primary files:

- `Public/World/OGExistentialContinuity.h`
- `Private/World/OGExistentialContinuity.cpp`
- Existing `OGWorldIndividualDefinitions` and `OGCharacterWorldLifeExecution`
- Root's `OGGameCoreTerminalHistory`, protected archive service and native concluded-World interfaces

`UOGExistentialContinuityDefinition`, system `existential_continuity`, declares source-specific continuation routes and positive terminal evidence. Routes evaluate actual subject state, actually owned items, actually equipped items, or actual related World entities with an explicit subject-reference path. Thus intrinsic properties, artifacts, retained operations and linked agents can participate through their genuine canonical records.

Item evidence contains its actual identity, owner, definition, rank, quality, durability, evolution and history. Equipped-item routes also retain the exact wearer, slot and binding state; equipment and ownership are not interchangeable. Related records retain their real relationship fields. Their containing record identity is exposed separately as `canonical_entity_id` and `canonical_entity_kind`, so an operation's patient or a contract's subordinate is not overwritten.

For a qualified restoration, Regression or reincarnation, `$mechanism` and `fact.mechanism` refer to the same actual selected eligible source. Existing object actions and other authorized effects can consume or use that precise source. `world_state_inputs.existential_continuity.selected_mechanism` retains route identity, source state and qualification evidence. Selection does not spend, heal or create an artifact on its own; actual effects remain responsible for their lawful changes.

The existing lifecycle enum now supports `ExistentialDestroy`, `Regress`, `Reincarnate` and `Terminate`. Exceptional transitions require their continuity law. Regression/reincarnation also require an exact route and actual executable inheritance/reconstitution effects. They retain the same canonical individual identity, create a new incarnation identity, preserve the prior incarnation and its actual state/evidence, and execute the existing native effects. They do not roll back the saved World, reset development by a percentage, erase civilization, guarantee retention or remint a combat reward life.

Physical death remains distinct from ordinary zero-HP incapacity and from exceptional existential destruction. Original-individual restoration remains distinct from a Heroic Record and a newly acquired Manifestation of the same Identity. Recover/restore/new-incarnation transitions require any retained native HP to have been genuinely restored by their effects before availability resumes.

Terminal continuity requires the actual destroyed state, positive source-law evidence and no viable continuation. An absent definition or missing installed recovery rule does not prove terminal destruction. The terminal qualification is checked again after the proposed consequences, so a newly surviving route prevents terminal publication. Current recovery assessment and ongoing recovery have safe player projections without exposing internal route identities or hidden metaphysics.

New lifecycle events are connected to the existing autonomy availability watch and strategic, territory, geography and facility consequence consumers. Existing local clocks, followups, costs, succession/effect execution, reports and transaction boundaries remain authoritative. The character overview now reads actual continuity instead of calling every live-record copy available for deployment.

The root's terminal flow authenticates the local protagonist's exact terminal receipt, settles/releases the runtime, rechecks that conclusion, preserves the database outside rotating snapshots, writes a protected history index, and only then retires the current World. Concluded histories are browsed read-only through the existing audience-scoped Chronicle projection. A terminal subordinate does not itself authorize a new protagonist World.

This is source-driven metaphysical execution. A legitimate restoration still requires an installed, genuinely applicable law, actual qualifying sources and effects capable of completing that restoration. No universal resurrection, recovery time, inheritance percentage, body or resource price was invented.

## Grand competitions and succession

Primary files:

- `Public/Progression/OGGrandCompetition.h`
- `Private/Progression/OGGrandCompetition.cpp`
- `OGNativeEncounterDefinition` Grand reference and source closure
- `OGGameCoreEncounterRecovery` committed opening/completion hook
- `OGNativeRulerCharacter` Classes & Grand panel and Chronicle presentation

`UOGGrandCompetitionDefinition`, system `grand_competition`, attaches a Class-specific contest law to a real native encounter. Its declared competing teams supply their actual leaders as claimants. The opening requires genuine Crown mastery, current individual life, the actual Class predicates, and real pre-opening HP evidence from the native opening receipt. A caller cannot provide a nominal winner or substitute GP comparison for combat.

The contest records immutable opening seat evidence, the source law, each real claimant's Class recognition, expression, life state and canonical qualification inputs. Settlement requires the actual completed native roster. It retains that roster proof, the seat state at settlement and the winning claimant's renewed qualification evidence.

Only a genuinely surviving winning side with its qualified living claimant can produce a new appointment. A changed seat makes the contest superseded instead of overwriting an intervening mandate. A draw, unsupported winning side or no longer qualified claimant makes no new appointment. A victorious incumbent retains the mandate. A new winner vacates and appoints through the existing Class recognition lifecycle inside the native combat transaction. Crown mastery is not erased by a seat change.

Contest records are checked against their exact native opening, source event and transition receipt. The Class service remains the unique-seat authority. Existing voluntary, exceptional and other lawful appointments remain available; the implementation does not impose a universal mandatory battle.

The character panel shows actual recorded Class/Crown mastery, expression and attested personal mandate, then paged genuine contest outcomes. It can return to the exact currently running contest or open that contest's combat history. It filters another Ruler's private history and does not invent challengers, seats, eligibility or playable encounters.

A contest still needs its installed lawful encounter, real participants and Class qualification source. This work does not manually generate a universal roster of challengers or an obligatory tournament schedule.

## Historical replay

Primary files:

- `Public/Combat/OGCombatHistory.h`, `Private/Combat/OGCombatHistory.cpp`
- `Private/Runtime/OGGameCoreHistoricalReplay.cpp`
- `Public/UI/OGNativeCombatHistoryWidget.h`, corresponding implementation
- `OGNativeRulerRecords` and character contest entry points

The actual native opening transaction retains participant and team evidence, pre-opening preparation, native passives, rank evidence, source/package closure and an immutable detached model when supported. Actual terminal completion is attached through its own real receipt and terminal-roster proof. An unsupported replay never blocks or substitutes for the real fight's native execution solely because it cannot be detached.

Historical replay recreates the recorded opening with frozen mechanics. Current-evolved replay uses exactly the original player individuals under current command authority, with their real installed Version, earned skills, equipment, development, vitality and Rank. The historical opposing setup is retained. The candidate is frozen again before publication; canonical callbacks and installed UObject dependencies are not left reachable from the running exercise.

Player commands and opponent actions use the existing shared native validation and combat executor. The native panel provides actual source/ability/target selection, action legality, resources, effects, active/reserve/defeated state, shared tactical opponent steps and real computed exercise outcomes. It does not write canonical vitality, inventory, advancement, rewards, Auto clear evidence or World events.

### Exact currently unsupported replay cases

- The retained detached model is the existing fully settled declarative Turn model. World execution, spatial/physical delivery, fields, canonical Domain state, specialized native mechanisms and external callbacks that cannot be closed into that model are unavailable for historical simulation.
- Duplicate-Identity/exclusivity callback cases rejected by that existing model remain unavailable, even if a real native encounter legitimately admitted those participants.
- Live canonical capability requirements, nonlocal conditions or unsupported effect/passive consumers are not guessed or approximated.
- A current-evolved Version that needs one of those unsupported adapters, incompatible captured/current effect revisions, missing source authority or a no-longer-commandable original individual cannot be substituted with another team member.
- No historical opening is fabricated for fights completed before the new capture path. Older preparation without exact participant-role evidence cannot be used for direct history-based rematch admission.
- A battle that has already completed during opening reactions can retain its authentic history but may lack a supported running detached model.
- Historical replay has native interactive battle controls and computed results; this workstream does not claim a detached physical 3D replay scene, broad physical/spatial simulation coverage or device-qualified combat presentation.

The player sees availability and meaningful effect values. Model diagnostics, content IDs, raw native field paths and debug-number strings are not used as player-facing replay labels.

## Replay interruption and recovery

`FOGHistoricalReplayStorage` saves noncanonical exercise files under `Saved/OfflineGame/HistoricalExercises/<Ruler>/`. These files are distinct from the canonical database, concluded histories, recovery catalog and trusted clear/reward evidence.

An exercise records its exact original battle/opening/completion identities, immutable archive hash, same individual roster and sides, historical/evolved selection, exercise-start chronology, action cursor, frozen authority/model values and native checkpoint. A preceding verified local exercise checkpoint is retained across replacement, and an interrupted/corrupt latest replacement can fall back to it. An unpublished pending file is not resumed as an accepted action.

Core executes a selected command or opponent step on a detached candidate, saves that candidate, then publishes it to the UI. A failed save does not advance the displayed exercise. Closing/backgrounding or canonical runtime release therefore does not require a final canonical write to preserve accepted exercise actions.

Resume rechecks the original real history, owner, participants, sides and chronology before reopening the exercise. A saved evolved team preserves its state at the exercise's start; it is not silently rebuilt from a later current Version. Native history provides continue, completed-outcome review and explicit removal of the local exercise. Removing a local exercise does not delete the original battle or World history.

These local exercise checkpoints are not included in the canonical database backup format. A World imported on another device can retain its real captured battle history while having no local paused-exercise files. Physical interruption/storage-failure qualification remains outstanding.

## Genuine canonical rematches

`UOGCanonicalRematchDefinition`, system `canonical_rematch`, supplies an actual encounter recurrence predicate and exact lawful entry costs. `FOGCanonicalRematchService` reviews the genuine current participants, their real current Identity/Version and availability, the original completed encounter witness, current source law and encounter provenance, and actual entry balances.

The review token covers that current situation. Admission occurs inside the existing native opening transaction before opening reactions. It rechecks the situation, verifies the same actual participants, spends actual costs, and records the causal link between the original battle and new real encounter. Native combat then handles genuine injury, expenditure, death, consequence and applicable rewards through its existing authority and reward ledger. Old victory evidence is not used to mint a second reward life.

The UI distinguishes historical exercise from real rematch, reviews actual entry costs and conditions, starts the real encounter, reconnects actual participant bodies and returns to World presentation. If World presentation is not ready after admission, the real encounter remains saved and the UI offers a further World-entry attempt.

This route requires original individuals who currently exist and can actually participate, the original canonical role evidence, a current legitimate recurrence law and an installed encounter. It does not resurrect unavailable opponents, conjure substitutes, reconstruct lost Worlds, impose a blanket noncanonical classification on genuine temporal phenomena or invent repeatable rewards. Additional temporal/reconstruction mechanisms must first establish their legitimate real participants and causal conditions through the game's existing World mechanics.

## Next substantive work and qualification handoff

The original mandatory backlog remains authoritative. Within this workstream's area, meaningful remaining work includes faithful detached adapters and presentation for currently unsupported physical/World/specialized encounters; broader temporal/reconstruction entry paths once real native mechanics can establish their participants; and any further legitimate continuity mechanisms whose actual sources and shared executors become available. Source-driven encounter, Class and metaphysical laws must be produced and installed through the authorized NoWorld operational/content pipelines, with no fabricated individual content or invented foundational values.

Independent Extra High/Dot qualification should exercise transaction failure/retry, interrupted acquisition, source changes, budget and floor/target stopping boundaries; native competition opening/terminal/instant-terminal cases and intervening seat changes; causal death versus incapacity and original restoration versus new Manifestation; surviving-route/terminal rejection and incarnation effects; historical isolation and same-team evolution; saved-exercise interruption/fallback; genuine rematch costs/receipts/recovery; and actual native UI/build/device behavior. This is a responsibility handoff, not a claim that those checks have run.

The root implementation owns terminal archive/new-World UI, acquisition presentation, opening/narrative and aggregate publication. Other workers own operational Asterion authoring and native World/motion/production work. Preserve their concurrent paths and use their exact handoffs for those claims.
