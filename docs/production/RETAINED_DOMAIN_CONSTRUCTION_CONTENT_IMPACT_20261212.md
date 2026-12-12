# Retained Domain construction content impact

## Connected native behavior

`FOGDomainConstructionDependencies::Read` is used directly by `FOGNativeContentLibrary::ReviewDisable`. Both opening a disable review and confirming it run this read-only projection against the current canonical tick. `FOGNativeContentDisableReview::Matches` compares its retained-source witness and current source observations before the existing `DeactivateInstalledDefinitionPackage` operation is requested.

The collector does not change `FOGOptionalPackageHost` policy. A retained construction does not block deactivation, hold a newly acquired consumer lease, expand the host's affected-package set, activate a source, or confer installation/recovery authority. Existing native consumers and canonical package rules still determine whether the actual operation can proceed.

## Exact source contract

The collector reads canonical `domain_core.operation_resolved` receipts containing `noworld.domain_concept_construction.v1` proof. Receipt identity, original Core, actor, target, operation, construction request, exact construction tick, result Concept and profile provenance must agree with the saved event. An event revision is never treated as a world tick.

Direct package sources are the exact `CaptureDefinitionProvenance` objects retained in:

| Proof field | Retained role |
| --- | --- |
| `profile_provenance` | Original operational profile |
| `constructor_provenance` | Original construction law |
| `envelope.source` | Native envelope power |
| `inputs[].powers[].source` | Installed constituent power |

Each source retains its `definition_system`, `definition_id`, published `definition_sources`, and `package_versions` map with versions and hashes. The collector checks that the descriptors identify the source definition and that every package owner named by them has a valid version and hash in the saved closure. It also checks that the saved input rows and their installed and constructed powers account for the original request and input Concepts. Missing rows, omitted power sources, and unresolved package pins make the advice incomplete. Generated Concept and power IDs are used only to match saved identities. Present-day package records do not supply historical pins.

A derived constituent instead carries an immutable `origin_core_id`, `concept_id`, `receipt_id`, exact native snapshot and original recipe hash. Its input Concept marker supplies the matching original power, constructor and exact creation tick. The identity, recipe hash and exact snapshot witness must agree with the original receipt. Cross-Core inheritance is established from matching canonical fusion and absorbed-lineage records at the relevant historical tick. Shared ancestors are deduplicated. Cyclic receipt ancestry and unresolved inheritance are reported as incomplete evidence.

The read includes every retained construction receipt, including constructions no longer exposed by a current active Concept. It also inspects current Core Concept records without dropping suppressed or lost markers. A marker carried into an absorber retains its original receipt owner. The current holder's saved state, grade, lineage and lifecycle participate in private staleness evidence. Older state and native proof remain preserved in the receipt even when the current Concept changes.

## Package impact and restart

The host supplies the actual affected package IDs. The collector finds receipts whose explicit source closure intersects that set, follows their real derived dependencies and consumers, and retains the complete source closure needed by those affected constructions. The native review observes the current canonical package records, dependency rows and retained native snapshots of those sources. Confirmation checks the recorded source evidence and the new package observations, including residency and lease counts. A historical pin records the exact source required for recovery.

All inspection uses saved World state. It does not resolve optional definitions, decode executable native snapshots, rebuild powers, or activate packages. Consequently the original source requirements remain inspectable after restart, deactivation or removal of the currently installed source.

The player sees the existing discovery-filtered package list and general saved-source recovery guidance. Private Core/Concept identities, receipt IDs, exact source descriptors and counts are not displayed. Malformed retained proof produces an explicit incomplete-advice state and participates in the review witness; it does not introduce a new deactivation veto. Database failures or a changing read boundary prevent a stable review from being returned.

## Consistency and qualification boundary

The collector requires a stable ordinary canonical read stamp before and after the complete scan. The stamp and query clock are not exported into the staleness witness, so unrelated canonical writes or clock advancement alone do not invalidate unchanged retained evidence. Relevant receipt, holder, inheritance and package changes do invalidate it.

Receipt reads use bounded keyset pages of 128 rows with continuation until history is exhausted. This is not a historical cutoff. The current store APIs for Core IDs and each Core's Concept records still materialize their normalized lists. Collection is synchronous and the private receipt/source graph is proportional to retained construction history. Large-World latency remains a qualification responsibility; this source slice makes no performance or native-device acceptance claim.

This collector covers Domain construction provenance. It does not claim a universal retained-dependency inventory for every unrelated gameplay receipt family. No tests, builds, CI or device qualification were run as part of this source workstream.
