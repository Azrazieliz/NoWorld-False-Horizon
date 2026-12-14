#include "UI/OGNativeLogisticsWidget.h"

#include "OGNativeTerritoryPresentation.h"
#include "Blueprint/WidgetTree.h"
#include "Components/Overlay.h"
#include "Components/SizeBox.h"
#include "Components/TextBlock.h"
#include "Components/VerticalBox.h"
#include "Components/VerticalBoxSlot.h"
#include "Engine/GameInstance.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "Runtime/OGGate12RulerSessionSubsystem.h"
#include "Runtime/OGWorldStrategicRuntime.h"
#include "UI/OGNativeUiStyle.h"
#include "UI/OGReactiveUiSubsystem.h"
#include "World/OGProjectService.h"
#include "World/OGCivilizationLogisticsService.h"
#include "World/OGPhysicalItemStack.h"
#include "World/OGRulerDiplomacyService.h"
#include "World/OGSharedWorldStateService.h"
#include "World/OGTerritoryControlService.h"

using namespace OGNativeTerritoryPresentation;
namespace
{
const FLinearColor CargoGold(.78f,.68f,.47f,1.f),CargoMuted(.63f,.65f,.70f,1.f),CargoWarning(.9f,.63f,.44f,1.f);
void AddChoice(TMap<FString,FOGEntityId>& Options,const FOGEntityId& Id,const FString& Title)
{
    if (!Id.IsValid()) return;
    for (const auto& Pair:Options) if (Pair.Value==Id) return;
    FString Unique=Title; int32 Ordinal=2;
    while (Options.Contains(Unique)) Unique=Title+FString::Printf(TEXT(" · %d"),Ordinal++);
    Options.Add(Unique,Id);
}
bool ContainsChoice(const TMap<FString,FOGEntityId>& Options,const FOGEntityId& Id)
{ for (const auto& Pair:Options) if (Pair.Value==Id) return true; return false; }
FString ChoiceName(const TMap<FString,FOGEntityId>& Options,const FOGEntityId& Id)
{ for (const auto& Pair:Options) if (Pair.Value==Id) return Pair.Key; return TEXT("Unavailable"); }
bool Quantity(const FString& Text,int64& Out)
{
    const FString Value=Text.TrimStartAndEnd(); Out=0;
    if (Value.IsEmpty()) return true;
    for (const TCHAR Char:Value)
    {
        if (Char<TEXT('0') || Char>TEXT('9') || Out>(MAX_int64-(Char-TEXT('0')))/10) return false;
        Out=Out*10+(Char-TEXT('0'));
    }
    return true;
}
FString ShipmentStatus(FName Status)
{
    if (Status==TEXT("active")) return TEXT("In transit");
    if (Status==TEXT("delivered")) return TEXT("Delivered");
    if (Status==TEXT("awaiting_route")) return TEXT("Waiting at a waypoint");
    if (Status==TEXT("returned_to_waypoint")) return TEXT("Returned to a waypoint");
    if (Status==TEXT("returned")) return TEXT("Returned");
    if (Status==TEXT("interrupted")) return TEXT("Interrupted");
    if (Status==TEXT("awaiting_outcome")) return TEXT("Awaiting the journey's outcome");
    if (Status==TEXT("lost")) return TEXT("Lost");
    if (Status==TEXT("captured")) return TEXT("Captured");
    if (Status==TEXT("delayed")) return TEXT("Delayed");
    return TEXT("Current status unavailable");
}
FString Blocked(FName Reason)
{
    if (Reason==TEXT("army")) return TEXT("Check the detachment, its location and the receiving army.");
    if (Reason==TEXT("cargo")) return TEXT("The source does not hold the selected cargo amount.");
    if (Reason==TEXT("departure_cost")) return TEXT("The Ruler's remaining resources do not cover the first departure charges.");
    if (Reason==TEXT("capacity")) return TEXT("The first route or provider cannot carry this load alongside its current journeys.");
    if (Reason==TEXT("stockpile")) return TEXT("The chosen route does not connect the selected stockpiles.");
    if (Reason==TEXT("route")) return TEXT("The first route's physical connection is currently unavailable.");
    return TEXT("This shipment cannot depart in its current state.");
}
}

void UOGNativeLogisticsActionButton::Invoke() { if (Panel) Panel->Invoke(Action); }
void UOGNativeLogisticsSelector::Changed(FString Selected,ESelectInfo::Type) { if (Panel) Panel->Select(Field,Selected); }
void UOGNativeLogisticsQuantityBox::Changed(const FText& Value) {
    if (!Panel) return;
    if (ItemId.IsValid()) Panel->SetUnits(ItemId,Value);
    else Panel->SetCargo(Resource,Value);
}

void UOGNativeLogisticsWidget::NativeOnInitialized()
{
    Super::NativeOnInitialized();
    if (WidgetTree)
    { Body=WidgetTree->ConstructWidget<UVerticalBox>(); WidgetTree->RootWidget=Body; Rebuild(); }
}
void UOGNativeLogisticsWidget::NativeConstruct()
{
    Super::NativeConstruct();
    if (auto* Core=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGGameCoreSubsystem>():nullptr)
    {
        ObservedCore=Core; Core->OnCanonicalRuntimeReleasing.RemoveAll(this);
        Core->OnCanonicalRuntimeReleasing.AddUObject(this,&ThisClass::ClearContext);
    }
}
void UOGNativeLogisticsWidget::NativeDestruct()
{
    if (auto* Core=ObservedCore.Get()) Core->OnCanonicalRuntimeReleasing.RemoveAll(this);
    ObservedCore.Reset(); ClearReview(); Super::NativeDestruct();
}
void UOGNativeLogisticsWidget::NativeTick(const FGeometry& Geometry,float DeltaSeconds)
{
    Super::NativeTick(Geometry,DeltaSeconds);
    auto* Session=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
    if (Owner.IsValid() && (!Session || !Session->IsBoundToStoredRuler() || Session->BoundRulerId!=Owner)) ClearContext();
    if (!FocusAction.IsEmpty() && WidgetTree)
    {
        const FString Requested=MoveTemp(FocusAction);
        WidgetTree->ForEachWidget([&](UWidget* Widget)
        { if (auto* Action=Cast<UOGNativeLogisticsActionButton>(Widget); Action && Action->Action==Requested && Action->GetIsEnabled()) Action->SetKeyboardFocus(); });
    }
}
void UOGNativeLogisticsWidget::ClearReview()
{ RouteOptions.Reset(); RouteRequest={}; RequestId=FOGEntityId(); Reviewed=FOGLogisticsDepartureReview(); ReviewedRequest=FOGShipmentRequest(); if (ReviewBody) ReviewBody->ClearChildren(); }
void UOGNativeLogisticsWidget::ClearContext()
{
    bCreateRoute=false; Endpoints.Reset(); NewDestination={}; ClearReroute();
    ClearReview(); Owner=HoldingId=RootLocation=Provider=SourceOwner=DestinationOwner=NextRoute=FOGEntityId();
    OwnedArmies.Reset(); Providers.Reset(); Sources.Reset(); Destinations.Reset(); NextRoutes.Reset(); Names.Reset(); Locations.Reset(); Routes.Reset();
    Path.Reset(); ResetLoad(); CargoChoices.Reset(); HistoryBefore=HistoryNext=FOGWorldEventCursor(); HistoryBack.Reset();
    Feedback.Reset(); FocusAction.Reset(); if (Body) Body->ClearChildren(); ReviewBody=nullptr;
}
void UOGNativeLogisticsWidget::BindContext(const FOGEntityId& Ruler,const FOGTerritorySummaryViewModel& Holding)
{
    if (Owner!=Ruler || HoldingId!=Holding.TerritoryId || RootLocation!=Holding.RootLocationId) ClearContext();
    Owner=Ruler; HoldingId=Holding.TerritoryId; RootLocation=Holding.RootLocationId;
    if (!Provider.IsValid()) Provider=Owner;
    if (!SourceOwner.IsValid()) SourceOwner=HoldingId;
    if (!DestinationOwner.IsValid()) DestinationOwner=Owner;
    Rebuild();
}
bool UOGNativeLogisticsWidget::Resolve(UOGGameCoreSubsystem*& Core,UOGGate12RulerSessionSubsystem*& Session,IOGWorldStore*& Store,FString& Error) const
{
    auto* GI=GetGameInstance(); Core=GI?GI->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
    Session=GI?GI->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr; Store=Core && Core->IsCoreReady()?Core->GetWorldStore():nullptr;
    if (!Store || !Store->IsOpen() || Store->IsWriteTransactionActive() || !Session || !Session->IsBoundToStoredRuler() ||
        Session->BoundRulerId!=Owner || Session->CurrentDestination!=EOGRulerPrimaryDestination::Territory ||
        !Session->TerritoryProjection.Territories.ContainsByPredicate([&](const auto& H)
            {return H.TerritoryId==HoldingId && H.RootLocationId==RootLocation && RetainsHolding(H.ControlState);}))
    { Error=TEXT("The current owned holding is unavailable for logistics."); return false; }
    return true;
}
void UOGNativeLogisticsWidget::Text(UVerticalBox* Parent,const FString& Value,int32 Size,const FLinearColor& Color)
{
    if (!Parent || !WidgetTree || Value.IsEmpty()) return;
    auto* Caption=WidgetTree->ConstructWidget<UTextBlock>(); Caption->SetText(FText::FromString(Value));
    Caption->SetFont(FOGNativeUiStyle::Typography(Size>=22?EOGNativeTextRole::Heading:Size<18?EOGNativeTextRole::Caption:EOGNativeTextRole::Body));
    Caption->SetColorAndOpacity(Color); Caption->SetAutoWrapText(true); Parent->AddChildToVerticalBox(Caption)->SetPadding(FMargin(0.f,6.f));
}
void UOGNativeLogisticsWidget::Button(UVerticalBox* Parent,const FString& Caption,const FString& Action,bool Enabled)
{
    auto* Control=WidgetTree->ConstructWidget<UOGNativeLogisticsActionButton>(); Control->Panel=this; Control->Action=Action;
    Control->SetIsEnabled(Enabled && !bBusy); FOGNativeUiStyle::SkinButton(*Control); Control->OnClicked.AddDynamic(Control,&UOGNativeLogisticsActionButton::Invoke);
    auto* Label=WidgetTree->ConstructWidget<UTextBlock>(); Label->SetText(FText::FromString(Caption)); Label->SetAutoWrapText(true);
    Label->SetFont(FOGNativeUiStyle::Typography(EOGNativeTextRole::Body,true)); Label->SetJustification(ETextJustify::Center);
    Control->AddChild(Label); auto* Bounds=WidgetTree->ConstructWidget<USizeBox>(); Bounds->SetMinDesiredHeight(54.f); Bounds->AddChild(Control);
    Parent->AddChildToVerticalBox(FOGNativeUiStyle::Surface(*WidgetTree,Bounds,EOGNativeSurface::Action))->SetPadding(FMargin(0.f,5.f));
}
void UOGNativeLogisticsWidget::Selector(const FString& Caption,FName Field,const TMap<FString,FOGEntityId>& Options,const FOGEntityId& Selected)
{
    Text(Body,Caption,19,CargoGold); auto* Select=WidgetTree->ConstructWidget<UOGNativeLogisticsSelector>(); Select->Panel=this; Select->Field=Field;
    TArray<FString> Labels; Options.GetKeys(Labels); Labels.Sort();
    for (const auto& Name:Labels) Select->AddOption(Name);
    Select->SetSelectedOption(ChoiceName(Options,Selected)); Select->SetIsEnabled(!Options.IsEmpty());
    Select->OnSelectionChanged.AddDynamic(Select,&UOGNativeLogisticsSelector::Changed); Body->AddChildToVerticalBox(Select);
}

bool UOGNativeLogisticsWidget::ReadChoices(UOGGate12RulerSessionSubsystem& Session,IOGWorldStore& Store,int64 Tick,FString& Error)
{
    OwnedArmies.Reset(); Providers.Reset(); Sources.Reset(); Destinations.Reset(); NextRoutes.Reset(); Names.Reset(); Locations.Reset(); Routes.Reset();
    AddChoice(Providers,Owner,TEXT("Your Ruler")); AddChoice(Sources,Owner,TEXT("Your Ruler's inventory")); AddChoice(Destinations,Owner,TEXT("Your Ruler's inventory"));
    Names.Add(Owner,TEXT("Your Ruler"));
    TSet<FOGEntityId> ControlledHoldings;
    for (const auto& Holding:Session.TerritoryProjection.Territories)
    {
        if (!RetainsHolding(Holding.ControlState)) continue;
        const FString Name=KnownEntityTitle(Store,Holding.TerritoryId,Holding.bMainTerritory?TEXT("Main territory"):TEXT("Owned territory"));
        Names.Add(Holding.TerritoryId,Name); Locations.Add(Holding.RootLocationId,Name);
        if (Holding.ControlState!=TEXT("displaced"))
        {
            FOGTerritoryEffectiveControlResult Current;
            if (!FOGTerritoryControlService(Store).EvaluateEffectiveControl(Holding.TerritoryId,Tick,Current,Error)) return false;
            if (!Current.EffectiveRulerIds.Contains(Owner)) continue;
            ControlledHoldings.Add(Holding.TerritoryId); AddChoice(Destinations,Holding.TerritoryId,Name+TEXT(" · Stockpile"));
            if (Holding.TerritoryId==HoldingId) AddChoice(Sources,Holding.TerritoryId,Name+TEXT(" · Stockpile"));
        }
    }
    for (const auto& Identity:Session.OwnedRoster)
        for (const auto& M:Identity.Manifestations)
        {
            if (M.bLocked || M.AcquisitionWorldTick>Tick) continue;
            FString Name=Label(TEXT("identity"),Identity.IdentityId,TEXT("Owned Manifestation"));
            if (!M.BuildLabel.IsEmpty()) Name+=TEXT(" · ")+M.BuildLabel;
            AddChoice(Providers,M.ManifestationId,Name); Names.Add(M.ManifestationId,Name);
        }
    TArray<FOGEntityId> Ids;
    if (!Store.ListEntityIdsByKind(TEXT("domain_core"),Ids,Error)) return false;
    for (const auto& Id:Ids)
    {
        bool Found=false; FOGDomainCoreRecord Core;
        if (!Store.TryReadDomainCore(Id,Found,Core,Error)) return false;
        if (!Found || Core.CreatedWorldTick>Tick || Core.ControllerRulerId!=Owner || !ControlledHoldings.Contains(Core.TerritoryId)) continue;
        const FString Name=KnownEntityTitle(Store,Id,TEXT("Owned Core"))+TEXT(" · ")+Names.FindRef(Core.TerritoryId);
        Names.Add(Id,Name); AddChoice(Destinations,Id,Name);
        if (Core.TerritoryId==HoldingId) AddChoice(Sources,Id,Name);
    }
    TArray<FOGRulerDiplomacyFaction> Led,Known;
    if (!FOGRulerDiplomacyService(Store).ReadFactions(Owner,Led,Known,Error,Tick) || !Store.ListEntityIdsByKind(TEXT("army"),Ids,Error)) return false;
    for (const auto& Id:Ids)
    {
        bool Found=false; FOGArmyRecord Army;
        if (!Store.TryReadArmy(Id,Found,Army,Error)) return false;
        if (!Found || Army.Headcount<=0 || Army.State==TEXT("destroyed") || Army.State==TEXT("captured") ||
            !Led.ContainsByPredicate([&](const auto& F){return F.Id==Army.FactionId;})) continue;
        OwnedArmies.Add(Id,Army);
        const FString Name=KnownEntityTitle(Store,Id,TEXT("Your army")); Names.Add(Id,Name); AddChoice(Providers,Id,Name);
    }
    TArray<FOGProjectRecord> Projects;
    if (!FOGProjectService(Store).ListOwnedProjects(Owner,RootLocation,Projects,Error)) return false;
    for (const auto& Project:Projects)
        if (Project.ResolveWorldTick<=Tick && (Project.Status==EOGProjectStatus::Completed || Project.Status==EOGProjectStatus::Failed || Project.Status==EOGProjectStatus::Cancelled))
            AddChoice(Sources,Project.ProjectId,TEXT("Project stockpile · ")+Label(TEXT("project"),Project.ProjectTypeId,TEXT("Local Project")));
    TArray<FOGLogisticsRouteRecord> OwnedRoutes;
    if (!Store.ListLogisticsRoutesByOwner(Owner,OwnedRoutes,Error)) return false;
    const auto KnownLocation=[&](const FOGEntityId& Id)
    {
        if (Locations.Contains(Id)) return true;
        bool Known=false; EOGLocationKnowledgeLevel Level=EOGLocationKnowledgeLevel::Unknown;
        if (!FOGSharedWorldStateService(Store).TryReadLocationKnowledge(Owner,Id,Known,Level,Error,Tick)) return false;
        if (!Known || Level<EOGLocationKnowledgeLevel::Located) return false;
        Locations.Add(Id,KnownEntityTitle(Store,Id,TEXT("Known location"))); return true;
    };
    for (const auto& Route:OwnedRoutes)
        if (Route.OwnerEntityId==Owner && Route.LatestKnownWorldTick<=Tick && KnownLocation(Route.OriginLocationId) && KnownLocation(Route.DestinationLocationId))
            Routes.Add(Route.RouteId,Route);
    if (!Error.IsEmpty()) return false;
    FOGEntityId Endpoint; TSet<FOGEntityId> Used;
    for (const auto& Id:Path)
    {
        const auto* Route=Routes.Find(Id);
        if (!Route || Used.Contains(Id) || (Endpoint.IsValid() && Endpoint!=Route->OriginLocationId))
        { Path.Reset(); ResetLoad(); Endpoint=FOGEntityId(); Used.Reset(); ClearReview(); break; }
        Used.Add(Id); Endpoint=Route->DestinationLocationId;
    }
    TArray<FOGEntityId> OrderedRoutes; Routes.GetKeys(OrderedRoutes); OrderedRoutes.Sort([](const auto& A,const auto& B){return A.ToString()<B.ToString();});
    for (const auto& Id:OrderedRoutes)
    {
        const auto& Route=Routes.FindChecked(Id); if (Path.Contains(Id)) continue;
        bool OriginFits=Endpoint.IsValid()?Endpoint==Route.OriginLocationId:Route.OriginLocationId==RootLocation;
        if (!Endpoint.IsValid() && !OriginFits &&
            !FOGTerritoryControlService(Store).HasSecuredControlAtLocation(Route.OriginLocationId,Owner,HoldingId,Tick,OriginFits,Error)) return false;
        if (!OriginFits) continue;
        AddChoice(NextRoutes,Id,Locations.FindRef(Route.OriginLocationId)+TEXT(" → ")+Locations.FindRef(Route.DestinationLocationId)+
            TEXT(" · ")+Label(TEXT("transport"),Route.TransportCapabilityId,TEXT("Owned route")));
    }
    if (!ContainsChoice(Providers,Provider)) { Provider=Owner; ClearReview(); }
    if (!ContainsChoice(Sources,SourceOwner)) { SourceOwner=Owner; ResetLoad(); ClearReview(); }
    if (!ContainsChoice(Destinations,DestinationOwner)) { DestinationOwner=Owner; ClearReview(); }
    if (!ContainsChoice(NextRoutes,NextRoute))
    { NextRoute=FOGEntityId(); TArray<FString> Labels; NextRoutes.GetKeys(Labels); Labels.Sort(); if (!Labels.IsEmpty()) NextRoute=NextRoutes.FindChecked(Labels[0]); }
    return true;
}

void UOGNativeLogisticsWidget::Rebuild()
{
    if (!Body || !WidgetTree) return; Body->ClearChildren(); ReviewBody=nullptr; CargoChoices.Reset(); ItemChoices.Reset(); Deployments.Reset(); Recipients.Reset();
    UOGGameCoreSubsystem* Core=nullptr; UOGGate12RulerSessionSubsystem* Session=nullptr; IOGWorldStore* Store=nullptr; FString Error;
    if (!Owner.IsValid() || !Resolve(Core,Session,Store,Error)) return;
    Text(Body,TEXT("PLAN A SHIPMENT"),24,CargoGold);
    Text(Body,TEXT("Move goods, resources and armies through your transport network. Cargo stays in the journey's custody until its outcome is resolved."),17,CargoMuted);
    if (!Feedback.IsEmpty()) Text(Body,Feedback,18,CargoGold);
    if (!ReadChoices(*Session,*Store,Core->GetCanonicalWorldTick(),Error))
    { Text(Body,FOGNativeUiStyle::ActionFailure(TEXT("strategy"),Error).ToString(),17,CargoWarning); ClearReview(); return; }
    Selector(TEXT("Capability provider"),TEXT("provider"),Providers,Provider);
    Button(Body,bCreateRoute?TEXT("CLOSE ROUTE PLANNER"):TEXT("CREATE A ROUTE"),TEXT("planner"));
    if (bCreateRoute)
    {
        BuildRouteChoices(*Core,*Store);
        if (auto* Theme=UOGReactiveUiSubsystem::Find(this)) Theme->TrackTree(this);
        return;
    }
    Selector(TEXT("Cargo source"),TEXT("source"),Sources,SourceOwner);
    Selector(TEXT("Deliver to"),TEXT("destination"),Destinations,DestinationOwner);
    Text(Body,TEXT("ROUTE"),22,CargoGold);
    for (int32 I=0;I<Path.Num();++I)
    {
        const auto& Route=Routes.FindChecked(Path[I]);
        Text(Body,FString::Printf(TEXT("%d · "),I+1)+Locations.FindRef(Route.OriginLocationId)+TEXT(" → ")+Locations.FindRef(Route.DestinationLocationId),18);
    }
    if (!NextRoutes.IsEmpty())
    { Selector(Path.IsEmpty()?TEXT("Departure route"):TEXT("Next connected route"),TEXT("route"),NextRoutes,NextRoute); Button(Body,TEXT("ADD ROUTE LEG"),TEXT("add-route"),NextRoute.IsValid()); }
    else Text(Body,Path.IsEmpty()?TEXT("No known owned route begins in this holding."):TEXT("No further known owned route continues from this endpoint."),17,CargoMuted);
    if (!Path.IsEmpty()) Button(Body,TEXT("REMOVE LAST ROUTE LEG"),TEXT("remove-route"));
    if (!CargoText.IsEmpty() || !ItemText.IsEmpty() || MovingArmy.IsValid()) Button(Body,TEXT("CLEAR CARGO AND DEPLOYMENT"),TEXT("reset-load"));
    if (!Path.IsEmpty())
    {
        const auto& Route=Routes.FindChecked(Path[0]); auto* Library=UOGDefinitionLibrary::Get();
        const auto* Definition=Library?Cast<UOGTransportDefinition>(Library->Resolve(TEXT("world.transport"),Route.TransportCapabilityId)):nullptr;
        if (Definition)
        {
            Text(Body,TEXT("RESOURCE CARGO"),22,CargoGold);
            for (const auto& Load:Definition->Plan.ResourceLoads)
            {
                bool Found=false; int64 Balance=0;
                if (!Store->TryReadResourceBalance(SourceOwner,Load.ResourceId,Found,Balance,Error,Core->GetCanonicalWorldTick())) break;
                CargoChoices.Add(Load.ResourceId);
                Text(Body,Label(TEXT("resource"),Load.ResourceId,TEXT("Cargo resource"))+TEXT(" · ")+FText::AsNumber(Balance).ToString()+TEXT(" available at source"),18);
                auto* Input=WidgetTree->ConstructWidget<UOGNativeLogisticsQuantityBox>(); Input->Panel=this; Input->Resource=Load.ResourceId;
                Input->SetHintText(NSLOCTEXT("NoWorld","ShipmentAmount","Whole amount to send"));
                Input->SetText(FText::FromString(CargoText.Contains(Load.ResourceId)?CargoText.FindChecked(Load.ResourceId):TEXT("0")));
                FOGNativeUiStyle::StyleSearch(*Input); Input->OnTextChanged.AddDynamic(Input,&UOGNativeLogisticsQuantityBox::Changed); Body->AddChildToVerticalBox(Input);
            }
            BuildPhysicalCargo(*Store,Definition->Plan,Core->GetCanonicalWorldTick());
        }
        else Text(Body,TEXT("Install the route's transport content to review its cargo and charges."),17,CargoWarning);
    }
    Button(Body,TEXT("REVIEW SHIPMENT"),TEXT("review"),!Path.IsEmpty() && (!CargoChoices.IsEmpty() || !ItemChoices.IsEmpty() || !Deployments.IsEmpty()));
    Button(Body,TEXT("REFRESH LOGISTICS"),TEXT("refresh"));
    ReviewBody=WidgetTree->ConstructWidget<UVerticalBox>(); Body->AddChildToVerticalBox(ReviewBody); RebuildReview();
    BuildShipmentHistory(*Store,Core->GetCanonicalWorldTick());
    BuildRerouteReview(*Store,Core->GetCanonicalWorldTick());
    if (!Error.IsEmpty()) FOGNativeUiStyle::ActionFailure(TEXT("strategy"),Error);
    if (auto* Theme=UOGReactiveUiSubsystem::Find(this)) Theme->TrackTree(this);
}

bool UOGNativeLogisticsWidget::ReadRequest(FOGShipmentRequest& Out,FString& Error) const
{
    Out=FOGShipmentRequest(); Error.Reset();
    if (!ContainsChoice(Providers,Provider) || !ContainsChoice(Sources,SourceOwner) || !ContainsChoice(Destinations,DestinationOwner) || Path.IsEmpty())
    { Error=TEXT("Select actual source, destination, provider and route legs."); return false; }
    Out.OwnerId=Owner; Out.ProviderId=Provider; Out.SourceOwnerId=SourceOwner; Out.DestinationOwnerId=DestinationOwner; Out.RouteIds=Path;
    TArray<FOGContentId> Ids=CargoChoices.Array(); Ids.Sort([](const auto& A,const auto& B){return A.ToString()<B.ToString();});
    for (const auto& Id:Ids)
    {
        int64 Amount=0;
        if (!Quantity(CargoText.FindRef(Id),Amount)) { Error=TEXT("Cargo quantities must be exact nonnegative whole resource amounts."); return false; }
        if (Amount>0) { FOGProjectResourceCost Cargo; Cargo.ResourceId=Id; Cargo.Amount=Amount; Out.Cargo.Add(Cargo); }
    }
    TArray<FOGEntityId> Items; ItemText.GetKeys(Items);
    Items.Sort([](const auto& A,const auto& B){return A.ToString()<B.ToString();});
    for (const auto& Item:Items)
    {
        int64 Units=0;
        if (!Quantity(ItemText.FindChecked(Item),Units) || Units>MAX_int32) return false;
        if (Units==0) continue;
        if (!ItemChoices.Contains(Item)) return false;
        Out.PhysicalCargo.Add(FOGShipmentPhysicalCargo{Item,static_cast<int32>(Units)});
    }
    if ((MovingArmy.IsValid() && !ContainsChoice(Deployments,MovingArmy)) ||
        (ReinforceArmy.IsValid() && !ContainsChoice(Recipients,ReinforceArmy))) return false;
    Out.MovingArmyId=MovingArmy; Out.ReinforceArmyId=ReinforceArmy;
    if (Out.Cargo.IsEmpty() && Out.PhysicalCargo.IsEmpty() && !MovingArmy.IsValid()) return false;
    return true;
}
void UOGNativeLogisticsWidget::Select(FName Field,const FString& Option)
{
    if (bBusy) return;
    if (Field==TEXT("deploy") || Field==TEXT("reinforce"))
    {
        const auto* Army=(Field==TEXT("deploy")?Deployments:Recipients).Find(Option);
        if (!Army) return;
        if (Field==TEXT("deploy")) { MovingArmy=*Army; ReinforceArmy={}; }
        else ReinforceArmy=*Army;
        ClearReview(); Feedback.Reset(); Rebuild(); return;
    }
    if (Field==TEXT("endpoint"))
    {
        const auto* Destination=Endpoints.Find(Option); if (!Destination || !bCreateRoute) return;
        NewDestination=*Destination; ClearReview(); Feedback.Reset(); Rebuild(); return;
    }
    const auto& Options=Field==TEXT("provider")?Providers:Field==TEXT("source")?Sources:Field==TEXT("destination")?Destinations:NextRoutes;
    const auto* Id=Options.Find(Option); if (!Id) return;
    if (Field==TEXT("route")) { NextRoute=*Id; return; }
    if (Field==TEXT("provider")) Provider=*Id;
    else if (Field==TEXT("source")) { SourceOwner=*Id; ResetLoad(); }
    else if (Field==TEXT("destination")) DestinationOwner=*Id;
    else return;
    ClearReview(); Feedback.Reset(); Rebuild();
}
void UOGNativeLogisticsWidget::SetCargo(const FOGContentId& Resource,const FText& Amount)
{
    if (bBusy || !CargoChoices.Contains(Resource)) return;
    CargoText.Add(Resource,Amount.ToString()); ClearReview();
}
void UOGNativeLogisticsWidget::RebuildReview()
{
    if (!ReviewBody) return; ReviewBody->ClearChildren(); if (!RequestId.IsValid()) return;
    Text(ReviewBody,TEXT("REVIEW DEPARTURE"),23,CargoGold);
    Text(ReviewBody,ChoiceName(Sources,Reviewed.SourceOwnerId)+TEXT(" → ")+ChoiceName(Destinations,Reviewed.DestinationOwnerId),18);
    Text(ReviewBody,TEXT("Provider · ")+ChoiceName(Providers,Reviewed.ProviderId),17,CargoMuted);
    for (const auto& Cargo:Reviewed.Cargo)
        Text(ReviewBody,Label(TEXT("resource"),Cargo.Id,TEXT("Cargo resource"))+TEXT(" · Send ")+FText::AsNumber(Cargo.Amount).ToString()+
            TEXT(" · Source remaining ")+FText::AsNumber(Cargo.AvailableAfterCargo).ToString(),18);
    for (const auto& Item:Reviewed.Items)
        Text(ReviewBody,ItemChoices.FindRef(Item.ItemId)+TEXT(" · Send ")+FText::AsNumber(Item.Units).ToString()+
            TEXT(" of ")+FText::AsNumber(Item.Available).ToString(),18);
    if (Reviewed.MovingArmyId.IsValid())
    {
        Text(ReviewBody,TEXT("Deploy · ")+ChoiceName(Deployments,Reviewed.MovingArmyId),18);
        if (Reviewed.ReinforceArmyId.IsValid())
            Text(ReviewBody,TEXT("Merge on arrival · ")+ChoiceName(Recipients,Reviewed.ReinforceArmyId),18,CargoWarning);
    }
    Text(ReviewBody,TEXT("FIRST DEPARTURE CHARGES"),20,CargoGold);
    if (Reviewed.DepartureCosts.IsEmpty()) Text(ReviewBody,TEXT("No resource charge is authored for the first departure."),17,CargoMuted);
    for (const auto& Cost:Reviewed.DepartureCosts)
        Text(ReviewBody,Label(TEXT("resource"),Cost.Id,TEXT("Departure resource"))+TEXT(" · ")+FText::AsNumber(Cost.Amount).ToString()+
            TEXT(" charged · ")+FText::AsNumber(Cost.AvailableAfterCargo).ToString()+TEXT(" available after cargo"),17);
    for (int32 I=0;I<Reviewed.Legs.Num();++I)
    {
        const auto& Leg=Reviewed.Legs[I]; Text(ReviewBody,FString::Printf(TEXT("Leg %d · "),I+1)+Label(TEXT("transport"),Leg.MechanismId,TEXT("Owned route")),20,CargoGold);
        Text(ReviewBody,TEXT("Load · ")+FOGUiNumberFormatter::Format(Leg.Load,true,false)+TEXT(" · Route capacity · ")+
            FOGUiNumberFormatter::Format(Leg.RouteCapacity,true,false)+TEXT(" · Provider capacity · ")+FOGUiNumberFormatter::Format(Leg.ProviderCapacity,true,false),17);
        Text(ReviewBody,FText::AsNumber(Leg.AuthoredDuration).ToString()+
            (Leg.bLocalDuration?TEXT(" local ticks"):TEXT(" World ticks")),16,CargoMuted);
        Text(ReviewBody,TEXT("Known route risk · ")+FText::AsNumber(Leg.KnownRiskBps/100.0).ToString()+TEXT("%"),16,CargoMuted);
        if (I>0)
        {
            for (const auto& Cost:Leg.DepartureCosts) Text(ReviewBody,TEXT("Later departure charge · ")+Label(TEXT("resource"),Cost.ResourceId,TEXT("Resource"))+
                TEXT(" · ")+FText::AsNumber(Cost.Amount).ToString(),17,CargoMuted);
            if (!Leg.bCurrentlyConnected) Text(ReviewBody,TEXT("This later connection is currently unavailable."),17,CargoWarning);
        }
    }
    Text(ReviewBody,TEXT("Departure is checked against the route's actual conditions when sent. Later legs charge their own costs and check capacity when reached; their current plan does not guarantee arrival."),17,CargoMuted);
    if (!Reviewed.bMayRequest) Text(ReviewBody,Blocked(Reviewed.BlockedReason),18,CargoWarning);
    Button(ReviewBody,TEXT("SEND SHIPMENT"),TEXT("confirm"),Reviewed.bMayRequest);
    Button(ReviewBody,TEXT("CANCEL REVIEW"),TEXT("cancel"));
}

void UOGNativeLogisticsWidget::BuildShipmentHistory(IOGWorldStore& Store,int64 Tick)
{
    Text(Body,TEXT("YOUR SHIPMENTS"),23,CargoGold); FString Error; TArray<FOGWorldEvent> Events;
    if (!Store.ListWorldEventsPage(Owner,TEXT("logistics.departed"),true,24,HistoryBefore,Events,HistoryNext,Error))
    { Text(Body,FOGNativeUiStyle::ActionFailure(TEXT("strategy"),Error).ToString(),17,CargoWarning); return; }
    int32 Shown=0; TSet<FOGEntityId> Seen;
    for (const auto& Event:Events)
    {
        if (!Event.bChronicleEligible || Event.WorldTick>Tick || Event.WorldTick<0 || Seen.Contains(Event.PrimaryEntity)) continue;
        FOGLogisticsShipmentView Shipment; FString Unavailable;
        if (!FOGLogisticsManagement::ReadOwnedShipment(Store,Owner,Event.PrimaryEntity,Tick,Shipment,Unavailable)) continue;
        Seen.Add(Shipment.ShipmentId);
        Text(Body,Locations.FindRef(Shipment.OriginLocationId).IsEmpty()?TEXT("Owned shipment"):
            Locations.FindRef(Shipment.OriginLocationId)+TEXT(" → ")+(Locations.Contains(Shipment.DestinationLocationId)?Locations.FindChecked(Shipment.DestinationLocationId):TEXT("Known destination")),20);
        Text(Body,ShipmentStatus(Shipment.Status),18,CargoGold);
        for (const auto& Cargo:Shipment.Cargo) Text(Body,Label(TEXT("resource"),Cargo.ResourceId,TEXT("Cargo resource"))+TEXT(" · ")+FText::AsNumber(Cargo.Amount).ToString(),16,CargoMuted);
        if (Shipment.CurrentLocationId.IsValid() && Shipment.CurrentLocationId!=Shipment.DestinationLocationId)
            Text(Body,TEXT("Last known waypoint · ")+(Locations.Contains(Shipment.CurrentLocationId)
                ?Locations.FindChecked(Shipment.CurrentLocationId):FString(TEXT("Unidentified location"))),16,CargoMuted);
        if (Shipment.bManualWait)
            Button(Body,Shipment.Status==TEXT("awaiting_route") ? TEXT("REVIEW DEPARTURE AGAIN") : TEXT("REVIEW ARRIVAL AGAIN"),
                TEXT("resume/")+Shipment.ShipmentId.ToString());
        if ((Shipment.Status==TEXT("awaiting_route") || Shipment.Status==TEXT("returned_to_waypoint"))
            && Shipment.CurrentLocationId.IsValid() && Shipment.DestinationLocationId.IsValid())
            Button(Body,TEXT("REVIEW ONWARD ROUTE"),TEXT("reroute/")+Shipment.ShipmentId.ToString());
        ++Shown;
    }
    if (!Shown) Text(Body,HistoryNext.EventId.IsValid()?TEXT("No owned shipments in this part of the departure history."):TEXT("No owned shipments are recorded here."),17,CargoMuted);
    if (!HistoryBack.IsEmpty()) Button(Body,TEXT("NEWER SHIPMENTS"),TEXT("history-newer"));
    if (HistoryNext.EventId.IsValid()) Button(Body,TEXT("OLDER SHIPMENTS"),TEXT("history-older"));
}

void UOGNativeLogisticsWidget::ClearReroute()
{ RerouteShipment={}; ReroutePath.Reset(); RerouteRequest={}; ResumeReview={}; }

bool UOGNativeLogisticsWidget::ReadOnwardPath(IOGWorldStore& Store,const FOGEntityId& ShipmentId,int64 Tick,
    FOGLogisticsShipmentView& Out,TArray<FOGEntityId>& OutPath,FString& Error) const
{
    Out={}; OutPath.Reset();
    if (!FOGLogisticsManagement::ReadOwnedShipment(Store,Owner,ShipmentId,Tick,Out,Error)) return false;
    if ((Out.Status!=TEXT("awaiting_route") && Out.Status!=TEXT("returned_to_waypoint"))
        || !Out.CurrentLocationId.IsValid() || !Out.DestinationOwnerId.IsValid() || !Out.ProviderId.IsValid()
        || !Out.DestinationLocationId.IsValid() || Out.CurrentLocationId==Out.DestinationLocationId)
    { Error=TEXT("This shipment is not waiting at an onward waypoint."); return false; }
    if (!FOGCivilizationLogisticsService(Store).FindTransportPath(Owner,Out.ProviderId,
        Out.CurrentLocationId,Out.DestinationLocationId,Tick,OutPath,Error) || OutPath.IsEmpty()) return false;
    FOGEntityId Previous=Out.CurrentLocationId; TSet<FOGEntityId> Seen;
    for (const auto& Id:OutPath)
    {
        bool Found=false; FOGLogisticsRouteRecord Route;
        if (!Store.TryReadLogisticsRoute(Id,Found,Route,Error) || !Found ||
            Route.OwnerEntityId!=Owner || Route.LatestKnownWorldTick>Tick ||
            Route.OriginLocationId!=Previous || Seen.Contains(Id))
        { Error=TEXT("The available onward route has changed."); return false; }
        Seen.Add(Id); Previous=Route.DestinationLocationId;
    }
    return Previous==Out.DestinationLocationId;
}

void UOGNativeLogisticsWidget::BuildRerouteReview(IOGWorldStore& Store,int64 Tick)
{
    if (!RerouteRequest.IsValid()) return;
    const auto Name=[&](const FOGEntityId& Id)
    {
        if (const auto* Known=Locations.Find(Id)) return *Known;
        return FString(TEXT("Unidentified location"));
    };
    if (ResumeReview.ShipmentId.IsValid())
    {
        Text(Body,ResumeReview.bInTransit?TEXT("CHECK ARRIVAL"):TEXT("RESUME AT THE WAYPOINT"),22,CargoGold);
        Text(Body,Name(RerouteShipment.CurrentLocationId)+TEXT(" → ")+Name(RerouteShipment.DestinationLocationId),18);
        Text(Body,ResumeReview.bInTransit
            ? TEXT("This leg is already paid. Check whether the shipment can arrive now. It could still be held, returned or lost.")
            : TEXT("Ask the same carrier to continue. Only a successful departure incurs a new leg charge."),17,CargoMuted);
        Text(Body,TEXT("Known route risk · ")+FText::AsNumber(ResumeReview.KnownRiskBps/100.0).ToString()+TEXT("%"),17,CargoMuted);
        for (const auto& Cargo:ResumeReview.HeldCargo)
            Text(Body,Label(TEXT("resource"),Cargo.ResourceId,TEXT("Resource"))+TEXT(" · ")+FText::AsNumber(Cargo.Amount).ToString()+TEXT(" held"),17);
        TMap<FOGContentId,int32> Totals;
        for (const auto& Item:ResumeReview.HeldItems) ++Totals.FindOrAdd(Item.DefinitionId);
        TArray<FOGContentId> Types; Totals.GetKeys(Types);
        Types.Sort([](const auto& A,const auto& B){return A.ToString()<B.ToString();});
        for (const auto& Type:Types)
            Text(Body,Label(TEXT("item"),Type,TEXT("Physical item"))+TEXT(" · ")+FText::AsNumber(Totals.FindChecked(Type)).ToString()+TEXT(" held"),17);
        if (ResumeReview.MovingArmyId.IsValid())
            Text(Body,TEXT("Travelling group · ")+FText::AsNumber(ResumeReview.Headcount).ToString(),17);
        if (!ResumeReview.PossibleDepartureCosts.IsEmpty())
            Text(Body,ResumeReview.bInTransit?TEXT("ONWARD CHARGES IF THE NEXT LEG STARTS"):TEXT("DEPARTURE CHARGES"),17,CargoGold);
        for (const auto& Cost:ResumeReview.PossibleDepartureCosts)
            Text(Body,Label(TEXT("resource"),Cost.Id,TEXT("Resource"))+TEXT(" · ")+FText::AsNumber(Cost.Amount).ToString()+
                TEXT(" needed · ")+FText::AsNumber(Cost.Balance).ToString()+TEXT(" available"),17,Cost.Amount>Cost.Balance?CargoWarning:CargoMuted);
        if (!ResumeReview.bCanAsk)
            Text(Body,ResumeReview.BlockedReason==TEXT("cost")?TEXT("Your balance does not cover this departure."):
                ResumeReview.BlockedReason==TEXT("capacity")?TEXT("The carrier or route cannot take this load yet."):
                TEXT("The current connection does not permit departure."),17,CargoWarning);
        Button(Body,ResumeReview.bInTransit?TEXT("CHECK JOURNEY NOW"):TEXT("CONTINUE JOURNEY"),
            TEXT("resume-confirm/")+RerouteRequest.ToString(),ResumeReview.bCanAsk);
        Button(Body,TEXT("KEEP WAITING"),TEXT("reroute-cancel"));
        return;
    }
    Text(Body,TEXT("ONWARD ROUTE REVIEW"),22,CargoGold);
    Text(Body,Name(RerouteShipment.CurrentLocationId)+TEXT(" → ")+Name(RerouteShipment.DestinationLocationId),18);
    bool Valid=true;
    for (int32 I=0;I<ReroutePath.Num();++I)
    {
        bool Found=false; FOGLogisticsRouteRecord Route; FString Error;
        if (!Store.TryReadLogisticsRoute(ReroutePath[I],Found,Route,Error) || !Found ||
            Route.OwnerEntityId!=Owner || Route.LatestKnownWorldTick>Tick) { Valid=false; break; }
        Text(Body,FString::Printf(TEXT("%d · "),I+1)+Name(Route.OriginLocationId)+TEXT(" → ")+Name(Route.DestinationLocationId),17,CargoMuted);
        Text(Body,Label(TEXT("transport"),Route.TransportCapabilityId,TEXT("Transport capability")),16,CargoMuted);
        const auto* Library=UOGDefinitionLibrary::Get();
        const auto* Definition=Library?Cast<UOGTransportDefinition>(Library->Resolve(TEXT("world.transport"),Route.TransportCapabilityId)):nullptr;
        if (!Definition) { Valid=false; break; }
        for (const auto& Charge:Definition->Plan.DepartureCosts)
            Text(Body,TEXT("Departure charge · ")+Label(TEXT("resource"),Charge.ResourceId,TEXT("Resource"))+TEXT(" · ")+FText::AsNumber(Charge.Amount).ToString(),16,CargoMuted);
    }
    Text(Body,TEXT("The existing cargo remains in this shipment. Departure depends on current capacity, authority and charges; later legs depend on actual outcomes."),16,CargoMuted);
    Button(Body,TEXT("CONFIRM ONWARD ROUTE"),TEXT("reroute-confirm/")+RerouteRequest.ToString(),Valid);
    Button(Body,TEXT("CANCEL ROUTE REVIEW"),TEXT("reroute-cancel"));
}

bool UOGNativeLogisticsWidget::TryDismissReview()
{
    if (bBusy) return true;
    if (RerouteRequest.IsValid()) { Invoke(TEXT("reroute-cancel")); return true; }
    if (!RequestId.IsValid()) return false;
    Invoke(TEXT("cancel"));
    return true;
}

void UOGNativeLogisticsWidget::Invoke(const FString& Action)
{
    if (bBusy) return;
    UOGGameCoreSubsystem* Core=nullptr; UOGGate12RulerSessionSubsystem* Session=nullptr; IOGWorldStore* Store=nullptr; FString Error;
    if (!Resolve(Core,Session,Store,Error)) { ClearContext(); return; }
    Feedback.Reset(); FocusAction=Action;
    if (Action==TEXT("reroute-cancel")) { ClearReroute(); Rebuild(); return; }
    if (Action.StartsWith(TEXT("resume/")))
    {
        FGuid Guid;
        if (!FGuid::Parse(Action.Mid(7),Guid)) return;
        ClearReroute(); ClearReview();
        const auto Tick=Core->GetCanonicalWorldTick();
        if (FOGLogisticsManagement::ReadOwnedShipment(*Store,Owner,FOGEntityId(Guid),Tick,RerouteShipment,Error) &&
            FOGLogisticsManagement::ReviewResume(*Store,Core->GetOptionalPackageHost(),Owner,FOGEntityId(Guid),Tick,ResumeReview,Error))
        {
            RerouteRequest=FOGEntityId::NewId();
            FocusAction=ResumeReview.bCanAsk?TEXT("resume-confirm/")+RerouteRequest.ToString():FString(TEXT("reroute-cancel"));
        }
        else { ClearReroute(); Feedback=FOGNativeUiStyle::ActionFailure(TEXT("strategy"),Error).ToString(); }
        Rebuild(); return;
    }
    if (Action.StartsWith(TEXT("resume-confirm/")))
    {
        if (!RerouteRequest.IsValid() || Action!=TEXT("resume-confirm/")+RerouteRequest.ToString() ||
            !ResumeReview.bCanAsk || !ResumeReview.ShipmentId.IsValid() || ResumeReview.ShipmentId!=RerouteShipment.ShipmentId) return;
        FOGWorldStrategicCommand Command; Command.Action=EOGWorldStrategicAction::ResumeShipment;
        Command.RequestId=RerouteRequest; Command.SubjectId=ResumeReview.ShipmentId; Command.TerritoryId=HoldingId;
        auto Payload=MakeShared<FJsonObject>(); Payload->SetStringField(TEXT("shipment_resume_witness"),ResumeReview.Witness);
        Command.PayloadJson.Reset();
        if (!FJsonSerializer::Serialize(Payload,TJsonWriterFactory<>::Create(&Command.PayloadJson))) return;
        const auto BoundOwner=Owner,BoundHolding=HoldingId;
        ClearReroute(); FOGWorldStrategicCommandResult Result; bool Applied=false;
        { TGuardValue<bool> Busy(bBusy,true); Applied=Core->ExecuteWorldStrategicCommand(Command,Result,Error); }
        if (!IsValid(Core) || !Core->IsCoreReady() || Core->GetWorldStore()!=Store || Owner!=BoundOwner || HoldingId!=BoundHolding ||
            !IsValid(Session) || !Session->IsBoundToStoredRuler() || Session->BoundRulerId!=BoundOwner ||
            Session->CurrentDestination!=EOGRulerPrimaryDestination::Territory) return;
        Feedback=Applied?FString(TEXT("The carrier will check this journey again. Refresh to see the outcome."))
            :FOGNativeUiStyle::ActionFailure(TEXT("strategy"),Error).ToString();
        Rebuild(); return;
    }
    if (Action.StartsWith(TEXT("reroute/")))
    {
        FGuid Guid;
        if (!FGuid::Parse(Action.Mid(8),Guid)) return;
        ClearReroute(); ClearReview();
        if (ReadOnwardPath(*Store,FOGEntityId(Guid),Core->GetCanonicalWorldTick(),RerouteShipment,ReroutePath,Error))
            RerouteRequest=FOGEntityId::NewId();
        else { ClearReroute(); Feedback=FOGNativeUiStyle::ActionFailure(TEXT("strategy"),Error).ToString(); }
        Rebuild(); return;
    }
    if (Action.StartsWith(TEXT("reroute-confirm/")))
    {
        if (!RerouteRequest.IsValid() || ResumeReview.ShipmentId.IsValid() || Action!=TEXT("reroute-confirm/")+RerouteRequest.ToString()) return;
        FOGLogisticsShipmentView Current; TArray<FOGEntityId> CurrentPath;
        if (!ReadOnwardPath(*Store,RerouteShipment.ShipmentId,Core->GetCanonicalWorldTick(),Current,CurrentPath,Error)
            || Current.UpdatedWorldTick!=RerouteShipment.UpdatedWorldTick || Current.Status!=RerouteShipment.Status
            || Current.CurrentLocationId!=RerouteShipment.CurrentLocationId || Current.DestinationOwnerId!=RerouteShipment.DestinationOwnerId
            || Current.DestinationLocationId!=RerouteShipment.DestinationLocationId || Current.ProviderId!=RerouteShipment.ProviderId
            || CurrentPath!=ReroutePath)
        { ClearReroute(); Feedback=TEXT("The shipment or onward route changed. Review it again."); Rebuild(); return; }
        FOGWorldStrategicCommand Command; Command.Action=EOGWorldStrategicAction::RerouteShipment;
        Command.RequestId=RerouteRequest; Command.SubjectId=Current.ShipmentId; Command.TargetId=Current.DestinationOwnerId;
        Command.Participants=CurrentPath; Command.TerritoryId=HoldingId;
        const auto BoundOwner=Owner,BoundHolding=HoldingId;
        ClearReroute(); FOGWorldStrategicCommandResult Result; bool Applied=false;
        { TGuardValue<bool> Busy(bBusy,true); Applied=Core->ExecuteWorldStrategicCommand(Command,Result,Error); }
        if (!IsValid(Core) || !Core->IsCoreReady() || Core->GetWorldStore()!=Store || Owner!=BoundOwner || HoldingId!=BoundHolding ||
            !IsValid(Session) || !Session->IsBoundToStoredRuler() || Session->BoundRulerId!=BoundOwner ||
            Session->CurrentDestination!=EOGRulerPrimaryDestination::Territory) return;
        Feedback=Applied?FString(TEXT("Onward route accepted. Follow the actual shipment here."))
            :FOGNativeUiStyle::ActionFailure(TEXT("strategy"),Error).ToString();
        Rebuild(); return;
    }
    if (RerouteRequest.IsValid()) ClearReroute();
    if (Action==TEXT("clear-army") || Action==TEXT("clear-recipient") || Action==TEXT("reset-load"))
    {
        if (Action==TEXT("reset-load")) ResetLoad();
        if (Action==TEXT("clear-army")) MovingArmy={};
        ReinforceArmy={}; ClearReview(); Rebuild(); return;
    }
    if (Action==TEXT("planner"))
    { bCreateRoute=!bCreateRoute; NewDestination={}; ClearReview(); Rebuild(); return; }
    if (bCreateRoute)
    {
        const auto* Option=RouteOptions.Find(Action);
        if (!Option || !RouteRequest.IsValid() || Option->ProviderId!=Provider ||
            Option->Route.DestinationLocationId!=NewDestination || Option->Route.OwnerEntityId!=Owner) return;
        FOGWorldStrategicCommand Command; Command.Action=EOGWorldStrategicAction::SaveTransportRoute;
        Command.SubjectId=Provider; Command.RequestId=RouteRequest;
        Command.LocationId=Option->Route.OriginLocationId; Command.TargetId=NewDestination;
        Command.DefinitionId=Option->Route.TransportCapabilityId;
        auto Payload=MakeShared<FJsonObject>(); Payload->SetStringField(TEXT("new_route_witness"),Option->Witness);
        Command.PayloadJson.Reset(); FJsonSerializer::Serialize(Payload,TJsonWriterFactory<>::Create(&Command.PayloadJson));
        const auto BoundOwner=Owner,BoundHolding=HoldingId;
        ClearReview();
        if (!ReadChoices(*Session,*Store,Core->GetCanonicalWorldTick(),Error) ||
            Command.SubjectId!=Provider || Command.LocationId!=(Path.IsEmpty()?RootLocation:Routes.FindChecked(Path.Last()).DestinationLocationId))
        { Feedback=TEXT("The route choices have changed. Check the connection again."); Rebuild(); return; }
        FOGWorldStrategicCommandResult Result; bool Applied=false;
        { TGuardValue<bool> Busy(bBusy,true); Applied=Core->ExecuteWorldStrategicCommand(Command,Result,Error); }
        if (!IsValid(Core) || !Core->IsCoreReady() || Core->GetWorldStore()!=Store || Owner!=BoundOwner || HoldingId!=BoundHolding ||
            !IsValid(Session) || !Session->IsBoundToStoredRuler() || Session->BoundRulerId!=BoundOwner ||
            Session->CurrentDestination!=EOGRulerPrimaryDestination::Territory) return;
        if (!Applied) Feedback=FOGNativeUiStyle::ActionFailure(TEXT("strategy"),Error).ToString();
        else
        {
            Feedback=TEXT("Route created. Add it as the next leg to use it."); NextRoute=Result.EntityId;
            bCreateRoute=false; NewDestination={};
        }
        Rebuild(); return;
    }
    if (Action==TEXT("review") || Action==TEXT("confirm"))
    {
        const auto ReviewedId=RequestId;
        if (!ReadChoices(*Session,*Store,Core->GetCanonicalWorldTick(),Error))
        { ClearReview(); Feedback=FOGNativeUiStyle::ActionFailure(TEXT("strategy"),Error).ToString(); Rebuild(); return; }
        if (Action==TEXT("confirm") && ReviewedId!=RequestId)
        { Feedback=TEXT("The shipment choices changed. Review the current route and stockpiles again."); Rebuild(); return; }
    }
    if (Action==TEXT("add-route"))
    { if (!ContainsChoice(NextRoutes,NextRoute)) return; Path.Add(NextRoute); ClearReview(); }
    else if (Action==TEXT("remove-route"))
    { if (Path.IsEmpty()) return; Path.RemoveAt(Path.Num()-1); if (Path.IsEmpty()) ResetLoad(); ClearReview(); }
    else if (Action==TEXT("refresh")) ClearReview();
    else if (Action==TEXT("cancel")) ClearReview();
    else if (Action==TEXT("history-older"))
    { if (!HistoryNext.EventId.IsValid()) return; HistoryBack.Add(HistoryBefore); HistoryBefore=HistoryNext; }
    else if (Action==TEXT("history-newer"))
    { if (HistoryBack.IsEmpty()) return; HistoryBefore=HistoryBack.Last(); HistoryBack.RemoveAt(HistoryBack.Num()-1); }
    else if (Action==TEXT("review"))
    {
        ClearReview(); FOGShipmentRequest Request;
        if (!ReadRequest(Request,Error)) Feedback=TEXT("Select available cargo or an army and check the route. Use whole quantities for goods and resources.");
        else if (!FOGLogisticsManagement::ReviewShipment(*Store,Core->GetOptionalPackageHost(),Request,Core->GetCanonicalWorldTick(),Reviewed,Error))
            Feedback=FOGNativeUiStyle::ActionFailure(TEXT("strategy"),Error).ToString();
        else { ReviewedRequest=MoveTemp(Request); RequestId=FOGEntityId::NewId(); FocusAction=TEXT("confirm"); }
    }
    else if (Action==TEXT("confirm"))
    {
        if (!RequestId.IsValid() || !Reviewed.bMayRequest || Reviewed.OwnerId!=Owner) return;
        FOGShipmentRequest Request; FOGLogisticsDepartureReview Current;
        if (!ReadRequest(Request,Error) || !FOGLogisticsManagement::ReviewShipment(*Store,Core->GetOptionalPackageHost(),Request,
            Core->GetCanonicalWorldTick(),Current,Error))
        { ClearReview(); Feedback=FOGNativeUiStyle::ActionFailure(TEXT("strategy"),Error).ToString(); Rebuild(); return; }
        if (!Current.bMayRequest || Current.Witness!=Reviewed.Witness)
        { Reviewed=MoveTemp(Current); ReviewedRequest=MoveTemp(Request); RequestId=FOGEntityId::NewId(); Feedback=TEXT("The shipment or its departure resources changed. Review the current details again."); Rebuild(); return; }
        FOGWorldStrategicCommand Command; Command.Action=EOGWorldStrategicAction::StartShipment; Command.RequestId=RequestId;
        Command.SubjectId=Request.ProviderId; Command.TargetId=Request.DestinationOwnerId;
        Command.Participants=Request.RouteIds; Command.Resources=Request.Cargo;
        Command.TerritoryId=HoldingId;
        auto Payload=MakeShared<FJsonObject>(); Payload->SetStringField(TEXT("source_owner_id"),Request.SourceOwnerId.ToString());
        if (Request.MovingArmyId.IsValid()) Payload->SetStringField(TEXT("moving_army_id"),Request.MovingArmyId.ToString());
        if (Request.ReinforceArmyId.IsValid()) Payload->SetStringField(TEXT("reinforce_army_id"),Request.ReinforceArmyId.ToString());
        TArray<TSharedPtr<FJsonValue>> Objects;
        for (const auto& Item:Request.PhysicalCargo)
        {
            auto Row=MakeShared<FJsonObject>(); Row->SetStringField(TEXT("item_id"),Item.ItemId.ToString());
            Row->SetStringField(TEXT("units_exact"),LexToString(Item.Units)); Objects.Add(MakeShared<FJsonValueObject>(Row));
        }
        Payload->SetArrayField(TEXT("physical_cargo"),Objects);
        Payload->SetStringField(TEXT("logistics_review_witness"),Current.Witness);
        Command.PayloadJson.Reset();
        FJsonSerializer::Serialize(Payload,TJsonWriterFactory<>::Create(&Command.PayloadJson));
        const auto BoundOwner=Owner,BoundHolding=HoldingId;
        ClearReview(); FOGWorldStrategicCommandResult Result; bool Applied=false;
        { TGuardValue<bool> Busy(bBusy,true); Applied=Core->ExecuteWorldStrategicCommand(Command,Result,Error); }
        if (!IsValid(Core) || !Core->IsCoreReady() || Core->GetWorldStore()!=Store || Owner!=BoundOwner || HoldingId!=BoundHolding ||
            !Session->IsBoundToStoredRuler() || Session->BoundRulerId!=BoundOwner ||
            Session->CurrentDestination!=EOGRulerPrimaryDestination::Territory) return;
        if (!Applied) Feedback=FOGNativeUiStyle::ActionFailure(TEXT("strategy"),Error).ToString();
        else
        {
            Feedback=TEXT("Shipment sent. Its cargo and first departure charges are saved."); ResetLoad();
            HistoryBefore=HistoryNext=FOGWorldEventCursor(); HistoryBack.Reset();
        }
    }
    else return;
    Rebuild();
}

void UOGNativeLogisticsWidget::BuildRouteChoices(UOGGameCoreSubsystem& Core,IOGWorldStore& Store)
{
    Endpoints.Reset(); RouteOptions.Reset(); RouteRequest=FOGEntityId::NewId();
    const auto Tick=Core.GetCanonicalWorldTick();
    const auto Origin=Path.IsEmpty()?RootLocation:Routes.FindChecked(Path.Last()).DestinationLocationId;
    Text(Body,TEXT("FROM · ")+Locations.FindRef(Origin),20,CargoGold);
    FString Error; FOGSharedWorldStateService Knowledge(Store);
    TArray<FOGKnowledgeFactRecord> Facts;
    if (!Store.ListKnowledgeFactsByOwner(Owner,Facts,Error))
    { Text(Body,FOGNativeUiStyle::ActionFailure(TEXT("strategy"),Error).ToString(),17,CargoWarning); return; }
    for (const auto& Fact:Facts)
    {
        if (Fact.FactKey!=Knowledge.LocationKnowledgeFactKey() || Fact.OwnerEntityId!=Owner || Fact.SubjectEntityId==Origin) continue;
        bool Known=false; EOGLocationKnowledgeLevel Level=EOGLocationKnowledgeLevel::Unknown;
        if (!Knowledge.TryReadLocationKnowledge(Owner,Fact.SubjectEntityId,Known,Level,Error,Tick) ||
            !Known || Level<EOGLocationKnowledgeLevel::Located) continue;
        if (!Locations.Contains(Fact.SubjectEntityId))
            Locations.Add(Fact.SubjectEntityId,KnownEntityTitle(Store,Fact.SubjectEntityId,TEXT("Known place")));
    }
    TArray<FOGEntityId> Places; Locations.GetKeys(Places);
    Places.Sort([](const auto& A,const auto& B){return A.ToString()<B.ToString();});
    for (const auto& Id:Places) if (Id!=Origin) AddChoice(Endpoints,Id,Locations.FindChecked(Id));
    if (Endpoints.IsEmpty()) { Text(Body,TEXT("Locate a second place to plan a connection."),17,CargoMuted); return; }
    Selector(TEXT("Connect to"),TEXT("endpoint"),Endpoints,NewDestination);
    if (!ContainsChoice(Endpoints,NewDestination)) return;
    Text(Body,TEXT("Creating a route does not send cargo. Charges apply when a shipment departs."),17,CargoMuted);
    TArray<UDataAsset*> Assets;
    if (auto* Library=UOGDefinitionLibrary::Get()) Library->List(TEXT("world.transport"),UOGTransportDefinition::StaticClass(),Assets);
    for (const auto* Asset:Assets)
    {
        const auto* Definition=Cast<UOGTransportDefinition>(Asset);
        FOGLogisticsRouteReview Review;
        if (!Definition || !FOGLogisticsManagement::ReviewNewRoute(Store,Core.GetOptionalPackageHost(),Owner,Provider,
            RouteRequest,Origin,NewDestination,Definition->DefinitionId,Tick,Review,Error)) continue;
        Text(Body,Label(TEXT("transport"),Definition->DefinitionId,TEXT("Transport"))+TEXT(" · Capacity ")+
            FOGUiNumberFormatter::Format(Review.Route.Capacity,true,false),20,CargoGold);
        Text(Body,FText::AsNumber(Review.Duration).ToString()+(Review.bLocalDuration?TEXT(" local ticks"):TEXT(" World ticks"))+
            TEXT(" · Known risk ")+FText::AsPercent(Review.Route.RiskBps/10000.0).ToString(),17);
        for (const auto& Cost:Review.Costs)
            Text(Body,Label(TEXT("resource"),Cost.ResourceId,TEXT("Resource"))+TEXT(" × ")+
                FText::AsNumber(Cost.Amount).ToString()+TEXT(" per departure"),17);
        const FString Key=TEXT("create-route/")+Review.Witness;
        RouteOptions.Add(Key,MoveTemp(Review));
        Button(Body,TEXT("ESTABLISH CONNECTION"),Key);
    }
    if (RouteOptions.IsEmpty()) Text(Body,TEXT("No available transport can establish this connection. Try another provider or destination."),17,CargoMuted);
}

void UOGNativeLogisticsWidget::ResetLoad()
{
    CargoText.Reset(); ItemChoices.Reset(); ItemText.Reset(); Deployments.Reset(); Recipients.Reset();
    MovingArmy={}; ReinforceArmy={};
}

void UOGNativeLogisticsWidget::SetUnits(const FOGEntityId& Item,const FText& Amount)
{
    if (bBusy || !ItemChoices.Contains(Item)) return;
    ItemText.Add(Item,Amount.ToString()); ClearReview();
}

void UOGNativeLogisticsWidget::BuildPhysicalCargo(IOGWorldStore& Store,const FOGTransportPlan& Plan,int64 Tick)
{
    const auto Origin=Routes.FindChecked(Path[0]).OriginLocationId;
    const auto Destination=Routes.FindChecked(Path.Last()).DestinationLocationId;
    if (!Plan.ObjectLoads.IsEmpty())
    {
        Text(Body,TEXT("PHYSICAL GOODS"),22,CargoGold);
        TArray<FOGItemInstanceRecord> Items; FString Error;
        if (!Store.ListItemInstancesByOwner(SourceOwner,Items,Error))
        { Text(Body,FOGNativeUiStyle::ActionFailure(TEXT("strategy"),Error).ToString(),17,CargoWarning); return; }
        Items.Sort([](const auto& A,const auto& B){return A.ItemId.ToString()<B.ItemId.ToString();});
        for (const auto& Item:Items)
        {
            bool Available=false,Equipped=false; FString Reason;
            FOGContainerContentRecord Placement; FOGEquipmentBindingRecord Binding;
            if (Item.OwnerEntityId!=SourceOwner ||
                !Plan.ObjectLoads.ContainsByPredicate([&](const auto& Rule){return Rule.ObjectId==Item.DefinitionId;}) ||
                !FOGPhysicalItemStack::ReadAvailableAt(Item,Tick,Available,Error) || !Available ||
                !FOGPhysicalItemStack::ReadCustodyAvailability(Store,Item,Available,Reason,Error) || !Available ||
                !Store.TryReadEquipmentBindingByItem(Item.ItemId,Equipped,Binding,Error) || Equipped ||
                !FOGPhysicalItemStack::Read(Store,Item,Placement,Error)) continue;
            const auto Name=Label(TEXT("item"),Item.DefinitionId,TEXT("Physical item"))+
                FString::Printf(TEXT(" · Stack %d"),ItemChoices.Num()+1);
            ItemChoices.Add(Item.ItemId,Name);
            Text(Body,Name+TEXT(" · ")+FText::AsNumber(Placement.Amount).ToString()+TEXT(" available"),18);
            auto* Input=WidgetTree->ConstructWidget<UOGNativeLogisticsQuantityBox>(); Input->Panel=this; Input->ItemId=Item.ItemId;
            Input->SetHintText(NSLOCTEXT("NoWorld","ShipmentUnits","Whole units to send"));
            Input->SetText(FText::FromString(ItemText.FindRef(Item.ItemId)));
            FOGNativeUiStyle::StyleSearch(*Input); Input->OnTextChanged.AddDynamic(Input,&UOGNativeLogisticsQuantityBox::Changed);
            Body->AddChildToVerticalBox(Input);
        }
        if (ItemChoices.IsEmpty()) Text(Body,TEXT("No available goods at the source match this transport."),17,CargoMuted);
    }
    if (Plan.MilitaryUnitLoad.GetSign()<=0) return;
    const auto* Moving=OwnedArmies.Find(MovingArmy);
    for (const auto& Pair:OwnedArmies)
    {
        const auto& Army=Pair.Value;
        if (Army.State==TEXT("in_transit") || Army.State==TEXT("deployed")) continue;
        const FString Name=Names.FindRef(Pair.Key)+TEXT(" · ")+FText::AsNumber(Army.Headcount).ToString()+TEXT(" troops");
        if (Army.LocationId==Origin) AddChoice(Deployments,Pair.Key,Name);
        if (Moving && Pair.Key!=MovingArmy && Army.LocationId==Destination && Army.FactionId==Moving->FactionId)
            AddChoice(Recipients,Pair.Key,Name);
    }
    if (!Deployments.IsEmpty()) Selector(TEXT("Deploy an army"),TEXT("deploy"),Deployments,MovingArmy);
    if (!MovingArmy.IsValid()) return;
    Button(Body,TEXT("REMOVE ARMY"),TEXT("clear-army"));
    if (!Recipients.IsEmpty()) Selector(TEXT("Reinforce on arrival · optional"),TEXT("reinforce"),Recipients,ReinforceArmy);
    if (ReinforceArmy.IsValid()) Button(Body,TEXT("KEEP DETACHMENT INDEPENDENT"),TEXT("clear-recipient"));
}
