# World gameplay implementation handoff — 11 December 2026

Branch: work/noworld-architecture-reconciliation-20261209.

This handoff covers the strategic assignment, the authorized Living World continuation, and the exploration/ecology and economic/object overflow amendment. It records source implementation and remaining inputs. No tests, test development, static preflight, compilation, build, CI investigation, or device qualification were performed for this assignment. Runtime correctness and native acceptance remain unqualified.

## Shared production path

OGWorldStrategicRuntime.cpp, OGWorldStrategicCommands.cpp, OGWorldStrategicEffects.cpp, and OGWorldLivingExecution.cpp connect the services to the existing WorldStore, simulation clock, Director, native Ruler session, and durable receipts. New execution does not introduce another clock, event queue, Director, or Project system.

Installed definitions supply capabilities, conditions, costs, durations, priorities, outcome rules, and irreversible-loss envelopes. OGStrategicRuleExecution.cpp reads actual canonical state. OGStrategicOutcomeScope.cpp resolves affected owners and nested authored consequences before the existing offline governor authorizes resolution. The runtime commits effects, receipts, pending schedules, and canonical time together; failed effect batches roll back. Actual applied scopes determine cumulative loss charging.

Durable append-order receipt ingestion wakes meaningful autonomous work. Retained source-event anchors and causal application records prevent replay from becoming repeated rewards or self-triggering lifecycle loops. Same-tick transitions use the existing sequenced clock actions.

## Principal source map

Paths are under Source/OfflineGame. This is a map of execution responsibilities, not an exhaustive changed-file inventory.

| Responsibility | Principal source | Implemented execution |
|---|---|---|
| Geography and Reality/local time | Private/World/OGTerritorialGeography.cpp | Authored Locations, Territories, membership, geometry, Reality/time bindings, local-duration projection, and receipt-backed changes. |
| Control and reclamation | Private/World/OGTerritoryControlExecution.cpp | Actual acquisition outcomes, displacement, transfer, neutralization, reinforcement, co-sovereignty, local-calendar reclamation and physical-control settlement. |
| Ruler/Overlord and hierarchy | Private/World/OGSovereigntyExecution.cpp | Separate personal/structural eligibility, direct/delegated scope, superior/subordinate permissions and terms, command closure and title progression. |
| Core lifecycle | Private/World/OGDomainCoreExecution.cpp | Genesis, awakening/evolution, suppression/sealing, isolation/corruption, restoration, damage/capture/destruction and exceptional reconstitution. |
| Concepts and Core fusion | Private/World/OGDomainCoreExecution.cpp | Directional prerequisites, actual inputs/costs, synthesized outcomes, instability, provenance and retained lineage. |
| Reserve and Authority | Private/World/OGDomainCoreExecution.cpp; OGDomainPowerExecution.cpp | Exact local accrual, costs/overdraw, cooldowns, Authority, supported native command powers and capability/stat evidence. |
| Sovereignty acquisition and anchoring | Private/Gacha/OGRulerGachaAccessService.cpp; territory execution | Actual territorial continuity and time-domain qualification, permanent first unlock, one-time authored allocation and manifestation anchoring. |
| Warfare and armies | Private/World/OGMilitaryExecution.cpp; OGMilitaryLogisticsInternal.cpp | Persistent operations/fronts, capability vectors, actual orders/intervention, casualties, attrition, reinforcement, withdrawal, occupation and history. |
| Civilization and development | Private/World/OGCivilizationDevelopment.cpp | Authored strategic population needs, settlement dimensions/specialization, production, development, decline/recovery, revolt and independence outcomes. |
| Projects and facilities | Private/World/OGProjectService.cpp; OGProjectPhasePlan.cpp; OGOperationalFacilities.cpp | Conditional phases, resources, participants, deadlines and interruption; independent receipt-backed facility operation, dependencies, damage, capture, destruction and restoration. |
| Logistics and networks | Private/World/OGLogisticsExecution.cpp | Persistent routes, actual providers/capacity, stock and physical-item custody, local travel, crossings, interception, loss, delivery, rerouting and reinforcement. |
| Dispatch | Private/World/OGDispatchMissionExecution.cpp; OGDispatchAuthored.cpp | Participant availability/capabilities, objective progression, constraints, risk/abort policies, exceptional outcomes, recovery, rewards and reports. |
| Director | Private/World/OGWorldDirectorExecution.cpp | Canonical eligibility, authored selection/scheduling, concurrent persistent progression, bounded authored delays, offline consequences, release and history/report integration. |
| Individual life/relationships | Private/World/OGCharacterWorldLifeExecution.cpp | Modular generation, promotion retaining identity, recruitment/release, incapacity/capture, death/revival, causal relationships and follow-up history. |
| Heroic records | Private/World/OGHeroicPatternExecution.cpp; Private/Gacha/OGHeroicGachaEligibility.cpp | Actual original death and installed Pattern eligibility, retained life/death provenance, and narrow existing-banner eligibility. |
| Individual autonomy | Private/World/OGIndividualAutonomyService.cpp | Opt-in meaningful objectives, known/perceived targets, actual availability/capabilities, real child operations and contextual native interactions, observed results and interruption. |
| Knowledge/language/memory | Private/World/OGCharacterKnowledgeExecution.cpp | Source-backed observation/assertions/beliefs, authored uncertainty/conflict handling, language/channel delivery, semantic memory operations and strict evidence verification. |
| Narrative/quests | Private/Narrative/OGNarrativeService.cpp | Existing narrative Projects execute evidence-based objectives, commands, consequences and timed follow-up through the shared runtime. |
| Exploration/ecology | Private/World/OGWorldExplorationService.cpp; OGWorldExplorationPoint.cpp; OGWorldEcologyRecovery.cpp | Authored survey/traversal/exposure, actual native contact, physical discovery/movement, exact-source extraction/recovery, habitat and donor conditions. |
| Economic/object work | Private/Objects/OGObjectWorkExecution.cpp; OGObjectActionService.cpp; OGMerchantRestock.cpp | Timed crafting/repair/services as existing Projects, real material/resource escrow and tools, authored outcomes/settlement, actual professional offers and supplier shipments. |

Military outcome selection and consequence assessment use the same materialized context, including actual post-casualty presence. Losses can resolve without falsely granting occupation when no surviving presence remains. Later phase admission pays its own costs at its own sequenced boundary.

Physical custody is shared through OGPhysicalItemStack.cpp and existing inventory, storage, equipment, harvest and Project paths. An item retained by active work or shipment cannot also be independently consumed, transferred, equipped, restored, used as another work input, or credited as an available harvest tool. Actual settlement supplies the precise Project or shipment authority. Reservation does not invent unequipping or erase the real effects of equipment that remains worn.

Object-work cancellation and interruption use authored retain/return/forfeit policies. Collection returns only remaining escrow to recorded owners. Consumed material is not recreated. Finished physical goods remain at the Project worksite until an actual owned representative collects them or a real shipment transports them. Merchant replenishment moves finite supplier inventory through actual shipment capacity, time, interception and delivery.

## Native and causal connections

- The existing native Ruler session invokes strategic commands and transactional gameplay actions. Detailed interaction panels are not part of this source delivery.
- Existing interaction hosts execute autonomous contextual actions with actual graph roles, participants, body bindings and completion receipts.
- OGPackagedWorldSubsystem.cpp and OGWorldSimulationReceiver.cpp admit the controlled entity's authored destination package, resolve its unique Location frame, and restore its canonical local position. Ruler and controlled character locations remain distinct.
- Exploration operations retain the exact native handoff cause and pending/blocked/placed state. Missing packages, frames, bodies or adapters produce retained blockers.
- New knowledge-producing receipts carry exact applied fact rows. A declaration of success does not create independent discovery, knowledge, military victory, facility operation, shipment delivery or mission success.
- Domain capability eligibility is protected from recursively satisfying itself through its own projected grants.
- Individual lifecycle rules are idempotent per actual root-causal receipt and individual/pair. A real follow-up deadline produces its own causal receipt; no new autonomous queue or arbitrary loop cap was added.

## Authored inputs still required

These are content responsibilities. The implementation supplies no invented balancing coefficients, prices, casualty rates, travel periods, population values, generic teleportation, or universal natural respawn rules.

1. Geography/membership, World/Reality identities, time mappings/calendars, acquisition predicates and control strengths, sovereign qualification/delegation, Core operations/profiles, Concept/power references, Reserve intervals and fusion rules.
2. Army constitutions and capability axes, military objectives/phases/orders, resource/casualty rules, intervention requirements, occupation/surrender and permitted offline consequences.
3. Civilization dimensions and settlement/population abstractions; needs, specialization, development prerequisites, resource flows, technology/magic, decline/recovery and revolt rules.
4. Project phases, construction/reconstruction recipes, participants/tools/resources, work periods, deadlines and failure rules; independent facilities, dependencies and operating costs.
5. Routes, providers, exact capacity and physical-object loads, location/Reality crossing rules, durations, interceptions, reinforcement cargo and exceptional transportation.
6. Dispatch objectives, participant requirements, risk/abort policies, exceptional events, outcome criteria, actual rewards and recovery periods.
7. Director events, canonical eligibility, priorities, concurrency dependencies, scheduling bounds, release conditions, geopolitical responses, report content and cumulative-loss envelopes.
8. Individual origin/composition/native-binding variants, life/autonomy profiles, causal relationship rules; knowledge observation/belief/language/communication definitions; memory operations; narrative arcs, quests and interaction graphs.
9. Exploration definitions/contact points, hazards, arrivals and discovery evidence; ecology sources with original viability, habitat requirements, real donors and authored recovery/retry duration.
10. Object recipes/service offers, actual counterparties/professional workers, timed outcome alternatives and escrow policy; finite suppliers and transport-backed merchant restock rules. Craft definitions must provide an authored duration or explicitly declare an instantaneous mechanism through bExplicitInstantExecution. Existing Craft content without either needs that authored input. Transport ObjectLoads must agree with the merchant rule's physical load and actual provider capacity.

## Exact external and Extra High handoff

- Independent source review/correction, tests, compilation/build, execution, persistence/reload/offline scenarios, and native/device qualification remain to be performed. No pass status is claimed.
- Detailed UI, reports/presentation, content authoring and secondary integration remain delegated.
- Original World packages must provide authenticated residency mappings, unique authored Location frames, native bodies, interaction graphs and ecology/exploration placements. Source machinery cannot manufacture those assets.
- A controlled pawn owned by a level that must unload requires that content's persistent-body handoff adapter. The receiver records the dependency; it does not pretend an unavailable body arrived.
- Domain powers require supported executable references and real native consumers. Unsupported reference types remain explicit errors; no full combat development was undertaken.
- Recovery/resurrection requires authored restoration of retained native vitality when needed; lifecycle transitions do not supply free healing.
- Heroic acquisition requires published Identity/Version definitions, matching Patterns, access states and exact banner references. Sovereignty/heroic hooks use existing acquisition machinery; general Gacha economics and unrelated character progression remain outside this assignment.
- Asterion internals and artistic production remain outside this assignment.

Continue from the committed branch and these production entrypoints. This is a source implementation handoff, not another architectural reconciliation request.
