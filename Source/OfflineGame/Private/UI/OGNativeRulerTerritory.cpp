#include "UI/OGGate12NativeRulerWidget.h"

#include "OGNativeTerritoryPresentation.h"
#include "Blueprint/WidgetTree.h"
#include "Components/Border.h"
#include "Components/EditableTextBox.h"
#include "Components/HorizontalBox.h"
#include "Components/HorizontalBoxSlot.h"
#include "Components/Overlay.h"
#include "Components/SizeBox.h"
#include "Components/VerticalBox.h"
#include "Components/VerticalBoxSlot.h"
#include "Components/WrapBox.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "Runtime/OGGate12RulerSessionSubsystem.h"
#include "UI/OGNativeUiStyle.h"
#include "UI/OGNativeLogisticsWidget.h"
#include "UI/OGNativeMilitaryWidget.h"
#include "UI/OGNativeDomainConceptWidget.h"
#include "UI/OGReactiveUiSubsystem.h"
#include "World/OGStartingRegionPresentation.h"
#include "World/OGTerritoryControlService.h"
#include "World/OGSovereigntyService.h"
#include "World/OGSharedWorldStateService.h"

using namespace OGNativeTerritoryPresentation;
namespace
{
const FLinearColor StrategyGold(.78f,.68f,.47f,1.f),StrategyMuted(.63f,.65f,.70f,1.f),StrategyWarning(.9f,.63f,.44f,1.f);
const TCHAR* StrategySections[]={TEXT("TERRITORY"),TEXT("DOMAIN / CORE"),TEXT("PROJECTS"),TEXT("DISPATCH"),TEXT("ARMIES / WAR"),TEXT("LOGISTICS"),TEXT("RELATIONS")};
FString RouteState(FName State)
{
    if (State==TEXT("open") || State==TEXT("active")) return TEXT("Open");
    if (State==TEXT("closed")) return TEXT("Closed");
    if (State==TEXT("blocked")) return TEXT("Blocked");
    if (State==TEXT("disrupted")) return TEXT("Disrupted");
    return TEXT("Recorded route");
}
}

void UOGGate12NativeRulerWidget::ClearTerritoryStrategyReview()
{
    if (NativeDomainConceptPanel) NativeDomainConceptPanel->CancelReview();
    SelectedDomainConstruction={};
    PendingTerritoryAction=NAME_None; PendingTerritoryRequest=FOGEntityId();
    PendingDomainOperation=FOGDomainOperationReview(); PendingDomainGenesis=FOGDomainGenesisReview();
}
void UOGGate12NativeRulerWidget::SaveTerritoryMapView()
{ if (TerritoryMapWidget) TerritoryMapView=TerritoryMapWidget->GetViewState(); }
void UOGGate12NativeRulerWidget::ResetTerritoryStrategy()
{
    if (NativeLogisticsPanel) NativeLogisticsPanel->ClearContext();
    NativeLogisticsPanel=nullptr;
    if (NativeMilitaryPanel) NativeMilitaryPanel->ClearContext();
    NativeMilitaryPanel=nullptr;
    if (NativeDomainConceptPanel) NativeDomainConceptPanel->ClearContext();
    NativeDomainConceptPanel=nullptr;
    ClearTerritoryStrategyReview(); TerritoryStrategyRuler=FOGEntityId();
    TerritorySection=0; bTerritoryDomainsOnly=false; TerritorySearch.Reset(); TerritoryFeedback.Reset();
    TerritoryNames.Reset(); TerritoryChoices.Reset(); VisibleDomainCores.Reset(); VisibleGenesisProfiles.Reset();
    DomainTargetOptions.Reset(); SelectedDomainCore=SelectedDomainTarget=FOGEntityId();
    AtlasLinks.Reset(); AtlasRealities.Reset(); AtlasSite={}; AtlasReality={};
    AtlasPage=SelectedTerritoryOverlayIndex=TerritoryHoldingPage=0; bAtlasTrail=false;
    AtlasSearch.Reset(); AtlasSearchEditor=nullptr; AtlasTrail.Reset();
    TerritoryMapView=FOGExploredMapViewState(); SelectedTerritoryId=FOGEntityId();
    if (auto* Rows=TerritoryHoldingRows.Get()) Rows->ClearChildren();
    TerritoryHoldingRows.Reset();
}
void UOGGate12NativeRulerWidget::HandleTerritorySearch(const FText& Search)
{ TerritorySearch=Search.ToString(); TerritoryHoldingPage=0; RebuildTerritoryHoldingRows(); }

void UOGGate12NativeRulerWidget::RebuildTerritoryHoldingRows()
{
    auto* Rows=TerritoryHoldingRows.Get(); if (!Rows) return;
    Rows->ClearChildren();
    TArray<FOGEntityId> Ids; TerritoryChoices.GetKeys(Ids);
    Ids.Sort([&](const auto& A,const auto& B)
    {
        const auto& Left=TerritoryChoices.FindChecked(A); const auto& Right=TerritoryChoices.FindChecked(B);
        if (Left.bMainTerritory!=Right.bMainTerritory) return Left.bMainTerritory;
        const int32 Order=TerritoryNames.FindRef(A).CompareTo(TerritoryNames.FindRef(B));
        return Order!=0?Order<0:A.ToString()<B.ToString();
    });
    const FString Search=TerritorySearch.TrimStartAndEnd(); TArray<FOGEntityId> Matching;
    for (const auto& Id:Ids)
    {
        const auto& Holding=TerritoryChoices.FindChecked(Id);
        bool bHasCore=false;
        for (const auto& Pair:VisibleDomainCores) if (Pair.Value.TerritoryId==Id) { bHasCore=true; break; }
        if (bTerritoryDomainsOnly && Holding.DomainState==TEXT("none") && !bHasCore) continue;
        const FString Name=TerritoryNames.FindRef(Id).ToString();
        if (!Search.IsEmpty() && !Name.Contains(Search,ESearchCase::IgnoreCase)) continue;
        Matching.Add(Id);
    }
    constexpr int32 PageSize=12;
    const int32 Pages=FMath::Max(1,FMath::DivideAndRoundUp(Matching.Num(),PageSize));
    TerritoryHoldingPage=FMath::Clamp(TerritoryHoldingPage,0,Pages-1);
    for (int32 I=TerritoryHoldingPage*PageSize; I<Matching.Num() && I<(TerritoryHoldingPage+1)*PageSize; ++I)
    {
        const auto& Id=Matching[I]; const auto& Holding=TerritoryChoices.FindChecked(Id);
        const FString Name=TerritoryNames.FindRef(Id).ToString();
        AddAction(Rows,(Id==SelectedTerritoryId?TEXT("SELECTED · "):TEXT(""))+Name+
            (Holding.bMainTerritory?TEXT(" · Main territory"):TEXT(""))+TEXT("\n")+ControlLabel(Holding.ControlState)+
            (Holding.bContested?TEXT(" · Contested"):TEXT("")),TEXT("strategy/holding/")+Id.ToString());
    }
    if (Pages>1)
    {
        auto* Paging=WidgetTree->ConstructWidget<UWrapBox>(); Rows->AddChildToVerticalBox(Paging);
        if (TerritoryHoldingPage>0) AddCompactAction(Paging,TEXT("Previous holdings"),TEXT("strategy/holdings-previous"));
        if (TerritoryHoldingPage+1<Pages) AddCompactAction(Paging,TEXT("Next holdings"),TEXT("strategy/holdings-next"));
        AddMessage(Rows,FString::Printf(TEXT("Holdings %d–%d of %d"),TerritoryHoldingPage*PageSize+1,
            FMath::Min(Matching.Num(),(TerritoryHoldingPage+1)*PageSize),Matching.Num()),15,StrategyMuted);
    }
    if (Matching.IsEmpty()) AddMessage(Rows,TerritoryChoices.IsEmpty()?TEXT("You do not currently hold Territory."):
        TEXT("No holdings match this view."),17,StrategyMuted);
    if (auto* Theme=UOGReactiveUiSubsystem::Find(this)) Theme->TrackTree(this);
}

void UOGGate12NativeRulerWidget::BuildTerritory()
{
    auto* GI=GetGameInstance();
    auto* Session=GI?GI->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
    auto* Core=GI?GI->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
    auto* Store=Core && Core->IsCoreReady()?Core->GetWorldStore():nullptr;
    if (!Session || !Session->IsBoundToStoredRuler() || !Store || !Content || !WidgetTree) return;
    if (TerritoryStrategyRuler!=Session->BoundRulerId)
    { ResetTerritoryStrategy(); TerritoryStrategyRuler=Session->BoundRulerId; }
    TerritoryNames.Reset(); TerritoryChoices.Reset(); VisibleDomainCores.Reset();
    for (const auto& Holding:Session->TerritoryProjection.Territories)
    {
        // Expired claims belong in Chronicle. They cannot expose another
        // sovereign's current Domain through this owned management interface.
        if (!RetainsHolding(Holding.ControlState)) continue;
        TerritoryChoices.Add(Holding.TerritoryId,Holding);
        TerritoryNames.Add(Holding.TerritoryId,FText::FromString(KnownEntityTitle(*Store,Holding.TerritoryId,
            Holding.bMainTerritory?TEXT("Main territory"):TEXT("Unnamed territory"))));
    }
    FString Error; TArray<FOGEntityId> CoreIds;
    if (Store->ListEntityIdsByKind(TEXT("domain_core"),CoreIds,Error))
        for (const auto& Id:CoreIds)
        {
            bool Found=false; FOGDomainCoreRecord Record;
            if (!Store->TryReadDomainCore(Id,Found,Record,Error)) break;
            if (!Found || Record.CreatedWorldTick>Core->GetCanonicalWorldTick() || !TerritoryChoices.Contains(Record.TerritoryId)) continue;
            const auto& Holding=TerritoryChoices.FindChecked(Record.TerritoryId);
            if (Record.ControllerRulerId==Session->BoundRulerId ||
                (Record.Lifecycle==EOGDomainCoreLifecycle::Broken && Holding.ControlState!=TEXT("displaced")))
                VisibleDomainCores.Add(Id,Record);
        }
    if (!TerritoryChoices.Contains(SelectedTerritoryId))
    {
        SelectedTerritoryId=FOGEntityId();
        for (const auto& Holding:Session->TerritoryProjection.Territories)
            if (TerritoryChoices.Contains(Holding.TerritoryId)) { SelectedTerritoryId=Holding.TerritoryId; break; }
        ClearTerritoryStrategyReview(); SelectedDomainCore=SelectedDomainTarget=FOGEntityId();
    }

    if (SourceRecordAction.StartsWith(TEXT("record-view/territory/")))
        AddAction(Content,TEXT("BACK TO RECORD"),TEXT("record-return"));
    AddMessage(Content,TEXT("YOUR TERRITORY"),28,StrategyGold);
    bool bSovereigntyKnown=false; FOGRulerSovereigntyStateRecord Sovereignty;
    if (FOGSovereigntyService(*Store).ReadKnownSovereignty(Session->BoundRulerId,Session->BoundRulerId,
        Core->GetCanonicalWorldTick(),bSovereigntyKnown,Sovereignty,Error) && bSovereigntyKnown)
    {
        const auto Title=[](FName Value)->FString
        { if (Value==TEXT("overlord")) return TEXT("Overlord"); if (Value==TEXT("ruler")) return TEXT("Ruler"); return TEXT("No current sovereign title"); };
        AddMessage(Content,Title(Sovereignty.CurrentTitle),21,StrategyGold);
        if (Sovereignty.HistoricalPeakTitle!=Sovereignty.CurrentTitle && Sovereignty.HistoricalPeakTitle!=TEXT("none"))
            AddMessage(Content,TEXT("Historic title · ")+Title(Sovereignty.HistoricalPeakTitle),16,StrategyMuted);
    }
    Error.Reset();
    auto* Modes=WidgetTree->ConstructWidget<UWrapBox>(); Content->AddChildToVerticalBox(Modes);
    AddCompactAction(Modes,TEXT("ATLAS"),TEXT("strategy/atlas"),!bAtlasTrail);
    AddCompactAction(Modes,TEXT("LOCAL TRAIL"),TEXT("strategy/trail"),bAtlasTrail);
    if (!bAtlasTrail) BuildTerritoryAtlas(*Session);
    else
    {
        AddMessage(Content,TEXT("Your explored route"),17,StrategyMuted);
        TerritoryMapWidget=WidgetTree->ConstructWidget<UOGGate12ExploredMapWidget>();
        if (const auto* Player=GetWorld()?GetWorld()->GetFirstPlayerController():nullptr)
            if (const auto* Pawn=Player->GetPawn())
            {
                const FVector Position=Pawn->GetActorLocation(); TArray<FVector2D> Trail;
                if (const auto* Visited=Cast<AOGWorldPrototypeCharacter>(Pawn)) Trail=Visited->GetVisitedMapTrailForHud();
                if (Position.IsFinite()) TerritoryMapWidget->SetKnownWorldTrail(Trail,FVector2D(Position.X,Position.Y));
            }
        TerritoryMapWidget->RestoreViewState(TerritoryMapView);
        const FVector2D View=GetCachedGeometry().GetLocalSize();
        const float Height=static_cast<float>(FMath::Clamp(View.Y>0?View.Y*.44:450.0,280.0,540.0));
        auto* MapBounds=WidgetTree->ConstructWidget<USizeBox>();
        MapBounds->SetHeightOverride(Height); MapBounds->SetMinDesiredWidth(200.f); MapBounds->AddChild(TerritoryMapWidget);
        Content->AddChildToVerticalBox(FOGNativeUiStyle::Surface(*WidgetTree,MapBounds,EOGNativeSurface::Panel))
            ->SetPadding(FMargin(0.f,8.f));
        auto* Tools=WidgetTree->ConstructWidget<UHorizontalBox>(); Content->AddChildToVerticalBox(Tools);
        for (const auto& Tool:{TPair<FString,FString>(TEXT("+"),TEXT("map/zoom-in")),
            TPair<FString,FString>(TEXT("−"),TEXT("map/zoom-out")),TPair<FString,FString>(TEXT("CENTER ON YOU"),TEXT("map/center"))})
        {
            auto* Cell=WidgetTree->ConstructWidget<UVerticalBox>();
            Tools->AddChildToHorizontalBox(Cell)->SetSize(FSlateChildSize(ESlateSizeRule::Fill)); AddAction(Cell,Tool.Key,Tool.Value);
        }
        AddMessage(Content,TerritoryMapWidget->HasKnownTrail()?TEXT("Drag to pan. Pinch or scroll to zoom."):
            TEXT("Explore this World to reveal your route."),15,StrategyMuted);
    }
    bool bHasMainTerritory=false;
    for (const auto& Pair:TerritoryChoices) if (Pair.Value.bMainTerritory) { bHasMainTerritory=true; break; }
    AddAction(Content,TEXT("MAIN TERRITORY"),TEXT("strategy/main-view"),bHasMainTerritory);

    auto* Search=WidgetTree->ConstructWidget<UEditableTextBox>();
    Search->SetHintText(NSLOCTEXT("NoWorld","SearchOwnedHoldings","Search your holdings"));
    Search->SetText(FText::FromString(TerritorySearch)); FOGNativeUiStyle::StyleSearch(*Search);
    Search->OnTextChanged.AddDynamic(this,&ThisClass::HandleTerritorySearch); Content->AddChildToVerticalBox(Search);
    AddAction(Content,bTerritoryDomainsOnly?TEXT("SHOW ALL TERRITORY"):TEXT("SHOW DOMAINS AND CORES"),TEXT("strategy/domain-list"));
    auto* Holdings=WidgetTree->ConstructWidget<UVerticalBox>(); Content->AddChildToVerticalBox(Holdings); TerritoryHoldingRows=Holdings;
    RebuildTerritoryHoldingRows();
    const auto* Holding=TerritoryChoices.Find(SelectedTerritoryId);
    if (!Holding)
    {
        ResetTerritoryProjectOrders(); ResetGathering();
        AddMessage(Content,TEXT("Territory is established through actual control of a place. Your journey and characters remain available without a holding."),17,StrategyMuted);
        BuildDiplomacy(*Session); return;
    }
    AddMessage(Content,TerritoryNames.FindRef(Holding->TerritoryId).ToString(),27,StrategyGold);
    auto* Sections=WidgetTree->ConstructWidget<UWrapBox>(); Sections->SetExplicitWrapSize(false);
    Content->AddChildToVerticalBox(Sections);
    if (TerritorySection!=0) PageSectionAnchor=Sections;
    for (int32 I=0;I<UE_ARRAY_COUNT(StrategySections);++I)
    {
        auto* Cell=WidgetTree->ConstructWidget<UVerticalBox>(); Sections->AddChildToWrapBox(Cell);
        AddAction(Cell,FString(I==TerritorySection?TEXT("• "):TEXT(""))+StrategySections[I],FString::Printf(TEXT("strategy/section/%d"),I));
    }
    if (!TerritoryFeedback.IsEmpty()) AddMessage(Content,TerritoryFeedback,17,StrategyGold);
    if (PendingTerritoryAction==TEXT("main"))
    {
        AddMessage(Content,TEXT("Make this your Main Territory?"),23,StrategyGold);
        AddMessage(Content,TEXT("Your existing holdings remain yours. This selects the center of your sovereignty."),17);
        AddAction(Content,TEXT("CONFIRM MAIN TERRITORY"),TEXT("strategy/confirm"));
        AddAction(Content,TEXT("CANCEL"),TEXT("strategy/cancel"));
    }
    if (TerritorySection==1) { BuildDomainManagement(*Session,*Holding); return; }
    if (TerritorySection==2) { BuildTerritoryProjectOrders(*Session,*Holding); return; }
    if (TerritorySection==3) { BuildGathering(*Session,*Holding); return; }
    if (TerritorySection==4) { BuildTerritoryMilitary(*Session,*Holding); return; }
    if (TerritorySection==5) { BuildTerritoryLogistics(*Session,*Holding); return; }
    if (TerritorySection==6) { BuildDiplomacy(*Session); return; }

    AddMessage(Content,ControlLabel(Holding->ControlState)+(Holding->bContested?TEXT(" · Contested"):TEXT("")),20);
    TArray<FOGTerritoryClaimRecord> Claims;
    if (Store->ListTerritoryClaimsByRuler(Session->BoundRulerId,Claims,Error))
    {
        const int64 Tick=Core->GetCanonicalWorldTick();
        for (const auto& Claim:Claims)
        {
            if (Claim.TerritoryId!=Holding->TerritoryId || Claim.ClaimStartWorldTick>Tick || Claim.UpdatedWorldTick>Tick
                || !RetainsHolding(Claim.ControlState)) continue;
            AddMessage(Content,ControlLabel(Claim.ControlState)+TEXT(" · Control strength ")+
                FText::AsPercent(FMath::Clamp(Claim.ControlStrengthBps,0,10000)/10000.0).ToString(),17,StrategyMuted);
            if (Claim.ControlState==TEXT("displaced") && Claim.bHasReclaimDeadline)
                AddMessage(Content,Claim.ReclaimDeadlineWorldTick>Tick
                    ?TEXT("Reclamation window remains open."):TEXT("Reclamation deadline reached; refresh current control."),16,StrategyWarning);
        }
    }
    Error.Reset();
    if (Holding->ControlState==TEXT("displaced"))
        AddMessage(Content,TEXT("Your claim remains during its reclamation window. Regaining control depends on the actual situation in this holding."),17,StrategyWarning);
    if (Holding->ControlState!=TEXT("displaced")) AddMessage(Content,DomainLabel(Holding->DomainState),18,StrategyMuted);
    bool Found=false; FOGTerritoryRecord Actual;
    if (Store->TryReadTerritory(Holding->TerritoryId,Found,Actual,Error) && Found && Holding->ControlState!=TEXT("displaced"))
        AddMessage(Content,TEXT("Population · ")+FText::AsNumber(Actual.Population).ToString(),18);
    AddMessage(Content,Holding->bMainTerritory?TEXT("This is your Main Territory."):TEXT("This holding is part of your sovereignty."),17,StrategyMuted);
    if (!Holding->bMainTerritory) AddAction(Content,TEXT("MAKE MAIN TERRITORY"),TEXT("strategy/review-main"),Holding->ControlState!=TEXT("displaced"));
    AddMessage(Content,TEXT("Territory and its Domain are distinct. An intact heart can preserve a Domain while its physical holdings are rebuilt."),16,StrategyMuted);
}

void UOGGate12NativeRulerWidget::BuildTerritoryMilitary(const UOGGate12RulerSessionSubsystem& Session,const FOGTerritorySummaryViewModel& Holding)
{
    auto* Core=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
    auto* Store=Core?Core->GetWorldStore():nullptr; if (!Store) return;
    const int64 Tick=Core->GetCanonicalWorldTick(); FString Error;
    TArray<FOGRulerDiplomacyFaction> Led,Known;
    if (!FOGRulerDiplomacyService(*Store).ReadFactions(Session.BoundRulerId,Led,Known,Error,Tick))
    { AddMessage(Content,FOGNativeUiStyle::ActionFailure(TEXT("strategy"),Error).ToString(),17); return; }
    TSet<FOGEntityId> OwnedFactions; for (const auto& Faction:Led) OwnedFactions.Add(Faction.Id);
    AddMessage(Content,TEXT("YOUR ARMIES HERE"),21,StrategyGold);
    TArray<FOGEntityId> Ids; int32 Shown=0;
    if (Store->ListEntityIdsByKind(TEXT("army"),Ids,Error))
        for (const auto& Id:Ids)
        {
            bool Found=false; FOGArmyRecord Army;
            if (!Store->TryReadArmy(Id,Found,Army,Error)) break;
            if (!Found || !OwnedFactions.Contains(Army.FactionId) || Army.LocationId!=Holding.RootLocationId) continue;
            AddMessage(Content,KnownEntityTitle(*Store,Id,TEXT("Your army")),20);
            AddMessage(Content,FText::AsNumber(Army.Headcount).ToString()+TEXT(" troops"),17,StrategyMuted);
            TArray<FOGArmyCapabilityRecord> Capabilities;
            if (Store->ListArmyCapabilities(Id,Capabilities,Error))
                for (const auto& Capability:Capabilities)
                    AddMessage(Content,Label(TEXT("military_capability"),Capability.CapabilityId,TEXT("Recorded capability"))+TEXT(" · ")+
                        FOGUiNumberFormatter::Format(Capability.Magnitude,true,false),16,StrategyMuted);
            ++Shown;
        }
    if (!Shown) AddMessage(Content,TEXT("None of your faction's armies are stationed at this location."),17,StrategyMuted);
    AddMessage(Content,TEXT("YOUR FACTIONS' WARS"),21,StrategyGold); Shown=0; Ids.Reset();
    if (Store->ListEntityIdsByKind(TEXT("war"),Ids,Error))
        for (const auto& Id:Ids)
        {
            bool Found=false; FOGWarRecord War;
            if (!Store->TryReadWar(Id,Found,War,Error)) break;
            if (!Found || War.StartWorldTick>Tick || !War.Participants.ContainsByPredicate([&](const auto& Participant)
                {return OwnedFactions.Contains(Participant.FactionId);})) continue;
            AddMessage(Content,KnownEntityTitle(*Store,Id,TEXT("Recorded war")),20);
            AddMessage(Content,War.Status==EOGWarStatus::Active?TEXT("Ongoing"):War.Status==EOGWarStatus::Resolved?TEXT("Resolved"):
                War.Status==EOGWarStatus::Withdrawn?TEXT("Withdrawn"):TEXT("Collapsed"),17,StrategyMuted);
            TArray<FOGWarFrontRecord> Fronts;
            if (Store->ListWarFronts(Id,Fronts,Error))
                for (const auto& Front:Fronts)
                {
                    bool Located=false; EOGLocationKnowledgeLevel Knowledge=EOGLocationKnowledgeLevel::Unknown;
                    if (Front.StartWorldTick>Tick || !FOGSharedWorldStateService(*Store).TryReadLocationKnowledge(Session.BoundRulerId,
                        Front.LocationId,Located,Knowledge,Error,Tick) || !Located || Knowledge<EOGLocationKnowledgeLevel::Located) continue;
                    AddMessage(Content,TEXT("Front · ")+KnownEntityTitle(*Store,Front.LocationId,TEXT("Known location")),16,StrategyMuted);
                }
            ++Shown;
        }
    if (!Shown) AddMessage(Content,TEXT("Your factions are not involved in a recorded war."),17,StrategyMuted);
    if (!Error.IsEmpty()) AddMessage(Content,FOGNativeUiStyle::ActionFailure(TEXT("strategy"),Error).ToString(),16,StrategyWarning);
    if (!NativeMilitaryPanel) NativeMilitaryPanel=WidgetTree->ConstructWidget<UOGNativeMilitaryWidget>();
    NativeMilitaryPanel->BindContext(Session.BoundRulerId,Holding);
    Content->AddChildToVerticalBox(NativeMilitaryPanel)->SetPadding(FMargin(0.f,12.f));
}

void UOGGate12NativeRulerWidget::BuildTerritoryLogistics(const UOGGate12RulerSessionSubsystem& Session,const FOGTerritorySummaryViewModel& Holding)
{
    auto* Core=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
    auto* Store=Core?Core->GetWorldStore():nullptr; if (!Store) return;
    FString Error; TArray<FOGLogisticsRouteRecord> Routes;
    AddMessage(Content,TEXT("YOUR TRANSPORT ROUTES"),21,StrategyGold);
    if (!Store->ListLogisticsRoutesByOwner(Session.BoundRulerId,Routes,Error))
    { AddMessage(Content,FOGNativeUiStyle::ActionFailure(TEXT("strategy"),Error).ToString(),17); return; }
    int32 Shown=0;
    const auto LocationName=[&](const FOGEntityId& Id)
    {
        bool Known=Id==Holding.RootLocationId;
        if (!Known)
        {
            EOGLocationKnowledgeLevel Level=EOGLocationKnowledgeLevel::Unknown;
            if (!FOGSharedWorldStateService(*Store).TryReadLocationKnowledge(Session.BoundRulerId,Id,Known,Level,Error,
                Core->GetCanonicalWorldTick()) || Level<EOGLocationKnowledgeLevel::Located) Known=false;
        }
        return Known?KnownEntityTitle(*Store,Id,TEXT("Known location")):FString(TEXT("Undiscovered location"));
    };
    for (const auto& Route:Routes)
    {
        if (Route.LatestKnownWorldTick>Core->GetCanonicalWorldTick() ||
            (Route.OriginLocationId!=Holding.RootLocationId && Route.DestinationLocationId!=Holding.RootLocationId)) continue;
        AddMessage(Content,LocationName(Route.OriginLocationId)+TEXT(" → ")+LocationName(Route.DestinationLocationId),20);
        AddMessage(Content,RouteState(Route.Status),17,StrategyMuted);
        AddMessage(Content,Label(TEXT("transport"),Route.TransportCapabilityId,TEXT("Installed transport capability")),17);
        AddMessage(Content,TEXT("Capacity · ")+FOGUiNumberFormatter::Format(Route.Capacity,true,false),16,StrategyMuted);
        ++Shown;
    }
    if (!Shown) AddMessage(Content,TEXT("No owned transport route connects to this location."),17,StrategyMuted);
    AddMessage(Content,TEXT("Journeys follow the carrying capacity and movement abilities of their actual providers."),16,StrategyMuted);
    if (!NativeLogisticsPanel) NativeLogisticsPanel=WidgetTree->ConstructWidget<UOGNativeLogisticsWidget>();
    NativeLogisticsPanel->BindContext(Session.BoundRulerId,Holding);
    Content->AddChildToVerticalBox(NativeLogisticsPanel)->SetPadding(FMargin(0.f,12.f));
}
