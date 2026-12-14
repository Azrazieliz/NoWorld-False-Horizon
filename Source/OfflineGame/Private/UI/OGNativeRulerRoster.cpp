#include "UI/OGGate12NativeRulerWidget.h"

#include "Blueprint/WidgetTree.h"
#include "Components/EditableTextBox.h"
#include "Components/TextBlock.h"
#include "Components/WrapBox.h"
#include "Engine/GameInstance.h"
#include "Runtime/OGGate12RulerSessionSubsystem.h"

namespace
{
// Two full rows in dense presentation, three in comfortable. Each page can
// honor every approved model choice without allocating a stage per identity.
constexpr int32 PortraitsPerRosterPage=6;
const TArray<FName>& NativeRosterRarities()
{
    static const TArray<FName> Order={TEXT("R"),TEXT("SR"),TEXT("SSR"),TEXT("UR"),TEXT("LR"),TEXT("MR")};
    return Order;
}

struct FRosterPageChoice
{
    int32 IdentityIndex=INDEX_NONE;
    FOGEntityId CopyId;
    bool bHasOrder=false;
    int32 Order=0;
    FString OrderText;
};
}

void UOGGate12NativeRulerWidget::ResetRosterView()
{
    RosterViewRuler={};
    RosterSearchQuery.Reset();
    RosterQueryRevision=0;
    RosterPage=RosterPageCount=0;
    RosterSearchDelay=0.f;
    RosterDisplayedCopies.Reset();
    RosterRankFilter={}; RosterClassFilter={}; RosterFantasmFilter={}; RosterRarityFilter=NAME_None;
    RosterRanks.Reset(); RosterClasses.Reset(); RosterFantasms.Reset();
    RosterRankOptions.Reset(); RosterClassOptions.Reset(); RosterFantasmOptions.Reset(); RosterRarityOptions.Reset();
    bRosterProtectedOnly=bRosterFavoritesOnly=bRosterFiltersOpen=false;
    RosterSearchField.Reset(); RosterPagesAbove.Reset(); RosterPagesBelow.Reset(); RosterResultCount.Reset();
}

void UOGGate12NativeRulerWidget::RefreshRosterFilterChoices()
{
    const auto* Session=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
    if (!Session || !Session->IsBoundToStoredRuler()) { ResetRosterView(); return; }
    TSet<FOGContentId> Ranks,Classes,Fantasms;
    TSet<FName> Rarities;
    for (const auto& Identity:Session->OwnedRoster)
        for (const auto& Copy:Identity.Manifestations)
        {
            if (Copy.RankId.IsValid()) Ranks.Add(Copy.RankId);
            if (Copy.WorldFantasmGradeId.IsValid()) Fantasms.Add(Copy.WorldFantasmGradeId);
            for (const auto& ClassId:Copy.ClassIds) if (ClassId.IsValid()) Classes.Add(ClassId);
            if (!Copy.CurrentRarity.IsNone()) Rarities.Add(Copy.CurrentRarity);
        }
    // Snapshot once for this page. Typing, paging and comparing sort keys
    // must not re-enumerate the entire asset library for each character.
    auto Options=[](FName Kind,const TSet<FOGContentId>& Allowed,TMap<FOGContentId,FOGNativeUiLabel>& Labels,
        TArray<FOGNativeUiLabel>& Out,FOGContentId& Filter)
    {
        UOGNativeUiContentDefinition::FindVisibleLabels(Kind,Allowed,Labels);
        Labels.GenerateValueArray(Out);
        Out.Sort([](const auto& A,const auto& B)
        {
            if (A.DisplayOrder!=B.DisplayOrder) return A.DisplayOrder<B.DisplayOrder;
            const int32 Result=A.Label.CompareTo(B.Label);
            return Result!=0?Result<0:A.ContentId.Value<B.ContentId.Value;
        });
        if (!Labels.Contains(Filter)) Filter={};
    };
    Options(TEXT("rank"),Ranks,RosterRanks,RosterRankOptions,RosterRankFilter);
    Options(TEXT("class"),Classes,RosterClasses,RosterClassOptions,RosterClassFilter);
    Options(TEXT("world_fantasm"),Fantasms,RosterFantasms,RosterFantasmOptions,RosterFantasmFilter);
    RosterRarityOptions.Reset();
    for (FName Tier:NativeRosterRarities()) if (Rarities.Contains(Tier)) RosterRarityOptions.Add(Tier);
    if (!RosterRarityOptions.Contains(RosterRarityFilter)) RosterRarityFilter=NAME_None;
}

void UOGGate12NativeRulerWidget::ProjectRosterPage(const UOGGate12RulerSessionSubsystem& Session,
    TArray<int32>& IdentityIndices)
{
    IdentityIndices.Reset();
    RosterDisplayedCopies.Reset();
    TArray<FString> Terms;
    RosterSearchQuery.ParseIntoArrayWS(Terms);
    auto Matches=[&](const FOGRosterIdentityViewModel& Identity,const FOGRosterManifestationViewModel& Copy)
    {
        // Every predicate must describe this same person. A favorite mage
        // plus an unrelated protected sibling is not a protected favorite.
        if (bRosterFavoritesOnly && !Copy.bFavorite) return false;
        if (bRosterProtectedOnly && !(Copy.bProtected || Copy.bLocked)) return false;
        if (RosterRankFilter.IsValid() && Copy.RankId!=RosterRankFilter) return false;
        if (RosterClassFilter.IsValid() && !Copy.ClassIds.Contains(RosterClassFilter)) return false;
        if (RosterFantasmFilter.IsValid() && Copy.WorldFantasmGradeId!=RosterFantasmFilter) return false;
        if (!RosterRarityFilter.IsNone() && Copy.CurrentRarity!=RosterRarityFilter) return false;
        if (Terms.IsEmpty()) return true;

        // Only player-visible text and the player's own build labels belong
        // in search. Content keys and unearned aliases are not search hints.
        FString Searchable=Identity.DisplayNameKey+TEXT(" ")+Copy.BuildLabel;
        auto Append=[&Searchable](const FOGNativeUiLabel* Row)
        { if (Row) Searchable+=TEXT(" ")+Row->Label.ToString(); };
        Append(RosterRanks.Find(Copy.RankId));
        Append(RosterFantasms.Find(Copy.WorldFantasmGradeId));
        for (const auto& ClassId:Copy.ClassIds) Append(RosterClasses.Find(ClassId));
        if (RosterRarityOptions.Contains(Copy.CurrentRarity)) Searchable+=TEXT(" ")+Copy.CurrentRarity.ToString();
        for (const FString& Term:Terms)
            if (!Searchable.Contains(Term,ESearchCase::IgnoreCase)) return false;
        return true;
    };

    TArray<FRosterPageChoice> Results;
    for (int32 Index=0;Index<Session.OwnedRoster.Num();++Index)
    {
        const auto& Identity=Session.OwnedRoster[Index];
        const FOGRosterManifestationViewModel* Match=nullptr;
        for (const auto& Copy:Identity.Manifestations)
        {
            if (!Matches(Identity,Copy)) continue;
            if (!Match) Match=&Copy;
            if (Copy.ManifestationId==Identity.SelectedManifestationId) { Match=&Copy; break; }
        }
        if (!Match) continue;
        auto& Choice=Results.AddDefaulted_GetRef();
        Choice.IdentityIndex=Index;
        Choice.CopyId=Match->ManifestationId;
        if (RosterSortMode==1 || RosterSortMode==4)
        {
            const auto* Row=RosterSortMode==1?RosterRanks.Find(Match->RankId):
                RosterFantasms.Find(Match->WorldFantasmGradeId);
            if (Row) { Choice.Order=Row->DisplayOrder; Choice.OrderText=Row->Label.ToString(); Choice.bHasOrder=true; }
        }
        else if (RosterSortMode==2)
        {
            TArray<FString> Names;
            for (const auto& ClassId:Match->ClassIds)
                if (const auto* Label=RosterClasses.Find(ClassId)) Names.Add(Label->Label.ToString());
            Names.Sort();
            Choice.bHasOrder=!Names.IsEmpty();
            Choice.OrderText=FString::Join(Names,TEXT(" / "));
        }
        else if (RosterSortMode==3)
        {
            Choice.Order=NativeRosterRarities().IndexOfByKey(Match->CurrentRarity);
            Choice.bHasOrder=Choice.Order!=INDEX_NONE;
        }
        else if (RosterSortMode==5 || RosterSortMode==6)
        {
            Choice.Order=RosterSortMode==5?Match->Level:Identity.ManifestationCount;
            Choice.bHasOrder=true;
        }
    }
    Results.Sort([&](const FRosterPageChoice& A,const FRosterPageChoice& B)
    {
        const auto& Left=Session.OwnedRoster[A.IdentityIndex];
        const auto& Right=Session.OwnedRoster[B.IdentityIndex];
        if (Left.bFavorite!=Right.bFavorite) return Left.bFavorite;
        if (A.bHasOrder!=B.bHasOrder) return A.bHasOrder;
        int32 Compared=A.Order==B.Order?A.OrderText.Compare(B.OrderText,ESearchCase::IgnoreCase):(A.Order<B.Order?-1:1);
        if (!Compared)
        {
            if (Left.DisplayNameKey.IsEmpty()!=Right.DisplayNameKey.IsEmpty()) return !Left.DisplayNameKey.IsEmpty();
            Compared=Left.DisplayNameKey.Compare(Right.DisplayNameKey,ESearchCase::IgnoreCase);
        }
        if (Compared) return bRosterDescending?Compared>0:Compared<0;
        return Left.IdentityId.Value.Compare(Right.IdentityId.Value,ESearchCase::CaseSensitive)<0;
    });

    RosterPageCount=Results.IsEmpty()?0:1+(Results.Num()-1)/PortraitsPerRosterPage;
    RosterPage=FMath::Clamp(RosterPage,0,FMath::Max(0,RosterPageCount-1));
    const int32 First=RosterPage*PortraitsPerRosterPage;
    const int32 Count=FMath::Min(Results.Num()-First,PortraitsPerRosterPage);
    for (int32 I=0;I<Count;++I)
    {
        const auto& Choice=Results[First+I];
        IdentityIndices.Add(Choice.IdentityIndex);
        RosterDisplayedCopies.Add(Session.OwnedRoster[Choice.IdentityIndex].IdentityId,Choice.CopyId);
    }
    UpdateRosterPaging(First,Count,Results.Num());
}

void UOGGate12NativeRulerWidget::UpdateRosterPaging(int32 First,int32 Count,int32 Total)
{
    if (auto* Summary=RosterResultCount.Get())
    {
        Summary->SetText(!Total?NSLOCTEXT("NoWorld","RosterEmptyFilter","No characters match this search and these filters."):
            FText::Format(NSLOCTEXT("NoWorld","RosterVisibleRange","Showing {0}–{1} of {2}"),
                FText::AsNumber(First+1),FText::AsNumber(First+Count),FText::AsNumber(Total)));
    }
    auto Build=[this](UWrapBox* Group,bool bAbove)
    {
        if (!Group) return;
        Group->ClearChildren();
        Group->SetIsEnabled(true);
        if (RosterPage>1) AddCompactAction(Group,TEXT("First"),TEXT("roster/page/first"));
        if (RosterPage>0) AddCompactAction(Group,TEXT("Previous"),TEXT("roster/page/previous"));
        if (RosterPage+1<RosterPageCount) AddCompactAction(Group,TEXT("Next"),TEXT("roster/page/next"));
        if (RosterPage+2<RosterPageCount) AddCompactAction(Group,TEXT("Last"),TEXT("roster/page/last"));
        if (bAbove && !RosterSearchQuery.IsEmpty()) AddCompactAction(Group,TEXT("Clear search"),TEXT("roster/clear-search"));
        Group->SetVisibility(Group->GetChildrenCount()?ESlateVisibility::SelfHitTestInvisible:ESlateVisibility::Collapsed);
    };
    Build(RosterPagesAbove.Get(),true);
    Build(RosterPagesBelow.Get(),false);
}
