#include "Gacha/OGGachaService.h"
#include "Progression/OGHigherOrderProgressionService.h"

#include "Events/OGWorldEvent.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "Gacha/OGRulerGachaAccessService.h"
#include "World/OGCharacterWorldStateService.h"
#include "Random/OGDeterministicRng.h"
#include "Math/OGCheckedTimeProjection.h"

namespace
{
const FName OriginRarityOrder[] = {
    TEXT("R"), TEXT("SR"), TEXT("SSR"), TEXT("UR"), TEXT("LR"), TEXT("MR")
};

int32 OriginRarityRank(FName Rarity)
{
    for (int32 Index = 0; Index < UE_ARRAY_COUNT(OriginRarityOrder); ++Index)
        if (OriginRarityOrder[Index] == Rarity) return Index;
    return INDEX_NONE;
}

int64 DrawWeightOrdinal(FOGDeterministicRng& Rng,int64 Total)
{
    // Keep every previously admitted banner's draw stream unchanged, down
    // to the number of rejected samples. Larger totals could not be played
    // before. Each positive int32 weight and the TArray count together fit
    // in signed int64, but a sum need not fit in int32.
    if (Total<=MAX_int32) return Rng.NextRange(0,static_cast<int32>(Total));
    const uint64 Span=static_cast<uint64>(Total);
    const uint64 Threshold=(uint64(0)-Span)%Span;
    for (;;)
    {
        const uint64 Sample=Rng.NextUInt64();
        if (Sample>=Threshold) return static_cast<int64>(Sample%Span);
    }
}

bool SelectWeightedEntry(
    const FOGGachaBannerDefinition& Banner,
    FOGDeterministicRng& Rng,
    int32 PullOrdinalSinceTop,
    bool bTopOnly,
    bool bFeaturedTopOnly,
    bool bUnfeaturedTopOnly,
    FName ExactRarity,
    int32& OutIndex,
    FString& OutError)
{
    // The reviewed soft-pity rule adds percentage POINTS to top-rarity
    // probability, not a multiplier to entry weights.
    const bool bAdditivePity = !bTopOnly && !bFeaturedTopOnly &&
        !bUnfeaturedTopOnly && ExactRarity.IsNone() && Banner.SoftPityStart > 0 &&
        PullOrdinalSinceTop > Banner.SoftPityStart &&
        Banner.SoftPityBonusPerPullBps > 0;
    bool bSoftTop = false;
    if (bAdditivePity)
    {
        const int32 EffectiveTopBps =
            FOGGachaService::CalculateTopRarityChanceBps(Banner, PullOrdinalSinceTop);
        bSoftTop = Rng.NextRange(0, 10000) < EffectiveTopBps;
    }
    const auto WeightOf=[&](const FOGGachaPoolEntry& Entry)->int64
    {
        const bool bTop = Entry.Rarity == Banner.TopRarity;

        if ((bTopOnly && !bTop) ||
            (bFeaturedTopOnly && (!bTop || !Entry.bFeatured)) ||
            (bUnfeaturedTopOnly && (!bTop || Entry.bFeatured)) ||
            (!ExactRarity.IsNone() && Entry.Rarity != ExactRarity) ||
            (bAdditivePity && bTop != bSoftTop) || Entry.Weight<=0) return 0;
        return Entry.Weight;
    };
    int64 TotalWeight=0;
    for (const auto& Entry:Banner.Entries) TotalWeight+=WeightOf(Entry);

    if (TotalWeight <= 0)
    {
        OutError = TEXT("No eligible gacha entry remains after pity/guarantee filtering.");
        return false;
    }

    const int64 Roll=DrawWeightOrdinal(Rng,TotalWeight);

    int64 Cursor = 0;
    for (int32 Index = 0; Index < Banner.Entries.Num(); ++Index)
    {
        Cursor+=WeightOf(Banner.Entries[Index]);
        if (Roll < Cursor)
        {
            OutIndex = Index;
            return true;
        }
    }

    OutError = TEXT("Gacha weighted selection failed unexpectedly.");
    return false;
}
}

int64 FOGGachaService::NextAcquisitionSeed(int64 Seed,int64 DrawCount)
{
    // Advance the unsigned stream before mapping its bits back to the
    // existing signed storage field. No signed addition may wrap here.
    const uint64 Bits=static_cast<uint64>(Seed)+static_cast<uint64>(DrawCount)+uint64(1);
    return Bits<=static_cast<uint64>(MAX_int64)?static_cast<int64>(Bits):
        MIN_int64+static_cast<int64>(Bits-(uint64(1)<<63));
}

int32 FOGGachaService::CalculateTopRarityChanceBps(
    const FOGGachaBannerDefinition& Banner, int32 PullOrdinalSinceTop)
{
    if (Banner.HardPity > 0 && PullOrdinalSinceTop >= Banner.HardPity)
        return 10000;
    int64 All = 0;
    int64 Top = 0;
    for (const FOGGachaPoolEntry& Entry : Banner.Entries)
    {
        if (Entry.Weight <= 0) continue;
        All += Entry.Weight;
        if (Entry.Rarity == Banner.TopRarity) Top += Entry.Weight;
    }
    if (All <= 0) return 0;
    // floor(2*x) followed by half-up rounding is the same rule as the
    // original (Top*10000+All/2)/All without its intermediate overflow.
    std::uint64_t TwiceBps=0;
    if (!OGCheckedTimeProjection::TryMulDiv(Top,20000,All,TwiceBps)) return 0;
    const int64 BaseBps=static_cast<int64>((TwiceBps+1)/2);
    const int64 Bonus = PullOrdinalSinceTop > Banner.SoftPityStart &&
        Banner.SoftPityStart > 0
        ? static_cast<int64>(PullOrdinalSinceTop - Banner.SoftPityStart) *
            static_cast<int64>(Banner.SoftPityBonusPerPullBps)
        : 0;
    return static_cast<int32>(FMath::Clamp<int64>(BaseBps + Bonus, 0, 10000));
}

bool FOGGachaService::CalculateOrdinaryRates(const FOGGachaBannerDefinition& Banner,
    const FOGGachaStateRecord& State,TArray<FOGGachaEntryChance>& Rates,FString& Error,bool bApplyGroupFloor)
{
    Rates.Reset();
    if (!ValidateBanner(Banner,Error)) return false;
    if (State.PullsSinceTopRarity<0 || State.PullsSinceTopRarity==MAX_int32)
    { Error=TEXT("Invalid pity counter."); return false; }
    int64 Top=0, Other=0, Featured=0, Standard=0;
    for (const auto& Entry:Banner.Entries)
        if (Entry.Rarity==Banner.TopRarity)
        {
            Top+=Entry.Weight;
            (Entry.bFeatured?Featured:Standard)+=Entry.Weight;
        }
        else Other+=Entry.Weight;
    const int32 Ordinal=State.PullsSinceTopRarity+1;
    const bool Hard=Ordinal>=Banner.HardPity;
    const bool Soft=!Hard && Banner.SoftPityStart>0 && Ordinal>Banner.SoftPityStart &&
        Banner.SoftPityBonusPerPullBps>0;
    const double PTop=Hard?1.0:Soft?CalculateTopRarityChanceBps(Banner,Ordinal)/10000.0:
        static_cast<double>(Top)/static_cast<double>(Top+Other);
    if (PTop<1.0 && Other==0)
    { Error=TEXT("The current ordinary draw distribution is unavailable."); return false; }
    for (const auto& Entry:Banner.Entries)
    {
        FOGGachaEntryChance Row; Row.Entry=Entry;
        if (Entry.Rarity!=Banner.TopRarity)
            Row.Probability=(!Soft && !Hard)?static_cast<double>(Entry.Weight)/static_cast<double>(Top+Other):
                (Other>0?(1.0-PTop)*Entry.Weight/Other:0.0);
        else if (!Banner.bFeaturedGuaranteeAfterMiss)
            Row.Probability=PTop*Entry.Weight/Top;
        else
        {
            const double PFeatured=State.bFeaturedGuarantee?1.0:0.5;
            Row.Probability=PTop*(Entry.bFeatured?PFeatured:1.0-PFeatured)*Entry.Weight/
                (Entry.bFeatured?Featured:Standard);
        }
        Rates.Add(MoveTemp(Row));
    }
    if (bApplyGroupFloor)
    {
        // The tenth ordinary slot is rolled first. Only the below-floor
        // probability is redistributed onto the authored replacement pool;
        // the featured redirect still happens after top rarity is selected.
        FName Replacement;
        if (!ResolveTenPullReplacementRarity(Banner,Replacement,Error)) { Rates.Reset(); return false; }
        double Displaced=0; int64 ReplacementWeight=0;
        for (auto& Row:Rates)
        {
            if (OriginRarityRank(Row.Entry.Rarity)<OriginRarityRank(Banner.TenPullFloorRarity))
            { Displaced+=Row.Probability; Row.Probability=0; }
            if (Row.Entry.Rarity==Replacement) ReplacementWeight+=Row.Entry.Weight;
        }
        for (auto& Row:Rates)
        {
            if (Row.Entry.Rarity!=Replacement) continue;
            if (Replacement==Banner.TopRarity && Banner.bFeaturedGuaranteeAfterMiss)
            {
                const double PFeatured=State.bFeaturedGuarantee?1.0:0.5;
                Row.Probability+=Displaced*(Row.Entry.bFeatured?PFeatured:1.0-PFeatured)*Row.Entry.Weight/
                    (Row.Entry.bFeatured?Featured:Standard);
            }
            else Row.Probability+=Displaced*Row.Entry.Weight/ReplacementWeight;
        }
    }
    return true;
}

bool FOGGachaService::ValidateBanner(
    const FOGGachaBannerDefinition& Banner,
    FString& OutError)
{
    OutError.Reset();

    if (!Banner.BannerId.IsValid() ||
        Banner.PityCategory.IsNone() ||
        !Banner.CurrencyId.IsValid() ||
        Banner.PullCost < 0 ||
        Banner.TopRarity.IsNone() ||
        Banner.HardPity <= 0 ||
        Banner.SoftPityStart < 0 ||
        Banner.SoftPityStart >= Banner.HardPity ||
        Banner.SoftPityBonusPerPullBps < 0 ||
        Banner.Entries.IsEmpty())
    {
        OutError = TEXT("Gacha banner has invalid identity, cost, pity, or pool configuration.");
        return false;
    }

    if (OriginRarityRank(Banner.TenPullFloorRarity) < OriginRarityRank(TEXT("SR")))
    {
        OutError = TEXT("The authored ten-pull floor must be an Origin Rarity of SR or higher.");
        return false;
    }

    TSet<FOGContentId> SeenTickets;
    for (const FOGContentId& TicketId :
         Banner.CompatibleTicketIds)
    {
        if (!TicketId.IsValid() ||
            TicketId == Banner.CurrencyId ||
            SeenTickets.Contains(TicketId))
        {
            OutError =
                TEXT("Gacha compatible ticket IDs must be valid, unique, and distinct from pull currency.");
            return false;
        }
        SeenTickets.Add(TicketId);
    }
    for (const auto& Ticket:Banner.CompatibleMultiPullTickets)
    {
        if (!Ticket.ResourceId.IsValid() || Ticket.ResourceId==Banner.CurrencyId ||
            SeenTickets.Contains(Ticket.ResourceId) || Ticket.DisplayName.IsEmpty() || Ticket.PullCount<2 || Ticket.PullCount>10)
        { OutError=TEXT("Multi-pull tickets need distinct authored resources and an exact draw count from two to ten."); return false; }
        SeenTickets.Add(Ticket.ResourceId);
    }

    for (const auto& Ticket:Banner.CompatibleGuaranteedTickets)
    {
        if (!Ticket.ResourceId.IsValid() || Ticket.ResourceId==Banner.CurrencyId ||
            SeenTickets.Contains(Ticket.ResourceId) || Ticket.DisplayName.IsEmpty() || Ticket.GuaranteedRarity.IsNone() || Ticket.Entries.IsEmpty())
        { OutError=TEXT("Guaranteed tickets require distinct resources and an original rarity-specific pool."); return false; }
        SeenTickets.Add(Ticket.ResourceId);
        TSet<FOGContentId> Versions;
        for (const auto& Entry:Ticket.Entries)
        {
            if (!Entry.IdentityId.IsValid() || !Entry.VersionId.IsValid() || Versions.Contains(Entry.VersionId) ||
                Entry.Rarity!=Ticket.GuaranteedRarity || Entry.Weight<=0 ||
                (!Entry.HeroicPatternId.IsEmpty() && !Entry.HeroicPatternId.IsValid()))
            { OutError=TEXT("Guaranteed pool entries must be distinct, eligible for the exact rarity, and have valid weights."); return false; }
            Versions.Add(Entry.VersionId);
        }
    }

    for (const FOGGachaSelectorTicket& Ticket : Banner.CompatibleSelectorTickets)
    {
        if (!Ticket.ResourceId.IsValid() || Ticket.ResourceId == Banner.CurrencyId ||
            SeenTickets.Contains(Ticket.ResourceId) || Ticket.DisplayName.IsEmpty() || Ticket.Choices.IsEmpty())
        {
            OutError = TEXT("A selector ticket requires a distinct resource and named, authored choices.");
            return false;
        }
        SeenTickets.Add(Ticket.ResourceId);
        TSet<FOGContentId> Versions;
        for (const FOGGachaPoolEntry& Choice : Ticket.Choices)
        {
            if (!Choice.IdentityId.IsValid() || !Choice.VersionId.IsValid() ||
                Choice.Rarity.IsNone() || Versions.Contains(Choice.VersionId) ||
                (!Choice.HeroicPatternId.IsEmpty() && !Choice.HeroicPatternId.IsValid()))
            {
                OutError = TEXT("Selector choices require distinct Versions with an Identity and rarity.");
                return false;
            }
            Versions.Add(Choice.VersionId);
        }
    }

    bool bHasTop = false;
    bool bHasFeaturedTop = false;
    bool bHasUnfeaturedTop = false;
    for (const FOGGachaPoolEntry& Entry : Banner.Entries)
    {
        if (!Entry.IdentityId.IsValid() ||
            !Entry.VersionId.IsValid() ||
            Entry.Rarity.IsNone() ||
            Entry.Weight <= 0 || (!Entry.HeroicPatternId.IsEmpty() && !Entry.HeroicPatternId.IsValid()))
        {
            OutError = TEXT("Gacha pool entry has invalid content IDs, rarity, or weight.");
            return false;
        }

        if (Entry.Rarity == Banner.TopRarity)
        {
            bHasTop = true;
            bHasFeaturedTop |= Entry.bFeatured;
            bHasUnfeaturedTop |= !Entry.bFeatured;
        }
    }

    if (!bHasTop)
    {
        OutError = TEXT("Gacha banner has no entry matching TopRarity.");
        return false;
    }

    if (Banner.bFeaturedGuaranteeAfterMiss &&
        (!bHasFeaturedTop || !bHasUnfeaturedTop))
    {
        OutError = TEXT("True featured 50/50 requires BOTH featured and standard top-rarity entries.");
        return false;
    }

    return true;
}

bool FOGGachaService::ResolveTenPullReplacementRarity(const FOGGachaBannerDefinition& Banner,
    FName& OutRarity, FString& OutError)
{
    const int32 MinimumRank = OriginRarityRank(Banner.TenPullFloorRarity);
    int32 ReplacementRank = UE_ARRAY_COUNT(OriginRarityOrder);
    for (const FOGGachaPoolEntry& Entry : Banner.Entries)
    {
        const int32 Rank = OriginRarityRank(Entry.Rarity);
        if (Entry.Weight > 0 && Rank >= MinimumRank && Rank < ReplacementRank)
            ReplacementRank = Rank;
    }
    if (ReplacementRank == UE_ARRAY_COUNT(OriginRarityOrder))
    {
        OutError = FString::Printf(TEXT("Ten-pull requires an eligible authored %s+ pool entry."),
            *Banner.TenPullFloorRarity.ToString());
        return false;
    }
    OutRarity = OriginRarityOrder[ReplacementRank];
    return true;
}

bool FOGGachaService::PullBatch(const FOGGachaBannerDefinition& Banner,
    const FOGEntityId& RulerId, int64 WorldTick, int64 Seed, int32 Count,
    TArray<FOGGachaPullResult>& OutResults, FString& OutError)
{ return PullBatchInternal(Banner,RulerId,WorldTick,Seed,Count,OutResults,OutError,true); }

bool FOGGachaService::PullBatchInternal(const FOGGachaBannerDefinition& SourceBanner,
    const FOGEntityId& RulerId,int64 WorldTick,int64 Seed,int32 Count,
    TArray<FOGGachaPullResult>& OutResults,FString& OutError,bool bOwnTransaction,const FOGContentId& BatchTicketId,
    const FOGContentId& DesignatedVersionId)
{
    OutResults.Reset();
    OutError.Reset();
    if (Count < 1 || Count > 10)
    {
        OutError = TEXT("A batch requires between one and ten pulls.");
        return false;
    }
    if (!ValidateBanner(SourceBanner, OutError) || !RulerId.IsValid())
    {
        if (OutError.IsEmpty()) OutError = TEXT("Gacha requires a valid owning Ruler ID.");
        return false;
    }
    FOGGachaBannerDefinition Banner;
    FString HeroicBindings;
    if (!ResolveEligibleBanner(SourceBanner,RulerId,WorldTick,Banner,OutError,nullptr,&HeroicBindings,BatchTicketId)) return false;
    FName ReplacementRarity;
    if (Count == 10 && !ResolveTenPullReplacementRarity(Banner, ReplacementRarity, OutError))
        return false;
    const FOGGachaPoolEntry* Designation = nullptr;
    if (!DesignatedVersionId.IsEmpty())
    {
        Designation = Banner.FindDesignatedEntry(BatchTicketId, DesignatedVersionId);
        if (Count != 1 || !Designation)
        {
            OutError = TEXT("This ticket does not offer the selected Version.");
            return false;
        }
    }
    if (bOwnTransaction && !Store.BeginTransaction(OutError)) return false;
    auto Fail = [this, &OutResults, &OutError,bOwnTransaction]()
    {
        OutResults.Reset();
        FString RollbackError;
        if (bOwnTransaction) Store.RollbackTransaction(RollbackError);
        if (!RollbackError.IsEmpty()) OutError += TEXT(" | Rollback error: ") + RollbackError;
        return false;
    };
    FOGEntityId PaymentBatchId;
    TOptional<FOGGachaBannerDefinition> GuaranteedPool;
    if (BatchTicketId.IsValid())
    {
        const auto* Ticket=Banner.CompatibleMultiPullTickets.FindByPredicate(
            [&](const auto& Row){return Row.ResourceId==BatchTicketId;});
        const auto* Guaranteed=Banner.CompatibleGuaranteedTickets.FindByPredicate(
            [&](const auto& Row){return Row.ResourceId==BatchTicketId;});
        bool Found=false; int64 Balance=0;
        if (!(Ticket && Ticket->PullCount==Count) && !(Guaranteed && Count==1) && !Designation)
        { OutError=TEXT("The selected ticket cannot pay this batch."); return Fail(); }
        if (Guaranteed)
        {
            GuaranteedPool.Emplace(Banner);
            auto& Draw=GuaranteedPool.GetValue();
            Draw.Entries=Guaranteed->Entries;
            Draw.TopRarity=Guaranteed->GuaranteedRarity;
            Draw.SoftPityStart=0; Draw.SoftPityBonusPerPullBps=0;
            Draw.bFeaturedGuaranteeAfterMiss=false;
            Draw.CompatibleMultiPullTickets.Reset();
            Draw.CompatibleGuaranteedTickets.Reset();
        }
        if (!Store.TryReadResourceBalance(RulerId,BatchTicketId,Found,Balance,OutError, WorldTick)) return Fail();
        if (!Found || Balance<1)
        { OutError=TEXT("The selected ticket is unavailable."); return Fail(); }
        if (!Store.SetResourceBalance(RulerId,BatchTicketId,Balance-1,OutError, WorldTick)) return Fail();
        PaymentBatchId=FOGEntityId::NewId();
    }
    const auto& Draw=GuaranteedPool.IsSet()?GuaranteedPool.GetValue():Banner;
    int64 NextSeed = Seed;
    const int32 FloorRank = OriginRarityRank(Banner.TenPullFloorRarity);
    bool bAlreadyMetFloor = false;
    for (int32 Index = 0; Index < Count; ++Index)
    {
        FOGGachaPullResult Result;
        // Roll the tenth slot normally before making a conditional replacement.
        const bool bApplyFloor = Count == 10 && Index == 9 &&
            !bAlreadyMetFloor;
        if (!PullInternal(Draw, RulerId, WorldTick, NextSeed, Result,
                OutError, false, bApplyFloor ? ReplacementRarity : NAME_None, BatchTicketId, PaymentBatchId, Index==0,
                GuaranteedPool.IsSet() || Designation != nullptr,Designation,{},&HeroicBindings))
            return Fail();
        bAlreadyMetFloor |= OriginRarityRank(Result.Rarity) >= FloorRank;
        NextSeed=NextAcquisitionSeed(NextSeed,Result.RngDrawCount);
        OutResults.Add(MoveTemp(Result));
    }
    if (bOwnTransaction && !Store.CommitTransaction(OutError)) return Fail();
    return true;
}

bool FOGGachaService::Pull(const FOGGachaBannerDefinition& Banner,
    const FOGEntityId& RulerId, int64 WorldTick, int64 Seed,
    FOGGachaPullResult& OutResult, FString& OutError)
{
    return PullInternal(Banner, RulerId, WorldTick, Seed, OutResult, OutError, true);
}

bool FOGGachaService::PullInternal(
    const FOGGachaBannerDefinition& SourceBanner,
    const FOGEntityId& RulerId,
    int64 WorldTick,
    int64 Seed,
    FOGGachaPullResult& OutResult,
    FString& OutError,
    bool bOwnTransaction,
    FName FinalPullReplacementRarity,const FOGContentId& BatchTicketId,const FOGEntityId& PaymentBatchId,
    bool bFirstPrepaidPull,bool bPreserveBannerPity,const FOGGachaPoolEntry* Designation,
    const FOGContentId& PreferredPaymentResource,const FString* ReviewedHeroicBindings)
{
    OutResult = FOGGachaPullResult();
    OutError.Reset();

    if (!ValidateBanner(SourceBanner, OutError))
    {
        return false;
    }

    if (!RulerId.IsValid() || WorldTick < 0)
    {
        OutError = TEXT("Gacha pull requires a valid owning Ruler and canonical World tick.");
        return false;
    }

    if (bOwnTransaction && !Store.BeginTransaction(OutError))
    {
        return false;
    }

    auto Fail = [this, &OutError, bOwnTransaction](const FString& Error)
    {
        OutError = Error;
        if (bOwnTransaction)
        {
            FString RollbackError;
            Store.RollbackTransaction(RollbackError);
            if (!RollbackError.IsEmpty())
                OutError += FString::Printf(TEXT(" | Rollback error: %s"), *RollbackError);
        }
        return false;
    };

    bool bRulerFound = false;
    FName RulerKind = NAME_None;
    FString RulerStateJson;
    int64 RulerRevision = 0;
    FString Error;
    FOGGachaBannerDefinition Banner;
    FString CurrentHeroicBindings;
    if (!ResolveEligibleBanner(SourceBanner,RulerId,WorldTick,Banner,Error,nullptr,&CurrentHeroicBindings,
        Designation?BatchTicketId:FOGContentId())) return Fail(Error);
    if (ReviewedHeroicBindings && (!CurrentHeroicBindings.Equals(*ReviewedHeroicBindings,ESearchCase::CaseSensitive) ||
        (!Designation && Banner.Entries.Num()!=SourceBanner.Entries.Num()) ||
        (Designation && !Banner.FindDesignatedEntry(BatchTicketId,Designation->VersionId))))
        return Fail(TEXT("The reviewed acquisition no longer has the same eligible Heroic sources."));

    if (!Store.TryReadEntity(
            RulerId,
            bRulerFound,
            RulerKind,
            RulerStateJson,
            RulerRevision,
            Error))
    {
        return Fail(Error);
    }

    if (!bRulerFound || RulerStateJson.Contains(TEXT("\"diagnosticFixture\"")))
    {
        return Fail(TEXT("Gacha pull owner does not exist in authoritative state."));
    }
    if (RulerKind==TEXT("character_manifestation"))
    {
        bool Found=false; FOGCharacterManifestationRecord Sovereign;
        if (!Store.TryReadCharacterManifestation(RulerId,Found,Sovereign,Error)) return Fail(Error);
        if (!Found || !Sovereign.IsLiveLifecycle() || Sovereign.AcquisitionWorldTick>WorldTick)
            return Fail(TEXT("The subordinate Ruler is not a live acquired sovereign at this tick."));
    }

    FOGRulerGachaAccessService AccessService(Store);
    bool bCanUseGacha = false;
    if (!AccessService.CanUseGacha(
            RulerId,
            WorldTick,
            bCanUseGacha,
            Error))
    {
        return Fail(Error);
    }

    if (!bCanUseGacha)
    {
        return Fail(
            TEXT("Gacha is not permanently unlocked for this Ruler."));
    }

    const bool bPrepaid=BatchTicketId.IsValid() && PaymentBatchId.IsValid();
    FOGContentId PaymentResourceId = bPrepaid?BatchTicketId:Banner.CurrencyId;
    bool bUsedTicket = bPrepaid;
    bool bPaymentKnown = false;
    int64 PaymentBalance = 0;

    if (!PreferredPaymentResource.IsEmpty() && (!PreferredPaymentResource.IsValid() || bPrepaid ||
        (PreferredPaymentResource!=Banner.CurrencyId && !Banner.CompatibleTicketIds.Contains(PreferredPaymentResource))))
        return Fail(TEXT("The acquisition plan selected a resource incompatible with this ordinary draw."));

    // Ordinary compatible tickets are additional access instruments, not a
    // second required grind. Consume one automatically before pull currency.
    if (!bPrepaid)
    {
        for (const FOGContentId& TicketId :
             Banner.CompatibleTicketIds)
        {
            if (PreferredPaymentResource.IsValid() && PreferredPaymentResource!=TicketId) continue;
            bool bTicketKnown = false;
            int64 TicketBalance = 0;
            if (!Store.TryReadResourceBalance(
                    RulerId,
                    TicketId,
                    bTicketKnown,
                    TicketBalance,
                    Error,WorldTick))
            {
                return Fail(Error);
            }

            if (bTicketKnown &&
                TicketBalance > 0)
            {
                PaymentResourceId =
                    TicketId;
                PaymentBalance =
                    TicketBalance;
                bPaymentKnown =
                    true;
                bUsedTicket =
                    true;
                break;
            }
        }
    }

    if (PreferredPaymentResource.IsValid() && PreferredPaymentResource!=Banner.CurrencyId && !bUsedTicket)
        return Fail(TEXT("The selected acquisition ticket is no longer available."));

    if (!bUsedTicket &&
        Banner.PullCost > 0)
    {
        if (!Store.TryReadResourceBalance(
                RulerId,
                Banner.CurrencyId,
                bPaymentKnown,
                PaymentBalance,
                Error,WorldTick))
        {
            return Fail(Error);
        }

        if (!bPaymentKnown ||
            PaymentBalance <
                Banner.PullCost)
        {
            return Fail(
                TEXT("Insufficient compatible ticket or gacha currency."));
        }
    }

    bool bStateFound = false;
    FOGGachaStateRecord State;
    if (!Store.TryReadGachaState(
            RulerId,
            Banner.PityCategory,
            bStateFound,
            State,
            Error))
    {
        return Fail(Error);
    }

    if (!bStateFound)
    {
        State.RulerId = RulerId;
        State.PityCategory = Banner.PityCategory;
    }

    if (bStateFound && WorldTick < State.UpdatedWorldTick)
        return Fail(TEXT("The pull predates the saved acquisition history."));

    if (State.RulerId!=RulerId || State.PityCategory!=Banner.PityCategory || State.UpdatedWorldTick<0 ||
        State.TotalPulls<0 || State.PullsSinceTopRarity<0 ||
        (!bPreserveBannerPity && (State.TotalPulls==MAX_int64 || State.PullsSinceTopRarity==MAX_int32)))
        return Fail(TEXT("Persistent gacha counters are invalid or exhausted."));
    const int32 PullOrdinalSinceTop =
        bPreserveBannerPity?1:State.PullsSinceTopRarity+1;
    const bool bHardPity =
        PullOrdinalSinceTop >= Banner.HardPity;

    FOGDeterministicRng Rng(static_cast<uint64>(Seed));
    int32 SelectedIndex = INDEX_NONE;
    if (!Designation && !SelectWeightedEntry(
            Banner,
            Rng,
            PullOrdinalSinceTop,
            bHardPity,
            false,
            false,
            NAME_None,
            SelectedIndex,
            Error))
    {
        return Fail(Error);
    }

    if (!Designation && !FinalPullReplacementRarity.IsNone() &&
        OriginRarityRank(Banner.Entries[SelectedIndex].Rarity) < OriginRarityRank(Banner.TenPullFloorRarity))
    {
        if (!SelectWeightedEntry(Banner, Rng, PullOrdinalSinceTop,
                false, false, false, FinalPullReplacementRarity, SelectedIndex, Error))
            return Fail(Error);
    }

    const FOGGachaPoolEntry* Selected =
        Designation ? Designation : &Banner.Entries[SelectedIndex];

    bool bTopRarity =
        Selected->Rarity == Banner.TopRarity;

    if (!Designation && bTopRarity && Banner.bFeaturedGuaranteeAfterMiss)
    {
        // Independent exactly balanced selection AFTER a top-rarity draw.
        const bool bUseFeatured = State.bFeaturedGuarantee ||
            Rng.NextRange(0, 2) == 0;
        if (!SelectWeightedEntry(
                Banner, Rng, PullOrdinalSinceTop,
                true, bUseFeatured, !bUseFeatured,
                NAME_None,
                SelectedIndex, Error))
            return Fail(Error);
        Selected = &Banner.Entries[SelectedIndex];
        bTopRarity = true;
    }

    FOGHeroicRecord HeroicSource;
    if (Selected->HeroicPatternId.IsValid())
    {
        bool Allowed=false;
        if (!FOGCharacterWorldStateService(Store).ResolveHeroicPatternAccess(RulerId,Selected->HeroicPatternId,
            Selected->IdentityId,Selected->VersionId,WorldTick,Allowed,HeroicSource,Error,PackageHost)) return Fail(Error);
        if (!Allowed) return Fail(TEXT("The selected Heroic Pattern is not currently released for this Ruler."));
    }

    int64 AcquisitionOrdinal = 0;
    if (!Store.TryReadNextAcquisitionOrdinal(RulerId,Selected->IdentityId,WorldTick,AcquisitionOrdinal,Error))
        return Fail(Error);
    const bool bDuplicate=AcquisitionOrdinal>0;

    FOGWorldEvent Event;
    Event.EventId = FOGEntityId::NewId();
    Event.EventType = TEXT("gacha_pull");
    Event.WorldTick = WorldTick;
    Event.PrimaryEntity = RulerId;
    Event.bChronicleEligible = false;

    FOGCharacterManifestationRecord Manifestation;
    Manifestation.ManifestationId = FOGEntityId::NewId();
    Manifestation.OwningRulerId = RulerId;
    Manifestation.IdentityId = Selected->IdentityId;
    Manifestation.ActiveVersionId = Selected->VersionId;
    Manifestation.Level = 1;
    Manifestation.CurrentRarity = Selected->Rarity;
    Manifestation.AcquisitionWorldTick = WorldTick;
    Manifestation.AcquisitionOrdinal = AcquisitionOrdinal;
    Manifestation.OriginPullEventId = Event.EventId;
    Manifestation.LifecycleState = FName(TEXT("active"));

    if (!Store.UpsertCharacterManifestation(
            Manifestation,
            WorldTick,
            Error))
    {
        return Fail(Error);
    }

    FOGManifestationReinforcementRecord Reinforcement;
    Reinforcement.ManifestationId =
        Manifestation.ManifestationId;
    Reinforcement.ReinforcementState =
        FName(TEXT("developing"));
    Reinforcement.bMaxReinforced =
        false;
    Reinforcement.UpdatedWorldTick =
        WorldTick;
    Reinforcement.StateJson =
        TEXT("{\"source\":\"gacha_acquisition\"}");

    if (!Store.UpsertManifestationReinforcement(
            Reinforcement,
            Error))
    {
        return Fail(Error);
    }

    // Acquisition is presentation-visible immediately but never performs the
    // first physical World Mode anchoring step. That explicit action is owned by
    // FOGTerritoryControlService once the Ruler is in effective Territory.

    if (bUsedTicket && !bPrepaid)
    {
        if (!Store.SetResourceBalance(
                RulerId,
                PaymentResourceId,
                PaymentBalance - 1,
                Error, WorldTick))
        {
            return Fail(Error);
        }
    }
    else if (!bPrepaid && Banner.PullCost > 0 &&
             !Store.SetResourceBalance(
                 RulerId,
                 Banner.CurrencyId,
                 PaymentBalance -
                     Banner.PullCost,
                 Error, WorldTick))
    {
        return Fail(Error);
    }

    if (!bPreserveBannerPity)
    {
        ++State.TotalPulls;
        State.UpdatedWorldTick = WorldTick;

        if (bTopRarity)
        {
            State.PullsSinceTopRarity = 0;
            State.bFeaturedGuarantee =
                Banner.bFeaturedGuaranteeAfterMiss &&
                !Selected->bFeatured;
        }
        else
        {
            State.PullsSinceTopRarity = PullOrdinalSinceTop;
        }

        if (!Store.UpsertGachaState(State, Error))
        {
            return Fail(Error);
        }
    }

    const int64 PaymentAmount=bPrepaid?(bFirstPrepaidPull?1:0):(bUsedTicket?1:Banner.PullCost);
    if (Rng.GetDrawCount()>static_cast<uint64>(MAX_int64))
        return Fail(TEXT("The acquisition draw sequence cannot be retained exactly."));
    Event.RelatedEntities.Add(Manifestation.ManifestationId);
    auto Payload=MakeShared<FJsonObject>();
    Payload->SetStringField(TEXT("banner"),Banner.BannerId.ToString());
    Payload->SetStringField(TEXT("identity"),Selected->IdentityId.ToString());
    Payload->SetStringField(TEXT("version"),Selected->VersionId.ToString());
    Payload->SetStringField(TEXT("rarity"),Selected->Rarity.ToString());
    Payload->SetBoolField(TEXT("featured"),Selected->bFeatured);
    Payload->SetBoolField(TEXT("duplicate"),bDuplicate);
    Payload->SetStringField(TEXT("payment_resource"),PaymentResourceId.ToString());
    Payload->SetBoolField(TEXT("used_ticket"),bUsedTicket);
    Payload->SetStringField(TEXT("payment_amount_exact"),LexToString(PaymentAmount));
    Payload->SetStringField(TEXT("payment_batch_id"),PaymentBatchId.IsValid()?PaymentBatchId.ToString():FString());
    Payload->SetBoolField(TEXT("advances_banner_pity"),!bPreserveBannerPity);
    Payload->SetBoolField(TEXT("designated"),Designation!=nullptr);
    Payload->SetStringField(TEXT("manifestation_id"),Manifestation.ManifestationId.ToString());
    Payload->SetStringField(TEXT("acquisition_ordinal_exact"),LexToString(AcquisitionOrdinal));
    Payload->SetStringField(TEXT("seed_exact"),LexToString(Seed));
    Payload->SetStringField(TEXT("rng_draws_exact"),LexToString(Rng.GetDrawCount()));
    Payload->SetBoolField(TEXT("top_rarity"),bTopRarity);
    Payload->SetStringField(TEXT("pity_category"),State.PityCategory.ToString());
    Payload->SetStringField(TEXT("total_pulls_after_exact"),LexToString(State.TotalPulls));
    Payload->SetStringField(TEXT("misses_after_exact"),LexToString(State.PullsSinceTopRarity));
    Payload->SetBoolField(TEXT("featured_guarantee_after"),State.bFeaturedGuarantee);
    Payload->SetStringField(TEXT("pity_tick_after_exact"),LexToString(State.UpdatedWorldTick));
    if (HeroicSource.RecordId.IsValid())
    {
        Payload->SetStringField(TEXT("heroic_pattern_id"),Selected->HeroicPatternId.ToString());
        Payload->SetStringField(TEXT("heroic_record_id"),HeroicSource.RecordId.ToString());
        Payload->SetStringField(TEXT("source_world_individual_id"),HeroicSource.SourceWorldEntityId.ToString());
        Payload->SetStringField(TEXT("source_death_event_id"),HeroicSource.DeathEventId.ToString());
        Event.RelatedEntities.AddUnique(HeroicSource.RecordId); Event.RelatedEntities.AddUnique(HeroicSource.SourceWorldEntityId);
        Event.RelatedEntities.AddUnique(HeroicSource.DeathEventId); Event.bChronicleEligible=true;
    }
    // Keep the existing JSON number schema without conversion through double.
    Payload->SetField(TEXT("seed"),MakeShared<FJsonValueNumberString>(LexToString(Seed)));
    Payload->SetField(TEXT("rng_draws"),MakeShared<FJsonValueNumberString>(LexToString(Rng.GetDrawCount())));
    if (!FJsonSerializer::Serialize(Payload,TJsonWriterFactory<>::Create(&Event.PayloadJson)))
        return Fail(TEXT("Could not encode the exact acquisition history."));

    if (!Store.AppendWorldEvent(Event, Error))
    {
        return Fail(Error);
    }

    if (Manifestation.CurrentRarity==TEXT("MR") &&
        !FOGHigherOrderProgressionService(Store,PackageHost).AcquireWorldFantasmFromGacha(
            Manifestation.ManifestationId,Event.EventId,WorldTick,Error)) return Fail(Error);

    if (bOwnTransaction && !Store.CommitTransaction(OutError))
    {
        FString RollbackError;
        Store.RollbackTransaction(RollbackError);
        return false;
    }

    OutResult.BannerId = Banner.BannerId;
    OutResult.IdentityId = Selected->IdentityId;
    OutResult.VersionId = Selected->VersionId;
    OutResult.Rarity = Selected->Rarity;
    OutResult.ManifestationId = Manifestation.ManifestationId;
    OutResult.bTopRarity = bTopRarity;
    OutResult.bFeatured = Selected->bFeatured;
    OutResult.bDuplicateIdentity = bDuplicate;
    OutResult.PaymentResourceId =
        PaymentResourceId;
    OutResult.bUsedTicket =
        bUsedTicket;
    OutResult.PaymentAmount=PaymentAmount;
    OutResult.PaymentBatchId=PaymentBatchId;
    OutResult.bAdvancedBannerPity=!bPreserveBannerPity;
    OutResult.Seed = Seed;
    OutResult.RngDrawCount =
        static_cast<int64>(Rng.GetDrawCount());
    OutResult.UpdatedState = State;

    return true;
}
