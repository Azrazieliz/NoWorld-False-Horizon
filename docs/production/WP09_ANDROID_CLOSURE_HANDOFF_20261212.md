# WP09 Android native closure handoff — 12 December 2026

NoWorld targets Android ARM64 only. Win64 is a development-host SDK for Unreal Editor and native tooling, not a game release target.

The approved WP09 gitlink remains 0fdb60ae13975f1c1f4b2d9d5e711a82123082fe, tree 90f6bac78deae1861d5e96d285b9cf596e1a073e. The exact source materialized in real hosted jobs. Both targets hit eight Rust compiler errors. Dot's isolated repair checkpoint 1b1bc80aaef70f090361bf777487633ce5cd329c resolves those Android Rust compilation errors, but bare Cargo reaches the linker without libasterion_accel.so. See run 49037322798, job 150835187036. Do not silently replace the approved pin or use a CPU-only substitute.

The actual pinned upstream Android builder (native/android/build.sh) builds the acceleration library, cooperative shaders and licensed QAIRT subset before linking Rust. It requires the owner's locally installed, licensed exact QAIRT 2.50.40.260831 SDK, current official Vulkan-Headers, cooperative shader compiler, JDK/API 35 platform and NDK r27c. No license was accepted, SDK fetched, licensed asset uploaded, production signing performed, device installed or native game executed by this campaign.

NoWorld's source adapter now calls that upstream builder with Android API 26, arm64-v8a only, the exact clean source checkpoint, cooperative variants enabled and fixture mode off. It can also admit an already built exact local AAR with --android-aar. Local license acknowledgement is an explicit prerequisite supplied by the authorized owner; it is never set by the script. It verifies source/tree, Cargo.lock, upstream native receipt, ELF dependency closure and exports, exact V81 manifest and bytes. It rejects missing acceleration components, other ABIs, fault-injection fixtures, stale or mutated package members, and partial staging. Only the pinned acceleration host Java source and necessary manifest declarations are included, not Nexus's unrelated exported services. No UE-owned libc++ runtime is overwritten; any required matching AAR runtime must match actual APK bytes before acceptance. The final package verifier checks the complete Android native and DSP inventory. All native and UE execution claims remain open.

## Local continuation

1. Recover authorized existing Windows UE 5.8 environment; inspect rather than reinstall or modify it.
2. Coordinate repaired WP09 checkpoint approval and pin promotion with Dot.
3. Review the exact SDK's local packaging license and authorized build inputs. If approved, set the documented environment variables on the authorized local host, then run:
   - `python Scripts/prepare_asterion_native.py --platform Win64 --materialize --build`
   - `python Scripts/prepare_asterion_native.py --platform Android/arm64-v8a --materialize --build --ndk-root <existing r27c NDK>`
   - Or use `--android-aar <exact local AAR>` instead of `--build`.
4. Preserve source, artifacts and receipts locally. Do not upload proprietary runtime components to GitHub. Compile UE, qualify the exact full native inventory, cook independent actual content and produce an Android development package. Compare complete native closure and Android signature with existing deployment identity before any authorized installation.
5. Native execution and actual Galaxy S26 Ultra acceleration/thermal/memory/compatibility, gameplay and persistence remain physical acceptance tasks. Do not infer success from the portable archive fixtures or ELF symbol checks.

## Host-side changes (14 December, source only)

The Android host now also checks the actual native and DSP locations against the prepared byte pins before binding WP09. The gameplay and canonical identity queues share memory admission. A single configured process ceiling is distinct from each prospective reservation: resident native bytes, outstanding grants, copied inputs, reply capacity, Android's current low-memory watermark and thermal signals are considered before starting work. No request is rewritten to fit, and a hold does not settle a gameplay result. Partial lifecycle transitions, stale readings, low-memory notifications and severe heat stop dispatch; cancellation retains durable work. Recovery rechecks pressure, source revisions and gameplay prerequisites. No inputs, runtime pins, developer builds or device evidence changed here.
