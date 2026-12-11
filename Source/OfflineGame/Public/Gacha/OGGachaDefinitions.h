#pragma once

#include "CoreMinimal.h"
#include "Characters/OGCharacterDefinitions.h"
#include "Content/OGContentId.h"
#include "Core/OGEntityId.h"
#include "OGGachaDefinitions.generated.h"

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGGachaPoolEntry
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    FOGContentId IdentityId;

    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    FOGContentId VersionId;

    /** Optional release gate backed by a canonical dead World individual's
     * Heroic Record. Acquiring a copy never resurrects that original life. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    FOGContentId HeroicPatternId;

    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    FName Rarity = NAME_None;

    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    int32 Weight = 1;

    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    bool bFeatured = false;
};

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGGachaMultiPullTicket
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId ResourceId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FText DisplayName;
    /** Exactly this many ordinary draws on this authored compatible banner. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 PullCount=0;
};

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGGachaGuaranteedTicket
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId ResourceId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FText DisplayName;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName GuaranteedRarity;
    /** This original pool is separate from ordinary banner pity. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGGachaPoolEntry> Entries;
};

/** Exceptional authored ticket. Its owner designates one exact Version from the listed choices. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGGachaSelectorTicket
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, BlueprintReadOnly) FOGContentId ResourceId;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FText DisplayName;
    /** The choice is explicit. Relative draw weights do not participate. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly) TArray<FOGGachaPoolEntry> Choices;
};

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGGachaBannerDefinition
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    FOGContentId BannerId;

    /** Pity can carry between compatible banners by sharing this category. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    FName PityCategory = NAME_None;

    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    FOGContentId CurrencyId;

    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    int64 PullCost = 0;

    /**
     * Ordinary one-pull ticket resources accepted by this banner, in authored
     * consumption priority. One compatible ticket is consumed before currency.
     */
    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    TArray<FOGContentId> CompatibleTicketIds;

    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    TArray<FOGGachaMultiPullTicket> CompatibleMultiPullTickets;

    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    TArray<FOGGachaGuaranteedTicket> CompatibleGuaranteedTickets;

    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    TArray<FOGGachaSelectorTicket> CompatibleSelectorTickets;

    const FOGGachaPoolEntry* FindDesignatedEntry(const FOGContentId& TicketId, const FOGContentId& Version) const
    {
        const auto* Ticket = CompatibleSelectorTickets.FindByPredicate(
            [&](const auto& Row) { return Row.ResourceId == TicketId; });
        return Ticket ? Ticket->Choices.FindByPredicate(
            [&](const auto& Entry) { return Entry.VersionId == Version; }) : nullptr;
    }

    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    FName TopRarity = NAME_None;

    /** A ten-draw batch guarantees this Origin Rarity or higher. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    FName TenPullFloorRarity = FName(TEXT("SR"));

    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    int32 SoftPityStart = 0;

    /** Added to top-rarity entry weight per pull after SoftPityStart. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    int32 SoftPityBonusPerPullBps = 0;

    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    int32 HardPity = 70;

    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    bool bFeaturedGuaranteeAfterMiss = true;

    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    TArray<FOGGachaPoolEntry> Entries;
};

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGGachaStateRecord
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    FOGEntityId RulerId;

    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    FName PityCategory = NAME_None;

    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    int32 PullsSinceTopRarity = 0;

    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    bool bFeaturedGuarantee = false;

    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    int64 TotalPulls = 0;

    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    int64 UpdatedWorldTick = 0;
};

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGGachaPullResult
{
    GENERATED_BODY()

    UPROPERTY(BlueprintReadOnly)
    FOGContentId BannerId;

    UPROPERTY(BlueprintReadOnly)
    FOGContentId IdentityId;

    UPROPERTY(BlueprintReadOnly)
    FOGContentId VersionId;

    UPROPERTY(BlueprintReadOnly)
    FName Rarity = NAME_None;

    UPROPERTY(BlueprintReadOnly)
    FOGEntityId ManifestationId;

    UPROPERTY(BlueprintReadOnly)
    bool bTopRarity = false;

    UPROPERTY(BlueprintReadOnly)
    bool bFeatured = false;

    UPROPERTY(BlueprintReadOnly)
    bool bDuplicateIdentity = false;

    /** Actual resource consumed for this pull: ticket when available, else currency. */
    UPROPERTY(BlueprintReadOnly)
    FOGContentId PaymentResourceId;

    UPROPERTY(BlueprintReadOnly)
    bool bUsedTicket = false;

    /** Exact debit on this result. Other results in a prepaid batch have a zero debit. */
    UPROPERTY(BlueprintReadOnly)
    int64 PaymentAmount = 0;

    UPROPERTY(BlueprintReadOnly)
    FOGEntityId PaymentBatchId;

    UPROPERTY(BlueprintReadOnly)
    bool bAdvancedBannerPity=true;

    UPROPERTY(BlueprintReadOnly)
    int64 Seed = 0;

    UPROPERTY(BlueprintReadOnly)
    int64 RngDrawCount = 0;

    UPROPERTY(BlueprintReadOnly)
    FOGGachaStateRecord UpdatedState;
};
