#pragma once

#include "CoreMinimal.h"
#include "Gacha/OGGachaDefinitions.h"

/** Limits are exact debits, not exchange values. An omitted resource is not
 * authorized by this plan. Ordinary tickets retain the banner's priority. */
struct OFFLINEGAME_API FOGAcquisitionBudget
{
    FOGContentId ResourceId;
    int64 MaximumSpend=0;
};

/** A stopping policy over genuine draws. It never changes their distribution.
 * Empty target fields mean no target stop. All nonempty target fields must
 * match the same result; MatchingResults counts new acquisitions in this plan. */
struct OFFLINEGAME_API FOGAcquisitionPlanRequest
{
    FOGEntityId RequestId,RulerId;
    FOGContentId BannerId;
    int64 MaximumPulls=1;
    int64 Seed=0;
    TArray<FOGAcquisitionBudget> Budgets;
    FOGContentId TargetIdentityId,TargetVersionId;
    FName MinimumRarity;
    bool bRequireFeatured=false;
    int64 MatchingResults=1;
};

struct OFFLINEGAME_API FOGAcquisitionPlanView
{
    FOGAcquisitionPlanRequest Request;
    FName Status;
    int64 CompletedPulls=0,MatchedResults=0,NextSeed=0,UpdatedWorldTick=0;
    TArray<FOGAcquisitionBudget> Spent;
    FOGEntityId LastResultReceipt;
    FOGEntityId LastTransitionReceipt;
    bool CanAdvance() const { return Status==TEXT("active"); }
};

/** Newest first. Use an explicit ordinal rather than filtering a mutable
 * roster or treating a new acquisition on another banner as this result. */
struct OFFLINEGAME_API FOGAcquisitionResultPage
{
    FOGEntityId Plan;
    int64 CompletedAtRead=0,NewestOrdinal=0,NextOlderOrdinal=0;
    TArray<FOGGachaPullResult> Results;
};

struct OFFLINEGAME_API FOGAcquisitionPlanPreview
{
    FOGAcquisitionPlanRequest Request;
    TArray<FOGAcquisitionBudget> Available;
    FOGContentId NextPaymentResource;
    int64 NextPaymentAmount=0;
    int64 AffordablePulls=0;
    bool bCanStart=false;
    FString ConfirmationToken;
    TArray<FString> MissingRequirements;
};
