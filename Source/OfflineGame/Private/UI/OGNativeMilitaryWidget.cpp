#include "UI/OGNativeMilitaryWidget.h"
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
#include "Serialization/JsonSerializer.h"
#include "UI/OGNativeUiStyle.h"
#include "UI/OGReactiveUiSubsystem.h"
#include "World/OGFactionWarService.h"
#include "World/OGRulerDiplomacyService.h"
#include "World/OGSharedWorldStateService.h"
#include "World/OGSovereigntyService.h"

using namespace OGNativeTerritoryPresentation;
namespace
{
template<class T> void Choice(TMap<FString,T>& Options,const FString& Title,const T& Id)
{
    for (const auto& Pair:Options) if (Pair.Value==Id) return;
    FString Name=Title; int32 Index=2;
    while (Options.Contains(Name)) Name=Title+FString::Printf(TEXT(" · %d"),Index++);
    Options.Add(Name,Id);
}
template<class T> FString ChoiceLabel(const TMap<FString,T>& Options,const T& Id)
{ for (const auto& Pair:Options) if(Pair.Value==Id) return Pair.Key; return FString(); }
template<class T> void KeepChoice(const TMap<FString,T>& Options,T& Id)
{
    if (!ChoiceLabel(Options,Id).IsEmpty()) return;
    Id=T(); TArray<FString> Labels; Options.GetKeys(Labels); Labels.Sort();
    if (!Labels.IsEmpty()) Id=Options.FindChecked(Labels[0]);
}
FString CommandOutcome(FName State)
{
    if(State==TEXT("pending")) return TEXT("Awaiting a decision");
    if(State==TEXT("executing") || State==TEXT("obeyed")) return TEXT("Under way");
    if(State==TEXT("delayed")) return TEXT("Delayed by current circumstances");
    if(State==TEXT("refused")) return TEXT("The order was refused");
    if(State==TEXT("reinterpreted")) return TEXT("The commander adapted the order");
    if(State==TEXT("disobeyed")) return TEXT("The commander acted against the order");
    if(State==TEXT("completed")) return TEXT("Completed");
    if(State==TEXT("withdrawn")) return TEXT("Withdrawn");
    return TEXT("A command outcome is recorded");
}
}
void UOGNativeMilitaryButton::Invoke(){if(Panel) Panel->Invoke(Action);}
void UOGNativeMilitarySelector::Changed(FString Value,ESelectInfo::Type){if(Panel) Panel->Select(Field,Value);}
void UOGNativeMilitaryWidget::NativeOnInitialized()
{
    Super::NativeOnInitialized(); if(!WidgetTree) return;
    Body=WidgetTree->ConstructWidget<UVerticalBox>(); WidgetTree->RootWidget=Body; Rebuild();
}
void UOGNativeMilitaryWidget::NativeConstruct()
{
    Super::NativeConstruct();
    if(auto* Core=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGGameCoreSubsystem>():nullptr)
    { ObservedCore=Core; Core->OnCanonicalRuntimeReleasing.RemoveAll(this); Core->OnCanonicalRuntimeReleasing.AddUObject(this,&ThisClass::ClearContext); }
}
void UOGNativeMilitaryWidget::NativeDestruct()
{
    if(auto* Core=ObservedCore.Get()) Core->OnCanonicalRuntimeReleasing.RemoveAll(this);
    ObservedCore.Reset(); ClearReview(); Super::NativeDestruct();
}
void UOGNativeMilitaryWidget::ClearReview(){RequestId={};Reviewed={};ReviewedRequest={};Waiting={};VisibleDelays.Reset();}
void UOGNativeMilitaryWidget::ClearContext()
{
    ClearReview(); Owner=HoldingId=RootLocation=WarId=FrontId={};DefinitionId={};SelectedObjective={};
    HistoryWar={};HistoryFrom={};HistoryActions.Reset();
    Armies.Reset();Opponents.Reset();Wars.Reset();Fronts.Reset();OwnedForces.Reset();ReportedForces.Reset();
    Definitions.Reset();Objectives.Reset();FrontLocations.Reset();Feedback.Reset(); if(Body) Body->ClearChildren();
}
void UOGNativeMilitaryWidget::BindContext(const FOGEntityId& Ruler,const FOGTerritorySummaryViewModel& Holding)
{
    if(Owner!=Ruler || HoldingId!=Holding.TerritoryId || RootLocation!=Holding.RootLocationId) ClearContext();
    Owner=Ruler;HoldingId=Holding.TerritoryId;RootLocation=Holding.RootLocationId;Rebuild();
}
bool UOGNativeMilitaryWidget::Resolve(UOGGameCoreSubsystem*& Core,UOGGate12RulerSessionSubsystem*& Session,IOGWorldStore*& Store,FString& Error) const
{
    auto* GI=GetGameInstance(); Core=GI?GI->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
    Session=GI?GI->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;Store=Core&&Core->IsCoreReady()?Core->GetWorldStore():nullptr;
    if(!Store || !Store->IsOpen() || Store->IsWriteTransactionActive() || !Session || !Session->IsBoundToStoredRuler() ||
        Session->BoundRulerId!=Owner || Session->CurrentDestination!=EOGRulerPrimaryDestination::Territory ||
        !Session->TerritoryProjection.Territories.ContainsByPredicate([&](const auto& H){return H.TerritoryId==HoldingId && RetainsHolding(H.ControlState);}))
    {Error=TEXT("The current military command session is unavailable.");return false;}return true;
}
void UOGNativeMilitaryWidget::Text(const FString& Value,bool Heading)
{
    if(!Body || Value.IsEmpty()) return;auto* Label=WidgetTree->ConstructWidget<UTextBlock>();Label->SetText(FText::FromString(Value));
    FOGNativeUiStyle::StyleText(*Label,Heading?EOGNativeTextRole::Heading:EOGNativeTextRole::Body,Heading);
    Body->AddChildToVerticalBox(Label)->SetPadding(FMargin(0.f,7.f));
}
void UOGNativeMilitaryWidget::Button(const FString& Caption,const FString& Action,bool Enabled)
{
    auto* Control=WidgetTree->ConstructWidget<UOGNativeMilitaryButton>();Control->Panel=this;Control->Action=Action;Control->SetIsEnabled(Enabled&&!bBusy);
    FOGNativeUiStyle::SkinButton(*Control);Control->OnClicked.AddDynamic(Control,&UOGNativeMilitaryButton::Invoke);
    auto* Label=WidgetTree->ConstructWidget<UTextBlock>();Label->SetText(FText::FromString(Caption));FOGNativeUiStyle::StyleText(*Label,EOGNativeTextRole::Body,true);
    Label->SetJustification(ETextJustify::Center);Control->AddChild(Label);
    auto* Bounds=WidgetTree->ConstructWidget<USizeBox>();Bounds->SetMinDesiredHeight(54.f);Bounds->AddChild(Control);
    Body->AddChildToVerticalBox(FOGNativeUiStyle::Surface(*WidgetTree,Bounds,EOGNativeSurface::Action))->SetPadding(FMargin(0.f,4.f));
}
void UOGNativeMilitaryWidget::Selector(FName Field,const FString& Caption,const TArray<FString>& Options,const FString& Selected)
{
    Text(Caption,true);auto* Control=WidgetTree->ConstructWidget<UOGNativeMilitarySelector>();Control->Panel=this;Control->Field=Field;
    TArray<FString> Sorted=Options;Sorted.Sort();for(const auto& Option:Sorted) Control->AddOption(Option);
    if(!Selected.IsEmpty()) Control->SetSelectedOption(Selected);Control->SetIsEnabled(!Options.IsEmpty()&&!bBusy);
    Control->OnSelectionChanged.AddDynamic(Control,&UOGNativeMilitarySelector::Changed);Body->AddChildToVerticalBox(Control);
}
bool UOGNativeMilitaryWidget::ReadChoices(UOGGate12RulerSessionSubsystem& Session,IOGWorldStore& Store,int64 Tick,FString& Error)
{
    Wars.Reset();Fronts.Reset();OwnedForces.Reset();ReportedForces.Reset();Definitions.Reset();Objectives.Reset();FrontLocations.Reset();
    TArray<FOGRulerDiplomacyFaction> Led,Known;
    if(!FOGRulerDiplomacyService(Store).ReadFactions(Owner,Led,Known,Error,Tick)) return false;
    TSet<FOGEntityId> CommandFactions;for(const auto& F:Led) CommandFactions.Add(F.Id);
    for(const auto& F:Known)
    {
        bool Found=false,Allowed=false;FOGFactionRecord Record;
        if(!Store.TryReadFaction(F.Id,Found,Record,Error)) return false;
        if(Found && Record.LeaderRulerId.IsValid() && !CommandFactions.Contains(F.Id))
        {
            if(!FOGSovereigntyService(Store).HasDelegatedPermission(Record.LeaderRulerId,Owner,HoldingId,TEXT("military"),Tick,Allowed,Error)) return false;
            if(Allowed) CommandFactions.Add(F.Id);
        }
    }
    TArray<FOGEntityId> Ids; if(!Store.ListEntityIdsByKind(TEXT("war"),Ids,Error)) return false;
    Ids.Sort([](const auto&A,const auto&B){return A.ToString()<B.ToString();});
    TMap<FOGEntityId,FOGWarRecord> CurrentWars;
    for(const auto& Id:Ids)
    {
        bool Found=false;FOGWarRecord War;if(!Store.TryReadWar(Id,Found,War,Error))return false;
        if(!Found || War.Status!=EOGWarStatus::Active || War.StartWorldTick>Tick ||
            !War.Participants.ContainsByPredicate([&](const auto&P){return CommandFactions.Contains(P.FactionId);}))continue;
        Choice(Wars,KnownEntityTitle(Store,Id,TEXT("Ongoing war")),Id);CurrentWars.Add(Id,War);
    }
    const auto PriorWar=WarId;KeepChoice(Wars,WarId);
    if(PriorWar!=WarId){FrontId={};Armies.Reset();Opponents.Reset();SelectedObjective={};ClearReview();}
    const auto KnownLocation=[&](const FOGEntityId& Id)
    {
        if(Id==RootLocation)return true;bool Found=false;EOGLocationKnowledgeLevel Level=EOGLocationKnowledgeLevel::Unknown;
        return FOGSharedWorldStateService(Store).TryReadLocationKnowledge(Owner,Id,Found,Level,Error,Tick)&&Found&&Level>=EOGLocationKnowledgeLevel::Located;
    };
    if(WarId.IsValid())
    {
        TArray<FOGWarFrontRecord> Available;if(!Store.ListWarFronts(WarId,Available,Error))return false;
        Available.Sort([](const auto&A,const auto&B){return A.FrontId.ToString()<B.FrontId.ToString();});
        for(const auto& Front:Available)
            if(Front.StartWorldTick<=Tick && (!Front.bHasEndWorldTick || Front.EndWorldTick>Tick) && KnownLocation(Front.LocationId))
            {Choice(Fronts,KnownEntityTitle(Store,Front.LocationId,TEXT("Known front")),Front.FrontId);FrontLocations.Add(Front.FrontId,Front.LocationId);}
    }
    const auto PriorFront=FrontId;KeepChoice(Fronts,FrontId);if(PriorFront!=FrontId){SelectedObjective={};ClearReview();}
    TArray<FOGKnowledgeFactRecord> Facts;if(!Store.ListKnowledgeFactsByOwner(Owner,Facts,Error))return false;
    TSet<FOGEntityId> Reported;
    for(const auto& Fact:Facts)
    {
        bool Visible=false;if(!FOGSharedWorldStateService(Store).VerifyKnowledgeEvidence(Fact,Tick,Visible,Error))return false;
        if(Visible && Fact.SourceEventId.IsValid() && Fact.BeliefState!=TEXT("disproved") && Fact.BeliefState!=TEXT("retracted"))Reported.Add(Fact.SubjectEntityId);
    }
    if(!Store.ListEntityIdsByKind(TEXT("army"),Ids,Error))return false;
    Ids.Sort([](const auto&A,const auto&B){return A.ToString()<B.ToString();});
    const auto* War=CurrentWars.Find(WarId);TSet<int32> Sides;
    if(War)for(const auto& P:War->Participants)if(CommandFactions.Contains(P.FactionId))Sides.Add(P.SideIndex);
    for(const auto& Id:Ids)
    {
        bool Found=false;FOGArmyRecord Army;if(!Store.TryReadArmy(Id,Found,Army,Error))return false;
        if(!Found || !War)continue;
        const auto* Participant=War->Participants.FindByPredicate([&](const auto&P){return P.FactionId==Army.FactionId;});
        if(!Participant)continue;
        if(CommandFactions.Contains(Army.FactionId))Choice(OwnedForces,KnownEntityTitle(Store,Id,TEXT("Your army")),Id);
        else if(Reported.Contains(Id)&&!Sides.Contains(Participant->SideIndex))Choice(ReportedForces,KnownEntityTitle(Store,Id,TEXT("Reported opposing force")),Id);
    }
    Armies.RemoveAll([&](const auto&Id){return ChoiceLabel(OwnedForces,Id).IsEmpty();});
    Opponents.RemoveAll([&](const auto&Id){return ChoiceLabel(ReportedForces,Id).IsEmpty();});
    auto* Library=UOGDefinitionLibrary::Get();TArray<UDataAsset*> Sources;
    if(Library)Library->List(TEXT("world.military_operation"),UOGMilitaryOperationDefinition::StaticClass(),Sources);
    Sources.Sort([](const auto&A,const auto&B){return A.GetPathName()<B.GetPathName();});
    for(auto* Source:Sources)
    {
        auto* Definition=Cast<UOGMilitaryOperationDefinition>(Source);FString Unavailable;
        if(!Definition || !Definition->ValidateDefinition(Unavailable))continue;
        auto* Core=Session.GetGameInstance()->GetSubsystem<UOGGameCoreSubsystem>();
        auto Lease=Library->AcquireConsumer(TEXT("world.military_operation"),Definition->DefinitionId,Definition,Core?Core->GetOptionalPackageHost():nullptr,Unavailable);
        if(Lease)Choice(Definitions,Label(TEXT("world.military_operation"),Definition->DefinitionId,TEXT("Military operation")),Definition->DefinitionId);
    }
    KeepChoice(Definitions,DefinitionId);
    if(WarId.IsValid())
    {
        TArray<FOGWarObjectiveRecord> Available;if(!Store.ListWarObjectives(WarId,Available,Error))return false;
        for(const auto& Objective:Available)
            if((!Objective.FrontId.IsValid() || Objective.FrontId==FrontId) && Objective.Status==TEXT("active"))
            {
                const bool Local=Objective.FrontId.IsValid();
                Choice(Objectives,(Local?TEXT("Front · "):TEXT("Campaign · "))+
                    Label(TEXT("war_objective"),Objective.ObjectiveId,TEXT("Current objective")),
                    FOGMilitaryObjectiveChoice{Objective.ObjectiveId,FName(Local?TEXT("front"):TEXT("war")),false});
            }
        if (War && Library && DefinitionId.IsValid())
        {
            auto* Definition=Cast<UOGMilitaryOperationDefinition>(Library->Resolve(TEXT("world.military_operation"),DefinitionId));
            auto* Core=Session.GetGameInstance()->GetSubsystem<UOGGameCoreSubsystem>();
            if (!Definition || !Core) { Error=TEXT("The selected military source is unavailable."); return false; }
            auto Lease=Library->AcquireConsumer(TEXT("world.military_operation"),DefinitionId,Definition,Core->GetOptionalPackageHost(),Error);
            if (!Lease) return false;
            for (const auto& Contract:Definition->Plan.ObjectiveContracts)
            {
                const bool Local=Contract.Scope==TEXT("front");
                const auto Scope=Local?FrontId:FOGEntityId{};
                if (War->ObjectiveType!=Contract.RequiredWarObjectiveType ||
                    (Local?!FrontLocations.Contains(FrontId):!War->ObjectiveTargetEntityId.IsValid()) ||
                    Available.ContainsByPredicate([&](const auto& Row)
                    { return Row.ObjectiveId==Contract.ObjectiveId && Row.FrontId==Scope; })) continue;
                Choice(Objectives,(Local?TEXT("Propose for this front · "):TEXT("Propose for this campaign · "))+
                    Label(TEXT("war_objective"),Contract.ObjectiveId,TEXT("New objective")),
                    FOGMilitaryObjectiveChoice{Contract.ObjectiveId,Contract.Scope,true});
            }
        }
    }
    if(SelectedObjective.Id.IsValid() && ChoiceLabel(Objectives,SelectedObjective).IsEmpty())
    {SelectedObjective={};ClearReview();Feedback=TEXT("The objective changed. Choose the current objective before reviewing again.");}
    return Error.IsEmpty();
}
bool UOGNativeMilitaryWidget::ReadRequest(FOGMilitaryOperationRequest& Out)const
{
    Out={};if(!WarId.IsValid()||!FrontId.IsValid()||!DefinitionId.IsValid()||Armies.IsEmpty()||!FrontLocations.Contains(FrontId))return false;
    Out.IssuerId=Owner;Out.WarId=WarId;Out.FrontId=FrontId;Out.LocationId=FrontLocations.FindChecked(FrontId);Out.TerritoryId=HoldingId;
    Out.DefinitionId=DefinitionId;Out.ObjectiveId=SelectedObjective.Id;Out.ObjectiveScope=SelectedObjective.Scope;
    Out.bDeclareObjective=SelectedObjective.bDeclare;Out.ArmyIds=Armies;Out.OpposingArmyIds=Opponents;return true;
}
void UOGNativeMilitaryWidget::Rebuild()
{
    if(!Body||!WidgetTree)return;Body->ClearChildren();VisibleDelays.Reset();HistoryActions.Reset();
    UOGGameCoreSubsystem* Core=nullptr;UOGGate12RulerSessionSubsystem* Session=nullptr;IOGWorldStore* Store=nullptr;FString Error;
    if(!Resolve(Core,Session,Store,Error))return;
    if(Waiting.OperationId.IsValid() && RequestId.IsValid())
    {
        if(Waiting.WarId!=WarId || Waiting.HoldingId!=HoldingId){ClearReview();return;}
        ShowWaitingOrder(*Store);
        if(auto* Theme=UOGReactiveUiSubsystem::Find(this))Theme->TrackTree(this);
        return;
    }
    if(!ReadChoices(*Session,*Store,Core->GetCanonicalWorldTick(),Error)){Text(FOGNativeUiStyle::ActionFailure(TEXT("strategy"),Error).ToString());return;}
    Text(TEXT("DIRECT YOUR FORCES"),true);Text(TEXT("Choose the objective and forces. Commanders act according to their capabilities and circumstances."));
    if(!Feedback.IsEmpty())Text(Feedback);
    if(Wars.IsEmpty()){Text(TEXT("You have no command in an ongoing war."));return;}
    TArray<FString> Labels;Wars.GetKeys(Labels);Selector(TEXT("war"),TEXT("Campaign"),Labels,ChoiceLabel(Wars,WarId));
    Labels.Reset();Fronts.GetKeys(Labels);Selector(TEXT("front"),TEXT("Known front"),Labels,ChoiceLabel(Fronts,FrontId));
    if(Fronts.IsEmpty())Text(TEXT("No active front is located in your current knowledge."));
    Labels.Reset();Definitions.GetKeys(Labels);Selector(TEXT("operation"),TEXT("Intent"),Labels,ChoiceLabel(Definitions,DefinitionId));
    if(Definitions.IsEmpty())Text(TEXT("No compatible military operations are installed."));
    Labels.Reset();Objectives.GetKeys(Labels);Labels.Add(TEXT("No separate objective"));
    Selector(TEXT("objective"),TEXT("Objective"),Labels,SelectedObjective.Id.IsValid()?ChoiceLabel(Objectives,SelectedObjective):TEXT("No separate objective"));
    Text(TEXT("Assigned forces"),true);Labels.Reset();OwnedForces.GetKeys(Labels);Labels.Sort();
    for(const auto& Name:Labels){const auto& Id=OwnedForces.FindChecked(Name);Button((Armies.Contains(Id)?TEXT("REMOVE · "):TEXT("ASSIGN · "))+Name,TEXT("army/")+Id.ToString());}
    if(OwnedForces.IsEmpty())Text(TEXT("No forces under your command are participating in this war."));
    if(!ReportedForces.IsEmpty())
    {
        Text(TEXT("Reported opposition"),true);Text(TEXT("Reports identify these forces. Their current strength and position are not assumed."));
        Labels.Reset();ReportedForces.GetKeys(Labels);Labels.Sort();
        for(const auto& Name:Labels){const auto& Id=ReportedForces.FindChecked(Name);Button((Opponents.Contains(Id)?TEXT("REMOVE · "):TEXT("TARGET · "))+Name,TEXT("opponent/")+Id.ToString());}
    }
    FOGMilitaryOperationRequest Current;Button(TEXT("REVIEW ORDER"),TEXT("review"),ReadRequest(Current));Button(TEXT("REFRESH SITUATION"),TEXT("refresh"));
    if(RequestId.IsValid())
    {
        Text(TEXT("ORDER REVIEW"),true);
        Text(TEXT("First stage · ")+FText::AsNumber(Reviewed.InitialDurationTicks).ToString()+
            (Reviewed.bLocalDuration?TEXT(" local ticks after admission"):TEXT(" World ticks after admission")));
        for(const auto& Army:Reviewed.Armies)
        {
            Text(ChoiceLabel(OwnedForces,Army.ArmyId)+TEXT(" · ")+FText::AsNumber(Army.Headcount).ToString()+TEXT(" members"));
            for(const auto& Axis:Reviewed.Capabilities)if(Axis.ArmyId==Army.ArmyId)
                Text(Label(TEXT("military_capability"),Axis.CapabilityId,TEXT("Capability"))+TEXT(" · ")+FOGUiNumberFormatter::Format(Axis.Magnitude,true,false));
        }
        if(!Reviewed.bForcesAvailable)Text(TEXT("Some assigned forces are already committed or unavailable. The commander may delay or refuse this order."));
        for(const auto& Cost:Reviewed.InitialCosts)
            Text(Label(TEXT("resource"),Cost.ResourceId,TEXT("Resource"))+TEXT(" · ")+FText::AsNumber(Cost.Amount).ToString()+
                TEXT(" required for the first stage · ")+FText::AsNumber(Reviewed.ResourceBalances.FindRef(Cost.ResourceId)).ToString()+TEXT(" available"));
        Text(TEXT("Charges are paid when the corresponding stage can begin. Later stages depend on the actual outcome; this review does not promise victory or arrival."));
        if(ReviewedRequest.ObjectiveId.IsValid())
        {
            Text(ChoiceLabel(Objectives,SelectedObjective),true);
            if(ReviewedRequest.bDeclareObjective)
                Text(ReviewedRequest.ObjectiveScope==TEXT("front")?
                    TEXT("The first paid stage will establish this objective at the selected front. It will not mark it complete."):
                    TEXT("The first paid stage will establish this objective against the campaign’s original target. It will not mark it complete."));
        }
        if(Reviewed.bAwaitsPhysicalOutcome)Text(TEXT("An encounter involving the opposing forces here can bring the first decision forward."));
        if(!Reviewed.bMayRequest)Text(Reviewed.BlockedReason==TEXT("objective")?
            TEXT("The current campaign does not meet the conditions for that objective."):
            TEXT("You no longer have the required command authority."));
        Button(TEXT("ISSUE ORDER"),TEXT("confirm"),Reviewed.bMayRequest);Button(TEXT("CANCEL REVIEW"),TEXT("cancel"));
    }
    ShowCommandHistory(*Store,Core->GetCanonicalWorldTick());
    if(auto* Theme=UOGReactiveUiSubsystem::Find(this))Theme->TrackTree(this);
}
void UOGNativeMilitaryWidget::ShowCommandHistory(IOGWorldStore& Store,int64 At)
{
    Text(TEXT("COMMAND HISTORY"),true);
    if(HistoryWar!=WarId){HistoryWar=WarId;HistoryFrom={};}
    // Viewport batch only. Retain the two visible boundaries, not all prior
    // pages or the underlying command, opponent and consequence documents.
    constexpr int32 PageSize=8;
    FOGIssuedOrderPage Page;FOGCanonicalReadStamp Before,After;FString Error;
    const bool Stamped=Store.TryGetCanonicalReadStamp(Before);
    if(!Store.ListIssuedWarOrdersPage(WarId,Owner,At,HistoryFrom,PageSize,Page,Error) ||
        (Stamped && (!Store.TryGetCanonicalReadStamp(After) || Before!=After)))
    {
        Text(TEXT("Command history is unavailable. Refresh to read the current campaign."));
        if(!RequestId.IsValid())Button(TEXT("REFRESH HISTORY"),TEXT("refresh"));
        return;
    }
    const auto OfferPage=[&](const FOGIssuedOrderCursor& Cursor)
    {
        if(!Cursor.OrderId.IsValid() || RequestId.IsValid())return;
        const FString Action=(Cursor.bTowardNewer?TEXT("newer/"):TEXT("older/"))+WarId.ToString()+TEXT("/")+Cursor.OrderId.ToString();
        HistoryActions.Add(Action,Cursor);
        Button(Cursor.bTowardNewer?TEXT("NEWER ORDERS"):TEXT("OLDER ORDERS"),Action);
    };
    OfferPage(Page.Newer);
    for(const auto& Order:Page.Rows)
    {
        Text(Label(TEXT("world.military_operation"),Order.IntentId,TEXT("Military order"))+TEXT(" · ")+CommandOutcome(Order.OutcomeState));
        if(Order.OutcomeState==TEXT("delayed") && !RequestId.IsValid())
        {
            const FString Action=TEXT("wait/")+Order.OrderId.ToString();
            VisibleDelays.Add(Action,Order.OrderId);Button(TEXT("REVIEW DELAY"),Action);
        }
    }
    OfferPage(Page.Older);
    if(Page.Rows.IsEmpty())
        Text(HistoryFrom.OrderId.IsValid()?TEXT("No more orders on this page."):TEXT("You have not issued an order in this war."));
    if(HistoryFrom.OrderId.IsValid() && !RequestId.IsValid())Button(TEXT("MOST RECENT ORDERS"),TEXT("refresh"));
}
void UOGNativeMilitaryWidget::Select(FName Field,const FString& Value)
{
    if(bBusy || Waiting.OperationId.IsValid())return;
    if(Field==TEXT("war")){const auto* Id=Wars.Find(Value);if(!Id)return;WarId=*Id;FrontId={};Armies.Reset();Opponents.Reset();SelectedObjective={};}
    else if(Field==TEXT("front")){const auto*Id=Fronts.Find(Value);if(!Id)return;FrontId=*Id;SelectedObjective={};}
    else if(Field==TEXT("operation")){const auto*Id=Definitions.Find(Value);if(!Id)return;DefinitionId=*Id;}
    else if(Field==TEXT("objective")){const auto*Id=Objectives.Find(Value);if(!Id && Value!=TEXT("No separate objective"))return;SelectedObjective=Id?*Id:FOGMilitaryObjectiveChoice{};}
    else return;
    ClearReview();Feedback.Reset();Rebuild();
}
bool UOGNativeMilitaryWidget::TryDismissReview()
{
    if (bBusy) return true;
    if (!RequestId.IsValid()) return false;
    Invoke(TEXT("cancel"));
    return true;
}

void UOGNativeMilitaryWidget::Invoke(const FString& Action)
{
    if(bBusy)return;
    UOGGameCoreSubsystem* Core=nullptr;UOGGate12RulerSessionSubsystem* Session=nullptr;IOGWorldStore* Store=nullptr;FString Error;
    if(!Resolve(Core,Session,Store,Error)){ClearContext();return;}
    if(Action==TEXT("cancel")||Action==TEXT("refresh"))
    {
        if(Action==TEXT("refresh"))HistoryFrom={};
        ClearReview();Feedback.Reset();Rebuild();return;
    }
    if(const auto* Page=HistoryActions.Find(Action); Page && HistoryWar==WarId && !RequestId.IsValid())
    {
        HistoryFrom=*Page;Feedback.Reset();Rebuild();return;
    }
    if(Waiting.OperationId.IsValid())
    {
        if(RequestId.IsValid() && Action==TEXT("ask/")+RequestId.ToString()) AskAgain(*Core,*Session,*Store);
        return;
    }
    if(const auto* Selected=VisibleDelays.Find(Action); Selected && !RequestId.IsValid())
    {
        const auto Order=*Selected;ClearReview();Feedback.Reset();
        FOGMilitaryWaitReview Current;
        if(!FOGFactionWarService(*Store).ReviewMilitaryWait(Owner,WarId,HoldingId,Order,Core->GetCanonicalWorldTick(),
            Core->GetOptionalPackageHost(),Current,Error))
            Feedback=FOGNativeUiStyle::ActionFailure(TEXT("strategy"),Error).ToString();
        else if(!Current.bCanAsk)Feedback=TEXT("The next decision is already scheduled. No new request is needed.");
        else {Waiting=MoveTemp(Current);RequestId=FOGEntityId::NewId();}
        Rebuild();return;
    }
    if(Action.StartsWith(TEXT("army/"))||Action.StartsWith(TEXT("opponent/")))
    {
        const bool Own=Action.StartsWith(TEXT("army/"));const auto& Choices=Own?OwnedForces:ReportedForces;auto& Selected=Own?Armies:Opponents;
        for(const auto& Pair:Choices)if(Action==(Own?TEXT("army/"):TEXT("opponent/"))+Pair.Value.ToString())
        {if(Selected.Contains(Pair.Value))Selected.Remove(Pair.Value);else Selected.Add(Pair.Value);ClearReview();Feedback.Reset();Rebuild();return;}
        return;
    }
    if(Action!=TEXT("review")&&Action!=TEXT("confirm"))return;
    const auto PriorRequest=RequestId;
    const auto PriorObjective=SelectedObjective;
    if(!ReadChoices(*Session,*Store,Core->GetCanonicalWorldTick(),Error)){ClearReview();Feedback=FOGNativeUiStyle::ActionFailure(TEXT("strategy"),Error).ToString();Rebuild();return;}
    if (!(PriorObjective==SelectedObjective))
    {ClearReview();Feedback=TEXT("The selected objective changed. Review the campaign again.");Rebuild();return;}
    FOGMilitaryOperationRequest Request;FOGMilitaryOperationReview Current;
    if(!ReadRequest(Request)||!FOGFactionWarService(*Store).ReviewMilitaryOperation(Request,Core->GetCanonicalWorldTick(),Core->GetOptionalPackageHost(),Current,Error))
    {ClearReview();Feedback=Error.IsEmpty()?TEXT("Choose a known front, an operation and the forces you intend to command."):FOGNativeUiStyle::ActionFailure(TEXT("strategy"),Error).ToString();Rebuild();return;}
    if(Action==TEXT("review")||!PriorRequest.IsValid()||PriorRequest!=RequestId||Current.Witness!=Reviewed.Witness)
    {
        if(Action==TEXT("confirm"))Feedback=TEXT("The situation changed. Review the current forces, source and costs before issuing this order.");
        Reviewed=MoveTemp(Current);ReviewedRequest=MoveTemp(Request);RequestId=FOGEntityId::NewId();Rebuild();return;
    }
    if(!Current.bMayRequest)return;
    FOGWorldStrategicCommand Command;Command.Action=EOGWorldStrategicAction::MilitaryOperation;Command.RequestId=RequestId;
    Command.SubjectId=Request.WarId;Command.TargetId=Request.FrontId;Command.TerritoryId=Request.TerritoryId;
    Command.LocationId=Request.LocationId;Command.DefinitionId=Request.DefinitionId;Command.Participants=Request.ArmyIds;Command.Opponents=Request.OpposingArmyIds;
    auto Payload=MakeShared<FJsonObject>();Payload->SetStringField(TEXT("military_review_witness"),Current.Witness);
    if(Request.ObjectiveId.IsValid())
    {
        Payload->SetStringField(TEXT("objective_id"),Request.ObjectiveId.ToString());
        Payload->SetStringField(TEXT("objective_scope"),Request.ObjectiveScope.ToString());
        if (Request.bDeclareObjective) Payload->SetBoolField(TEXT("declare_objective"),true);
    }
    Command.PayloadJson.Reset();FJsonSerializer::Serialize(Payload,TJsonWriterFactory<>::Create(&Command.PayloadJson));
    const auto PreviousOwner=Owner,PreviousHolding=HoldingId;FOGWorldStrategicCommandResult Result;bool Applied=false;
    {TGuardValue<bool> Busy(bBusy,true);Applied=Core->ExecuteWorldStrategicCommand(Command,Result,Error);}
    if(!IsValid(Core)||!Core->IsCoreReady()||Core->GetWorldStore()!=Store||Owner!=PreviousOwner||HoldingId!=PreviousHolding||
        !IsValid(Session)||!Session->IsBoundToStoredRuler()||Session->BoundRulerId!=PreviousOwner)return;
    if(Applied){ClearReview();HistoryFrom={};Feedback=TEXT("Your order and the commander's response have been recorded. Follow the campaign here.");}
    else Feedback=FOGNativeUiStyle::ActionFailure(TEXT("strategy"),Error).ToString();
    Rebuild();
}

void UOGNativeMilitaryWidget::ShowWaitingOrder(IOGWorldStore& Store)
{
    Text(TEXT("REVIEW DELAY"),true);
    Text(Label(TEXT("world.military_operation"),Waiting.DefinitionId,TEXT("Military order"))+
        TEXT(" · Stage ")+FText::AsNumber(Waiting.StageNumber).ToString(),true);
    if(!Feedback.IsEmpty())Text(Feedback);
    if(Waiting.FrontId.IsValid())
    {
        const FString Front=ChoiceLabel(Fronts,Waiting.FrontId);
        if(!Front.IsEmpty())Text(Front);
    }
    for (const auto& Army:Waiting.Assigned) Text(KnownEntityTitle(Store,Army,TEXT("Assigned army")));
    if(Waiting.ObjectiveId.IsValid())
        Text(Label(TEXT("war_objective"),Waiting.ObjectiveId,TEXT("Original objective")));
    if(Waiting.bAlreadyPaid)
        Text(TEXT("This stage has already been paid for. Ask for the outcome to be assessed again, without paying twice."));
    else
    {
        Text(Waiting.bAwaitingCommand?
            TEXT("The commander has not accepted this order. Ask for a new decision on the original terms."):
            TEXT("The assigned forces are waiting to start this stage. Ask for its conditions to be checked again."));
        Text(FText::AsNumber(Waiting.DurationTicks).ToString()+
            (Waiting.bLocalDuration?TEXT(" local ticks after admission"):TEXT(" World ticks after admission")));
        for(const auto& Cost:Waiting.Costs)
            Text(Label(TEXT("resource"),Cost.ResourceId,TEXT("Resource"))+TEXT(" · ")+FText::AsNumber(Cost.Amount).ToString()+
                TEXT(" on admission · ")+FText::AsNumber(Waiting.Balances.FindRef(Cost.ResourceId)).ToString()+TEXT(" available"));
        if(Waiting.bDeclaringObjective)Text(TEXT("The proposed objective will be established only if this stage begins."));
        Text(TEXT("The original costs apply only if this stage can begin."));
    }
    Text(TEXT("The same order may remain delayed. No new forces are assigned and no outcome is guaranteed."));
    Button(TEXT("ASK FOR RECONSIDERATION"),TEXT("ask/")+RequestId.ToString(),Waiting.bCanAsk);
    Button(TEXT("CANCEL REVIEW"),TEXT("cancel"));
}

void UOGNativeMilitaryWidget::AskAgain(UOGGameCoreSubsystem& Core,UOGGate12RulerSessionSubsystem& Session,IOGWorldStore& Store)
{
    if(!RequestId.IsValid() || !Waiting.bCanAsk || Waiting.HoldingId!=HoldingId || Waiting.WarId!=WarId)return;
    FString Error;
    FOGMilitaryWaitReview Current;
    if(!FOGFactionWarService(Store).ReviewMilitaryWait(Owner,WarId,HoldingId,Waiting.OrderId,Core.GetCanonicalWorldTick(),
        Core.GetOptionalPackageHost(),Current,Error) || !Current.bCanAsk)
    {ClearReview();Feedback=TEXT("This order is no longer waiting on the same terms. Nothing was submitted.");Rebuild();return;}
    if (Waiting.Witness!=Current.Witness || Waiting.OperationId!=Current.OperationId)
    {
        Waiting=MoveTemp(Current);RequestId=FOGEntityId::NewId();
        Feedback=TEXT("The campaign changed. Check the current terms before asking again.");Rebuild();return;
    }
    FOGWorldStrategicCommand Command;Command.Action=EOGWorldStrategicAction::ReconsiderMilitaryOrder;
    Command.RequestId=RequestId;Command.SubjectId=Waiting.OrderId;Command.TargetId=Waiting.OperationId;Command.TerritoryId=HoldingId;
    auto Payload=MakeShared<FJsonObject>();Payload->SetStringField(TEXT("war_id"),WarId.ToString());
    Payload->SetStringField(TEXT("military_wait_witness"),Waiting.Witness);Command.PayloadJson.Reset();
    if(!FJsonSerializer::Serialize(Payload,TJsonWriterFactory<>::Create(&Command.PayloadJson)))
    {ClearReview();Feedback=TEXT("The review could not be retained. No request was made.");Rebuild();return;}
    const auto PreviousOwner=Owner,PreviousHolding=HoldingId;FOGWorldStrategicCommandResult Result;bool Applied=false;
    {TGuardValue<bool> Busy(bBusy,true);Applied=Core.ExecuteWorldStrategicCommand(Command,Result,Error);}
    if(!IsValid(&Core) || !Core.IsCoreReady() || Core.GetWorldStore()!=&Store || PreviousOwner!=Owner || PreviousHolding!=HoldingId ||
        !IsValid(&Session) || !Session.IsBoundToStoredRuler() || Session.BoundRulerId!=PreviousOwner || RequestId!=Command.RequestId)return;
    ClearReview();
    if(!Applied)Feedback=FOGNativeUiStyle::ActionFailure(TEXT("strategy"),Error).ToString();
    else
    {
        bool Found=false;FOGWorldEvent Receipt;
        const bool Recorded=Result.EntityId==Command.TargetId && Result.ReceiptId.IsValid() &&
            Store.TryReadWorldEvent(Result.ReceiptId,Found,Receipt,Error) && Found && Receipt.EventId==Result.ReceiptId &&
            Receipt.EventType==TEXT("world.strategic_command_applied") && Receipt.PrimaryEntity==Owner &&
            Receipt.RelatedEntities.Contains(Command.TargetId) && Receipt.RelatedEntities.Contains(Command.RequestId);
        Feedback=Recorded?TEXT("Reconsideration was requested for the original order. Check its next decision in Command history."):
            TEXT("The decision could not be confirmed here. Check Command history before asking again.");
    }
    Rebuild();
}
