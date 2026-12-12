# Native Records and evidence — 2026-12-12

## Connected responsibilities

This source slice addresses the cumulative native Records responsibility: separate Reports, Chronicle, Codex and Intelligence views; useful search and filters; real history continuation; readable uncertainty; source navigation; and relevant actions. It changes reusable native presentation and read adapters. It does not author an individual narrative, reveal concealed facts or replace the existing narrative runtime.

The four-part Records hub remains. Codex and the existing quest/dialogue journal retain their established services. The new native implementation replaces the raw Chronicle event-type/world-tick loop and the raw Intelligence fact-key loop in `OGGate12NativeRulerWidget.cpp`.

## Source files

| Source | Responsibility |
| --- | --- |
| `Public/UI/OGNativeRecordsPresentation.h` and `Private/UI/OGNativeRecordsPresentation.cpp` | Stable, owner-scoped Chronicle and verified KnowledgeFact projection; source event visibility; category/label and safe text adapters |
| `Private/UI/OGNativeRulerRecords.cpp` | Native filters, search, cursor navigation, detail/source views, report acknowledgement and owned-context navigation |
| `Public/UI/OGGate12NativeRulerWidget.h` and corresponding implementation | Records state, native callbacks, lifecycle cleanup and destination routing |
| `Private/Narrative/OGNarrativeChronicle.h` and implementation | One shared saved-memory receipt summary used by both the existing journal and general Chronicle |
| `UI/OGReportPresentation` | Shared safe knowledge text, existing report evidence/deadline logic and published report-category fallback labels |
| `Persistence/OGKnowledgeFactPage`, `IOGWorldStore::ListKnowledgeFactsPage` and SQLite implementation | Exact stored key continuation for current owner knowledge, with original fact decoding and historical alias checks |
| `Database/Migrations/0022_knowledge_owner_continuation.sql` | Read indexes for owner/update ordering and owner/subject name lookup; no fact or receipt rewrite |

## Chronicle continuation

The native Chronicle reads the existing `ListWorldEventsPage` descending `(world_tick,event_id)` cursor. It is not limited to the session's 25 recent summary rows. Each interaction scans a bounded batch of 128 ledger rows and presents up to 24 matching entries. The work budget is not a history horizon: an empty filtered batch keeps its actual continuation cursor, and the interface explicitly offers to continue searching older history.

The cursor stops at the last displayed matching row when a further matching row exists within the batch; otherwise it resumes after the scanned batch. Newer-page navigation retains previous cursor positions, and the player can return to the newest history. Category or search changes restart at the newest page. A backend cursor that does not move backwards is rejected. No query silently changes to an unrestricted global event scan.

Chronicle entries must be marked Chronicle-eligible, belong to the current Ruler as primary or related participant, and fall at or before the actual current canonical time. Source event navigation rechecks the same conditions. The current projection presents explicit personal receipt summaries only when the Ruler is the primary subject; a related-entity reference does not grant an unrestricted view of another participant's payload.

Source-defined narrative summaries use the existing saved-receipt interpretation. The shared helper accepts the established narrative receipt schemas and action kinds, and renders only the saved display name, decision text, outcome summary and retained branch-change acknowledgement. It does not consult the current narrative graph for future choices or outcomes.

## Intelligence as knowledge and belief

Intelligence reads only the Ruler's KnowledgeFacts and verifies each fact's existing evidence chain at the actual observation tick. Future learned/updated records are excluded. Confirmed, estimated, rumored, contradicted and outdated states remain separate. Confidence is displayed as the recorded belief confidence, with an explicit explanation that this is not certainty about the World.

The interface reads the belief's own permitted textual summary. It never substitutes current authoritative subject state for a belief, never marks a rumor as confirmed, and never prints raw `ValueJson`. Subject/source names come from confirmed, evidence-verified name facts rather than unrestricted entity-state reads. Unknown source identities stay unknown.

A source-event ID alone does not grant visibility. The source must exist in the Ruler's accessible Chronicle, precede the fact's update, and satisfy current time/ownership checks before the source button is offered. Opening the source re-reads those conditions.

The native list filters by meaningful gameplay family, belief state and the actual player-facing title/body/subject/source. `ListKnowledgeFactsPage` decodes up to 128 current owned rows from SQLite for each interaction and the view emits up to 24 matches. One additional ordering key confirms whether more rows exist. The keyset order is update tick descending, then exact UTF-8 fact spelling and stored subject identity ascending. The cursor and record selection preserve that spelling independently of `FName` display casing. Empty filtered batches retain continuation, so searching can reach older matching knowledge without a fixed history cap.

Each selected row is decoded through the original exact fact reader while the ordering SELECT retains its SQLite read snapshot. The existing `FName` identity resolver rejects ambiguous historical aliases, including an alias that lies on another page. Native evidence verification and per-page canonical read stamps remain mandatory. Only name facts for subjects and sources in the current page are looked up, using the same evidence checks; the latest confirmed usable name wins with an explicit lexical tie-break. Chronicle and single-source-event projection use this targeted lookup too.

Migration 0022 adds the owner/update and owner/subject read indexes without changing knowledge or receipts. Store adapters without this paging implementation return an explicit unavailable result rather than silently materializing all facts. Page continuation reads current knowledge, not a long-lived historical snapshot: a belief updated ahead of an existing cursor appears again when the player refreshes the newest page. Query filters, owner/section changes and refresh reset continuation. SQL row batches do not impose a knowledge limit, and they are not a measured wall-time guarantee: evidence resolution and aliases for an individual subject can still require additional work. Reports retain their existing owner-list API.

## Reports and real actions

Reports use the existing `FOGReportPresentation` owner, causal source, acknowledgement and evidence checks. The list supports summary search, gameplay category, urgent/unread/read filters, priority ordering and incremental display. Expanded reports use the same verified analysis as the existing report system. A current reclamation deadline is presented as an open reclamation window with a route to the actual holding, not an invented civil calendar date.

Mark-as-read uses the existing `AcknowledgeOwnedReport` service. When that service reports a projection error after its write, the native handler re-reads the exact owned saved report before describing the action as failed. It does not write acknowledgement state directly. Source-event actions revalidate history visibility. Character and Territory actions use the current owned roster/retained holding projection and navigate through the existing session.

## Published labels and privacy

The existing independently deliverable `ui_content` definitions can provide these labels:

| UI label kind | Content identity used by the adapter |
| --- | --- |
| `event_type` | The existing valid content ID, or `event:` followed by the exact event type |
| `knowledge_fact` | The existing valid content ID, or `knowledge:` followed by the exact fact key |
| `report_category` | The existing valid content ID, or `report:` followed by the exact report category |

These are presentation lookups; they introduce no mechanical eligibility or access authority. Unmapped types receive plain gameplay-family labels. Internal identifiers, JSON, raw world ticks, native package paths and fact keys are not used as normal-player fallback copy. Producers can supply explicit summary fields for personal Chronicle records. Missing prose stays missing rather than being fabricated.

## Lifecycle and present boundaries

Search and category changes rebuild the rows while retaining the native input widget. Page/action focus restoration runs on a later native tick. Section changes, explicit refresh, canonical runtime release, owner change and destruction clear page/source selection. The interface revalidates the owner and current destination before handling cached row actions.

The general Chronicle currently covers the existing owner-related eligible ledger. It does not infer a new historical knowledge grant for unrelated events merely because they appear in global state. Chronology is ordered by the retained exact ledger keys; a general-purpose authored calendar/date display is not claimed by this slice. Rich graphical relationship timelines, geographic event overlays and deeper learned Grand/sovereign intelligence remain distinct interface work.

This is an implementation contract, not evidence of an Unreal build, Android execution, final visual acceptance, complete authored media, or completion of all native Records responsibilities.
