#pragma once
#include "CoreMinimal.h"
#include "Objects/OGObjectActionDefinition.h"
#include "Persistence/OGWorldStore.h"

class UOGObjectOfferDefinition;
struct FOGObjectOfferSpecification;
struct FOGStandingSupplyTurn;
class FOGCanonicalClockRuntime;

/** Read-only projection of an issued production order; never grants ownership or advances work. */
struct OFFLINEGAME_API FOGOwnedObjectWorkView
{
    FOGEntityId ProjectId, IssuanceId, LocationId, AssigneeId;
    FString DisplayName, Witness;
    EOGProjectStatus Status=EOGProjectStatus::Active;
    FName Phase;
    int32 ProgressBps=0, HeldItemStacks=0, FinishedItemStacks=0;
    bool bDefinitionAvailable=false, bCommission=false, bPresent=false;
    bool bMayCancel=false, bMayCollect=false;
    EOGObjectEscrowDisposition Cancellation=EOGObjectEscrowDisposition::Retain;
    TMap<FOGContentId,int64> HeldResources;
};

/** One canonical transaction for use, crafting, repair and stocked exchanges.
 * No UI-provided prices/grants and no alternate item database or wallet. */
class OFFLINEGAME_API FOGObjectActionService
{
public:
    explicit FOGObjectActionService(IOGWorldStore& InStore):Store(InStore) {}
    bool Preview(const UOGObjectActionDefinition& Definition,const FOGObjectActionContext& Context,
        int64 WorldTick,FOGObjectActionPreview& Out,FString& Error) const;
    bool Apply(const UOGObjectActionDefinition& Definition,const FOGObjectActionPreview& Reviewed,
        const FOGEntityId& RequestId,int64 WorldTick,bool& AlreadyApplied,TArray<FOGEntityId>& CreatedItems,FString& Error);
    /** Native orchestration only: caller owns commit/rollback of an already-open Store transaction. */
    bool ApplyWithinTransaction(const UOGObjectActionDefinition& Definition,const FOGObjectActionPreview& Reviewed,
        const FOGEntityId& RequestId,int64 WorldTick,bool& AlreadyApplied,TArray<FOGEntityId>& CreatedItems,FString& Error);
    /** Existing object transaction with canonical World consequences. Timed actions issue a real Project. */
    bool Execute(const UOGObjectActionDefinition& Definition,const FOGObjectActionPreview& Reviewed,
        const FOGEntityId& RequestId,int64 WorldTick,const FOGWorldStrategicEffectExecutor& Effects,
        FOGCanonicalClockRuntime* Clock,bool& AlreadyApplied,TArray<FOGEntityId>& CreatedItems,
        FOGEntityId& OutProject,FString& Error);
    bool BeginWork(const UOGObjectActionDefinition& Definition,const FOGObjectActionPreview& Reviewed,
        const FOGEntityId& RequestId,int64 WorldTick,const FOGWorldStrategicEffectExecutor& Effects,
        FOGCanonicalClockRuntime* Clock,FOGEntityId& OutProject,FString& Error);
    bool AdvanceWork(const FOGEntityId& Project,int64 WorldTick,bool bOffline,
        const FOGWorldStrategicEffectExecutor& Effects,FOGCanonicalClockRuntime* Clock,
        int64& OutNextDue,FString& OutOutcomeJson,FString& Error);
    bool DescribeWorkConsequences(const FOGEntityId& Project,int64 WorldTick,
        TSharedPtr<FJsonObject>& Out,FString& Error) const;
    bool RefreshWorkDeadline(const FOGEntityId& Project,int64 WorldTick,FString& Error);
    bool ReadOwnedWork(const FOGEntityId& Project,const FOGEntityId& Ruler,int64 Tick,
        FOGOwnedObjectWorkView& Out,FString& Error);
    bool ListOwnedWorkPage(const FOGEntityId& Ruler,int64 Tick,const FOGWorldEventCursor& Before,
        TArray<FOGOwnedObjectWorkView>& Out,FOGWorldEventCursor& Next,int32& Unavailable,FString& Error);
    bool CancelWork(const FOGEntityId& Project,const FOGEntityId& Ruler,const FOGEntityId& Request,
        int64 WorldTick,FString& Error);
    bool InterruptWork(const FOGEntityId& Project,const FOGEntityId& Cause,int64 WorldTick,
        bool bCancel,const FString& Reason,FString& Error);
    /** Explicit collection of still-existing property, never a refund of consumed materials. */
    bool CollectWorkEscrow(const FOGEntityId& Project,const FOGEntityId& Ruler,const FOGEntityId& Request,
        int64 WorldTick,FString& Error);
    static bool WatchesEventType(FName Type);
    bool ObserveReceipt(const FOGEntityId& Event,int64 WorldTick,FString& Error);
    static bool ReadWorkReservation(const IOGWorldStore& Store,const FOGEntityId& Item,
        const FOGEntityId& ExcludedProject,bool& Reserved,FString& Error);
    /** Native shop/world producer publishes access, never creates stock/currency or an NPC.
     * RemainingUses=-1 is an explicit unlimited offer; zero closes it. */
    bool PublishOffer(const UOGObjectActionDefinition& Definition,const FOGEntityId& Counterparty,
        const FOGEntityId& AllowedRuler,int64 RemainingUses,int64 OpensTick,int64 ClosesTick,
        const FOGEntityId& RequestId,int64 WorldTick,FString& Error);
    /** Publish a bound NPC or station's authored profile as one transaction. */
    bool RestockOffers(const UOGObjectOfferDefinition& Profile,const FOGEntityId& Merchant,
        int64 Tick,FString& Error);
    static FOGEntityId AuthoredPublicationId(const FOGEntityId& Counterparty,
        const FOGContentId& PublicationId, const FOGContentId& ActionId);
    bool PublishOffers(const UOGObjectOfferDefinition& Profile, const FOGEntityId& Counterparty,
        int64 WorldTick, FString& Error);
    bool MatchesLegacyAuthoredOfferQuote(const FOGEntityId& Counterparty,
        const FOGObjectOfferSpecification& Spec,const FString& Quote,int64 Tick) const;
private:
    friend class FOGWorldStrategicRuntime;
    bool EnrollStandingSupply(const UOGObjectOfferDefinition& Profile,const FOGEntityId& Supplier,
        int64 Tick,FString& Error);
    bool ObserveStandingSupply(const FOGEntityId& Program,const FOGWorldDirectorScheduleRecord& Schedule,int64 Tick,bool bAssess,
        TSharedPtr<FJsonObject>& Result,FString& Error);
    bool RestockInScope(const UOGObjectOfferDefinition& Profile,const FOGEntityId& Merchant,
        int64 Tick,FString& Error,FOGStandingSupplyTurn* Turn);
    bool ReadActiveAuthoredAllocation(const FOGEntityId& Counterparty, const FOGObjectOfferSpecification& Spec,
        int64 Tick, bool& Active, FString& Error, const FString* ExpectedLegacyQuote=nullptr) const;
    bool PublishOfferInTransaction(const UOGObjectActionDefinition& Definition,
        const FOGEntityId& Counterparty, const FOGEntityId& AllowedRuler, int64 RemainingUses,
        int64 OpensTick, int64 ClosesTick, const FOGEntityId& RequestId, int64 WorldTick, FString& Error);
    bool ApplyImpl(const UOGObjectActionDefinition&,const FOGObjectActionPreview&,const FOGEntityId&,int64,
        bool&,TArray<FOGEntityId>&,FString&,bool bRequiresCallerTransaction,
        const FOGWorldStrategicEffectExecutor& Effects={},FOGCanonicalClockRuntime* Clock=nullptr,
        bool bCompletingWork=false);
    IOGWorldStore& Store;
};
