# Native resource shipments — 2026-12-12

## Real command path

The Territory Logistics section now contains a reusable native resource-shipment composer. It sends `EOGWorldStrategicAction::StartShipment` through `UOGGameCoreSubsystem::ExecuteWorldStrategicCommand`, using the existing canonical clock, strategic transaction, logistics custody, departure and receipt machinery.

No route, resource, transport capability, provider, territory or outcome is invented. The composer creates only the local draft until a reviewed shipment is confirmed. It does not update balances, escrow, provider reservations, time or shipment status itself.

## Implemented source

| Source | Responsibility |
| --- | --- |
| `Public/UI/OGNativeLogisticsWidget.h` and `Private/UI/OGNativeLogisticsWidget.cpp` | Reusable native input, context lifecycle, exact quantities, connected route selection, review, command and owned shipment history |
| `Public/World/OGLogisticsManagement.h` | Read-only commodity shipment review and owned shipment projection |
| `Private/World/OGLogisticsExecution.cpp` | Review beside the existing stockpile, route geometry, load, provider-capacity and reservation helpers |
| `Private/Runtime/OGWorldStrategicCommands.cpp` | Optional fresh `logistics_review_witness` check after the clock pump and before the original command transaction |
| `UI/OGGate12NativeRulerWidget.h` and `Private/UI/OGNativeRulerTerritory.cpp` | One cached native panel, current holding binding and canonical-context cleanup |

The existing source-stockpile-authority block was extracted into `RequireSourceStockpile` and reused by both review and `StartShipment`. Its original controlled/delegated source rules are preserved. The existing route preflight was split into the same geometry/context preparation and the existing final authored predicate call. The actual departure still uses both in its original transaction.

## Native composition

The player chooses a real capability provider, source stockpile, destination stockpile, ordered route chain and positive whole resource amounts. Current native provider choices include the Ruler, available roster Manifestations and led-faction armies. Sources include the Ruler's inventory, the selected controlled holding/Core stockpiles and applicable completed/failed/cancelled local Project stockpiles. Destinations include the Ruler's inventory and current owned holding/Core stockpiles.

These are native discovery/selection choices; they do not narrow the existing general logistics service's broader ownership/delegation contracts. The service rechecks authority when the actual command executes.

Route selection uses actual owned records whose endpoints are known through current owned holdings or the existing located-or-better knowledge evidence. The first leg starts within the selected holding's actual control/membership context. Each additional leg starts at the preceding destination. Duplicate route IDs are excluded, matching the existing command's directed-path contract. Removing a leg edits only the draft.

Cargo fields come from the first route's actual transport definition load mapping. Input uses an exact integer parser rather than a floating-point spinner. Multiple resources are supported. Each field shows the selected source's actual balance. There is no default cargo grant, automatic stock manufacture or arbitrary maximum shipment size beyond the original persistent resource and exact-capacity representations.

## What the review proves

`ReviewResourceShipment` requires stable current canonical reads and uses the existing helpers to inspect:

- The exact owner, provider, source and destination identities and revisions.
- Original source-stockpile authority and physical endpoint connection.
- An existing continuous directed route chain and the actual admitted transport provenance for each leg.
- Exact normalized cargo amounts and the source's actual balances.
- Authored resource load, route allocation and the provider's actual capacity.
- The first departure's currently available route/provider reservation pool.
- The first leg's aggregated departure charges and the Ruler's remaining balance after cargo when both debits use the same wallet.
- Current per-leg known risk and later-leg authored departure charges, clearly presented as conditional.

The review never reserves capacity, consumes cargo, creates a shipment entity or advances time. Its private witness binds the selected participants, routes, source provenance, relevant revisions, exact loads and current displayed resource/availability state. It is a stale-review check, not an execution grant.

## Final eligibility and later legs

The original departure predicate can inspect the newly created shipment as its subject. A read-only native review cannot fabricate that entity. Consequently, the review's request-availability flag verifies existing authority, custody, physical connection, resources and current first-leg capacity; it does not claim that every subject-dependent authored condition has already passed. The native review explicitly says that actual departure conditions are checked when the shipment is sent.

The original `StartShipment` transaction creates the real custody entity, checks the authored requirements against that actual subject, debits the real source cargo and first departure resources, reserves the real capacity and appends the departure evidence. Failure rolls back that command. The new native code does not replace those mechanics or reinterpret their predicates.

Later route costs and capacity are evaluated when each leg is reached. The current review shows their authored plans without promising that the connection, provider, resources, risk or outcome will remain unchanged. No invented aggregate travel coefficient, default speed, future success probability or guaranteed arrival estimate is introduced. Existing local/canonical duration semantics remain with the logistics service.

Confirmation reads the review again. If its witness changed, the panel presents a new review rather than sending the old draft. The strategic command repeats the witness check after the Core clock pump, closing the native-review/command boundary. The original command fingerprint and receipt replay path remain authoritative for idempotence.

## Shipment history and lifecycle

The panel pages through actual owner-related `logistics.departed` ledger entries and then reads only shipments whose saved owner is the current Ruler. Status and remaining cargo come from the shipment's stored state. The page size is a per-view bound, not a total-history cap. Unknown location names remain unavailable; the panel does not query undiscovered geographic truth to fill them in.

The native panel is cached across ordinary parent page reconstruction so a local draft can survive that presentation change. Reviewed confirmation state clears on native destruction, participant/source/cargo/path changes and explicit refresh. Canonical runtime release, owner changes and holding/context changes clear the full local context. Every action resolves the current session, owner, holding, destination and open store again before dispatch.

## Remaining boundaries

This connected native composer covers commodity resource shipments over existing owned routes. Native route authoring, foreign/contracted provider selection, physical-item quantity/custody selection, whole-army deployment/reinforcement, rerouting and resumed shipment-order forms remain substantive interface work. Their existing canonical services are preserved. The panel does not claim to implement those forms through a resource-only review.

Military operation and army-constitution command composition remains separate. Current native military inspection still uses real faction armies, normalized capabilities and known fronts. The Domain Concept-construction backend also requires explicit actual inputs; its generic Core-operation button cannot substitute for a complete native synthesis editor.

This document records a connected native source path. It makes no claim of an Unreal build, Android device run, final visual acceptance, loaded transport media or complete strategic-interface coverage. Qualification belongs to the separate review/build workstream.
