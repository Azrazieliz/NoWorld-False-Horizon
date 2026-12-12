#include "UI/OGGate12NativeRulerWidget.h"

#include "Blueprint/WidgetTree.h"
#include "Components/CanvasPanel.h"
#include "Components/EditableTextBox.h"
#include "Components/CanvasPanelSlot.h"
#include "Components/Overlay.h"
#include "Components/OverlaySlot.h"
#include "Components/SizeBox.h"
#include "Components/TextBlock.h"
#include "Components/VerticalBox.h"
#include "Components/WrapBox.h"
#include "Engine/GameInstance.h"
#include "OGNativeTerritoryPresentation.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "Runtime/OGGate12RulerSessionSubsystem.h"
#include "UI/OGNativeUiStyle.h"
#include "World/OGRealityGraphService.h"
#include "World/OGSharedWorldStateService.h"

namespace OGAtlas
{
using namespace OGNativeTerritoryPresentation;
struct FSite
{
    FOGEntityId Parent,Reality;
    FString Name;
    TArray<FOGEntityId> Holdings;
    TMap<FOGEntityId,FString> Links;
    TArray<FString> Facts;
    bool bLocated=false;
};

struct FChart
{
    TMap<FOGEntityId,FSite> Sites;
    TMap<FOGEntityId,FString> Realities;
    TArray<FOGEntityId> Order;
    bool Read(IOGWorldStore& Store,const FOGEntityId& Ruler,int64 Tick,
        const TMap<FOGEntityId,FOGTerritorySummaryViewModel>& Holdings,const TMap<FOGEntityId,FText>& Names,
        FName Layer,FString& Error);
};

bool FChart::Read(IOGWorldStore& Store,const FOGEntityId& Ruler,int64 Tick,
    const TMap<FOGEntityId,FOGTerritorySummaryViewModel>& Holdings,const TMap<FOGEntityId,FText>& Names,
    FName Layer,FString& Error)
{
    FOGCanonicalReadStamp Before,After;
    if (!Store.TryGetCanonicalReadStamp(Before)) return false;
    FOGSharedWorldStateService Knowledge(Store);
    TArray<FOGKnowledgeFactRecord> Facts;
    if (!Store.ListKnowledgeFactsByOwner(Ruler,Facts,Error)) return false;
    for (const auto& Fact:Facts)
    {
        if (Fact.FactKey!=Knowledge.LocationKnowledgeFactKey() || Fact.OwnerEntityId!=Ruler) continue;
        bool Known=false; EOGLocationKnowledgeLevel Level=EOGLocationKnowledgeLevel::Unknown;
        if (!Knowledge.TryReadLocationKnowledge(Ruler,Fact.SubjectEntityId,Known,Level,Error,Tick)) return false;
        if (Known && Level>=EOGLocationKnowledgeLevel::Located) Sites.FindOrAdd(Fact.SubjectEntityId).bLocated=true;
    }
    for (const auto& Pair:Holdings)
        if (Pair.Value.RootLocationId.IsValid()) Sites.FindOrAdd(Pair.Value.RootLocationId).Holdings.Add(Pair.Key);

    FOGRealityGraphService Graph(Store);
    Sites.GetKeys(Order);
    Order.Sort([](const auto& A,const auto& B){return A.ToString()<B.ToString();});
    int32 Anonymous=0;
    for (const auto& Id:Order)
    {
        auto& Site=Sites.FindChecked(Id);
        FOGLocationRecord Location; bool Found=false;
        if (!Store.TryReadLocation(Id,Found,Location,Error)) return false;
        if (!Found || Location.CreatedWorldTick>Tick || Location.LatestGeometryWorldTick>Tick)
        { Sites.Remove(Id); continue; }
        Site.Holdings.Sort([](const auto& A,const auto& B){return A.ToString()<B.ToString();});
        Site.Name=Site.bLocated?KnownEntityTitle(Store,Id,TEXT("")):FString();
        if (Site.Name.IsEmpty() && !Site.Holdings.IsEmpty()) Site.Name=Names.FindRef(Site.Holdings[0]).ToString();
        if (Site.Name.IsEmpty()) Site.Name=FString::Printf(TEXT("Known place %d"),++Anonymous);
        // Only chart confirmed locations and the Ruler's own current roots.
        // A displaced claim alone cannot expose fresh geographic information.
        if (!Site.bLocated && !Site.Holdings.ContainsByPredicate([&](const auto& Territory)
            { return Holdings.FindChecked(Territory).ControlState!=TEXT("displaced"); }))
        { Sites.Remove(Id); continue; }
        Site.Parent=Location.ParentLocationId;
        FOGEntityId Reality,Clock; FString BindingError;
        if (Graph.ResolveLocationRealityTime(Id,Tick,Reality,Clock,BindingError) && Reality.IsValid())
        {
            Site.Reality=Reality;
            if (!Realities.Contains(Reality))
                Realities.Add(Reality,FString::Printf(TEXT("Reality %d"),Realities.Num()+1));
        }
    }
    Order.RemoveAll([&](const auto& Id){return !Sites.Contains(Id);});
    for (const auto& Id:Order)
    {
        auto& Site=Sites.FindChecked(Id);
        if (Id==Site.Reality && Site.bLocated) Realities.Add(Id,Site.Name);
        if (auto* Parent=Sites.Find(Site.Parent); Parent && Site.Parent!=Id && Parent->bLocated && Site.bLocated)
        {
            Site.Links.Add(Site.Parent,TEXT("Within"));
            Parent->Links.Add(Id,TEXT("Contains"));
        }
        if (Layer==TEXT("control"))
            for (const auto& Territory:Site.Holdings)
            {
                const auto& Holding=Holdings.FindChecked(Territory);
                Site.Facts.Add(Names.FindRef(Territory).ToString()+TEXT(" · ")+ControlLabel(Holding.ControlState)+
                    (Holding.bMainTerritory?TEXT(" · Main"):TEXT(""))+(Holding.bContested?TEXT(" · Contested"):TEXT("")));
            }
    }
    if (Layer==TEXT("logistics"))
    {
        TArray<FOGLogisticsRouteRecord> Routes;
        if (!Store.ListLogisticsRoutesByOwner(Ruler,Routes,Error)) return false;
        for (const auto& Route:Routes)
        {
            auto* From=Sites.Find(Route.OriginLocationId); auto* To=Sites.Find(Route.DestinationLocationId);
            if (!From || !To || Route.OwnerEntityId!=Ruler || Route.LatestKnownWorldTick>Tick) continue;
            const FString Transport=Label(TEXT("transport"),Route.TransportCapabilityId,TEXT("Transport"));
            const FString RouteStatus=Route.Status==TEXT("open") || Route.Status==TEXT("active")?TEXT("Open"):
                Route.Status==TEXT("blocked")?TEXT("Blocked"):Route.Status==TEXT("disrupted")?TEXT("Disrupted"):
                Route.Status==TEXT("closed")?TEXT("Closed"):TEXT("Recorded");
            const FString Detail=TEXT(" · ")+RouteStatus+TEXT(" · ")+Transport+TEXT(" · Capacity ")+FOGUiNumberFormatter::Format(Route.Capacity,true,false);
            From->Facts.Add(TEXT("To ")+To->Name+Detail); To->Facts.Add(TEXT("From ")+From->Name+Detail);
            if (From!=To)
            {
                From->Links.Add(Route.DestinationLocationId,TEXT("Route"));
                To->Links.Add(Route.OriginLocationId,TEXT("Route"));
            }
        }
    }
    else if (Layer==TEXT("threat"))
    {
        TArray<FOGRulerDiplomacyFaction> Led,Known;
        if (!FOGRulerDiplomacyService(Store).ReadFactions(Ruler,Led,Known,Error,Tick)) return false;
        TSet<FOGEntityId> Factions;
        for (const auto& Faction:Led) Factions.Add(Faction.Id);
        TArray<FOGEntityId> Wars;
        if (!Factions.IsEmpty() && !Store.ListEntityIdsByKind(TEXT("war"),Wars,Error)) return false;
        for (const auto& Id:Wars)
        {
            bool Found=false; FOGWarRecord War;
            if (!Store.TryReadWar(Id,Found,War,Error)) return false;
            if (!Found || War.StartWorldTick>Tick || War.Status!=EOGWarStatus::Active ||
                !War.Participants.ContainsByPredicate([&](const auto& Side){return Factions.Contains(Side.FactionId);})) continue;
            TArray<FOGWarFrontRecord> Fronts;
            if (!Store.ListWarFronts(Id,Fronts,Error)) return false;
            for (const auto& Front:Fronts)
                if (auto* Site=Sites.Find(Front.LocationId); Site && Site->bLocated && Front.State==TEXT("active") &&
                    Front.StartWorldTick<=Tick && (!Front.bHasEndWorldTick || Front.EndWorldTick>Tick))
                    Site->Facts.Add(TEXT("Active front · ")+KnownEntityTitle(Store,Id,TEXT("Your faction’s war")));
        }
    }
    else if (Layer==TEXT("projects"))
    {
        TArray<FOGEntityId> Projects;
        if (!Store.ListEntityIdsByKind(TEXT("project"),Projects,Error)) return false;
        for (const auto& Id:Projects)
        {
            bool Found=false; FOGProjectRecord Project;
            if (!Store.TryReadProject(Id,Found,Project,Error)) return false;
            if (!Found || Project.OwnerEntityId!=Ruler || Project.StartWorldTick>Tick ||
                Project.Status!=EOGProjectStatus::Active) continue;
            if (auto* Site=Sites.Find(Project.LocationId))
                Site->Facts.Add(Label(TEXT("project"),Project.ProjectTypeId,TEXT("Project"))+
                    TEXT(" · ")+FText::AsPercent(Project.ProgressBps/10000.0).ToString());
        }
    }
    else if (Layer==TEXT("dispatch"))
    {
        TArray<FOGEntityId> Orders;
        if (!Store.ListDispatchIds(Ruler,true,Orders,Error)) return false;
        for (const auto& Id:Orders)
        {
            bool Found=false; FOGDispatchRecord OrderRecord;
            if (!Store.TryReadDispatch(Id,Found,OrderRecord,Error)) return false;
            if (!Found || OrderRecord.OwnerEntityId!=Ruler || OrderRecord.Status!=EOGDispatchStatus::Active ||
                OrderRecord.StartWorldTick>Tick) continue;
            auto* Site=Sites.Find(OrderRecord.TargetEntityId);
            if (!Site) continue;
            FString Name,Outcome;
            if (!FOGGatheringDispatch::ReadSummary(OrderRecord,Name,Outcome) || Name.IsEmpty()) Name=TEXT("Dispatch");
            Site->Facts.Add(Name+TEXT(" · Party of ")+FText::AsNumber(OrderRecord.ParticipantEntityIds.Num()).ToString());
        }
    }
    else if (Layer==TEXT("resources"))
    {
        TArray<UDataAsset*> Assets;
        if (auto* Library=UOGDefinitionLibrary::Get()) Library->List(TEXT("gathering_dispatch"),UOGGatheringDispatchDefinition::StaticClass(),Assets);
        for (const auto* Asset:Assets)
        {
            const auto* Rule=Cast<UOGGatheringDispatchDefinition>(Asset);
            if (!Rule || Rule->DispatchType!=EOGDispatchType::Gathering) continue;
            auto* Site=Sites.Find(Rule->LocationId); if (!Site) continue;
            for (const auto& Territory:Site->Holdings)
            {
                if (Holdings.FindChecked(Territory).ControlState==TEXT("displaced")) continue;
                FOGGatheringDispatchQuote Quote;
                if (!FOGGatheringDispatch(Store).PreviewParty(*Rule,Ruler,Territory,{},Tick,Quote,Error)) return false;
                if (!Quote.bVisible) continue;
                // This is the authored collection quantity. The live party review
                // separately checks availability, depletion and lawful access.
                Site->Facts.AddUnique(Quote.ResourceName+TEXT(" · Collection order × ")+FText::AsNumber(Quote.Amount).ToString());
            }
        }
    }
    return Store.TryGetCanonicalReadStamp(After) && Before==After;
}
}

void UOGGate12NativeRulerWidget::CommitAtlasSearch(const FText& Search,ETextCommit::Type Method)
{
    if (Method!=ETextCommit::OnEnter || !AtlasSearchEditor) return;
    if (AtlasSearchEditor->GetText().ToString()!=Search.ToString()) return;
    InvokeAction(TEXT("strategy/search"));
}

void UOGGate12NativeRulerWidget::BuildTerritoryAtlas(UOGGate12RulerSessionSubsystem& Session)
{
    AtlasLinks.Reset(); AtlasRealities.Reset();
    auto* Core=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
    auto* Store=Core && Core->IsCoreReady()?Core->GetWorldStore():nullptr;
    if (!Store) return;
    const auto& Layers=Session.TerritoryProjection.AnalyticalOverlays;
    const TMap<FName,FString> Titles={
        {FName(TEXT("control")),TEXT("Control")},{FName(TEXT("logistics")),TEXT("Routes")},
        {FName(TEXT("threat")),TEXT("Fronts")},{FName(TEXT("resources")),TEXT("Gathering")},
        {FName(TEXT("projects")),TEXT("Projects")},{FName(TEXT("dispatch")),TEXT("Dispatch")}};
    if (!Layers.IsValidIndex(SelectedTerritoryOverlayIndex)) SelectedTerritoryOverlayIndex=0;
    const FName Layer=Layers.IsValidIndex(SelectedTerritoryOverlayIndex)?Layers[SelectedTerritoryOverlayIndex]:FName(TEXT("control"));
    const FLinearColor Ink=Layer==TEXT("threat")?FLinearColor(.97f,.46f,.31f):
        Layer==TEXT("logistics")?FLinearColor(.42f,.83f,.93f):FLinearColor(.89f,.74f,.46f);
    auto* Filters=WidgetTree->ConstructWidget<UWrapBox>(); Content->AddChildToVerticalBox(Filters);
    for (int32 I=0;I<Layers.Num();++I)
        if (const auto* Title=Titles.Find(Layers[I]))
            AddCompactAction(Filters,*Title,FString::Printf(TEXT("overlay/%d"),I),I==SelectedTerritoryOverlayIndex);

    OGAtlas::FChart Chart; FString Error;
    if (!Chart.Read(*Store,Session.BoundRulerId,Core->GetCanonicalWorldTick(),TerritoryChoices,TerritoryNames,Layer,Error))
    {
        if (!Error.IsEmpty()) FOGNativeUiStyle::ActionFailure(TEXT("strategy"),Error);
        AddMessage(Content,TEXT("The chart could not be updated. Select a layer to refresh."),17);
        return;
    }
    if (Chart.Order.IsEmpty())
    { AddMessage(Content,TEXT("Locate a place by exploring or receiving a report to add it to your atlas."),17); return; }
    auto* Focus=Chart.Sites.Find(AtlasSite);
    if (!Focus) AtlasSite={};
    if (Focus) AtlasReality=Focus->Reality;
    AtlasTrail.RemoveAll([&](const auto& Id){return !Chart.Sites.Contains(Id);});
    if (!Chart.Realities.Contains(AtlasReality)) AtlasReality={};
    auto* Worlds=WidgetTree->ConstructWidget<UWrapBox>(); Content->AddChildToVerticalBox(Worlds);
    AddCompactAction(Worlds,TEXT("All known places"),TEXT("strategy/all-realities"),!AtlasReality.IsValid() && !Focus);
    TArray<FOGEntityId> Realities; Chart.Realities.GetKeys(Realities);
    Realities.Sort([&](const auto& A,const auto& B){return Chart.Realities.FindChecked(A)<Chart.Realities.FindChecked(B);});
    for (const auto& Id:Realities)
    {
        AtlasRealities.Add(Id);
        AddCompactAction(Worlds,Chart.Realities.FindChecked(Id),TEXT("strategy/reality/")+Id.ToString(),AtlasReality==Id);
    }
    AtlasSearchEditor=WidgetTree->ConstructWidget<UEditableTextBox>();
    AtlasSearchEditor->SetHintText(NSLOCTEXT("NoWorld","ChartSearch","Find a known place or activity"));
    AtlasSearchEditor->SetText(FText::FromString(AtlasSearch));
    FOGNativeUiStyle::StyleSearch(*AtlasSearchEditor);
    AtlasSearchEditor->OnTextCommitted.AddDynamic(this,&ThisClass::CommitAtlasSearch);
    Content->AddChildToVerticalBox(AtlasSearchEditor)->SetPadding(FMargin(0,8));
    auto* SearchActions=WidgetTree->ConstructWidget<UWrapBox>(); Content->AddChildToVerticalBox(SearchActions);
    AddCompactAction(SearchActions,TEXT("Find"),TEXT("strategy/search"));
    if (!AtlasSearch.IsEmpty()) AddCompactAction(SearchActions,TEXT("Clear search"),TEXT("strategy/clear-search"));
    if (!AtlasTrail.IsEmpty()) AddCompactAction(SearchActions,TEXT("Previous place"),TEXT("strategy/back-place"));
    const FString Query=AtlasSearch.TrimStartAndEnd();
    TArray<FOGEntityId> Visible;
    for (const auto& Id:Chart.Order)
    {
        const auto& Site=Chart.Sites.FindChecked(Id);
        if (Focus? !Focus->Links.Contains(Id):(AtlasReality.IsValid() && Site.Reality!=AtlasReality)) continue;
        if (!Query.IsEmpty() && !Site.Name.Contains(Query,ESearchCase::IgnoreCase) &&
            !Site.Facts.ContainsByPredicate([&](const auto& Fact){return Fact.Contains(Query,ESearchCase::IgnoreCase);})) continue;
        Visible.Add(Id);
    }
    Visible.Sort([&](const auto& A,const auto& B)
    {
        const auto& Left=Chart.Sites.FindChecked(A); const auto& Right=Chart.Sites.FindChecked(B);
        if (Left.Facts.IsEmpty()!=Right.Facts.IsEmpty()) return !Left.Facts.IsEmpty();
        const int32 Cmp=Left.Name.Compare(Right.Name);
        return Cmp?Cmp<0:A.ToString()<B.ToString();
    });
    // These are logical edges. No local position in one Location is projected
    // into the coordinate space of a different level or Reality.
    AddMessage(Content,Focus?TEXT("Known connections · Tap the center to return"):TEXT("Known places · Schematic view"),16,Ink);
    if (!Query.IsEmpty())
        AddMessage(Content,FString::Printf(TEXT("%s matches"),*FText::AsNumber(Visible.Num()).ToString()),16,Ink);
    if (Visible.IsEmpty() && !Query.IsEmpty())
        AddMessage(Content,TEXT("No known places match. Clear the search or choose another chart layer."),16);
    auto* Canvas=WidgetTree->ConstructWidget<UCanvasPanel>();
    auto* Backdrop=WidgetTree->ConstructWidget<UOGGate12ExploredMapWidget>();
    auto* Surface=WidgetTree->ConstructWidget<UOverlay>();
    for (auto* Layout:{Surface->AddChildToOverlay(Backdrop),Surface->AddChildToOverlay(Canvas)})
    { Layout->SetHorizontalAlignment(HAlign_Fill); Layout->SetVerticalAlignment(VAlign_Fill); }
    auto* Frame=WidgetTree->ConstructWidget<USizeBox>();
    const auto View=GetCachedGeometry().GetLocalSize();
    Frame->SetHeightOverride(static_cast<float>(FMath::Clamp(View.Y*.45,320.0,480.0)));
    Frame->AddChild(Surface); Content->AddChildToVerticalBox(Frame);
    const auto Node=[&](float X,float Y,const FString& Title,const FString& Subtitle,const FString& Action,bool Highlight)
    {
        auto* Button=WidgetTree->ConstructWidget<UOGGate12RulerActionButton>();
        Button->RulerWidget=this; Button->ActionId=Action; Button->OnClicked.AddDynamic(Button,&UOGGate12RulerActionButton::InvokeAction);
        FOGNativeUiStyle::SkinButton(*Button);
        auto* Caption=WidgetTree->ConstructWidget<UTextBlock>();
        Caption->SetJustification(ETextJustify::Center);
        Caption->SetText(FText::FromString(Title+TEXT("\n")+Subtitle));
        Caption->SetClipping(EWidgetClipping::ClipToBounds);
        FOGNativeUiStyle::StyleText(*Caption,EOGNativeTextRole::Caption,Highlight);
        if (Highlight) Caption->SetColorAndOpacity(FSlateColor(Ink));
        Button->AddChild(Caption);
        auto* Layout=Canvas->AddChildToCanvas(FOGNativeUiStyle::Surface(*WidgetTree,Button,EOGNativeSurface::Action,Highlight));
        Layout->SetAnchors(FAnchors(X-.145f,Y-.118f,X+.145f,Y+.118f));
        Layout->SetOffsets(FMargin(0.f));
    };
    constexpr int32 PageSize=6;
    const int32 Pages=FMath::Max(1,FMath::DivideAndRoundUp(Visible.Num(),PageSize));
    AtlasPage=FMath::Clamp(AtlasPage,0,Pages-1);
    const int32 First=AtlasPage*PageSize,Count=FMath::Min(PageSize,Visible.Num()-First);
    const auto Hub=Focus?Focus->Name:AtlasReality.IsValid()?Chart.Realities.FindChecked(AtlasReality):FString(TEXT("Atlas"));
    Node(.5f,.5f,Hub,FText::AsNumber(Visible.Num()).ToString()+(Focus?TEXT(" connections"):TEXT(" places")),
        Focus?TEXT("strategy/sites"):TEXT("strategy/all-realities"),true);
    TArray<FVector2D> Anchors;
    for (int32 I=0;I<Count;++I)
    {
        const auto& Id=Visible[First+I]; AtlasLinks.Add(Id);
        const auto& Site=Chart.Sites.FindChecked(Id);
        const float X=I%2?.835f:.165f,Y=(I/2+1.f)/((Count+1-I%2)/2+1.f);
        Anchors.Emplace(X,Y);
        FString Subtitle=Focus?Focus->Links.FindRef(Id):Chart.Realities.FindRef(Site.Reality);
        if (!Site.Facts.IsEmpty())
        {
            if (!Subtitle.IsEmpty()) Subtitle+=TEXT(" · ");
            Subtitle+=Titles.FindRef(Layer)+TEXT(" × ")+FText::AsNumber(Site.Facts.Num()).ToString();
        }
        if (Subtitle.IsEmpty()) Subtitle=TEXT("Known place");
        Node(X,Y,Site.Name,Subtitle,TEXT("strategy/site/")+Id.ToString(),!Site.Facts.IsEmpty());
    }
    Backdrop->SetAtlasConnections(Anchors,Ink);
    if (Pages>1)
    {
        auto* Navigation=WidgetTree->ConstructWidget<UWrapBox>(); Content->AddChildToVerticalBox(Navigation);
        if (AtlasPage>0) AddCompactAction(Navigation,TEXT("Previous"),TEXT("strategy/previous"));
        AddMessage(Content,FString::Printf(TEXT("Page %d of %d"),AtlasPage+1,Pages),16);
        if (AtlasPage+1<Pages) AddCompactAction(Navigation,TEXT("Next"),TEXT("strategy/next"));
    }
    if (!Focus) return;
    AddMessage(Content,Focus->Name,21,Ink);
    if (Focus->Facts.IsEmpty()) AddMessage(Content,TEXT("No known activity on this layer here."),16);
    for (const auto& Fact:Focus->Facts) AddMessage(Content,Fact,17);
    for (const auto& Id:Focus->Holdings)
        AddAction(Content,TEXT("MANAGE · ")+TerritoryNames.FindRef(Id).ToString(),TEXT("strategy/holding/")+Id.ToString());
}
