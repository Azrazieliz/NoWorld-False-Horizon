#include "UI/OGNativeDomainConceptWidget.h"
#include "Blueprint/WidgetTree.h"
#include "Components/SizeBox.h"
#include "Components/TextBlock.h"
#include "Components/VerticalBox.h"
#include "Components/VerticalBoxSlot.h"
#include "Engine/GameInstance.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "Runtime/OGGate12RulerSessionSubsystem.h"
#include "UI/OGNativeUiStyle.h"
#include "UI/OGNativeUiContent.h"
#include "UI/OGUiViewModels.h"
#include "Persistence/OGWorldStore.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "UObject/StrongObjectPtr.h"

namespace
{
const FLinearColor ConceptGold(.78f,.68f,.47f,1.f),ConceptMuted(.63f,.65f,.70f,1.f),ConceptWarning(.9f,.63f,.44f,1.f);
FString ResourceName(const FOGContentId& Id)
{ return UOGNativeUiContentDefinition::LabelOr(TEXT("resource"),Id,FText::FromString(TEXT("Resource name unavailable"))).ToString(); }
bool ParseIndex(const FString& Text,int32& Out)
{ return LexTryParseString(Out,*Text) && Out>=0 && Text==LexToString(Out); }
}
void UOGNativeDomainConceptActionButton::Invoke() { if (Panel) Panel->Invoke(Action,Generation); }
void UOGNativeDomainConceptSelector::Changed(FString Value,ESelectInfo::Type) { if (Panel) Panel->Select(Group,Value,Generation); }

void UOGNativeDomainConceptWidget::NativeOnInitialized()
{
    Super::NativeOnInitialized();
    if (WidgetTree) { Body=WidgetTree->ConstructWidget<UVerticalBox>(); WidgetTree->RootWidget=Body; }
}
void UOGNativeDomainConceptWidget::NativeConstruct()
{
    Super::NativeConstruct();
    if (auto* Core=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGGameCoreSubsystem>():nullptr)
    {
        ObservedCore=Core; Core->OnCanonicalRuntimeReleasing.RemoveAll(this);
        Core->OnCanonicalRuntimeReleasing.AddUObject(this,&ThisClass::ClearContext);
    }
    if (Owner.IsValid()) Rebuild();
}
void UOGNativeDomainConceptWidget::NativeDestruct()
{
    if (auto* Core=ObservedCore.Get()) Core->OnCanonicalRuntimeReleasing.RemoveAll(this);
    ObservedCore.Reset(); ++ContextSerial; ++ViewSerial; Source.Reset(); ClearReview();
    // Keep submitted commands within the same canonical session when the
    // editor detaches. Their original requests are recovered on return.
    Super::NativeDestruct();
}
void UOGNativeDomainConceptWidget::NativeTick(const FGeometry& Geometry,float DeltaSeconds)
{
    Super::NativeTick(Geometry,DeltaSeconds);
    auto* Session=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
    if (Owner.IsValid() && (!Session || !Session->IsBoundToStoredRuler() || Session->BoundRulerId!=Owner))
    { ClearContext(); return; }
    if (!Session || Session->CurrentDestination!=EOGRulerPrimaryDestination::Territory) return;
    if (auto* Library=UOGDefinitionLibrary::Get(); Library && LibraryRevision!=Library->GetRevision())
    { LibraryRevision=Library->GetRevision(); ClearReview(); Source.Reset(); bRefresh=true; }
    if (bRefresh && !bBusy && Owner.IsValid()) { bRefresh=false; Rebuild(); }
    if (!FocusAction.IsEmpty() && WidgetTree)
    {
        const FString Wanted=MoveTemp(FocusAction);
        WidgetTree->ForEachWidget([&](UWidget* Widget)
        { if (auto* Action=Cast<UOGNativeDomainConceptActionButton>(Widget); Action && Action->Generation==ViewSerial &&
            Action->Action==Wanted && Action->GetIsEnabled()) Action->SetKeyboardFocus(); });
    }
}
void UOGNativeDomainConceptWidget::ClearReview()
{ RequestId={}; Reviewed={}; }
void UOGNativeDomainConceptWidget::CancelReview()
{ ++ContextSerial; ++ViewSerial; ClearReview(); Source.Reset(); }
FString UOGNativeDomainConceptWidget::SelectionKey() const
{ return HoldingId.ToString()+TEXT("|")+CoreId.ToString()+TEXT("|")+TargetId.ToString()+TEXT("|")+OperationId.ToString(); }
void UOGNativeDomainConceptWidget::ResetSelection()
{
    CancelReview(); Inputs.Reset(); NextInputs.Reset(); Options.Reset();
    HoldingId=CoreId=TargetId=FOGEntityId(); OperationId={}; LibraryRevision=-1;
    Feedback.Reset(); FocusAction.Reset(); bRefresh=false; if (Body) Body->ClearChildren();
}
void UOGNativeDomainConceptWidget::ClearContext()
{
    ResetSelection(); PendingSubmissions.Reset(); Owner={}; BoundStore=nullptr; BoundDatabaseEpoch=0;
}
void UOGNativeDomainConceptWidget::BindContext(const FOGEntityId& Ruler,const FOGEntityId& Territory,
    const FOGEntityId& Core,const FOGEntityId& Target,const FOGContentId& Operation)
{
    const auto* CoreRuntime=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
    const auto* Store=CoreRuntime && CoreRuntime->IsCoreReady()?CoreRuntime->GetWorldStore():nullptr;
    FOGCanonicalReadStamp Stamp;
    if (Owner!=Ruler || (Store && BoundStore!=Store)) ClearContext();
    if (!Store || !Store->TryGetCanonicalReadStamp(Stamp)) { ResetSelection(); return; }
    if (BoundStore && BoundDatabaseEpoch!=Stamp.DatabaseEpoch) ClearContext();
    BoundStore=Store; BoundDatabaseEpoch=Stamp.DatabaseEpoch;
    if (HoldingId!=Territory || CoreId!=Core || TargetId!=Target || OperationId!=Operation) ResetSelection();
    Owner=Ruler; HoldingId=Territory; CoreId=Core; TargetId=Target; OperationId=Operation;
    Rebuild();
}
bool UOGNativeDomainConceptWidget::Resolve(UOGGameCoreSubsystem*& Core,UOGGate12RulerSessionSubsystem*& Session,
    IOGWorldStore*& Store,FString& Error) const
{
    auto* GI=GetGameInstance(); Core=GI?GI->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
    Session=GI?GI->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
    Store=Core && Core->IsCoreReady()?Core->GetWorldStore():nullptr;
    FOGCanonicalReadStamp Stamp;
    if (!Store || Store!=BoundStore || !Store->TryGetCanonicalReadStamp(Stamp) || Stamp.DatabaseEpoch!=BoundDatabaseEpoch ||
        !Session || !Session->IsBoundToStoredRuler() ||
        Session->BoundRulerId!=Owner || Session->CurrentDestination!=EOGRulerPrimaryDestination::Territory ||
        !CoreId.IsValid() || !OperationId.IsValid() || !Session->TerritoryProjection.Territories.ContainsByPredicate([&](const auto& Holding)
            {return Holding.TerritoryId==HoldingId && (Holding.ControlState==TEXT("controlled") || Holding.ControlState==TEXT("effective") || Holding.ControlState==TEXT("displaced"));}))
    { Error=TEXT("The owning Ruler and selected Domain context are no longer available."); return false; }
    return true;
}
FOGDomainConceptConstructionRequest UOGNativeDomainConceptWidget::Request() const
{
    FOGDomainConceptConstructionRequest Result; Result.ActorId=Owner; Result.CoreId=CoreId; Result.TargetId=TargetId;
    Result.OperationId=OperationId; Result.RequestId=RequestId; Result.ConceptInputs=Inputs; return Result;
}
void UOGNativeDomainConceptWidget::Text(UVerticalBox* Parent,const FString& Value,int32 Size,const FLinearColor& Color)
{
    if (!Parent || !WidgetTree || Value.IsEmpty()) return;
    auto* Caption=WidgetTree->ConstructWidget<UTextBlock>(); Caption->SetText(FText::FromString(Value));
    Caption->SetFont(FOGNativeUiStyle::Typography(Size>=22?EOGNativeTextRole::Heading:Size<18?EOGNativeTextRole::Caption:EOGNativeTextRole::Body));
    Caption->SetColorAndOpacity(Color); Caption->SetAutoWrapText(true); Parent->AddChildToVerticalBox(Caption)->SetPadding(FMargin(0.f,6.f));
}
void UOGNativeDomainConceptWidget::Button(UVerticalBox* Parent,const FString& Caption,const FString& Action,bool Enabled)
{
    if (!Parent || !WidgetTree) return;
    auto* Size=WidgetTree->ConstructWidget<USizeBox>(); Size->SetMinDesiredHeight(48.f);
    auto* Button=WidgetTree->ConstructWidget<UOGNativeDomainConceptActionButton>();
    Button->Panel=this; Button->Action=Action; Button->Generation=ViewSerial;
    FOGNativeUiStyle::SkinButton(*Button); Button->SetIsEnabled(Enabled && !bBusy);
    auto* Label=WidgetTree->ConstructWidget<UTextBlock>(); Label->SetText(FText::FromString(Caption));
    Label->SetFont(FOGNativeUiStyle::Typography(EOGNativeTextRole::Body)); Label->SetAutoWrapText(true);
    Button->AddChild(Label); Button->OnClicked.AddDynamic(Button,&UOGNativeDomainConceptActionButton::Invoke);
    Size->AddChild(Button); Parent->AddChildToVerticalBox(FOGNativeUiStyle::Surface(*WidgetTree,Size,EOGNativeSurface::Action))->SetPadding(FMargin(0.f,4.f));
}
void UOGNativeDomainConceptWidget::Rebuild(bool ReadSource)
{
    if (!Body || !WidgetTree) return;
    ++ViewSerial; Body->ClearChildren(); Options.Reset();
    UOGGameCoreSubsystem* Core=nullptr; UOGGate12RulerSessionSubsystem* Session=nullptr; IOGWorldStore* Store=nullptr; FString Error;
    if (!Resolve(Core,Session,Store,Error)) { Source.Reset(); ClearReview(); return; }
    if (!Feedback.IsEmpty()) Text(Body,Feedback,18,ConceptWarning);
    if (PendingSubmissions.Contains(SelectionKey()))
    {
        Text(Body,TEXT("RECOVER CONSTRUCTION RESULT"),23,ConceptGold);
        Text(Body,TEXT("This submitted request keeps its original identity. Retry it to recover the saved result before starting another construction."),17,ConceptMuted);
        Button(Body,TEXT("RECOVER SAME REQUEST"),TEXT("retry")); return;
    }
    if (ReadSource)
    {
        TSharedPtr<FOGNativeDomainConceptSource> Current;
        if (!FOGNativeDomainConceptPresentation::ReadSource(*Store,Core->GetOptionalPackageHost(),Request(),Core->GetCanonicalWorldTick(),Current,Error) ||
            !Current || Current->TerritoryId!=HoldingId)
        {
            Source.Reset(); Inputs.Reset(); NextInputs.Reset(); ClearReview();
            Text(Body,TEXT("The selected Core's construction source or current Authority is unavailable."),18,ConceptWarning);
            FOGNativeUiStyle::ActionFailure(TEXT("strategy"),Error); Button(Body,TEXT("REFRESH CONSTRUCTION"),TEXT("refresh")); return;
        }
        if (Source && Source->Witness!=Current->Witness && RequestId.IsValid())
        { ClearReview(); Text(Body,TEXT("The Core or its sources changed. Review the current selection again."),17,ConceptWarning); }
        Source=MoveTemp(Current);
    }
    if (!Source) return;
    if (auto* Library=UOGDefinitionLibrary::Get()) LibraryRevision=Library->GetRevision();
    Text(Body,Source->OperationTitle.ToString(),24,ConceptGold);
    Text(Body,Source->ConstructorTitle.ToString(),19); Text(Body,Source->ProfileTitle.ToString(),16,ConceptMuted);
    Text(Body,Source->Description.ToString(),17,ConceptMuted);
    Text(Body,TEXT("Choose actual Concepts in the order required by each group. Each Concept can be used once across this construction. Compatibility is checked when reviewed."),17,ConceptMuted);
    Text(Body,FOGNativeDomainConceptPresentation::InputFate(Source->InputResultState),18,ConceptWarning);
    TSet<FOGContentId> Used;
    for (const auto& Pair:Inputs) for (const auto& Id:Pair.Value) Used.Add(Id);
    for (int32 GroupIndex=0;GroupIndex<Source->Groups.Num();++GroupIndex)
    {
        const auto& Group=Source->Groups[GroupIndex]; const auto* Chosen=Inputs.Find(Group.Name);
        Text(Body,Group.Title.ToString(),22,ConceptGold); Text(Body,Group.Description.ToString(),17,ConceptMuted);
        Text(Body,FString::Printf(TEXT("Choose %d to %d · %d selected"),Group.Minimum,Group.Maximum,Chosen?Chosen->Num():0),17);
        TArray<FString> Families;
        if (Group.bStats) Families.Add(TEXT("attribute effects")); if (Group.bRules) Families.Add(TEXT("Domain rules"));
        if (Group.bCapabilities) Families.Add(TEXT("capabilities")); if (Group.bCommands) Families.Add(TEXT("Ruler commands"));
        if (!Families.IsEmpty()) Text(Body,TEXT("Can contribute · ")+FString::Join(Families,TEXT(", ")),16,ConceptMuted);
        if (Group.Name==Source->GradeGroup)
            Text(Body,FString::Printf(TEXT("Input %d in this group supplies the resulting grade."),Source->GradeOccurrence+1),17,ConceptGold);
        if (Chosen) for (int32 Index=0;Index<Chosen->Num();++Index)
        {
            const auto* Choice=Source->Find((*Chosen)[Index]);
            const bool Available=Choice && Choice->bHasTitle && Group.Choices.Contains(Choice->Id);
            Text(Body,FString::Printf(TEXT("%d · "),Index+1)+(Available?Choice->Title.ToString():TEXT("Input unavailable")),19);
            if (Available)
            { Text(Body,TEXT("Grade · ")+FText::AsNumber(Choice->Grade).ToString(),16,ConceptMuted); Text(Body,Choice->Description.ToString(),16,ConceptMuted); }
            const FString Suffix=FString::Printf(TEXT("/%d/%d"),GroupIndex,Index);
            Button(Body,TEXT("MOVE EARLIER"),TEXT("up")+Suffix,Index>0);
            Button(Body,TEXT("MOVE LATER"),TEXT("down")+Suffix,Index+1<Chosen->Num());
            Button(Body,TEXT("REMOVE INPUT"),TEXT("remove")+Suffix);
        }
        auto* Select=WidgetTree->ConstructWidget<UOGNativeDomainConceptSelector>();
        Select->Panel=this; Select->Group=GroupIndex; Select->Generation=ViewSerial;
        auto& GroupOptions=Options.FindOrAdd(GroupIndex); FString Selected; bool MissingNames=false;
        for (const auto& Id:Group.Choices)
        {
            const auto* Choice=Source->Find(Id); if (!Choice || Used.Contains(Id)) continue;
            if (!Choice->bHasTitle) { MissingNames=true; continue; }
            const FString Base=Choice->Title.ToString()+TEXT(" · Grade ")+FText::AsNumber(Choice->Grade).ToString();
            FString Name=Base; int32 Ordinal=2;
            while (GroupOptions.Contains(Name)) Name=Base+FString::Printf(TEXT(" · %d"),Ordinal++);
            GroupOptions.Add(Name,Id); Select->AddOption(Name); if (NextInputs.FindRef(Group.Name)==Id) Selected=Name;
        }
        if (!Selected.IsEmpty()) Select->SetSelectedOption(Selected);
        else NextInputs.Remove(Group.Name);
        Select->OnSelectionChanged.AddDynamic(Select,&UOGNativeDomainConceptSelector::Changed);
        Select->SetIsEnabled(!GroupOptions.IsEmpty() && (!Chosen || Chosen->Num()<Group.Maximum));
        Body->AddChildToVerticalBox(Select)->SetPadding(FMargin(0.f,6.f));
        if (GroupOptions.IsEmpty()) Text(Body,TEXT("No additional named active Concept is available for this group."),16,ConceptMuted);
        if (MissingNames) Text(Body,TEXT("Some owned Concepts have no available display name in the current content."),16,ConceptWarning);
        Button(Body,TEXT("ADD SELECTED INPUT"),FString::Printf(TEXT("add/%d"),GroupIndex),
            NextInputs.FindRef(Group.Name).IsValid() && (!Chosen || Chosen->Num()<Group.Maximum));
    }
    FString SelectionReason; const bool Valid=FOGNativeDomainConceptPresentation::ValidateSelection(*Source,Inputs,SelectionReason);
    if (!Valid) Text(Body,SelectionReason,17,ConceptMuted);
    Button(Body,TEXT("REVIEW CONSTRUCTION"),TEXT("review"),Valid);
    Button(Body,TEXT("CLEAR INPUTS"),TEXT("clear"),!Inputs.IsEmpty());
    Button(Body,TEXT("REFRESH SOURCES"),TEXT("refresh"));
    BuildReview(*Store,Core->GetCanonicalWorldTick());
}
void UOGNativeDomainConceptWidget::BuildReview(IOGWorldStore& Store,int64 Tick)
{
    if (!RequestId.IsValid() || !Source) return;
    Text(Body,TEXT("REVIEW CONSTRUCTION"),23,ConceptGold);
    if (!Reviewed.bMayRequest)
        Text(Body,TEXT("This selection cannot currently be qualified. Its known costs and inputs are shown here; no Concept has been created."),18,ConceptWarning);
    for (const auto& Cost:Reviewed.Costs.Resources)
        Text(Body,ResourceName(Cost.Id)+TEXT(" · ")+FText::AsNumber(Cost.Cost).ToString()+TEXT(" required · ")+
            FText::AsNumber(Cost.Balance).ToString()+TEXT(" owned"),17,Cost.Balance<Cost.Cost?ConceptWarning:ConceptMuted);
    if (Reviewed.Costs.Resources.IsEmpty()) Text(Body,TEXT("No Ruler resource charge is required by this action."),17,ConceptMuted);
    Text(Body,TEXT("Domain Reserve · ")+FText::AsNumber(Reviewed.Costs.ReserveCost).ToString()+TEXT(" required · ")+
        FText::AsNumber(Reviewed.Costs.StoredReserve).ToString()+TEXT(" stored"),17);
    if (Reviewed.Costs.ReserveDebt>0) Text(Body,TEXT("Existing Reserve debt · ")+FText::AsNumber(Reviewed.Costs.ReserveDebt).ToString(),17,ConceptWarning);
    if (Reviewed.Costs.bAllowsOverdraw && Reviewed.Costs.ReserveCost>Reviewed.Costs.StoredReserve)
        Text(Body,TEXT("This action permits Reserve debt. Its overdraw durability cost is ")+
            FOGUiNumberFormatter::Format(Reviewed.Costs.OverdrawDamage,true,false)+TEXT("."),17,ConceptWarning);
    if (Reviewed.Costs.DurabilityChange.GetSign()!=0) Text(Body,TEXT("Durability change · ")+
        FOGUiNumberFormatter::Format(Reviewed.Costs.DurabilityChange,true,false),17);
    if (Reviewed.Costs.NewMaximumDurability.GetSign()>0) Text(Body,TEXT("New maximum durability · ")+
        FOGUiNumberFormatter::Format(Reviewed.Costs.NewMaximumDurability,true,false),17);
    if (Reviewed.bMayRequest)
    {
        Text(Body,TEXT("Resulting grade · ")+FText::AsNumber(Reviewed.Construction.ResultConcept.Grade).ToString(),20,ConceptGold);
        TArray<FString> Mechanics; FOGNativeDomainConceptPresentation::DescribeResult(Store,Owner,Tick,Reviewed,Mechanics);
        for (const auto& Line:Mechanics) Text(Body,Line,17);
        Text(Body,FOGNativeDomainConceptPresentation::InputFate(Source->InputResultState),18,ConceptWarning);
        Text(Body,TEXT("Confirming pays the listed costs and applies this construction together. The Domain and its inputs are checked again before it is saved."),17,ConceptMuted);
    }
    Button(Body,TEXT("CONFIRM CONSTRUCTION"),TEXT("confirm"),Reviewed.bMayRequest);
    Button(Body,TEXT("CANCEL REVIEW"),TEXT("cancel"));
}
void UOGNativeDomainConceptWidget::Select(int32 GroupIndex,const FString& Option,uint64 Generation)
{
    if (bBusy || Generation!=ViewSerial || !Source || !Source->Groups.IsValidIndex(GroupIndex) || PendingSubmissions.Contains(SelectionKey())) return;
    const auto* GroupOptions=Options.Find(GroupIndex); const auto* Id=GroupOptions?GroupOptions->Find(Option):nullptr; if (!Id) return;
    NextInputs.Add(Source->Groups[GroupIndex].Name,*Id); FocusAction=FString::Printf(TEXT("add/%d"),GroupIndex); Rebuild(false);
}
void UOGNativeDomainConceptWidget::Submit()
{
    if (bBusy) return;
    const FString Key=SelectionKey();
    const auto* Pending=PendingSubmissions.Find(Key); if (!Pending) return;
    UOGGameCoreSubsystem* Core=nullptr; UOGGate12RulerSessionSubsystem* Session=nullptr; IOGWorldStore* Store=nullptr; FString Error;
    if (!Resolve(Core,Session,Store,Error)) return;
    const uint64 Before=ContextSerial;
    const FOGWorldStrategicCommand Intent=Pending->Command;
    const FOGDomainConceptConstructionRequest Submitted=Pending->Request;
    TStrongObjectPtr<UOGNativeDomainConceptWidget> KeepAlive(this);
    bool Saved=false; FOGContentId Result;
    if (!FOGDomainConstructionManagement::ReadApplied(*Store,Submitted,Core->GetCanonicalWorldTick(),Saved,Result,Error))
    { Feedback=TEXT("The saved result could not be checked. Keep this request and retry when the World is available."); Rebuild(false); return; }
    if (!Saved)
    {
        FOGWorldStrategicCommandResult Applied;
        { TGuardValue<bool> Busy(bBusy,true); Core->ExecuteWorldStrategicCommand(Intent,Applied,Error); }
        UOGGameCoreSubsystem* CurrentCore=nullptr; UOGGate12RulerSessionSubsystem* CurrentSession=nullptr; IOGWorldStore* CurrentStore=nullptr; FString CurrentError;
        if (Before!=ContextSerial || !IsValid(this) || !Resolve(CurrentCore,CurrentSession,CurrentStore,CurrentError) ||
            CurrentCore!=Core || CurrentSession!=Session || CurrentStore!=Store) return;
        if (!FOGDomainConstructionManagement::ReadApplied(*Store,Submitted,Core->GetCanonicalWorldTick(),Saved,Result,CurrentError))
        { Feedback=TEXT("The request was submitted, but its saved result could not be read. Recover the same request before continuing."); Rebuild(false); return; }
        if (!Saved)
        {
            // A stable absence proves this attempt did not commit. The user
            // returns to review; no failed projection silently creates a new ID.
            PendingSubmissions.Remove(Key); ClearReview();
            Feedback=TEXT("The construction was not saved. Review the current inputs, control and costs again.");
            FOGNativeUiStyle::ActionFailure(TEXT("strategy"),Error); Rebuild(); return;
        }
    }
    PendingSubmissions.Remove(Key); ClearReview(); Inputs.Reset(); NextInputs.Reset();
    FocusAction=TEXT("review");
    if (OnApplied.IsBound())
    {
        Feedback.Reset(); OnApplied.Execute(); return;
    }
    Feedback=TEXT("The new Concept and its source history are saved. The listed costs and input changes were applied together.");
    Rebuild();
}
bool UOGNativeDomainConceptWidget::TryDismissReview()
{
    if (bBusy) return true;
    if (PendingSubmissions.Contains(SelectionKey()) || !RequestId.IsValid()) return false;
    Invoke(TEXT("cancel"), ViewSerial);
    return true;
}

void UOGNativeDomainConceptWidget::Invoke(const FString& Action,uint64 Generation)
{
    if (bBusy || Generation!=ViewSerial) return;
    TStrongObjectPtr<UOGNativeDomainConceptWidget> KeepAlive(this);
    if (Action==TEXT("retry")) { Submit(); return; }
    if (PendingSubmissions.Contains(SelectionKey())) return;
    UOGGameCoreSubsystem* Core=nullptr; UOGGate12RulerSessionSubsystem* Session=nullptr; IOGWorldStore* Store=nullptr; FString Error;
    if (!Resolve(Core,Session,Store,Error)) { CancelReview(); bRefresh=true; return; }
    Feedback.Reset(); FocusAction=Action;
    if (Action==TEXT("cancel")) { ClearReview(); Rebuild(false); return; }
    if (Action==TEXT("clear")) { ClearReview(); Inputs.Reset(); NextInputs.Reset(); Rebuild(); return; }
    if (Action==TEXT("refresh")) { ClearReview(); Rebuild(); return; }
    if (Action==TEXT("review") || Action==TEXT("confirm"))
    {
        const uint64 Before=ContextSerial;
        if (Action==TEXT("review"))
        {
            // Settle only the actual shared clock before the read-only review.
            bool Settled=false;
            { TGuardValue<bool> Busy(bBusy,true); Settled=Core->PumpCanonicalClock(Error); }
            UOGGameCoreSubsystem* CurrentCore=nullptr; UOGGate12RulerSessionSubsystem* CurrentSession=nullptr; IOGWorldStore* CurrentStore=nullptr;
            if (Before!=ContextSerial || !Resolve(CurrentCore,CurrentSession,CurrentStore,Error) || CurrentCore!=Core ||
                CurrentSession!=Session || CurrentStore!=Store) return;
            if (!Settled) { ClearReview(); Feedback=TEXT("The World must finish its current time update before this construction can be reviewed."); Rebuild(false); return; }
        }
        TSharedPtr<FOGNativeDomainConceptSource> ActualSource;
        if (!FOGNativeDomainConceptPresentation::ReadSource(*Store,Core->GetOptionalPackageHost(),Request(),Core->GetCanonicalWorldTick(),ActualSource,Error) ||
            !ActualSource || ActualSource->TerritoryId!=HoldingId)
        { ClearReview(); Source.Reset(); Inputs.Reset(); Feedback=TEXT("The selected Core's construction is currently unavailable."); Rebuild(false); return; }
        Source=MoveTemp(ActualSource);
        FString Invalid;
        if (!FOGNativeDomainConceptPresentation::ValidateSelection(*Source,Inputs,Invalid))
        { ClearReview(); Feedback=Invalid; Rebuild(false); return; }
        if (Action==TEXT("review")) { ClearReview(); RequestId=FOGEntityId::NewId(); }
        else if (!RequestId.IsValid() || !Reviewed.bMayRequest) return;
        const auto CurrentRequest=Request(); FOGDomainConstructionReview Current;
        if (!FOGDomainConstructionManagement::Review(*Store,Core->GetOptionalPackageHost(),CurrentRequest,
            Core->GetCanonicalWorldTick(),Current,Error))
        { ClearReview(); Feedback=TEXT("This construction could not be reviewed from the current World. Refresh and try again."); FOGNativeUiStyle::ActionFailure(TEXT("strategy"),Error); Rebuild(false); return; }
        if (Action==TEXT("review") || !Current.bMayRequest || Current.Witness!=Reviewed.Witness)
        {
            if (Action==TEXT("confirm")) Feedback=TEXT("The construction or its costs changed. Review the updated result before confirming.");
            Reviewed=MoveTemp(Current); FocusAction=TEXT("confirm"); Rebuild(false); return;
        }
        FPendingSubmission Pending; Pending.Request=CurrentRequest;
        Pending.Command.Action=EOGWorldStrategicAction::CoreOperation;
        Pending.Command.RequestId=RequestId; Pending.Command.SubjectId=CoreId; Pending.Command.TargetId=TargetId; Pending.Command.DefinitionId=OperationId;
        const auto Serialized=FOGDomainConceptSynthesisService::SerializeRequest(Pending.Request);
        auto Payload=MakeShared<FJsonObject>(); Payload->SetObjectField(TEXT("concept_inputs"),Serialized->GetObjectField(TEXT("concept_inputs")));
        Payload->SetStringField(TEXT("construction_review_witness"),Current.Witness);
        FJsonSerializer::Serialize(Payload,TJsonWriterFactory<>::Create(&Pending.Command.PayloadJson));
        PendingSubmissions.Add(SelectionKey(),MoveTemp(Pending)); ClearReview(); Submit(); return;
    }
    if (!Source) return;
    TArray<FString> Parts; Action.ParseIntoArray(Parts,TEXT("/"),false); int32 GroupIndex=INDEX_NONE,Index=INDEX_NONE;
    if (Parts.Num()<2 || !ParseIndex(Parts[1],GroupIndex) || !Source->Groups.IsValidIndex(GroupIndex)) return;
    const auto& Group=Source->Groups[GroupIndex]; auto& Values=Inputs.FindOrAdd(Group.Name);
    if (Parts[0]==TEXT("add") && Parts.Num()==2)
    {
        const auto Selected=NextInputs.FindRef(Group.Name); const auto* Choice=Source->Find(Selected);
        bool Used=false; for (const auto& Pair:Inputs) if (Pair.Value.Contains(Selected)) { Used=true; break; }
        if (!Choice || !Choice->bHasTitle || !Group.Choices.Contains(Selected) || Used || Values.Num()>=Group.Maximum) return;
        Values.Add(Selected); NextInputs.Remove(Group.Name);
        FocusAction=FString::Printf(TEXT("remove/%d/%d"),GroupIndex,Values.Num()-1);
    }
    else
    {
        if (Parts.Num()!=3 || !ParseIndex(Parts[2],Index) || !Values.IsValidIndex(Index)) return;
        if (Parts[0]==TEXT("remove"))
        {
            Values.RemoveAt(Index);
            FocusAction=Values.IsEmpty()?TEXT("refresh"):FString::Printf(TEXT("remove/%d/%d"),GroupIndex,FMath::Min(Index,Values.Num()-1));
        }
        else if (Parts[0]==TEXT("up") && Index>0)
        { Values.Swap(Index,Index-1); FocusAction=FString::Printf(TEXT("remove/%d/%d"),GroupIndex,Index-1); }
        else if (Parts[0]==TEXT("down") && Index+1<Values.Num())
        { Values.Swap(Index,Index+1); FocusAction=FString::Printf(TEXT("remove/%d/%d"),GroupIndex,Index+1); }
        else return;
    }
    ClearReview(); Rebuild();
}
