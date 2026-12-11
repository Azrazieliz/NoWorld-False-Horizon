#pragma once
#include "CoreMinimal.h"
#include "Objects/OGObjectActionDefinition.h"
#include "Persistence/OGWorldStore.h"

class UOGObjectOfferDefinition;
struct FOGObjectOfferSpecification;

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
    bool ReadActiveAuthoredAllocation(const FOGEntityId& Counterparty, const FOGObjectOfferSpecification& Spec,
        int64 Tick, bool& Active, FString& Error, const FString* ExpectedLegacyQuote=nullptr) const;
    bool PublishOfferInTransaction(const UOGObjectActionDefinition& Definition,
        const FOGEntityId& Counterparty, const FOGEntityId& AllowedRuler, int64 RemainingUses,
        int64 OpensTick, int64 ClosesTick, const FOGEntityId& RequestId, int64 WorldTick, FString& Error);
    bool ApplyImpl(const UOGObjectActionDefinition&,const FOGObjectActionPreview&,const FOGEntityId&,int64,
        bool&,TArray<FOGEntityId>&,FString&,bool bRequiresCallerTransaction);
    IOGWorldStore& Store;
};
