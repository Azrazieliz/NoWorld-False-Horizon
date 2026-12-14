#pragma once

#include "CoreMinimal.h"
#include "Persistence/OGWorldStore.h"
#include "World/OGWorldBodyKinematics.h"

class UOGWorldSimulationDefinition;
class FOGOptionalPackageHost;
struct FOGCommittedCharacterConstitution;

/** Read-only projection of an already issued Dispatch leg. Rebuilt at
 * movement admission and checkpoint. No path or actor pointer is persisted. */
struct OFFLINEGAME_API FOGDispatchNavigation
{
    FOGEntityId Order,Operation,Owner,Destination;
    FOGContentId Action;
    FString Fingerprint;
    int64 Earliest=-1,LastObserved=-1;
    bool bObservationPending=false;
    bool Matches(const FOGDispatchNavigation& Other) const
    {
        return Order==Other.Order && Operation==Other.Operation && Owner==Other.Owner &&
            Destination==Other.Destination && Action==Other.Action &&
            Fingerprint==Other.Fingerprint && Earliest==Other.Earliest;
    }
};

/** Read fence only. Canonical records remain in the shared Store. */
struct OFFLINEGAME_API FOGFoundationWorldBodyState
{
    FOGEntityId EntityId;
    FName EntityKind;
    FString EntityJson;
    int64 EntityRevision = 0;
    FOGWorldPresenceRecord Presence;
    bool bHasKinematics=false;
    FOGWorldBodyKinematics Kinematics;
    /** Controlled mode fences the existing local owner and exact active copy/version. */
    FOGEntityId LocalRulerId;
    bool bHasControlledManifestation = false;
    FOGCharacterManifestationRecord ControlledManifestation;
    bool bAvailable = false;
    /** Movement-only authority; a missing capability must not erase physical presence. */
    FOGContentId MovementProfileId, MovementDefinitionId;
    FString MovementAuthorityError;
    bool bAbsent = false;
    bool bHasSchedule = false;
    FOGWorldDirectorScheduleRecord Schedule;
    FOGWorldPresenceRecord Destination;
    FOGDispatchNavigation Passage;
};

/** Per-call adapter over existing presence and Director services.
 * Persisted schedule provenance supplies resolver_key, definition_id, subject_id,
 * location_id, local_position [x,y,z] and movement_context.
 * Does not create NPCs, schedules, locations, ownership or rewards. */
class OFFLINEGAME_API FOGFoundationWorldSimulationRuntime
{
public:
    explicit FOGFoundationWorldSimulationRuntime(IOGWorldStore& InStore, FOGOptionalPackageHost* InHost = nullptr)
        : Store(InStore), Host(InHost) {}
    static FName ResolverKey();
    static FName ArrivalEventType();
    static FName ControlledCheckpointEventType();
    static bool SameAuthority(const FOGFoundationWorldBodyState& A,
        const FOGFoundationWorldBodyState& B);
    bool Read(const UOGWorldSimulationDefinition& Definition, const FOGEntityId& Entity,
        int64 Tick, FOGFoundationWorldBodyState& Out, FString& Error) const;
    bool ActivateDue(const UOGWorldSimulationDefinition& Definition,
        const FOGFoundationWorldBodyState& Expected, int64 Tick, FString& Error);
    /** Rechecks the read fence inside the transaction. Arrival, authored state,
     * Director completion and receipt commit together. Completed replay is inert. */
    bool Checkpoint(const UOGWorldSimulationDefinition& Definition,
        const FOGFoundationWorldBodyState& Expected, const FVector& ActualLocalPosition,
        int64 Tick, bool bArrived, bool& bChanged, FString& Error);
    /** Measured locally controlled motion only; never activates/completes a schedule.
     * The receiver owns physical/controller/preemption validation. This command
     * revalidates canonical presence, local ownership and version inside its root transaction. */
    bool CheckpointControlled(const UOGWorldSimulationDefinition& Definition,
        const FOGFoundationWorldBodyState& Expected, const FVector& ActualLocalPosition,
        int64 Tick, bool& bChanged, FString& Error,const FOGWorldBodyKinematics* NativeMotion=nullptr);
private:
    friend class UOGWorldSimulationReceiver;
    bool CheckpointWithAuthority(const UOGWorldSimulationDefinition&,const FOGFoundationWorldBodyState&,
        const FVector&,int64,bool bArrived,bool bPassage,bool& bChanged,FString&);
    bool ReadCanonical(const UOGWorldSimulationDefinition&,const FOGEntityId&,int64,FOGFoundationWorldBodyState&,FString&) const;
    bool ReadMovementAuthority(const UOGWorldSimulationDefinition&,const FOGEntityId&,
        FOGCommittedCharacterConstitution&,FString&,int64 Tick,bool bWriteScope=false) const;
    bool CheckTransactionalMovementAuthority(const UOGWorldSimulationDefinition&,
        const FOGCommittedCharacterConstitution& Prepared,FOGFoundationWorldBodyState&,FString&,int64 Tick) const;
    IOGWorldStore& Store;
    FOGOptionalPackageHost* Host;
};
