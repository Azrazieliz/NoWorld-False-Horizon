#include "Runtime/OGFoundationWorldSimulationRuntime.h"
#include "Characters/OGCharacterConstitution.h"
#include "World/OGWorldSimulationReceiver.h"
#include "World/OGDispatchJourney.h"
#include "Runtime/OGGate12LocalRulerBootstrap.h"
#include "World/OGSharedWorldStateService.h"
#include "World/OGWorldDirectorService.h"
#include "World/OGTerritoryControlService.h"
#include "World/OGSovereigntyService.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"

namespace
{
bool FailFoundationWorldSimulation(FString& Error, const TCHAR* Message) { Error = Message; return false; }
bool ParseFoundationWorldSimulation(const FString& Text, TSharedPtr<FJsonObject>& Out, FString& Error)
{
    if (FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), Out) && Out) return true;
    return FailFoundationWorldSimulation(Error, TEXT("World simulation requires canonical JSON objects."));
}
bool Matches(const FJsonObject& Json, const TMap<FName, FString>& Selector)
{
    for (const auto& Pair : Selector)
    {
        FString Value;
        if (!Json.TryGetStringField(Pair.Key.ToString(), Value) || Value != Pair.Value) return false;
    }
    return true;
}
bool ReadId(const FJsonObject& Json, const TCHAR* Field, FOGEntityId& Out)
{
    FString Text; FGuid Guid;
    if (!Json.TryGetStringField(Field, Text) || !FGuid::Parse(Text, Guid) || !Guid.IsValid()) return false;
    Out = FOGEntityId(Guid); return true;
}
bool SamePresence(const FOGWorldPresenceRecord& A, const FOGWorldPresenceRecord& B)
{
    return A.EntityId == B.EntityId && A.LocationId == B.LocationId &&
        A.LocalPosition == B.LocalPosition && A.MovementContext == B.MovementContext &&
        A.UpdatedWorldTick == B.UpdatedWorldTick;
}
class FBodyTransaction
{
public:
    explicit FBodyTransaction(IOGWorldStore& InStore) : Store(InStore) {}
    ~FBodyTransaction() { if (bOpen) { FString Ignored; Store.RollbackTransaction(Ignored); } }
    bool Begin(FString& Error)
    {
        // Body effects must be durable before accepting a new physical read fence.
        if (Store.IsWriteTransactionActive()) return FailFoundationWorldSimulation(Error, TEXT("World body checkpoint requires its own root transaction."));
        bOpen = Store.BeginTransaction(Error); return bOpen;
    }
    bool Commit(FString& Error)
    {
        if (!Store.CommitTransaction(Error)) return false;
        bOpen = false; return true;
    }
private:
    IOGWorldStore& Store;
    bool bOpen = false;
};
}

FName FOGFoundationWorldSimulationRuntime::ResolverKey() { return FOGWorldDirectorService::NativeNavigationResolverKey(); }
FName FOGFoundationWorldSimulationRuntime::ArrivalEventType() { return FOGWorldDirectorService::NativeNavigationArrivalType(); }
FName FOGFoundationWorldSimulationRuntime::ControlledCheckpointEventType() { return TEXT("world.presence.controlled_checkpointed"); }

bool FOGFoundationWorldSimulationRuntime::SameAuthority(
    const FOGFoundationWorldBodyState& A, const FOGFoundationWorldBodyState& B)
{
    return A.EntityId == B.EntityId && A.EntityKind == B.EntityKind &&
        A.EntityRevision == B.EntityRevision && A.EntityJson == B.EntityJson &&
        A.LocalRulerId == B.LocalRulerId && A.bHasControlledManifestation == B.bHasControlledManifestation &&
        (!A.bHasControlledManifestation ||
        (A.ControlledManifestation.ManifestationId == B.ControlledManifestation.ManifestationId &&
        A.ControlledManifestation.OwningRulerId == B.ControlledManifestation.OwningRulerId &&
        A.ControlledManifestation.IdentityId == B.ControlledManifestation.IdentityId &&
        A.ControlledManifestation.ActiveVersionId == B.ControlledManifestation.ActiveVersionId &&
        A.ControlledManifestation.LifecycleState == B.ControlledManifestation.LifecycleState)) &&
        SamePresence(A.Presence, B.Presence) && A.bAvailable == B.bAvailable && A.Passage.Matches(B.Passage) &&
        A.bHasKinematics==B.bHasKinematics && (!A.bHasKinematics || A.Kinematics.Equals(B.Kinematics)) &&
        A.MovementProfileId == B.MovementProfileId && A.MovementDefinitionId == B.MovementDefinitionId &&
        A.bAbsent == B.bAbsent && A.bHasSchedule == B.bHasSchedule &&
        (!A.bHasSchedule || (A.Schedule.ScheduleId == B.Schedule.ScheduleId &&
        A.Schedule.Status == B.Schedule.Status && A.Schedule.ContentId == B.Schedule.ContentId &&
        A.Schedule.TemplateId == B.Schedule.TemplateId &&
        A.Schedule.ScheduledStartWorldTick == B.Schedule.ScheduledStartWorldTick &&
        A.Schedule.bHasScheduledStartWorldTick == B.Schedule.bHasScheduledStartWorldTick &&
        A.Schedule.DecisionProvenanceJson == B.Schedule.DecisionProvenanceJson));
}

bool FOGFoundationWorldSimulationRuntime::ReadMovementAuthority(const UOGWorldSimulationDefinition& D,
    const FOGEntityId& Entity, FOGCommittedCharacterConstitution& Proof, FString& Error, int64 Tick, bool bWriteScope) const
{
    Error.Reset();
    if (D.RequiredMovementCapabilities.IsEmpty()) return true;
    FOGFoundationCharacterContext Context; Context.EntityId = Entity;
    const bool bResolved = bWriteScope ?
        FOGCharacterConstitutionQuery::ResolveInActionTransaction(Store, Context, Host, Proof, Error, Tick) :
        FOGCharacterConstitutionQuery::ResolveCommitted(Store, Context, Host, Proof, Error, Tick);
    if (!bResolved) return false;
    if (!Proof.bHasConstitution)
        return FailFoundationWorldSimulation(Error, TEXT("Authored movement requires a canonical constitution."));
    for (const FName Capability : D.RequiredMovementCapabilities)
        if (!Proof.Projection.Capabilities.Contains(Capability))
        { Error = FString::Printf(TEXT("Canonical movement capability unavailable: %s"), *Capability.ToString()); return false; }
    return true;
}

namespace
{
void ApplyMovementAuthority(FOGFoundationWorldBodyState& State, const FOGCommittedCharacterConstitution& Proof,
    bool bPermitted, const FString& Error)
{
    State.MovementProfileId = Proof.ProfileId; State.MovementDefinitionId = Proof.DefinitionId;
    State.MovementAuthorityError = Error;
    State.bAvailable = State.bAvailable && bPermitted;
}
}

bool FOGFoundationWorldSimulationRuntime::CheckTransactionalMovementAuthority(const UOGWorldSimulationDefinition& D,
    const FOGCommittedCharacterConstitution& Prepared, FOGFoundationWorldBodyState& Current, FString& Error, int64 Tick) const
{
    FOGCommittedCharacterConstitution InTransaction;
    if (!ReadMovementAuthority(D, Current.EntityId, InTransaction, Error, Tick, true)) return false;
    // The preflight leases the precise definitions. Only the projection made
    // under the root write may authorize the schedule or physical mutation.
    if (InTransaction.ProfileId!=Prepared.ProfileId || InTransaction.DefinitionId!=Prepared.DefinitionId)
        return FailFoundationWorldSimulation(Error, TEXT("Authored movement definition changed before the physical write."));
    ApplyMovementAuthority(Current, InTransaction, true, Error);
    return true;
}

bool FOGFoundationWorldSimulationRuntime::Read(const UOGWorldSimulationDefinition& D,
    const FOGEntityId& Entity, int64 Tick, FOGFoundationWorldBodyState& Out, FString& Error) const
{
    if (!ReadCanonical(D, Entity, Tick, Out, Error)) return false;
    FOGCommittedCharacterConstitution Proof; FString MovementError;
    const bool bPermitted = ReadMovementAuthority(D, Entity, Proof, MovementError, Tick);
    ApplyMovementAuthority(Out, Proof, bPermitted, MovementError);
    return true;
}

bool FOGFoundationWorldSimulationRuntime::ReadCanonical(const UOGWorldSimulationDefinition& D,
    const FOGEntityId& Entity, int64 Tick, FOGFoundationWorldBodyState& Out, FString& Error) const
{
    Out = FOGFoundationWorldBodyState(); Error.Reset();
    if (!Store.IsOpen() || !Entity.IsValid() || Tick < 0 || !D.ValidateDefinition(Error))
        return FailFoundationWorldSimulation(Error, TEXT("World body needs a ready canonical Store, entity, tick and authored definition."));
    FOGFoundationWorldBodyState State; State.EntityId = Entity;
    bool Found = false;
    if (!Store.TryReadEntity(Entity, Found, State.EntityKind, State.EntityJson, State.EntityRevision, Error)) return false;
    TSharedPtr<FJsonObject> Json;
    if (!Found || State.EntityKind != D.EntityKind || !ParseFoundationWorldSimulation(State.EntityJson, Json, Error) ||
        Json->HasField(TEXT("diagnosticFixture")))
        return FailFoundationWorldSimulation(Error, TEXT("World body must bind an existing entity of the definition's exact kind."));
    if (!FOGSharedWorldStateService(Store).TryReadPhysicalPresence(Entity, Found, State.Presence, Error)) return false;
    if (!Found || State.Presence.LocalPosition.ContainsNaN() ||
        State.Presence.UpdatedWorldTick < 0 || State.Presence.UpdatedWorldTick > Tick)
        return FailFoundationWorldSimulation(Error, TEXT("World body is missing a valid canonical physical presence."));
    FOGLocationRecord Location;
    if (!Store.TryReadLocation(State.Presence.LocationId, Found, Location, Error)) return false;
    if (!Found || Location.LatestGeometryWorldTick > Tick)
        return FailFoundationWorldSimulation(Error, TEXT("Canonical presence needs Location geometry valid at this World tick."));
    State.bAbsent = !D.AbsentStateValues.IsEmpty() && Matches(*Json, D.AbsentStateValues);
    State.bAvailable = !State.bAbsent && Matches(*Json, D.RequiredStateValues) &&
        Location.bPhysicallyAccessible && State.Presence.MovementContext == D.MovementContext;
    if (D.bControlledPresence)
    {
        bool HasLocalRuler = false;
        if (!FOGGate12LocalRulerBootstrap::TryLoad(Store, HasLocalRuler, State.LocalRulerId, Error)) return false;
        if (!HasLocalRuler)
            return FailFoundationWorldSimulation(Error, TEXT("Controlled presence requires the existing world-embedded local Ruler binding."));
        if (Entity != State.LocalRulerId)
        {
            if (!FOGGate12LocalRulerBootstrap::ReadDeployableWorldManifestation(
                    Store, State.LocalRulerId, FOGContentId(), Entity, Tick, State.ControlledManifestation, Error))
                return false;
            State.bHasControlledManifestation = true;
        }
        // No Director read or route inference for genuine player-controlled presence.
        if (!FOGWorldBodyKinematicsService::Read(Store,State.Presence,
            State.bHasControlledManifestation?State.ControlledManifestation.ActiveVersionId:FOGContentId(),
            Tick,State.bHasKinematics,State.Kinematics,Error)) return false;
        Out = MoveTemp(State); return true;
    }
    const FString Field = D.ScheduleIdField.ToString();
    const auto WithoutSchedule=[&]()
    {
        // An authored AI schedule, including a malformed one, is never
        // displaced by the Dispatch. Only its genuinely free slot can move.
        if (D.bFollowDispatchPassages && State.bAvailable &&
            !FOGDispatchJourney::ReadNavigation(Store,State.Presence,Tick,State.Passage,Error)) return false;
        Out=MoveTemp(State);
        return true;
    };
    if (!Json->HasField(Field)) return WithoutSchedule();
    FString ScheduleText;
    if (!Json->TryGetStringField(Field, ScheduleText))
        return FailFoundationWorldSimulation(Error, TEXT("Canonical schedule selector must be an exact persisted schedule ID string."));
    if (ScheduleText.IsEmpty()) return WithoutSchedule();
    FGuid Guid;
    if (!FGuid::Parse(ScheduleText, Guid) || !Guid.IsValid())
        return FailFoundationWorldSimulation(Error, TEXT("Canonical schedule selector contains an invalid ID."));
    if (!Store.TryReadWorldDirectorSchedule(FOGEntityId(Guid), Found, State.Schedule, Error)) return false;
    if (!Found) return FailFoundationWorldSimulation(Error, TEXT("Canonical NPC schedule is not installed in the shared Director."));
    State.bHasSchedule = true;
    TSharedPtr<FJsonObject> Provenance;
    if (!ParseFoundationWorldSimulation(State.Schedule.DecisionProvenanceJson, Provenance, Error)) return false;
    FString Resolver, Definition, Context; FOGEntityId Subject;
    if (!Provenance->TryGetStringField(TEXT("resolver_key"), Resolver) || Resolver != ResolverKey().ToString() ||
        !Provenance->TryGetStringField(TEXT("definition_id"), Definition) || Definition != D.DefinitionId.ToString() ||
        !ReadId(*Provenance, TEXT("subject_id"), Subject) || Subject != Entity ||
        !ReadId(*Provenance, TEXT("location_id"), State.Destination.LocationId) ||
        !Provenance->TryGetStringField(TEXT("movement_context"), Context) || Context != D.MovementContext.ToString())
        return FailFoundationWorldSimulation(Error, TEXT("Director movement provenance must bind this exact subject, definition, location and movement context."));
    const TArray<TSharedPtr<FJsonValue>>* Position = nullptr;
    double XYZ[3] = {};
    if (!Provenance->TryGetArrayField(TEXT("local_position"), Position) || Position->Num() != 3)
        return FailFoundationWorldSimulation(Error, TEXT("Director destination needs three finite location-local coordinates."));
    for (int32 I = 0; I < 3; ++I)
        if (!(*Position)[I].IsValid() || !(*Position)[I]->TryGetNumber(XYZ[I]) || !FMath::IsFinite(XYZ[I]))
            return FailFoundationWorldSimulation(Error, TEXT("Director destination coordinates must be finite numbers."));
    State.Destination.EntityId = Entity;
    State.Destination.LocalPosition = FVector(XYZ[0], XYZ[1], XYZ[2]);
    State.Destination.MovementContext = D.MovementContext;
    if (State.Destination.LocationId != State.Presence.LocationId)
        return FailFoundationWorldSimulation(Error, TEXT("Cross-Location travel requires an authored transition; this receiver never teleports a route."));
    if (!State.Schedule.bHasScheduledStartWorldTick || State.Schedule.ScheduledStartWorldTick < 0 ||
        (State.Schedule.Status != TEXT("scheduled") && State.Schedule.Status != TEXT("active") &&
        State.Schedule.Status != TEXT("completed")))
        return FailFoundationWorldSimulation(Error, TEXT("World body requires a bounded scheduled, active or completed Director record."));
    if (State.Schedule.Status == TEXT("active"))
    {
        FOGWorldEvent Activation;
        if (!FOGWorldDirectorService(Store).ReadCanonicalActivation(State.Schedule, Tick, Activation, Error))
            return false;
    }
    else if (State.Schedule.Status == TEXT("completed"))
    {
        FOGWorldEvent Completion;
        if (!FOGWorldDirectorService(Store).ReadCanonicalCompletion(State.Schedule, Tick, Completion, Error))
            return false;

    }
    Out = MoveTemp(State); return true;
}

bool FOGFoundationWorldSimulationRuntime::ActivateDue(const UOGWorldSimulationDefinition& D,
    const FOGFoundationWorldBodyState& Expected, int64 Tick, FString& Error)
{
    Error.Reset();
    if (D.bControlledPresence) return FailFoundationWorldSimulation(Error, TEXT("Controlled presence cannot activate AI schedules."));
    // Prepare/pin published definitions first. Recheck mutable capability and
    // the canonical body under the same root transaction before changing either.
    FOGCommittedCharacterConstitution Proof; FString MovementError;
    const bool bPermitted = ReadMovementAuthority(D, Expected.EntityId, Proof, MovementError, Tick);
    FBodyTransaction Transaction(Store);
    if (!Transaction.Begin(Error)) return false;
    FOGFoundationWorldBodyState Current;
    if (!ReadCanonical(D, Expected.EntityId, Tick, Current, Error)) return false;
    if (!bPermitted) { Error = MovementError; return false; }
    if (!CheckTransactionalMovementAuthority(D, Proof, Current, Error, Tick)) return false;
    if (!SameAuthority(Current, Expected) || !Current.bAvailable || !Current.bHasSchedule ||
        Tick < Current.Schedule.ScheduledStartWorldTick)
        return FailFoundationWorldSimulation(Error, TEXT("Canonical state changed, is unavailable, or the NPC schedule is not due."));
    if (Current.Schedule.Status == TEXT("scheduled") &&
        !FOGWorldDirectorService(Store).ActivateDueContentWithAuthority(
            Current.Schedule.ScheduleId, Tick, Error, false, ResolverKey(), true)) return false;
    return Transaction.Commit(Error);
}

bool FOGFoundationWorldSimulationRuntime::Checkpoint(const UOGWorldSimulationDefinition& D,
    const FOGFoundationWorldBodyState& Expected, const FVector& Actual, int64 Tick,
    bool bArrived, bool& bChanged, FString& Error)
{
    return CheckpointWithAuthority(D,Expected,Actual,Tick,bArrived,false,bChanged,Error);
}

bool FOGFoundationWorldSimulationRuntime::CheckpointWithAuthority(const UOGWorldSimulationDefinition& D,
    const FOGFoundationWorldBodyState& Expected,const FVector& Actual,int64 Tick,
    bool bArrived,bool bPassage,bool& bChanged,FString& Error)
{
    bChanged = false; Error.Reset();
    if (D.bControlledPresence) return FailFoundationWorldSimulation(Error, TEXT("Controlled presence cannot checkpoint AI movement or arrival."));
    if (Actual.ContainsNaN()) return FailFoundationWorldSimulation(Error, TEXT("Actual body position must be finite."));
    // Prepare/pin published definitions first. Recheck mutable capability and
    // the canonical body under the same root transaction before changing either.
    FOGCommittedCharacterConstitution Proof; FString MovementError;
    const bool bPermitted = ReadMovementAuthority(D, Expected.EntityId, Proof, MovementError, Tick);
    FBodyTransaction Transaction(Store);
    if (!Transaction.Begin(Error)) return false;
    FOGFoundationWorldBodyState Current;
    if (!ReadCanonical(D, Expected.EntityId, Tick, Current, Error)) return false;
    // Status is the canonical replay fence, not the lifetime of a component or event callback.
    if (Current.bHasSchedule && Expected.bHasSchedule &&
        Current.Schedule.ScheduleId == Expected.Schedule.ScheduleId && Current.Schedule.Status == TEXT("completed"))
        return Transaction.Commit(Error);
    if (!bPermitted) { Error = MovementError; return false; }
    if (!CheckTransactionalMovementAuthority(D, Proof, Current, Error, Tick)) return false;
    const bool Authorized=bPassage ?
        D.bFollowDispatchPassages && !bArrived && !Current.bHasSchedule && Current.Passage.Operation.IsValid() :
        Current.bHasSchedule && Current.Schedule.Status==TEXT("active") && Tick>=Current.Schedule.ScheduledStartWorldTick;
    if (!SameAuthority(Current, Expected) || !Current.bAvailable || !Authorized)
        return FailFoundationWorldSimulation(Error, TEXT("Obsolete or unavailable World body cannot overwrite canonical presence or activity."));
    if (bArrived && FVector::Dist(Actual, Current.Destination.LocalPosition) > D.AcceptanceRadiusCm)
        return FailFoundationWorldSimulation(Error, TEXT("Path result did not physically reach the authored destination."));
    if (!bArrived && Actual == Current.Presence.LocalPosition) return Transaction.Commit(Error);
    auto Presence = Current.Presence; Presence.LocalPosition = Actual; Presence.UpdatedWorldTick = Tick;
    if (!FOGSharedWorldStateService(Store).UpdatePhysicalPresence(Presence, Error)) return false;
    if (bArrived && !D.ArrivalStateField.IsNone())
    {
        TSharedPtr<FJsonObject> State;
        if (!ParseFoundationWorldSimulation(Current.EntityJson, State, Error)) return false;
        State->SetStringField(D.ArrivalStateField.ToString(), D.ArrivalStateValue);
        FString Text; FJsonSerializer::Serialize(State.ToSharedRef(), TJsonWriterFactory<>::Create(&Text));
        if (!Store.UpsertEntity(Current.EntityId, Current.EntityKind, Tick, Text, Error)) return false;
    }
    auto Payload = MakeShared<FJsonObject>();
    if (bPassage)
    {
        // The path follower checkpoints distance traveled in the origin
        // frame, never arrival, rewards, elapsed travel or a Director result.
        Payload->SetStringField(TEXT("operation_id"),Current.Passage.Operation.ToString());
        Payload->SetStringField(TEXT("dispatch_id"),Current.Passage.Order.ToString());
    }
    else Payload->SetStringField(TEXT("schedule_id"), Current.Schedule.ScheduleId.ToString());
    Payload->SetStringField(TEXT("definition_id"), D.DefinitionId.ToString());
    Payload->SetStringField(TEXT("location_id"), Presence.LocationId.ToString());
    Payload->SetNumberField(TEXT("local_x"), Actual.X); Payload->SetNumberField(TEXT("local_y"), Actual.Y);
    Payload->SetNumberField(TEXT("local_z"), Actual.Z);
    FString Text; FJsonSerializer::Serialize(Payload, TJsonWriterFactory<>::Create(&Text));
    FOGWorldEvent Event; Event.EventId = FOGEntityId::NewId(); Event.WorldTick = Tick;
    Event.EventType = bArrived ? ArrivalEventType() : FName(TEXT("world.simulation.presence_checkpointed"));
    Event.PrimaryEntity = Current.EntityId;
    if (bPassage) Event.RelatedEntities={Current.Passage.Order,Current.Passage.Operation};
    else Event.RelatedEntities.Add(Current.Schedule.ScheduleId);
    Event.PayloadJson = Text; Event.bChronicleEligible = bArrived;
    if (!Store.AppendWorldEvent(Event, Error) ||
        (bArrived && !FOGWorldDirectorService(Store).CompleteScheduleWithAuthority(
            Current.Schedule.ScheduleId,Tick,Text,true,Error)) ||
        !Transaction.Commit(Error)) return false;
    bChanged = true; return true;
}

bool FOGFoundationWorldSimulationRuntime::CheckpointControlled(const UOGWorldSimulationDefinition& D,
    const FOGFoundationWorldBodyState& Expected, const FVector& Actual, int64 Tick,
    bool& bChanged, FString& Error,const FOGWorldBodyKinematics* NativeMotion)
{
    bChanged = false; Error.Reset();
    if (!D.bControlledPresence || Actual.ContainsNaN())
        return FailFoundationWorldSimulation(Error, TEXT("Controlled checkpoint requires its explicit source policy and finite measured position."));
    if (NativeMotion && !NativeMotion->Validate(Error)) return false;
    FBodyTransaction Transaction(Store);
    if (!Transaction.Begin(Error)) return false;
    FOGFoundationWorldBodyState Current;
    if (!Read(D, Expected.EntityId, Tick, Current, Error)) return false;
    if (!SameAuthority(Current, Expected) || !Current.bAvailable || Current.bHasSchedule ||
        !Current.LocalRulerId.IsValid())
        return FailFoundationWorldSimulation(Error, TEXT("Changed canonical position, availability, local owner or active version invalidates this physical writer."));
    const bool bPositionChanged = Actual != Current.Presence.LocalPosition;
    const bool bMotionChanged=NativeMotion && (!Current.bHasKinematics || !Current.Kinematics.Equals(*NativeMotion));
    auto Presence = Current.Presence;
    if (bPositionChanged)
    {
        Presence.LocalPosition = Actual;
        Presence.UpdatedWorldTick = Tick;
        if (!FOGSharedWorldStateService(Store).UpdatePhysicalPresence(Presence, Error)) return false;
    }

    FOGEntityId AnchorTerritory;
    TArray<FOGEntityId> AnchoredCopies;
    // A Manifestation's own movement is not the protagonist's first return.
    // This typed checkpoint already compared the local Ruler/body/Location
    // fence; all first anchors reuse that canonical transaction and position.
    if (Current.EntityId == Current.LocalRulerId)
    {
        if (!FOGTerritoryControlService(Store).FindUniqueEffectiveTerritoryAtLocation(
                Presence.LocationId, Current.LocalRulerId, Tick, AnchorTerritory, Error)) return false;
        if (AnchorTerritory.IsValid())
        {
            TArray<FOGCharacterManifestationRecord> Copies;
            TArray<FOGEntityId> ContractRulers;
            if (!FOGSovereigntyService(Store).ListContractRulers(Current.LocalRulerId,Tick,NAME_None,ContractRulers,Error)) return false;
            for (const auto& ContractRuler:ContractRulers)
            {
                TArray<FOGCharacterManifestationRecord> Contracts;
                if (!Store.ListCharacterManifestationsByOwner(ContractRuler,Contracts,Error)) return false;
                Copies.Append(Contracts);
            }
            for (const auto& Copy : Copies)
            {
                if (!Copy.IsLiveLifecycle() ||
                    Copy.AcquisitionWorldTick < 0 || Copy.AcquisitionWorldTick > Tick ||
                    Copy.WorldModeAnchorTerritoryId.IsValid()) continue;
                if (!Store.SetManifestationAnchor(Copy.ManifestationId, AnchorTerritory, Tick, Error))
                    return false;
                AnchoredCopies.Add(Copy.ManifestationId);
            }
        }
    }

    // A real, measured stationary boundary can prove first return without
    // rewriting the prior position or adding routine stationary events.
    if (!bPositionChanged && !bMotionChanged && AnchoredCopies.IsEmpty()) return Transaction.Commit(Error);

    auto Payload = MakeShared<FJsonObject>();
    Payload->SetStringField(TEXT("definition_id"), D.DefinitionId.ToString());
    Payload->SetStringField(TEXT("location_id"), Presence.LocationId.ToString());
    Payload->SetNumberField(TEXT("local_x"), Actual.X); Payload->SetNumberField(TEXT("local_y"), Actual.Y);
    Payload->SetNumberField(TEXT("local_z"), Actual.Z);
    if (!AnchoredCopies.IsEmpty())
        Payload->SetStringField(TEXT("first_anchor_territory_id"), AnchorTerritory.ToString());
    FOGWorldEvent Event; Event.EventId = FOGEntityId::NewId(); Event.WorldTick = Tick;
    Event.EventType = ControlledCheckpointEventType(); Event.PrimaryEntity = Current.EntityId;
    Event.bChronicleEligible = !AnchoredCopies.IsEmpty();
    Event.RelatedEntities = MoveTemp(AnchoredCopies);
    const auto Version=Current.bHasControlledManifestation?Current.ControlledManifestation.ActiveVersionId:FOGContentId();
    if (NativeMotion)
        Payload->SetObjectField(TEXT("native_kinematics"),FOGWorldBodyKinematicsService::Evidence(Presence,Version,Event.EventId,*NativeMotion));
    if (!FJsonSerializer::Serialize(Payload, TJsonWriterFactory<>::Create(&Event.PayloadJson)))
        return FailFoundationWorldSimulation(Error, TEXT("Controlled checkpoint receipt could not be serialized."));
    if (!Store.AppendWorldEvent(Event, Error) ||
        (NativeMotion && !FOGWorldBodyKinematicsService::Write(Store,Presence,Version,Event,*NativeMotion,Error)) ||
        !Transaction.Commit(Error)) return false;
    bChanged = true; return true;
}
