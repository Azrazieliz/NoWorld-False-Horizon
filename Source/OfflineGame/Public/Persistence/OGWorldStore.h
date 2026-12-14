#pragma once

#include "CoreMinimal.h"
#include "Characters/OGCharacterDefinitions.h"
#include "Content/OGContentId.h"
#include "Core/OGEntityId.h"
#include "Events/OGWorldEvent.h"
#include "Gacha/OGGachaDefinitions.h"
#include "Progression/OGProgressionRecords.h"
#include "Runtime/OGPackageReportManagementRecords.h"
#include "World/OGDispatchFactionWarRecords.h"
#include "World/OGItemKnowledgeCharacterRecords.h"
#include "Persistence/OGKnowledgeFactPage.h"
#include "World/OGRealityTimeRecords.h"
#include "World/OGStrategyExpansionRecords.h"
#include "World/OGTerritoryStateRecords.h"
#include "World/OGWorldStateRecords.h"

DECLARE_MULTICAST_DELEGATE_OneParam(FOGWorldStoreCommittedEvents,const TArray<FOGWorldEvent>&);

/** Clock selection only. This projection cannot stand in for a Director
 * schedule, resolver binding, decision provenance or a completion receipt. */
struct FOGDirectorQueueKey
{
    FOGEntityId ScheduleId;
    FOGContentId ContentId;
    FName Status;
    bool bHasStart=false;
    int64 Start=0;
    int64 Seed=0;

    static FOGDirectorQueueKey From(const FOGWorldDirectorScheduleRecord& S)
    { return {S.ScheduleId,S.ContentId,S.Status,S.bHasScheduledStartWorldTick,S.ScheduledStartWorldTick,S.ResolutionSeed}; }
    bool Matches(const FOGWorldDirectorScheduleRecord& S) const
    {
        return ScheduleId==S.ScheduleId && ContentId==S.ContentId && Status==S.Status &&
            bHasStart==S.bHasScheduledStartWorldTick && (!bHasStart || Start==S.ScheduledStartWorldTick) &&
            Seed==S.ResolutionSeed;
    }
};

/** Stack-only authority to publish an activation or terminal lifecycle change.
 * Schedule admission and exact replays do not need transition authority. */
class FOGDirectorLifecycleWriteAuthority final
{
private:
    friend class FOGWorldDirectorService;
    FOGDirectorLifecycleWriteAuthority() {}
    FOGDirectorLifecycleWriteAuthority(const FOGDirectorLifecycleWriteAuthority&) = delete;
    FOGDirectorLifecycleWriteAuthority& operator=(const FOGDirectorLifecycleWriteAuthority&) = delete;
};

/** Private Project service custody for installed plans, headers and their causal settlement. */
class FOGProjectWriteAuthority final
{
private:
    friend class FOGProjectService;
    FOGProjectWriteAuthority() {}
    FOGProjectWriteAuthority(const FOGProjectWriteAuthority&) = delete;
    FOGProjectWriteAuthority& operator=(const FOGProjectWriteAuthority&) = delete;
};

/** Stack-only authority to persist an admitted authored Dispatch lifecycle. */
class FOGDispatchWriteAuthority final
{
private:
    friend class FOGDispatchService;
    FOGDispatchWriteAuthority() {}
    FOGDispatchWriteAuthority(const FOGDispatchWriteAuthority&) = delete;
    FOGDispatchWriteAuthority& operator=(const FOGDispatchWriteAuthority&) = delete;
};

/** Non-persisted cache invalidation token, never a gameplay counter. */
struct FOGCanonicalReadStamp
{
    uint64 DatabaseEpoch=0;
    int64 LocalChanges=0;
    // SQLite connection-local observation number for other connections' commits.
    int64 DataVersion=0;
    // Nonzero only for a trusted action's active SQLite transaction. Never a
    // published cache stamp and never a persisted gameplay counter.
    uint64 TransactionEpoch=0;
    int32 TransactionDepth=0;
    bool operator==(const FOGCanonicalReadStamp& Other) const
    { return DatabaseEpoch==Other.DatabaseEpoch && LocalChanges==Other.LocalChanges && DataVersion==Other.DataVersion &&
        TransactionEpoch==Other.TransactionEpoch && TransactionDepth==Other.TransactionDepth; }
    bool operator!=(const FOGCanonicalReadStamp& Other) const { return !(*this==Other); }
};

/** Connection-local identity of one live transaction/savepoint. Unlike the
 * read stamp, its identity survives opening and closing child savepoints. */
struct FOGCanonicalTransactionFrame
{
    uint64 DatabaseEpoch=0;
    uint64 FrameId=0;
    int32 Depth=0;
    bool operator==(const FOGCanonicalTransactionFrame& Other) const
    { return DatabaseEpoch==Other.DatabaseEpoch && FrameId==Other.FrameId && Depth==Other.Depth; }
    bool operator!=(const FOGCanonicalTransactionFrame& Other) const { return !(*this==Other); }
};

class OFFLINEGAME_API IOGWorldStore
{
public:
    virtual ~IOGWorldStore() = default;

    virtual bool Open(const FString& AbsoluteDatabasePath, FString& OutError) = 0;
    /** Establish existing recovery identity without permission to create a World. */
    virtual bool OpenExisting(const FString&, FString& OutError)
    {
        OutError = TEXT("This World store does not support existing-image admission.");
        return false;
    }
    virtual void Close() = 0;
    virtual bool IsOpen() const = 0;

    /** Backends explicitly expose transaction ownership for cross-system atomic commands. */
    virtual bool IsWriteTransactionActive() const { return false; }
    /** Optional connection-local stamp for read projections. False means read afresh.
     * Only valid outside write transactions, and never compares different Store objects. */
    virtual bool TryGetCanonicalReadStamp(FOGCanonicalReadStamp& Out) const { Out={}; return false; }
    /** Trusted action evaluation only. Never publish or cache this uncommitted projection. */
    virtual bool TryGetActiveTransactionReadStamp(FOGCanonicalReadStamp& Out) const { Out={}; return false; }
    /** Stable frame identity for trusted multi-step writes; never persisted. */
    virtual bool TryGetActiveTransactionFrame(FOGCanonicalTransactionFrame& Out) const { Out={}; return false; }
    /** Actual successful outer commits/autocommit only. Feed lifetime is independent of the Store pointer. */
    virtual TSharedPtr<FOGWorldStoreCommittedEvents> GetCommittedEventFeed() { return nullptr; }
    virtual bool BeginTransaction(FString& OutError) = 0;
    virtual bool CommitTransaction(FString& OutError) = 0;
    virtual bool RollbackTransaction(FString& OutError) = 0;
    /** Native hypothetical execution against this actual Store. Its outer
     * frame can never commit or publish events; balanced child savepoints may
     * release into it. Unsupported backends must reject before any write. */
    virtual bool BeginRollbackOnlyTransaction(FString& OutError)
    { OutError=TEXT("This World store has no rollback-only execution scope."); return false; }
    /** Always discards the complete owned preview, including unbalanced
     * child frames and their buffered events. Never commits a transaction. */
    virtual bool EndRollbackOnlyTransaction(FString& OutError)
    { OutError=TEXT("This World store has no rollback-only execution scope."); return false; }
    virtual int32 GetSchemaVersion(FString& OutError) const = 0;

    virtual bool UpsertEntity(const FOGEntityId&, FName, int64, const FString&, FString&) = 0;
    virtual bool TryReadEntity(const FOGEntityId&, bool&, FName&, FString&, int64&, FString&) const = 0;
    /** Stable discovery of persisted autonomous lifecycles; entity payloads remain canonical. */
    virtual bool ListEntityIdsByKind(FName, TArray<FOGEntityId>& Out, FString& Error) const
    { Out.Reset(); Error=TEXT("This World store does not support entity-kind discovery."); return false; }

    /** Stable ascending UUID keyset. A full page returns its last identity as
     * Next; an empty/short page ends this pass. New identities preceding a
     * cursor are observed on the next pass, never silently skipped forever. */
    virtual bool ListEntityIdsByKindPage(FName Kind,const FOGEntityId& After,int32 Limit,
        TArray<FOGEntityId>& Out,FOGEntityId& Next,FString& Error) const
    {
        Out.Reset(); Next={};
        if (Kind.IsNone() || Limit<=0)
        { Error=TEXT("Entity paging requires an exact kind and a positive work budget."); return false; }
        TArray<FOGEntityId> All;
        if (!ListEntityIdsByKind(Kind,All,Error)) return false;
        All.Sort([](const auto& A,const auto& B){return A.ToString()<B.ToString();});
        const FString Key=After.IsValid()?After.ToString():FString();
        for (const auto& Id:All)
        {
            if (!Id.IsValid()) { Out.Reset(); Error=TEXT("Entity paging encountered an invalid retained identity."); return false; }
            if (After.IsValid() && Id.ToString()<=Key) continue;
            Out.Add(Id); if (Out.Num()==Limit) { Next=Id; break; }
        }
        return true;
    }

    virtual bool UpsertCharacterManifestation(const FOGCharacterManifestationRecord&, int64, FString&) = 0;
    virtual bool TryReadCharacterManifestation(const FOGEntityId&, bool&, FOGCharacterManifestationRecord&, FString&) const = 0;
    virtual bool ValidateOwnedVersionIdentity(const FOGContentId& Version,const FOGContentId& Identity,FString& Error) const = 0;
    virtual bool ListCharacterManifestationsByOwnerAndIdentity(
        const FOGEntityId&, const FOGContentId&, TArray<FOGCharacterManifestationRecord>&, FString&) const = 0;
    /** Read the next ordinary copy index inside the acquisition write.
     * Includes retired and converged copies. It is not a reservation. */
    virtual bool TryReadNextAcquisitionOrdinal(const FOGEntityId& Owner,const FOGContentId& Identity,
        int64 Tick,int64& Next,FString& Error) const
    {
        Next=0;
        if (!IsWriteTransactionActive() || !Owner.IsValid() || !Identity.IsValid() || Tick<0)
        { Error=TEXT("The acquisition order belongs to its owning transaction."); return false; }
        TArray<FOGCharacterManifestationRecord> Copies;
        if (!ListCharacterManifestationsByOwnerAndIdentity(Owner,Identity,Copies,Error)) return false;
        for (const auto& Copy:Copies)
        {
            if (Copy.OwningRulerId!=Owner || Copy.IdentityId!=Identity || Copy.AcquisitionWorldTick<0 ||
                Copy.AcquisitionWorldTick>Tick || Copy.AcquisitionOrdinal<0 || Copy.AcquisitionOrdinal==MAX_int64)
            { Error=TEXT("A retained copy has invalid or exhausted acquisition chronology."); return false; }
            Next=FMath::Max(Next,Copy.AcquisitionOrdinal+1);
        }
        return true;
    }
    virtual bool ListCharacterManifestationsByOwner(
        const FOGEntityId&, TArray<FOGCharacterManifestationRecord>&, FString&) const = 0;
    virtual bool SetManifestationLifecycle(
        const FOGEntityId&, FName, FString&) = 0;

    virtual bool UpsertGachaState(const FOGGachaStateRecord&, FString&) = 0;
    virtual bool TryReadGachaState(const FOGEntityId&, FName, bool&, FOGGachaStateRecord&, FString&) const = 0;

    virtual bool UpsertLocation(const FOGLocationRecord&, int64, FString&) = 0;
    virtual bool TryReadLocation(const FOGEntityId&, bool&, FOGLocationRecord&, FString&) const = 0;
    virtual bool UpsertWorldPresence(const FOGWorldPresenceRecord&, FString&) = 0;
    virtual bool TryReadWorldPresence(const FOGEntityId&, bool&, FOGWorldPresenceRecord&, FString&) const = 0;
    /** Location-scoped UUID keyset. A returned address is not proof of
     * perception, historic presence, availability, role, or commandability.
     * Consumers must reopen current presence and their own authority. */
    virtual bool ListPresentEntityIdsPage(const FOGEntityId& Location,FName Kind,
        const FOGEntityId& After,int32 Limit,TArray<FOGEntityId>& Out,FOGEntityId& Next,FString& Error) const
    {
        Out.Reset(); Next={}; Error.Reset();
        if (!Location.IsValid() || Kind.IsNone() || Limit<=0)
        { Error=TEXT("Local presence discovery needs a valid location, entity kind and page size."); return false; }
        FOGEntityId Cursor=After;
        do
        {
            TArray<FOGEntityId> Page; FOGEntityId Following;
            if (!ListEntityIdsByKindPage(Kind,Cursor,FMath::Min(Limit,128),Page,Following,Error))
            { Out.Reset(); return false; }
            if (Following.IsValid() && (Page.IsEmpty() || Page.Last()!=Following ||
                (Cursor.IsValid() && Following.ToString()<=Cursor.ToString())))
            { Error=TEXT("A local entity cursor did not advance."); Out.Reset(); return false; }
            for (const auto& Entity:Page)
            {
                bool Found=false; FOGWorldPresenceRecord Presence;
                if (!TryReadWorldPresence(Entity,Found,Presence,Error)) { Out.Reset(); return false; }
                if (!Found) continue;
                if (Presence.EntityId!=Entity)
                { Error=TEXT("A local presence belongs to a different entity."); Out.Reset(); return false; }
                if (Presence.LocationId!=Location) continue;
                Out.Add(Entity);
                if (Out.Num()==Limit) { Next=Entity; return true; }
            }
            Cursor=Following;
        } while (Cursor.IsValid());
        return true;
    }
    virtual bool UpsertKnowledgeFact(const FOGKnowledgeFactRecord&, FString&) = 0;
    virtual bool TryReadKnowledgeFact(const FOGEntityId&, FName, const FOGEntityId&, bool&, FOGKnowledgeFactRecord&, FString&) const = 0;
    virtual bool ListKnowledgeFactsByOwner(
        const FOGEntityId&, TArray<FOGKnowledgeFactRecord>&, FString&) const = 0;
    /** Same exact key+subject prefix as the planner. A cause witness may be
     * outside that prefix, but does not confer access to the omitted payload. */
    virtual bool ProjectOwnerKnowledge(const FOGEntityId& Owner,int64 Tick,const TArray<FName>& Keys,
        const FOGEntityId& Cause,int32 Limit,TArray<FOGKnowledgeFactRecord>& Out,bool& More,bool& Witness,FString& Error) const
    {
        Out.Reset(); More=false; Witness=false;
        if (!Owner.IsValid() || Tick<0 || Limit<=0)
        { Error=TEXT("Knowledge projection requires a current owner, clock and work allowance."); return false; }
        TArray<FOGKnowledgeFactRecord> All;
        if (!ListKnowledgeFactsByOwner(Owner,All,Error)) return false;
        All.Sort([](const auto& A,const auto& B)
            { return A.FactKey.ToString()+A.SubjectEntityId.ToString()<B.FactKey.ToString()+B.SubjectEntityId.ToString(); });
        for (auto& Fact:All)
        {
            if (Fact.OwnerEntityId!=Owner || Fact.UpdatedWorldTick>Tick || Fact.LearnedWorldTick>Tick) continue;
            if (Cause.IsValid() && Fact.SourceEventId==Cause) Witness=true;
            if (!Keys.Contains(Fact.FactKey)) continue;
            if (Out.Num()==Limit) { More=true; continue; }
            Out.Add(MoveTemp(Fact));
        }
        return true;
    }
    /** Bounded current owner knowledge, ordered by exact update tick descending,
     * stored fact spelling and subject ascending. Empty matching pages must
     * retain continuation; this is not a historical snapshot or knowledge cap. */
    virtual bool ListKnowledgeFactsPage(const FOGEntityId&, int64, int32,
        const FOGKnowledgeFactCursor&, TArray<FOGKnowledgeFactPageEntry>& Out,
        FOGKnowledgeFactCursor& Next, FString& Error) const
    { Out.Reset(); Next={}; Error=TEXT("This World store does not provide paged Knowledge reads."); return false; }

    virtual bool UpsertTerritory(const FOGTerritoryRecord&, int64, FString&) = 0;
    virtual bool TryReadTerritory(const FOGEntityId&, bool&, FOGTerritoryRecord&, FString&) const = 0;
    virtual bool UpsertLocationTerritory(const FOGLocationTerritoryRecord&, FString&, TOptional<int64> = {}) = 0;
    /** Geographic coverage, not sovereignty. A retained explicit zero is a
     * known absence, rather than a reason to fall back to a legacy root. */
    virtual bool ReadLocationTerritoryCoverage(const FOGEntityId&,const FOGEntityId&,int64,
        bool& bFound,int32& Coverage,FString& Error) const
    { bFound=false; Coverage=0; Error=TEXT("This World store cannot prove geographic coverage."); return false; }
    /** First-enrollment guard only. Includes zero, historical and future
     * coverage; never infer public territorial knowledge or control from it. */
    virtual bool HasRecordedLocationCoverage(const FOGEntityId&,bool& Any,FString& Error) const
    { Any=false; Error=TEXT("This World store cannot prove an unused geographic site."); return false; }
    virtual bool UpsertTerritoryClaim(const FOGTerritoryClaimRecord&, int64, FString&) = 0;
    virtual bool TryReadTerritoryClaim(const FOGEntityId&, bool&, FOGTerritoryClaimRecord&, FString&) const = 0;
    virtual bool ListTerritoryClaimsByTerritory(
        const FOGEntityId&, TArray<FOGTerritoryClaimRecord>&, FString&) const = 0;
    virtual bool ListTerritoryClaimsByRuler(
        const FOGEntityId&, TArray<FOGTerritoryClaimRecord>&, FString&) const = 0;
    virtual bool ListActiveClaimsForLocation(
        const FOGEntityId&, TArray<FOGTerritoryClaimRecord>&, FString&, int64 AsOfWorldTick = MAX_int64) const = 0;
    /** A covered claim born by observation may have a newer, unprovable state.
     * With no requested Ruler, any such claim can invalidate unique control. */
    virtual bool HasUnprovenLocationClaimState(const FOGEntityId& LocationId, int64 AsOfWorldTick,
        const FOGEntityId& RulerId, const FOGEntityId& RequiredTerritoryId, bool bHasOwnedClaim,
        bool& bOutUnproven, FString& OutError) const = 0;
    virtual bool UpsertRulerSovereigntyState(const FOGRulerSovereigntyStateRecord&, FString&) = 0;
    virtual bool TryReadRulerSovereigntyState(
        const FOGEntityId&, bool&, FOGRulerSovereigntyStateRecord&, FString&) const = 0;
    virtual bool UpsertRulerGachaAccess(const FOGRulerGachaAccessRecord&, FString&) = 0;
    virtual bool TryReadRulerGachaAccess(
        const FOGEntityId&, bool&, FOGRulerGachaAccessRecord&, FString&) const = 0;

    virtual bool UpsertDomainCore(const FOGDomainCoreRecord&, int64, FString&) = 0;
    virtual bool TryReadDomainCore(const FOGEntityId&, bool&, FOGDomainCoreRecord&, FString&) const = 0;
    virtual bool UpsertTerritoryDomainState(
        const FOGTerritoryDomainStateRecord&, FString&) = 0;
    virtual bool TryReadTerritoryDomainState(
        const FOGEntityId&, bool&, FOGTerritoryDomainStateRecord&, FString&) const = 0;
    virtual bool UpsertDomainCoreConcept(
        const FOGDomainCoreConceptRecord&, FString&) = 0;
    virtual bool ListDomainCoreConcepts(
        const FOGEntityId&, TArray<FOGDomainCoreConceptRecord>&, FString&) const = 0;
    virtual bool UpsertDomainCoreFusion(
        const FOGDomainCoreFusionRecord&, int64, FString&) = 0;
    virtual bool ListDomainCoreFusionsForResult(
        const FOGEntityId&, TArray<FOGDomainCoreFusionRecord>&, FString&) const = 0;
    virtual bool UpsertDomainCoreLineage(
        const FOGDomainCoreLineageRecord&, FString&) = 0;
    virtual bool ListDomainCoreLineage(
        const FOGEntityId&, TArray<FOGDomainCoreLineageRecord>&, FString&) const = 0;
    virtual bool SetResourceBalance(const FOGEntityId&, const FOGContentId&, int64, FString&, TOptional<int64> AppliedWorldTick = {}) = 0;
    virtual bool TryReadResourceBalance(const FOGEntityId&, const FOGContentId&, bool&, int64&, FString&, TOptional<int64> AsOfWorldTick = {}) const = 0;
    virtual bool UpsertProject(const FOGProjectRecord&, int64, FString&,
        const FOGProjectWriteAuthority* Authority = nullptr) = 0;
    virtual bool TryReadProject(const FOGEntityId&, bool&, FOGProjectRecord&, FString&) const = 0;

    virtual bool UpsertEntityRankState(const FOGEntityRankStateRecord&, FString&) = 0;
    virtual bool TryReadEntityRankState(
        const FOGEntityId&, bool&, FOGEntityRankStateRecord&, FString&) const = 0;

    virtual bool TryReadFactorInstance(
        const FOGEntityId&, bool&, FOGFactorInstanceRecord&, FString&) const = 0;
    virtual bool ListFactorInstancesByOwner(
        const FOGEntityId&, TArray<FOGFactorInstanceRecord>&, FString&) const = 0;
    virtual bool ListFactorLineageForChild(
        const FOGEntityId&, TArray<FOGFactorLineageRecord>&, FString&) const = 0;

    virtual bool UpsertEntityClass(const FOGEntityClassRecord&, FString&) = 0;
    virtual bool TryReadEntityClass(
        const FOGEntityId&, const FOGContentId&, bool&, FOGEntityClassRecord&, FString&) const = 0;
    virtual bool ListEntityClasses(
        const FOGEntityId&, TArray<FOGEntityClassRecord>&, FString&) const = 0;
    virtual bool TryReadGrandClassSeat(
        const FOGContentId&, bool&, FOGGrandClassSeatRecord&, FString&) const = 0;

    virtual bool ListEntitySkills(
        const FOGEntityId&, TArray<FOGEntitySkillRecord>&, FString&) const = 0;
    virtual bool ListSkillProvenance(
        const FOGEntityId&, const FOGContentId&, TArray<FOGSkillProvenanceRecord>&, FString&) const = 0;

    virtual bool UpsertManifestationRouteNode(
        const FOGManifestationRouteNodeRecord&, FString&,TOptional<int64> ObservationTick={}) = 0;
    virtual bool ListManifestationRouteNodes(
        const FOGEntityId&, TArray<FOGManifestationRouteNodeRecord>&, FString&) const = 0;
    virtual bool UpsertManifestationForm(
        const FOGManifestationFormRecord&, FString&,TOptional<int64> ObservationTick={}) = 0;
    virtual bool ListManifestationForms(
        const FOGEntityId&, TArray<FOGManifestationFormRecord>&, FString&) const = 0;
    virtual bool UpsertManifestationReinforcement(
        const FOGManifestationReinforcementRecord&, FString&) = 0;
    virtual bool TryReadManifestationReinforcement(
        const FOGEntityId&, bool&, FOGManifestationReinforcementRecord&, FString&) const = 0;

    virtual bool TryReadEntityTranscendenceState(
        const FOGEntityId&, bool&, FOGEntityTranscendenceStateRecord&, FString&) const = 0;
    virtual bool TryReadManifestationWorldFantasmState(
        const FOGEntityId&, bool&, FOGManifestationWorldFantasmStateRecord&, FString&) const = 0;
    virtual bool TryReadProtagonistWorldManifestationState(
        const FOGEntityId&, bool&, FOGProtagonistWorldManifestationStateRecord&, FString&) const = 0;

    virtual bool TryReadCharacterConvergence(
        const FOGEntityId&, bool&, FOGCharacterConvergenceRecord&, FString&) const = 0;
    virtual bool ListCharacterConvergencesByIdentity(
        const FOGContentId&, TArray<FOGCharacterConvergenceRecord>&, FString&) const = 0;
    virtual bool ListCharacterConvergenceSources(
        const FOGEntityId&, TArray<FOGCharacterConvergenceSourceRecord>&, FString&) const = 0;

    virtual bool UpsertTimeDomain(const FOGTimeDomainRecord&, int64, FString&) = 0;
    // Returns the selected mapping tick, the earliest known future tick, or INDEX_NONE.
    virtual bool TryReadTimeDomainMappingAt(const FOGEntityId&,int64,FOGTimeDomainRecord&,int64& KnownTick,FString&) const
    { KnownTick=INDEX_NONE; return true; }
    virtual bool TryReadNextTimeDomainMappingTick(const FOGEntityId&,int64,TOptional<int64>& Next,FString&) const
    { Next.Reset(); return true; }
    virtual bool TryReadTimeDomain(
        const FOGEntityId&, bool&, FOGTimeDomainRecord&, FString&) const = 0;
    virtual bool UpsertRealityNode(const FOGRealityNodeRecord&, int64, FString&) = 0;
    virtual bool TryReadRealityNode(
        const FOGEntityId&, bool&, FOGRealityNodeRecord&, FString&) const = 0;
    virtual bool ListChildRealityNodes(
        const FOGEntityId&, TArray<FOGRealityNodeRecord>&, FString&) const = 0;
    virtual bool UpsertJunction(const FOGJunctionRecord&, int64, FString&) = 0;
    virtual bool TryReadJunction(
        const FOGEntityId&, bool&, FOGJunctionRecord&, FString&) const = 0;
    virtual bool ListJunctionsFromReality(
        const FOGEntityId&, TArray<FOGJunctionRecord>&, FString&) const = 0;
    virtual bool UpsertWorldDirectorSchedule(
        const FOGWorldDirectorScheduleRecord&, int64, FString&,
        const FOGEntityId& DelayReceiptId = FOGEntityId(),
        const FOGDirectorLifecycleWriteAuthority* LifecycleAuthority = nullptr) = 0;
    virtual bool TryReadWorldDirectorSchedule(
        const FOGEntityId&, bool&, FOGWorldDirectorScheduleRecord&, FString&) const = 0;
    /** Ascending recovery candidates, not a claim that a timer is pending.
     * Every candidate still goes through the ordinary schedule/issuance reads. */
    virtual bool ListDirectorRegistrationCandidates(TArray<FOGEntityId>& Out,FString& Error) const
    { return ListEntityIdsByKind(TEXT("world_director_schedule"),Out,Error); }
    virtual bool ListWorldDirectorSchedulesByContent(
        const FOGContentId&, TArray<FOGWorldDirectorScheduleRecord>&, FString&) const = 0;
    virtual bool UpsertContentUnlockState(
        const FOGContentUnlockStateRecord&, FString&,
        const FOGDirectorLifecycleWriteAuthority* ReleaseAuthority = nullptr) = 0;
    virtual bool TryReadContentUnlockState(
        const FOGContentId&, bool&, FOGContentUnlockStateRecord&, FString&) const = 0;
    virtual bool UpsertOfflineSimulationState(
        const FOGOfflineSimulationStateRecord&, FString&) = 0;
    virtual bool TryReadOfflineSimulationState(
        const FOGEntityId&, bool&, FOGOfflineSimulationStateRecord&, FString&) const = 0;

    virtual bool ListDispatchIds(const FOGEntityId&,bool,TArray<FOGEntityId>& Out,FString& Error) const
    { Out.Reset(); Error=TEXT("This World store cannot list dispatches."); return false; }
    /** Internal exclusivity discovery, not a history query. Only active orders
     * and still-recovering terminal assignments are candidates; callers must
     * rejoin the issued order and authority before admitting a reservation. */
    virtual bool ListDispatchReservationIdsPage(const FOGEntityId& After,int32 Limit,
        TArray<FOGEntityId>& Out,FOGEntityId& Next,FString& Error) const
    { Out.Reset(); Next={}; Error=TEXT("This World store cannot list Dispatch reservations."); return false; }
    /** Internal dependency discovery, not shipment history or custody proof.
     * Scope is a route and/or a provider, OR one waiting endpoint. Active
     * reservations and waits have distinct statuses. Rejoin before use. */
    virtual bool ListShipmentDependencyIdsPage(const FOGEntityId& Route,const FOGEntityId& Provider,
        const FOGEntityId& Site,bool bWaiting,const FOGEntityId& After,int32 Limit,
        TArray<FOGEntityId>& Out,FOGEntityId& Next,FString& Error) const
    { Out.Reset(); Next={}; Error=TEXT("This World store cannot discover shipment dependencies."); return false; }
    /** Internal ecological candidate seek. Empty channel means an occupied
     * source under this exact parent unless bVacant explicitly requests
     * unoccupied candidates. A vacancy is not evidence that a species
     * previously lived here. A channel spans only the named
     * geographic ancestor, including vacant sites. A row is not movement,
     * harvest permission, or a grant of player knowledge. */
    virtual bool ListPopulationSitesPage(const FOGEntityId& Habitat,const FOGContentId& Species,
        const FOGContentId& Channel,const FOGEntityId& Exclude,const FOGEntityId& After,int32 Limit,
        TArray<TPair<FOGEntityId,FString>>& Out,FOGEntityId& Next,FString& Error,bool bVacant=false) const
    { Out.Reset(); Next={}; Error=TEXT("This World store cannot discover ecological dependencies."); return false; }
    /** Internal candidates only. One actor and either its current action
     * definition or its exact pending native handoff location. Rejoin actor,
     * site, owner, chronology, status and any movement receipt before use. */
    virtual bool ListExplorationContactsPage(const FOGEntityId& Actor,const FOGContentId& Definition,
        const FOGEntityId& HandoffLocation,const FOGEntityId& After,int32 Limit,
        TArray<FOGEntityId>& Out,FOGEntityId& Next,FString& Error) const
    { Out.Reset(); Next={}; Error=TEXT("This World store cannot discover physical exploration contacts."); return false; }
    /** Internal NPC approach seek. No navigation or knowledge authority.
     * Rejoin the active actor, tickets and parent Dispatch before moving. */
    virtual bool ListActiveDispatchPassages(const FOGEntityId& Actor,const FOGEntityId& After,int32 Limit,
        TArray<FOGEntityId>& Out,FOGEntityId& Next,FString& Error) const
    { Out.Reset(); Next={}; Error=TEXT("This World store cannot discover active Dispatch crossings."); return false; }
    /** Candidate reservation rows, not autonomous histories or an assertion
     * about which individual is able to move. Actual actor and bool rejoined. */
    virtual bool ListActivityReservationIdsPage(const FOGEntityId& After,int32 Limit,
        TArray<FOGEntityId>& Out,FOGEntityId& Next,FString& Error) const
    { Out.Reset(); Next={}; Error=TEXT("This World store cannot discover activity reservations."); return false; }
    /** Internal scheduler seek only. Completed and failed construction is
     * history. Eligibility and authority are never inferred from this index. */
    virtual bool ListConstructionWorkPage(bool Deferred,const FOGEntityId& After,int32 Limit,
        TArray<FOGEntityId>& Out,FOGEntityId& Next,FString& Error) const
    { Out.Reset(); Next={}; Error=TEXT("This World store cannot discover construction frontiers."); return false; }
    virtual bool UpsertDispatch(const FOGDispatchRecord&, int64, FString&,
        const FOGDispatchWriteAuthority* Authority = nullptr) = 0;
    virtual bool TryReadDispatch(const FOGEntityId&, bool&, FOGDispatchRecord&, FString&) const = 0;

    virtual bool ListDispatchObjectives(
        const FOGEntityId&, TArray<FOGDispatchObjectiveRecord>&, FString&) const = 0;
    virtual bool ListDispatchConstraints(
        const FOGEntityId&, TArray<FOGDispatchConstraintRecord>&, FString&) const = 0;

    virtual bool UpsertFaction(const FOGFactionRecord&, int64, FString&) = 0;
    virtual bool TryReadFaction(const FOGEntityId&, bool&, FOGFactionRecord&, FString&) const = 0;
    virtual bool ListFactionIdsLedBy(const FOGEntityId&,TArray<FOGEntityId>& Out,FString& Error) const
    { Out.Reset(); Error=TEXT("This World store cannot list factions by leader."); return false; }
    virtual bool UpsertFactionLink(const FOGFactionLinkRecord&, FString&) = 0;
    virtual bool TryReadFactionLink(const FOGEntityId&, const FOGEntityId&, EOGFactionLinkType, bool&, FOGFactionLinkRecord&, FString&) const = 0;

    virtual bool UpsertArmy(const FOGArmyRecord&, int64, FString&) = 0;
    virtual bool TryReadArmy(const FOGEntityId&, bool&, FOGArmyRecord&, FString&) const = 0;

    virtual bool UpsertArmyCapability(
        const FOGArmyCapabilityRecord&, FString&) = 0;
    virtual bool ListArmyCapabilities(
        const FOGEntityId&, TArray<FOGArmyCapabilityRecord>&, FString&) const = 0;

    virtual bool UpsertWar(const FOGWarRecord&, int64, FString&) = 0;
    virtual bool TryReadWar(const FOGEntityId&, bool&, FOGWarRecord&, FString&) const = 0;
    virtual bool UpsertWarFront(const FOGWarFrontRecord&, int64, FString&) = 0;
    virtual bool TryReadWarFront(
        const FOGEntityId&, bool&, FOGWarFrontRecord&, FString&) const = 0;
    virtual bool ListWarFronts(
        const FOGEntityId&, TArray<FOGWarFrontRecord>&, FString&) const = 0;
    virtual bool UpsertWarObjective(
        const FOGWarObjectiveRecord&, FString&) = 0;
    virtual bool ListWarObjectives(
        const FOGEntityId&, TArray<FOGWarObjectiveRecord>&, FString&) const = 0;
    virtual bool UpsertWarOrder(const FOGWarOrderRecord&, int64, FString&) = 0;
    virtual bool TryReadWarOrder(
        const FOGEntityId&, bool&, FOGWarOrderRecord&, FString&) const = 0;
    virtual bool ListWarOrders(
        const FOGEntityId&, TArray<FOGWarOrderRecord>&, FString&) const = 0;
    /** History only. Never feed an abbreviated row into adjudication. */
    virtual bool ListIssuedWarOrdersPage(const FOGEntityId& War,const FOGEntityId& Issuer,int64 At,
        const FOGIssuedOrderCursor& From,int32 Limit,FOGIssuedOrderPage& Out,FString& Error) const
    {
        Out={}; Error.Reset();
        if (!War.IsValid() || !Issuer.IsValid() || At<0 || Limit<=0 ||
            (From.bTowardNewer && !From.OrderId.IsValid()))
        { Error=TEXT("Command history needs a current campaign, issuer and valid page."); return false; }
        TArray<FOGWarOrderRecord> All;
        if (!ListWarOrders(War,All,Error)) return false;
        All.Sort([&](const auto& A,const auto& B)
        {
            if (A.IssuedWorldTick!=B.IssuedWorldTick)
                return From.bTowardNewer ? A.IssuedWorldTick<B.IssuedWorldTick : A.IssuedWorldTick>B.IssuedWorldTick;
            return From.bTowardNewer ? A.OrderId.ToString()>B.OrderId.ToString() : A.OrderId.ToString()<B.OrderId.ToString();
        });
        for (const auto& Row:All)
        {
            if (Row.WarId!=War || Row.IssuerEntityId!=Issuer || Row.IssuedWorldTick>At || !From.Accepts(Row)) continue;
            if (Out.Rows.Num()==Limit) { Out.Finish(From,true); return true; }
            Out.Rows.Add({Row.OrderId,Row.IntentId,Row.OutcomeState,Row.IssuedWorldTick});
        }
        Out.Finish(From,false); return true;
    }
    virtual bool UpsertWarParticipantHistory(
        const FOGWarParticipantHistoryRecord&, FString&) = 0;
    virtual bool ListWarParticipantHistory(
        const FOGEntityId&, TArray<FOGWarParticipantHistoryRecord>&, FString&) const = 0;

    virtual bool RequiresOwnedProjectExecution(const FOGProjectRecord&, bool&, FString&) const = 0;
    virtual bool UpsertProjectPhase(
        const FOGProjectPhaseRecord&, FString&,
        const FOGProjectWriteAuthority* Authority = nullptr) = 0;
    virtual bool ListProjectPhases(
        const FOGEntityId&, TArray<FOGProjectPhaseRecord>&, FString&) const = 0;
    virtual bool UpsertProjectAssignment(
        const FOGProjectAssignmentRecord&, FString&,
        const FOGProjectWriteAuthority* Authority = nullptr) = 0;
    virtual bool ListProjectAssignments(
        const FOGEntityId&, TArray<FOGProjectAssignmentRecord>&, FString&) const = 0;

    virtual bool UpsertCivilizationState(
        const FOGCivilizationStateRecord&, FString&) = 0;
    virtual bool ListCivilizationIds(TArray<FOGEntityId>& Out,FString& Error) const
    { Out.Reset(); Error=TEXT("This World store does not support civilization discovery."); return false; }
    /** Internal first-enrollment evidence for one Territory, not a public
     * history. Each key is a civilization and each value its start receipt.
     * Current allocations must still be read from the actual program. */
    virtual bool ListSettlementProgramStartsPage(const FOGEntityId&,const FOGEntityId&,int32,
        TArray<TPair<FOGEntityId,FOGEntityId>>& Out,FOGEntityId& Next,FString& Error) const
    { Out.Reset(); Next={}; Error=TEXT("This World store cannot prove prior settlement allocations."); return false; }
    virtual bool TryReadCivilizationState(
        const FOGEntityId&, bool&, FOGCivilizationStateRecord&, FString&) const = 0;
    virtual bool UpsertCivilizationDimension(
        const FOGCivilizationDimensionRecord&, FString&) = 0;
    virtual bool ListCivilizationDimensions(
        const FOGEntityId&, TArray<FOGCivilizationDimensionRecord>&, FString&) const = 0;

    virtual bool UpsertLogisticsRoute(
        const FOGLogisticsRouteRecord&, int64, FString&) = 0;
    virtual bool TryReadLogisticsRoute(
        const FOGEntityId&, bool&, FOGLogisticsRouteRecord&, FString&) const = 0;
    virtual bool ListLogisticsRoutesByOwner(
        const FOGEntityId&, TArray<FOGLogisticsRouteRecord>&, FString&) const = 0;

    virtual bool UpsertItemInstance(const FOGItemInstanceRecord&, int64, FString&) = 0;
    virtual bool TryReadItemInstance(
        const FOGEntityId&, bool&, FOGItemInstanceRecord&, FString&) const = 0;
    virtual bool ListItemInstancesByOwner(
        const FOGEntityId&, TArray<FOGItemInstanceRecord>&, FString&) const = 0;
    virtual bool UpsertItemModifier(const FOGItemModifierRecord&, FString&) = 0;
    virtual bool ListItemModifiers(
        const FOGEntityId&, TArray<FOGItemModifierRecord>&, FString&) const = 0;
    virtual bool UpsertEquipmentBinding(const FOGEquipmentBindingRecord&, FString&) = 0;
    virtual bool TryReadEquipmentBinding(
        const FOGEntityId&, const FOGContentId&, bool&, FOGEquipmentBindingRecord&, FString&) const = 0;
    // Global physical ownership lookup; never infer wearers from inventory ownership.
    virtual bool TryReadEquipmentBindingByItem(const FOGEntityId&, bool& Found,
        FOGEquipmentBindingRecord& Binding, FString& Error) const
    { Found=false; Binding=FOGEquipmentBindingRecord(); Error=TEXT("Store does not support authoritative equipment lookup."); return false; }
    virtual bool ListEquipmentBindings(
        const FOGEntityId&, TArray<FOGEquipmentBindingRecord>&, FString&) const = 0;
    virtual bool DeleteEquipmentBindingsForItem(
        const FOGEntityId&, FString&) = 0;
    virtual bool UpsertInventoryContainer(
        const FOGInventoryContainerRecord&, int64, FString&) = 0;
    virtual bool TryReadInventoryContainer(
        const FOGEntityId&, bool&, FOGInventoryContainerRecord&, FString&) const = 0;
    virtual bool ListInventoryContainersByOwner(
        const FOGEntityId&, TArray<FOGInventoryContainerRecord>&, FString&) const = 0;
    virtual bool UpsertContainerContent(const FOGContainerContentRecord&, FString&) = 0;
    virtual bool ListContainerContents(
        const FOGEntityId&, TArray<FOGContainerContentRecord>&, FString&) const = 0;
    virtual bool ListContainerPlacementsForItem(const FOGEntityId&,TArray<FOGContainerContentRecord>& Out,FString& Error) const
    { Out.Reset(); Error=TEXT("This World store cannot read item locations."); return false; }
    virtual bool DeleteContainerContentsForItem(
        const FOGEntityId&, FString&) = 0;
    virtual bool UpsertItemOwnerAffinity(
        const FOGItemOwnerAffinityRecord&, FString&) = 0;
    virtual bool TryReadItemOwnerAffinity(
        const FOGEntityId&, const FOGEntityId&, bool&, FOGItemOwnerAffinityRecord&, FString&) const = 0;
    virtual bool UpsertEquipmentProficiency(
        const FOGEquipmentProficiencyRecord&, FString&) = 0;
    virtual bool TryReadEquipmentProficiency(
        const FOGEntityId&, const FOGContentId&, bool&, FOGEquipmentProficiencyRecord&, FString&) const = 0;
    virtual bool ListEquipmentProficienciesByOwner(
        const FOGEntityId&, TArray<FOGEquipmentProficiencyRecord>&, FString&) const = 0;
    virtual bool UpsertManifestationPresentationState(
        const FOGManifestationPresentationStateRecord&, FString&) = 0;
    virtual bool TryReadManifestationPresentationState(
        const FOGEntityId&, bool&, FOGManifestationPresentationStateRecord&, FString&) const = 0;
    virtual bool UpsertOwnedPresentationUnlock(
        const FOGOwnedPresentationUnlockRecord&, FString&) = 0;
    virtual bool ListOwnedPresentationUnlocks(
        const FOGEntityId&, TArray<FOGOwnedPresentationUnlockRecord>&, FString&) const = 0;
    virtual bool UpsertEntityLanguage(const FOGEntityLanguageRecord&, FString&) = 0;
    virtual bool ListEntityLanguages(
        const FOGEntityId&, TArray<FOGEntityLanguageRecord>&, FString&) const = 0;
    virtual bool UpsertSemanticMemory(
        const FOGSemanticMemoryRecord&, int64, FString&) = 0;
    virtual bool TryReadSemanticMemory(
        const FOGEntityId&, bool&, FOGSemanticMemoryRecord&, FString&) const = 0;
    virtual bool ListSemanticMemoriesByOwner(
        const FOGEntityId&, TArray<FOGSemanticMemoryRecord>&, FString&) const = 0;
    /** Read in descending salience then ascending memory identity. A visitor
     * may look up supporting receipts but must not mutate this World. It can
     * stop the read successfully via Continue=false. SQLite streams one row
     * at a time; the fallback keeps non-SQL stores source-compatible. */
    virtual bool VisitSemanticMemoriesByOwner(const FOGEntityId& Owner,
        TFunctionRef<bool(const FOGSemanticMemoryRecord&,bool&)> Visit,FString& Error) const
    {
        TArray<FOGSemanticMemoryRecord> Rows;
        if (!ListSemanticMemoriesByOwner(Owner,Rows,Error)) return false;
        Rows.Sort([](const auto& A,const auto& B)
        { return A.SalienceBps==B.SalienceBps?A.MemoryId.ToString()<B.MemoryId.ToString():A.SalienceBps>B.SalienceBps; });
        for (const auto& Row:Rows)
        {
            if (Row.OwnerEntityId!=Owner)
            { Error=TEXT("Semantic memory enumeration crossed an owner boundary."); return false; }
            bool Continue=true;
            if (!Visit(Row,Continue)) return false;
            if (!Continue) break;
        }
        return true;
    }
    virtual bool UpsertNpcPromotionState(
        const FOGNpcPromotionStateRecord&, FString&) = 0;
    virtual bool TryReadNpcPromotionState(
        const FOGEntityId&, bool&, FOGNpcPromotionStateRecord&, FString&) const = 0;
    virtual bool UpsertCharacterAdultRuntimeState(
        const FOGCharacterAdultRuntimeStateRecord&, FString&) = 0;
    virtual bool TryReadCharacterAdultRuntimeState(
        const FOGEntityId&, bool&, FOGCharacterAdultRuntimeStateRecord&, FString&) const = 0;
    virtual bool UpsertHeroicRecord(
        const FOGHeroicRecord&, int64, FString&) = 0;
    virtual bool TryReadHeroicRecord(
        const FOGEntityId&, bool&, FOGHeroicRecord&, FString&) const = 0;
    virtual bool ListHeroicRecordsByIdentity(
        const FOGContentId&, TArray<FOGHeroicRecord>&, FString&) const = 0;

    virtual bool UpsertContentPackageRecord(
        const FOGContentPackageRecord&, FString&) = 0;
    virtual bool TryReadContentPackageRecord(
        const FOGContentId&, bool&, FOGContentPackageRecord&, FString&) const = 0;
    virtual bool ListContentPackageRecords(
        TArray<FOGContentPackageRecord>&, FString&) const = 0;
    /** Exclusive binary-ID seek. These internal IDs have no player
     * visibility authority. Callers must check each selected record. */
    virtual bool ListPackageIdsPage(const FOGContentId& Boundary,bool bReverse,int32 Limit,
        TArray<FOGContentId>& Out,FString& Error) const
    {
        Out.Reset();
        Error.Reset();
        if (Limit<=0 || (!Boundary.IsEmpty() && !Boundary.IsValid()))
        { Error=TEXT("Invalid package seek or page size."); return false; }
        TArray<FOGContentPackageRecord> All;
        if (!ListContentPackageRecords(All,Error)) return false;
        All.Sort([bReverse](const auto& A,const auto& B)
        {
            const int32 Order=A.PackageId.Value.Compare(B.PackageId.Value,ESearchCase::CaseSensitive);
            return bReverse?Order>0:Order<0;
        });
        for (const auto& Record:All)
        {
            const auto& Id=Record.PackageId;
            const int32 Order=Id.Value.Compare(Boundary.Value,ESearchCase::CaseSensitive);
            if (!Boundary.IsEmpty() && (bReverse?Order>=0:Order<=0)) continue;
            if (!Id.IsValid() || (!Out.IsEmpty() && Id==Out.Last()))
            { Error=TEXT("Invalid package page identity."); Out.Reset(); return false; }
            Out.Add(Id);
            if (Out.Num()==Limit) break;
        }
        return true;
    }
    virtual bool UpsertPackageDependency(
        const FOGPackageDependencyRecord&, FString&) = 0;
    /** Replacement is only legal within the native installation transaction. */
    virtual bool ClearPackageDependencies(const FOGContentId&,FString& Error)
    { Error=TEXT("This store does not support transactional dependency replacement."); return false; }
    virtual bool ListPackageDependencies(
        const FOGContentId&, TArray<FOGPackageDependencyRecord>&, FString&) const = 0;
    /** Direct reverse edges only, including inactive dependents. Native
     * storage resolves these by provider ID, without loading every manifest. */
    virtual bool ListPackageDependentIds(const FOGContentId& Provider,
        TArray<FOGContentId>& Out,FString& Error) const
    {
        Out.Reset();
        Error.Reset();
        if (!Provider.IsValid())
        { Error=TEXT("Package dependent lookup requires a valid provider."); return false; }
        TArray<FOGContentPackageRecord> Packages;
        if (!ListContentPackageRecords(Packages,Error)) return false;
        TArray<FOGContentId> Result;
        TSet<FOGContentId> Seen;
        for (const auto& Package:Packages)
        {
            TArray<FOGPackageDependencyRecord> Dependencies;
            if (!ListPackageDependencies(Package.PackageId,Dependencies,Error)) return false;
            for (const auto& Edge:Dependencies)
            {
                if (Edge.DependencyPackageId!=Provider) continue;
                if (!Edge.PackageId.IsValid() || Edge.PackageId!=Package.PackageId ||
                    !Edge.DependencyPackageId.IsValid() || Edge.PackageId==Provider ||
                    Edge.MinimumVersion<=0 || Seen.Contains(Edge.PackageId))
                { Error=TEXT("Malformed or duplicate package dependent."); return false; }
                Seen.Add(Edge.PackageId);
                Result.Add(Edge.PackageId);
            }
        }
        Result.Sort([](const FOGContentId& A,const FOGContentId& B)
        { return A.Value.Compare(B.Value,ESearchCase::CaseSensitive)<0; });
        Out=MoveTemp(Result);
        return true;
    }

    virtual bool UpsertReport(
        const FOGReportRecord&, int64, FString&) = 0;
    virtual bool TryReadReport(
        const FOGEntityId&, bool&, FOGReportRecord&, FString&) const = 0;
    virtual bool ListReportsByOwner(
        const FOGEntityId&, TArray<FOGReportRecord>&, FString&) const = 0;
    // Counters describe reports visible to this exact owner as of AtTick.
    // Failure is not an empty inbox. The native store streams metadata only.
    virtual bool CountReportsByOwnerAt(const FOGEntityId& Owner,int64 AtTick,
        int32& OutTotal,int32& OutUnread,FString& Error) const
    {
        OutTotal=OutUnread=0;
        Error.Reset();
        if (!Owner.IsValid() || AtTick<0)
        { Error=TEXT("Report counts require an owner and observation time."); return false; }
        TArray<FOGReportRecord> Rows;
        if (!ListReportsByOwner(Owner,Rows,Error)) return false;
        int32 Total=0,Unread=0;
        for (const auto& Row:Rows)
        {
            if (Row.CreatedWorldTick>AtTick) continue;
            if (Row.CreatedWorldTick<0 || Row.OwnerEntityId!=Owner || !Row.ReportId.IsValid() ||
                Row.Category.IsNone() || (Row.bAcknowledged && Row.AcknowledgedWorldTick<Row.CreatedWorldTick))
            { Error=TEXT("A delivered report has invalid ownership or chronology."); return false; }
            if (Row.SourceWorldEventId.IsValid())
            {
                FName Type;
                FOGEntityId Primary;
                bool bFound=false;
                int64 SourceTick=-1;
                if (!TryReadWorldEventIdentity(Row.SourceWorldEventId,bFound,Type,Primary,SourceTick,Error)) return false;
                if (!bFound || SourceTick<0 || SourceTick>Row.CreatedWorldTick)
                { Error=TEXT("A delivered report has invalid source evidence."); return false; }
            }
            ++Total;
            if (!Row.bAcknowledged || Row.AcknowledgedWorldTick>AtTick) ++Unread;
        }
        OutTotal=Total;
        OutUnread=Unread;
        return true;
    }
    virtual bool ListUnreadReportsByOwner(const FOGEntityId& Owner, int32 MinimumPriority,
        TArray<FOGReportRecord>& Out, FString& Error) const
    {
        if (!ListReportsByOwner(Owner, Out, Error)) return false;
        Out.RemoveAll([&](const auto& Report) { return Report.bAcknowledged || Report.Priority < MinimumPriority; });
        return true;
    }
    virtual bool UpsertReportDelivery(
        const FOGReportDeliveryRecord&, FString&) = 0;
    virtual bool TryReadReportDelivery(
        const FOGEntityId&, FName, bool&, FOGReportDeliveryRecord&, FString&) const = 0;
    virtual bool ListReportDeliveries(
        const FOGEntityId&, TArray<FOGReportDeliveryRecord>&, FString&) const = 0;

    virtual bool UpsertManifestationManagementMetadata(
        const FOGManifestationManagementMetadataRecord&, FString&) = 0;
    virtual bool TryReadManifestationManagementMetadata(
        const FOGEntityId&, bool&, FOGManifestationManagementMetadataRecord&, FString&) const = 0;
    virtual bool UpsertManifestationContextSelection(
        const FOGManifestationContextSelectionRecord&, FString&) = 0;
    virtual bool TryReadManifestationContextSelection(
        const FOGEntityId&, const FOGContentId&, bool&, FOGManifestationContextSelectionRecord&, FString&) const = 0;

    virtual bool UpsertContentPackage(const FOGContentId&, int32, const FString&, bool, bool, const FString&, FString&) = 0;
    virtual bool SetContentPackageActivated(const FOGContentId&, bool, FString&) = 0;
    virtual bool IsContentPackageActivated(const FOGContentId&, bool&, bool&, FString&) const = 0;

    virtual bool AppendWorldEvent(const FOGWorldEvent&, FString&) = 0;
    virtual bool TryReadWorldEvent(
        const FOGEntityId&, bool&, FOGWorldEvent&, FString&) const = 0;
    /** Exact ledger identity only. Not a substitute for payload, related-party,
     * knowledge or outcome proof. A construction receipt can contain an atlas. */
    virtual bool TryReadWorldEventIdentity(const FOGEntityId& Id,bool& Found,FName& Type,
        FOGEntityId& Primary,int64& Tick,FString& Error) const
    {
        Found=false; Type=NAME_None; Primary={}; Tick=-1;
        FOGWorldEvent Event;
        if (!TryReadWorldEvent(Id,Found,Event,Error)) return false;
        if (Found)
        {
            if (Event.EventId!=Id) { Error=TEXT("Event identity mismatch."); return false; }
            Type=Event.EventType; Primary=Event.PrimaryEntity; Tick=Event.WorldTick;
        }
        return true;
    }
    virtual bool ListWorldEvents(
        const FOGEntityId&, FName, bool, int32,
        TArray<FOGWorldEvent>&, FString&) const = 0;
    /** Receipt ingestion follows append order, including late historical receipts.
     * The persisted cursor is an event identity, never an implementation row number. */
    virtual bool ListWorldEventsAfterEvent(const FOGEntityId& After,int32 Limit,
        TArray<FOGWorldEvent>& Out,FString& Error) const
    {
        Out.Reset(); Error=TEXT("This World store does not support durable canonical receipt ingestion."); return false;
    }
    /** Strict append order of two retained receipts, including equal-tick
     * events. This does not infer a World-time relation or chronology from
     * UUIDs. Missing history returns bComparable=false, never a reversal. */
    virtual bool WasEventAppendedBefore(const FOGEntityId& Earlier,const FOGEntityId& Later,
        bool& bComparable,bool& bBefore,FString& Error) const
    {
        bComparable=false; bBefore=false; Error.Reset();
        if (!Earlier.IsValid() || !Later.IsValid()) return true;
        FOGEntityId Cursor; bool EarlierSeen=false,LaterSeen=false;
        for (;;)
        {
            TArray<FOGWorldEvent> Page;
            if (!ListWorldEventsAfterEvent(Cursor,64,Page,Error)) return false;
            if (Page.IsEmpty()) return true;
            for (const auto& Event:Page)
            {
                if (!Event.EventId.IsValid() || Event.EventId==Cursor)
                { Error=TEXT("Canonical receipt order has no advancing key."); return false; }
                Cursor=Event.EventId;
                EarlierSeen|=Cursor==Earlier; LaterSeen|=Cursor==Later;
                if (EarlierSeen && LaterSeen)
                { bComparable=true; bBefore=Earlier!=Later && Cursor==Later; return true; }
            }
        }
    }
    /** Optional bounded keyset paging for gameplay evidence beyond the newest window. */
    virtual bool ListWorldEventsPage(const FOGEntityId& Entity, FName Type, bool bChronicleOnly,
        int32 Limit, const FOGWorldEventCursor& Before, TArray<FOGWorldEvent>& Out,
        FOGWorldEventCursor& Next, FString& Error) const
    {
        Out.Reset(); Next = FOGWorldEventCursor();
        if (Before.EventId.IsValid())
        { Error = TEXT("This world store does not support paged event history."); return false; }
        if (!ListWorldEvents(Entity, Type, bChronicleOnly, Limit, Out, Error)) return false;
        if (Out.Num() == Limit && !Out.IsEmpty()) { Next.WorldTick = Out.Last().WorldTick; Next.EventId = Out.Last().EventId; }
        return true;
    }

    virtual bool BackupTo(const FString&, FString&) = 0;
    virtual bool RestoreFrom(const FString&, FString&) = 0;
    /** Full canonical schema, semantic and integrity admission. Fail closed
     * for stores which do not implement this proof. */
    virtual bool RunApplicationValidation(FString& OutReport, FString& OutError) const
    {
        OutReport.Reset();
        OutError = TEXT("This World store does not support canonical application validation.");
        return false;
    }
    virtual bool RunIntegrityCheck(FString&, FString&) const = 0;
    virtual bool Checkpoint(FString&) = 0;

    virtual const FString& GetDatabasePath() const = 0;

private:
    // Visit exactly the registered IDs in registry order. No unregistered
    // future schedules or historical timelines are exposed by this read.
    friend class FOGCanonicalClockRuntime;
    virtual bool VisitDirectorQueueKeys(const TArray<FOGEntityId>&,
        TFunctionRef<bool(int32,const FOGDirectorQueueKey&)>,bool& bSupported,FString&) const
    { bSupported=false; return true; }

    // Read acceleration belongs only to the existing strategic authority. No
    // gameplay producer may acknowledge another subject's dirty observation.
    // Stores without a transactional index retain the complete discovery path.
    friend class FOGWorldStrategicRuntime;
    virtual bool ObserveProjectRetentions(const FOGEntityId&,const TArray<FOGEntityId>&,bool,FString&)
    { return true; }
    virtual bool CompleteProjectRetentionPass(FString&) { return true; }
    friend struct FOGWorkReservationReader;
    /** A candidate ID is not a reservation. The object service must still
     * inspect each current active Project with its own exact exclusion. */
    virtual bool ListWorkReservationCandidates(const FOGEntityId&,TArray<FOGEntityId>& Out,FString& Error) const
    { return ListEntityIdsByKind(TEXT("project"),Out,Error); }
    virtual bool ObserveMilitaryBindings(const FOGEntityId&,const TArray<FOGEntityId>&,const FOGEntityId&,bool,FString&)
    { return true; }
    friend struct FOGMilitaryCandidateReader;
    /** False: actual force IDs. True: the encounter roster, not arbitrary
     * geographic access. These IDs confer neither custody nor contact. */
    virtual bool ListMilitaryCandidates(bool,const TArray<FOGEntityId>&,TArray<FOGEntityId>& Out,FString& Error) const
    { return ListEntityIdsByKind(TEXT("military_operation"),Out,Error); }
    friend struct FOGMerchantLotReader;
    virtual bool ListMerchantStockPage(const FOGEntityId&,const FOGContentId&,const FOGContentId&,const FOGContentId&,
        const FOGEntityId&,int32,TArray<FOGItemInstanceRecord>&,FOGEntityId&,bool& bIndexed,FString&) const
    { bIndexed=false; return true; }
    virtual bool PrepareStrategicDiscovery(int64,int64,bool,bool& bIncremental,FString&)
    { bIncremental=false; return true; }
    virtual bool ListStrategicChangesPage(FName,const FOGEntityId&,int32,TArray<FOGEntityId>&,FOGEntityId&,FString& Error) const
    { Error=TEXT("This World store has no transactional lifecycle invalidation index."); return false; }
    virtual bool ObserveStrategicWake(FName,const FOGEntityId&,int64,bool,FString&,
        const FOGEntityId& = FOGEntityId(),const FOGEntityId& = FOGEntityId()) { return true; }

    // Dispatch creation admits the ordered mandatory objectives and hard
    // constraints, not a later generic strategic mutation.
    friend class FOGDispatchService;
    virtual bool UpsertDispatchObjective(
        const FOGDispatchObjectiveRecord&, FString&) = 0;
    virtual bool UpsertDispatchConstraint(
        const FOGDispatchConstraintRecord&, FString&) = 0;

    // World Fantasm mutations require the qualified service's exact published
    // Origin Rarity evidence and encounter/lifecycle admission.
    friend class FOGHigherOrderProgressionService;
    virtual bool UpsertEntityTranscendenceState(
        const FOGEntityTranscendenceStateRecord&, FString&) = 0;
    virtual bool UpsertManifestationWorldFantasmState(
        const FOGManifestationWorldFantasmStateRecord&, FString&) = 0;

    // Learning and provenance must commit under one causal service decision.
    friend class FOGCharacterProgressionService;
    // Factor lineage and mutable expression must be written with their committed receipt.
    friend class FOGFactorService;
    virtual bool UpsertFactorInstance(const FOGFactorInstanceRecord&, int64, FString&) = 0;
    virtual bool UpsertFactorLineage(const FOGFactorLineageRecord&, FString&) = 0;
    virtual bool UpsertEntitySkill(const FOGEntitySkillRecord&, FString&) = 0;
    virtual bool UpsertSkillProvenance(const FOGSkillProvenanceRecord&, FString&) = 0;

    // Grand seat mutations belong to the lifecycle service, which checks
    // retained chronology and commits each changed seat with its receipt.
    friend class FOGClassRecognitionService;
    virtual bool UpsertGrandClassSeat(const FOGGrandClassSeatRecord&, FString&) = 0;
    virtual bool DeleteGrandClassSeat(const FOGContentId&, FString&) = 0;

    // First anchors are written only after the actual route establishes
    // eligibility; the writer also admits the exact as-of claim atomically.
    friend class FOGTerritoryControlService;
    friend class FOGFoundationWorldSimulationRuntime;
    virtual bool SetManifestationAnchor(
        const FOGEntityId&, const FOGEntityId&, int64, FString&) = 0;

    // Source links are written by the Convergence transaction that retires them.
    friend class FOGGrandConvergenceService;
    virtual bool UpsertCharacterConvergence(
        const FOGCharacterConvergenceRecord&, int64, FString&) = 0;
    virtual bool UpsertManifestationWithVersionEvidence(
        const FOGCharacterManifestationRecord&, int64, FString&) = 0;
    virtual bool UpsertCharacterConvergenceSource(
        const FOGCharacterConvergenceSourceRecord&, FString&) = 0;

    // Intrinsic personal Worlds have no collectible rarity or template
    // shortcut; only the service's canonical protagonist admission can write.
    virtual bool UpsertProtagonistWorldManifestationState(
        const FOGProtagonistWorldManifestationStateRecord&, FString&) = 0;
};
