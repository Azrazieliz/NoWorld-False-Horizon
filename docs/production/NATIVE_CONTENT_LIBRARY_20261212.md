# Native content-library source contract

## Integrated scope

The native Records destination now exposes a Content Library backed by a reusable read-only `FOGNativeContentLibrary` projection. It uses `FOGOptionalPackageHost`, `FOGPackageManagerService`, the canonical store, the installed package provider and the definition library. It is not a second installer, package registry or activation authority.

The interface provides category and availability filters, source-backed name/description search, grouped cards, adaptive one/two-column layout, incremental display without an installed-content limit, dependency details, version and storage information, measured native file size where available, and player-facing recovery guidance. Editing search text keeps the same native text field. Card rebuilds retain the relevant action focus; a disabling review brings its controls into view.

Actual controls invoke existing native enable/retry, deactivate, storage move, and Android archive-export operations. No synthetic installer, network transfer, progress percentage, update candidate or rollback receipt is created by the interface.

## Metadata and availability

Names and descriptions come from published `ui_content` labels of kind `package`, or from the optional `ui` object inside an authenticated installed manifest:

| Field | Contract |
| --- | --- |
| `display_name` | Human-facing title; an absent title remains unnamed |
| `description` | Human-facing description |
| `group` | `worlds`, `characters`, `audio`, `presentation`, `systems`, or `other` |

These are optional fields in the existing authenticated manifest, not a new file format or install authority. Published native labels take precedence for their authored localized title and display order. Imported manifest text cannot authenticate a delivery or impersonate native provenance. Raw internal IDs, hashes, filesystem URIs and host diagnostics are not fallback titles.

Every discovered entry first passes `FOGWorldRegionManifest::IsPlayerVisible`. Dependency and impact names are shown only when the corresponding entry passes the same discovery projection. Sealed or unreleased identifiers and metadata are not displayed.

`DescribeMountedPackage` observes an already retained native snapshot, its publication state, actual physical-mount witness, native dependency edges, consumer count and the file size measured at the host's retained filename. It does not mount, activate, verify bytes, infer a filename from imported JSON, or grant a consumer lease. A size from a different retained revision is not displayed as the current revision's size.

On Android the library also measures logical file sizes in the app's managed package and relocation directories (including inactive and retained copies, interrupted placements and receipts), separately from delivery and repair drafts. The selected-file observation above is not added to these totals. A cancellable worker observes metadata twice, folding identical device/inode aliases, never opening file contents or taking roots from World data. Unstable observations, unsupported links, ambiguous attribution, insufficient working space and unreadable entries withhold the figure. Neither the file sizes nor their availability imply physical allocation, reclaimable space, installation status, ownership or permission to delete. Provider originals, the APK, backups and private intelligence caches are outside these package totals.

Repair from a previously installed archive uses a separate fresh app-owned picker slot for each attempt. Returning to that exact visible package, version and content hash can offer the newest complete draft for deliberate review after interruption. A draft location supplies no authority. The native receipt is resolved before the worker hashes and prepares a managed copy and again at publication; the exact decision, path, physical witnesses, active review and existing native compatibility checks still apply. Leaving the page or suspending cancels pending publication. Only an exclusively owned fresh temporary file may be retired after a distinct verified replacement commits. Older, loose, partial and uncertain drafts are preserved. No picker callback installs or activates content.

Logical activation and native residency are separate. Enabled content may load on demand. A retained mismatched revision, failed restoration, missing installation declaration, or unavailable recorded files receives a distinct attention state. Unknown sizes and unchecked updates remain explicitly unknown; record flags are not promoted to current byte-verification evidence. The view does not rehash packages while searching or refreshing cards.

## Change review and lifecycle

Before a disable action, `DescribeDeactivationImpact` reads the existing host's `CollectAffectedPackages` closure. This includes both current logical edges and exact retained native edges, including dependencies whose current imported metadata has changed. Inspection does not deactivate anything.

The review retains relevant canonical records, dependency requirements, native source snapshots, publication and physical-residency state, and current lease counts. Confirmation reads the actual closure again and requires a fresh review when those observations change. `DeactivateInstalledDefinitionPackage` still performs the native host's transaction and live-consumer checks.

The same review now calls `FOGDomainConstructionDependencies::Read` for saved Domain construction recovery impact. It reads all retained construction receipts through keyset pages, exact current Concept markers regardless of active/suppressed/lost state, immutable original-construction links, and actual matching absorbed-Core lineage. Package references come only from the saved profile, constructor, envelope and installed-input provenance closures. Generated Concept or power IDs do not imply package ownership.

For every affected construction, the private review retains the full exact source closure, including required versions, hashes, published definition-source descriptors and original receipts. It also observes the current canonical/native identity of those source packages. These recovery sources do not expand the host's deactivation set. Changed receipt, current-holder, inheritance, required-source or current-source evidence requires another review at confirmation. Missing native sources remain inspectable after restart because this collector does not reconstruct powers or load their definitions.

Saved Domain dependencies are advisory. They never add a blanket veto or implicitly activate content. The interface explains that saved origins remain and that recovery requires the exact recorded sources; it displays no private Core/Concept identities or counts. Incomplete retained proof is explicitly reported without changing the existing deactivation policy. A database/read-consistency failure still prevents presenting a purportedly stable review. The detailed source contract is in `RETAINED_DOMAIN_CONSTRUCTION_CONTENT_IMPACT_20261212.md`.

Before other actions, the currently displayed record is compared with the current canonical record and discovery is checked again. Enable, move and archive retain their original native receipt and file-verification behavior. The interface never turns an imported record into `FOGTrustedOptionalPackageInstall` input.

Canonical replacement, a changed owning Ruler and widget teardown clear cached records, pending reviews and displayed rows. Definition-publication and actual World-release events invalidate the read-only projection. Technical errors remain diagnostics; the player receives concrete content-management guidance.

## Boundaries

This slice improves installed/discovered content management. It does not claim to provide an authenticated repository, a complete Android local delivery picker, update discovery, an inventory of retained install revisions, or remote transfer orchestration. Those require their real delivery/trust inputs and native source seams. Existing underlying install and revision-restore services remain intact.

Receipt history is traversed in bounded database pages without a retained-history cutoff. The present Core-ID and per-Core Concept APIs still materialize their normalized lists, and the complete dependency review is synchronous. Large-World review performance, Unreal compilation, native focus/navigation, Android document-provider behavior, device layout and physical mount transitions require qualification evidence. This document records source behavior, not a completed native-device acceptance run.
