# Native Territory and Domain interface — 2026-12-12

## Purpose and authority

This source slice connects the Territory destination to the game's existing sovereignty, Domain, Project, Dispatch, diplomacy, military and logistics records. It implements reusable native presentation and commands, without introducing an individual World, character, Core profile, Concept, army, transport asset or illustrative map.

It follows the cumulative implementation assignment's strategic runtime and Territory-interface responsibilities, the complementary native-experience directive, the corrected owner direction, `TUNING_UI_FREEZE.md`, and the retained original v040 AQ/AW decisions. Territory is actual sovereign space; a Domain is its metaphysical structure, maintained by its heart. Broken hearts, intact capture, displaced claims and historical inheritance remain distinct. No fixed Domain-count gate or new universal sovereignty ladder is introduced.

## Native destination and contextual sections

`OGNativeRulerTerritory.cpp` replaces the previous inline Territory builder. The five primary destinations are unchanged. Territory opens with the actual explored route, native pan/zoom controls and a player-position marker. Viewport pan and zoom survive ordinary page rebuilding. Holding search edits only the holding rows, preserving the text field's input state.

The holding list contains the session's current controlled, effective and displaced claims. Expired/lost claims are excluded from this owned-management view, because their records must not expose a subsequent sovereign's current Domain. The list supports actual Main Territory selection, a Domain/Core filter, current control and contestation labels, and stable entity selection. The Main Territory shortcut selects its context; it does not teleport the player or invent geographic coordinates.

The selected holding supplies these native sections:

| Section | Current connected source |
| --- | --- |
| Territory | Owned claim state, actual population where control remains, Main Territory designation and reviewed designation change |
| Domain / Core | Owned manageable hearts, Domain state, durability, stored Reserve/debt, Conditions, Concepts, retained lineage, actual operations, ordered Concept construction and eligible crystallization |
| Projects | Existing owned Project order, phase, role assignment and reviewed issue interface |
| Dispatch | Existing Gathering/Dispatch planning, party preview, orders and command interface |
| Armies / War | Actual led-faction armies at the holding, normalized capabilities, involved wars and known fronts |
| Logistics | Actual owned routes, transport capability/capacity/state, plus the reviewed native resource-shipment composer and owned shipment history described in `NATIVE_RESOURCE_SHIPMENTS_20261212.md` |
| Relations | Existing known-contact diplomacy and reviewed treaty/faction command interface |

Military information does not substitute cached aggregate power for normalized capabilities. Foreign fronts and route endpoints need the existing location-knowledge service's located-or-better evidence before a location name is shown. Owned metadata and admitted UI labels are used for names; unknown names receive plain descriptive labels, not generated lore or internal IDs.

## Domain inspection and review

`FOGDomainManagement` is a narrow read-only adapter beside the existing Domain execution helpers in `OGDomainCoreExecution.cpp`. Its public structures are in `World/OGDomainManagement.h`.

Inspection requires stable game-thread canonical reads, the current admitted Core profile, native source provenance and actual management Authority. A broken heart may be inspected through secured control of its holding even though breaking correctly clears the heart's controller. Inspection reads the actual Core, Domain, reserve balance and debt, retained Concepts and authored operations. It does not accrue Reserve, credit resources, run autonomous actions, advance local time, mutate a Project or write a receipt.

An operation review contains its exact actor/Core/target/operation identities, current fixed authored costs and balances, stored Reserve/debt, authored overdraw consequences and durability changes. Structural blockers include lifecycle, control, local recovery, awakening state, actor resources, target existence and exceptional reconstitution Project conditions. The review's request-availability flag is not an execution grant. Final authored eligibility, Reserve settlement and mechanical consequences remain in the existing Domain command transaction.

The native panel shows actual recorded Concepts and retained inherited history. Its dedicated Concept composer reads the selected operation's actual constructor and lets the player add, remove and reorder active owned Concepts in its source-defined groups. The groups' count limits, allowed inputs, contribution families, grade-source position and explicit input fate remain source-owned. No fixed catalogue of named combinations or grade/power formula is added.

The composer verifies current effective-controller/sovereign Domain authority before disclosing its source choices. Qualified review comes from `FOGDomainConceptSynthesisService::Review`, paired with the existing operation cost projection by `FOGDomainConstructionManagement`. It shows actual admitted result mechanics and grade alongside actor resources, Reserve/debt and durability consequences. Hidden eligibility JSON, private qualification evidence and internal source identifiers are not displayed. Missing real names or descriptions remain explicitly unavailable. See `NATIVE_DOMAIN_CONCEPT_COMPOSER_20261212.md` for display addresses and lifecycle details.

Optional targets are limited to the Ruler, selected owned holding/location, presently available roster Manifestations and completed owned local Projects. The recovery path selects a real completed local Project; it cannot conjure one or treat ordinary repair as lost-heart reconstitution. Targets are re-read by the review and the actual command.

Crystallization candidates are shown only after the actual genesis service evaluates them as currently available for the controlled holding. Merely installing a future profile does not disclose its title or requirements. Crystallization creates the existing dormant Core; awakening stays separate. A missing source keeps saved history intact and leaves management unavailable.

## Mutation ownership and lifecycle

All changes use `UOGGameCoreSubsystem::ExecuteWorldStrategicCommand` and the existing strategic runtime:

| Native action | Existing command |
| --- | --- |
| Make Main Territory | `SetMainTerritory` |
| Crystallize an eligible Core | `CrystallizeCore` |
| Apply a current Core operation | `CoreOperation` |
| Construct from ordered actual Concepts | `CoreOperation` with explicit `concept_inputs`, delegating to the existing constructor transaction |

The interface captures a fresh request identity for a reviewed action. Confirming re-reads the current review, compares its private staleness witness and asks for a renewed review when the visible resources, identity, source or relevant state changed. The `management_review_witness` payload is checked again inside the strategic runtime after the Core subsystem's clock pump and before the Domain command's transaction. Existing callers without a management-review payload keep the established command contract and receipt replay behavior. The witness is a stale-review check, never authorization or gameplay authority.

Explicit Concept inputs use a separate `construction_review_witness`, preserving the generic operation guard. The persistent request ID is bound to the reviewed ordered inputs, actual recipe and current cost/source state. The same canonical command rechecks this evidence after the clock pump and invokes the real paid construction service. The UI acknowledges the exact saved operation/proof join and retains an unresolved submitted command for recovery/replay with its original request identity. A failure to display an already saved result cannot silently cause another payment request.

Actual command receipt success is reported separately from projection-refresh failure: a committed change remains saved even if the native panel subsequently needs a refresh. Command failures retain detailed diagnostics in logging and show player-facing guidance.

Pending reviews clear on holding/Core/target/section changes, explicit refresh, destination departure, owner changes, canonical runtime release and widget destruction. The Concept editor can retain its local ordered draft during an ordinary same-context page reconstruction; an unresolved submitted intent keeps its original identity until checked or replayed. A different owner/Core/target/operation or canonical release clears that editor context. Re-entrant submission and stale child-button generations are guarded. Callback continuations verify the current UI context and WorldStore before applying feedback or selections.

## Explicit remaining implementation boundaries

The current map draws actual traversal and the current native Pawn's local position. The canonical general-purpose Location record has no universal cross-World geographic coordinate contract. This slice does not implement terrain tiles, discovered geographic polygon layers, a complete dimensional atlas, cross-Reality projection, military route drawing or fabricated locations. A Pawn without a traversal provider can contribute its actual position but does not receive an invented trail.

Armies/War currently inspects owned state. Logistics now includes actual reviewed resource-shipment composition over existing owned routes. Complete native army constitution, front creation, tactical orders, physical-item/military shipment composition, rerouting and route authoring remain substantive interface work. The existing generic strategic command services are preserved. Sovereign hierarchy, learned Grand-seat competition and richer strategic knowledge interfaces are also not claimed complete by this panel.

The existing Project, Dispatch and Relations interfaces are reused rather than duplicated. Their inherited presentation and any remaining workflow limitations are not erased by placing them in contextual sections.

This document records implemented source contracts. It does not assert an Unreal build, Android device execution, screenshot acceptance, installed-media completeness, performance qualification or the completion of every Territory-interface responsibility.
