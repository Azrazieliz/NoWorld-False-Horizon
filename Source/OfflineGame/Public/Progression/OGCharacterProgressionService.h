#pragma once

#include "CoreMinimal.h"
#include "Persistence/OGWorldStore.h"
#include "Progression/OGProgressionRecords.h"

class UOGCharacterVersionTransitionDefinition;
class UOGGameCoreSubsystem;
struct FOGVersionMechanicsReview;
class FJsonObject;
struct FOGEquipmentCatalog;

/**
 * Queryable Manifestation development state.
 *
 * Route IDs are open-ended content data. Evolution/Awakening/Corruption are not
 * hard-coded mutually-exclusive enum branches.
 */
class FOGOptionalPackageHost;

class OFFLINEGAME_API FOGCharacterProgressionService
{
public:
    explicit FOGCharacterProgressionService(IOGWorldStore& InStore,FOGOptionalPackageHost* InPackageHost=nullptr)
        : Store(InStore), PackageHost(InPackageHost)
    {
    }

    bool LearnSkill(
        const FOGEntitySkillRecord& Skill,
        const TArray<FOGSkillProvenanceRecord>& Provenance,
        FString& OutError);

    /** False means the current record cannot establish past state; it is not gameplay failure. */
    bool ReadSkillStateAt(const FOGEntitySkillRecord& Skill, FName RequiredState,
        int64 Tick, bool& bMatches, FString& OutError) const;
    static bool ReadSkillStateAt(const IOGWorldStore& ReadStore,const FOGEntitySkillRecord& Skill,FName RequiredState,
        int64 Tick,bool& bMatches,FString& OutError);

    bool SetRouteNode(const FOGManifestationRouteNodeRecord& Node,int64 WorldTick,FString& OutError);
    static constexpr const TCHAR* RouteObservationClockField=TEXT("route_state_observed_world_tick_exact");
    static bool ReadRouteObservationTick(const FOGManifestationRouteNodeRecord& Node,
        TOptional<int64>& OutObservation,FString& Error);
    static bool ValidateCurrentRouteAt(const FOGManifestationRouteNodeRecord& Node,int64 Tick,FString& Error);

    bool UnlockOrUpdateForm(const FOGManifestationFormRecord& Form,int64 WorldTick,FString& OutError);

    // Older rows legitimately have no explicit latest observation. The
    // immutable first unlock is never replaced by this separate clock.
    static constexpr const TCHAR* FormObservationClockField=TEXT("form_state_observed_world_tick_exact");
    static bool ReadFormObservationTick(const FOGManifestationFormRecord& Form,
        TOptional<int64>& OutObservation,FString& Error);
    static bool ValidateCurrentFormAt(const FOGManifestationFormRecord& Form,int64 Tick,FString& Error);

    bool SetReinforcement(
        const FOGManifestationReinforcementRecord& Reinforcement,
        FString& OutError);

    /** A current acquired body must not lend a newer Version to an earlier action. */
    static bool ValidateCurrentVersionAt(const IOGWorldStore& Store,const FOGCharacterManifestationRecord& Copy,
        int64 Tick,FString& Error);

    /** Shared by actual authored Version writers before they retain a physical kit. */
    static bool ValidateRetainedVersionEquipment(IOGWorldStore& Store,const FOGCharacterManifestationRecord& Next,
        int64 WorldTick,FOGEquipmentCatalog& Catalog,bool& HasManagedEquipment,FString& Error);

    /** Published, acquired continuing-state transition; owner and copy are mandatory. */
    bool TransitionVersion(const FOGEntityId& Owner,const FOGEntityId& Copy,
        const FOGContentId& RuleId,int64 WorldTick,FString& Error);

private:
    friend class FOGGrandConvergencePersistenceTest;
    friend class FOGCharacterVersionPresentation;
    // Called only inside the owning transition after provisional Version
    // evidence is visible and before vitality + event commit together.
    using FPreparePresentation=TFunction<bool(const FOGCharacterManifestationRecord&,
        const FOGCharacterManifestationRecord&,FJsonObject&,FString&)>;
    bool TransitionResolved(const FOGEntityId& Owner,const FOGEntityId& Copy,
        const UOGCharacterVersionTransitionDefinition& Rule,int64 WorldTick,FString& Error,
        FPreparePresentation PreparePresentation={},const FOGCanonicalReadStamp* ExpectedSource=nullptr,
        UOGGameCoreSubsystem* Core=nullptr,const FOGVersionMechanicsReview* Reviewed=nullptr,
        TFunction<void()> PublishPresentation={});
    bool ValidateManifestationExists(
        const FOGEntityId& ManifestationId,
        FString& OutError) const;

    IOGWorldStore& Store;
    FOGOptionalPackageHost* PackageHost=nullptr;
};
