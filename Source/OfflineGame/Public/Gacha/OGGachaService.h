#pragma once

#include "CoreMinimal.h"
#include "Gacha/OGGachaDefinitions.h"
#include "Gacha/OGAcquisitionPlan.h"
#include "Persistence/OGWorldStore.h"

class FOGOptionalPackageHost;
class UOGGachaExecutionDefinition;

/** Exact existing account inputs; tickets retain authored priority. */
struct OFFLINEGAME_API FOGGachaPaymentPreview
{
    FOGContentId ResourceId; int64 Balance=0,Spend=0; bool bTicket=false;
};
struct OFFLINEGAME_API FOGGachaBatchPreview
{
    FOGEntityId RulerId; FOGContentId BannerId; int32 Count=0;
    TArray<FOGGachaPaymentPreview> Payments;
    FOGContentId BatchTicketId;
    FOGContentId DesignatedVersionId;
    FOGContentId DesignatedIdentityId;
    FName GuaranteedTicketRarity;
    FOGGachaStateRecord Pity;
    int32 NextTopRarityChanceBps=0;
    bool bAccessUnlocked=false,bCanPull=false;
    TArray<FString> MissingRequirements;
    FString ConfirmationToken;
};

/**
 * Deterministic, persistent acquisition service.
 *
 * Banner content is immutable definition data. Pity/guarantee state and owned
 * Manifestations live in the authoritative world store.
 */
class OFFLINEGAME_API FOGGachaService
{
public:
    explicit FOGGachaService(IOGWorldStore& InStore,FOGOptionalPackageHost* InPackageHost=nullptr)
        : Store(InStore), PackageHost(InPackageHost)
    {
    }

    bool Pull(
        const FOGGachaBannerDefinition& Banner,
        const FOGEntityId& RulerId,
        int64 WorldTick,
        int64 Seed,
        FOGGachaPullResult& OutResult,
        FString& OutError);

    /** All acquisitions, payment, pity and history succeed or roll back together. */
    bool PullBatch(const FOGGachaBannerDefinition& Banner, const FOGEntityId& RulerId,
        int64 WorldTick, int64 Seed, int32 Count,
        TArray<FOGGachaPullResult>& OutResults, FString& OutError);

    /** Read-only exact payment/pity quote; no RNG, ownership or persistence changes. */
    bool PreviewBatch(const FOGGachaBannerDefinition&,const FOGEntityId&,int64,int32,
        FOGGachaBatchPreview&,FString&,const FOGContentId& BatchTicketId=FOGContentId(),
        const FOGContentId& DesignatedVersionId=FOGContentId()) const;
    /** Read-only presentation snapshot. No draw, spending, or change to the pity counter. */
    bool PreviewOrdinaryRates(const FOGGachaBannerDefinition& Source,const FOGEntityId& Ruler,
        int64 Tick,FOGGachaBannerDefinition& Eligible,TArray<FOGGachaEntryChance>& Rates,FString& Error) const;
    static bool CalculateOrdinaryRates(const FOGGachaBannerDefinition& Eligible,
        const FOGGachaStateRecord& State,TArray<FOGGachaEntryChance>& Rates,FString& Error,bool bApplyGroupFloor=false);
    /** Validate the reviewed quote in the same root transaction as the acquisition. */
    bool PullBatchReviewed(const FOGGachaBannerDefinition&,const FOGEntityId&,int64,int64,int32,
        const FString&,TArray<FOGGachaPullResult>&,FString&,const FOGContentId& BatchTicketId=FOGContentId(),
        const FOGContentId& DesignatedVersionId=FOGContentId());

    /** Existing strategic/individual action owns the transaction and chooses an
     * installed execution rule. Never grants free NPC copies or fabricated pity. */
    bool ExecuteAuthored(const FOGContentId& RuleId,const FOGEntityId& Ruler,const FOGEntityId& SourceEvent,
        const FOGEntityId& Request,int64 Tick,bool& bApplied,TArray<FOGGachaPullResult>& Out,FString& Error);

    /** Flexible, resumable acquisition. A frame advances at most one draw;
     * operational scheduling does not cap the authorized total quantity. */
    bool PreviewPlan(const FOGAcquisitionPlanRequest&,int64 Tick,FOGAcquisitionPlanPreview&,FString&) const;
    bool StartPlan(const FOGAcquisitionPlanRequest&,int64 Tick,const FString& ConfirmationToken,
        FOGAcquisitionPlanView&,FString&);
    bool ReadPlan(const FOGEntityId& Plan,const FOGEntityId& Ruler,FOGAcquisitionPlanView&,FString&) const;
    bool ReadPlanResults(const FOGEntityId& Plan,const FOGEntityId& Ruler,int64 Tick,int64 ThroughOrdinal,
        int32 Limit,FOGAcquisitionResultPage& Out,FString& Error) const;
    bool ListPlans(const FOGEntityId& Ruler,TArray<FOGAcquisitionPlanView>&,FString&) const;
    /** ExpectedCompleted is the durable cursor. Retrying an already committed
     * cursor returns its original result, without spending or advancing again. */
    bool AdvancePlan(const FOGEntityId& Plan,const FOGEntityId& Ruler,int64 Tick,int64 ExpectedCompleted,
        FOGAcquisitionPlanView&,TArray<FOGGachaPullResult>&,FString&);
    bool CancelPlan(const FOGEntityId& Plan,const FOGEntityId& Ruler,int64 Tick,FOGAcquisitionPlanView&,FString&);
    bool PreviewContinuation(const FOGEntityId& Plan,const FOGEntityId& Ruler,int64 Tick,
        FOGAcquisitionPlanPreview& Out,FString& Error) const;
    bool ResumePlan(const FOGEntityId& Plan,const FOGEntityId& Ruler,int64 Tick,FOGAcquisitionPlanView&,FString&,
        const FString& ReviewedContinuation=FString());

    static bool ValidateBanner(
        const FOGGachaBannerDefinition& Banner,
        FString& OutError);

    /** Read-only exact D02 additive soft-pity quote in basis points. */
    static int32 CalculateTopRarityChanceBps(
        const FOGGachaBannerDefinition& Banner,
        int32 PullOrdinalSinceTop);

private:
    static int64 NextAcquisitionSeed(int64 Seed,int64 DrawCount);
    bool ReadCommittedPlanDraw(const FOGAcquisitionPlanView& View,int64 Ordinal,
        FOGGachaPullResult& Out,FString& Error,bool* FromHeroic=nullptr) const;
    bool ResolveEligibleBanner(const FOGGachaBannerDefinition& Source,const FOGEntityId& Ruler,int64 Tick,
        FOGGachaBannerDefinition& Out,FString& Error,bool* IneligiblePool=nullptr,
        FString* HeroicBindings=nullptr,const FOGContentId& ReviewedTicket=FOGContentId()) const;
    bool ReviewContinuationOffer(const FOGAcquisitionPlanView& View,int64 Tick,const FString& OriginalPin,
        FOGAcquisitionPlanPreview& Out,FString& EligiblePin,FString& Error) const;
    static bool ResolveTenPullReplacementRarity(const FOGGachaBannerDefinition& Banner,
        FName& OutRarity, FString& OutError);
    bool BuildBatchPreview(const FOGGachaBannerDefinition&,const FOGEntityId&,int64,int32,
        FOGGachaBatchPreview&,FString&,const FOGContentId& BatchTicketId,const FOGContentId& DesignatedVersionId) const;
    bool PullBatchInternal(const FOGGachaBannerDefinition&,const FOGEntityId&,int64,int64,int32,
        TArray<FOGGachaPullResult>&,FString&,bool bOwnTransaction,const FOGContentId& BatchTicketId=FOGContentId(),
        const FOGContentId& DesignatedVersionId=FOGContentId());
    bool PullInternal(const FOGGachaBannerDefinition& Banner, const FOGEntityId& RulerId,
        int64 WorldTick, int64 Seed, FOGGachaPullResult& OutResult,
        FString& OutError, bool bOwnTransaction,
        FName FinalPullReplacementRarity=NAME_None,const FOGContentId& BatchTicketId=FOGContentId(),
        const FOGEntityId& PaymentBatchId=FOGEntityId(),bool bFirstPrepaidPull=false,bool bPreserveBannerPity=false,
        const FOGGachaPoolEntry* Designation=nullptr,const FOGContentId& PreferredPaymentResource=FOGContentId(),
        const FString* ReviewedHeroicBindings=nullptr);
    IOGWorldStore& Store;
    FOGOptionalPackageHost* PackageHost=nullptr;
};
