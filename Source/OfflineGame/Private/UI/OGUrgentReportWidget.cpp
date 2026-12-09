#include "UI/OGUrgentReportWidget.h"

#include "Blueprint/WidgetTree.h"
#include "Components/Border.h"
#include "Components/Button.h"
#include "Components/CanvasPanel.h"
#include "Components/CanvasPanelSlot.h"
#include "Components/HorizontalBox.h"
#include "Components/HorizontalBoxSlot.h"
#include "Components/ScrollBox.h"
#include "Components/SizeBox.h"
#include "Components/TextBlock.h"
#include "Components/VerticalBox.h"
#include "Components/VerticalBoxSlot.h"
#include "Engine/GameInstance.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "Runtime/OGGate12RulerSessionSubsystem.h"
#include "Runtime/OGReportService.h"
#include "Styling/CoreStyle.h"
#include "UI/OGReportPresentation.h"

void UOGUrgentReportWidget::NativeOnInitialized()
{
    Super::NativeOnInitialized();
    if (!WidgetTree) return;

    auto* Root = WidgetTree->ConstructWidget<UCanvasPanel>();
    WidgetTree->RootWidget = Root;
    Root->SetVisibility(ESlateVisibility::SelfHitTestInvisible);
    SetVisibility(ESlateVisibility::SelfHitTestInvisible);
    Panel = WidgetTree->ConstructWidget<UBorder>();
    Panel->SetBrushColor(FLinearColor(.07f, .038f, .022f, .96f));
    Panel->SetPadding(FMargin(12.f, 9.f));
    auto* Slot = Root->AddChildToCanvas(Panel);
    Slot->SetAnchors(FAnchors(.04f, .36f, .53f, .36f));
    Slot->SetOffsets(FMargin(0.f));
    Slot->SetAutoSize(true);
    Panel->SetVisibility(ESlateVisibility::Collapsed);
    auto* Rows = WidgetTree->ConstructWidget<UVerticalBox>();
    Panel->SetContent(Rows);

    auto CreateLabel = [&](int32 Size)
    {
        auto* Text = WidgetTree->ConstructWidget<UTextBlock>();
        Text->SetFont(FCoreStyle::GetDefaultFontStyle(TEXT("Regular"), Size));
        Text->SetColorAndOpacity(FLinearColor(.99f, .94f, .87f));
        Text->SetAutoWrapText(true);
        Text->SetVisibility(ESlateVisibility::HitTestInvisible);
        return Text;
    };
    Summary = CreateLabel(20);
    Summary->SetWrapTextAt(365.f);
    Rows->AddChildToVerticalBox(Summary)->SetPadding(FMargin(2.f, 0.f, 2.f, 4.f));
    Deadline = CreateLabel(16);
    Rows->AddChildToVerticalBox(Deadline);

    auto* Buttons = WidgetTree->ConstructWidget<UHorizontalBox>();
    Rows->AddChildToVerticalBox(Buttons);
    auto* Expand = WidgetTree->ConstructWidget<UButton>();
    ExpandLabel = CreateLabel(16);
    Expand->AddChild(ExpandLabel);
    Expand->OnClicked.AddDynamic(this, &ThisClass::ToggleAnalysis);
    Buttons->AddChildToHorizontalBox(Expand)->SetPadding(FMargin(0.f, 5.f, 8.f, 0.f));

    auto* Ack = WidgetTree->ConstructWidget<UButton>();
    auto* AckLabel = CreateLabel(16);
    AckLabel->SetText(FText::FromString(TEXT("Acknowledge")));
    Ack->AddChild(AckLabel);
    Ack->OnClicked.AddDynamic(this, &ThisClass::Acknowledge);
    Buttons->AddChildToHorizontalBox(Ack)->SetPadding(FMargin(0.f, 5.f, 0.f, 0.f));

    Analysis = CreateLabel(16);
    Analysis->SetWrapTextAt(365.f);
    auto* DetailLimit = WidgetTree->ConstructWidget<USizeBox>();
    DetailLimit->SetMaxDesiredHeight(125.f);
    auto* Details = WidgetTree->ConstructWidget<UScrollBox>();
    Details->AddChild(Analysis);
    DetailLimit->AddChild(Details);
    Rows->AddChildToVerticalBox(DetailLimit);
}

void UOGUrgentReportWidget::NativeTick(const FGeometry& Geometry, float DeltaSeconds)
{
    Super::NativeTick(Geometry, DeltaSeconds);
    Elapsed += DeltaSeconds;
    if (Elapsed < .75f) return;
    Elapsed = 0.f;
    Refresh();
}

void UOGUrgentReportWidget::Refresh()
{
    if (!Panel) return;
    auto* Game = GetGameInstance();
    auto* Core = Game ? Game->GetSubsystem<UOGGameCoreSubsystem>() : nullptr;
    auto* Session = Game ? Game->GetSubsystem<UOGGate12RulerSessionSubsystem>() : nullptr;
    auto* Store = Core ? Core->GetWorldStore() : nullptr;
    if (!Core || !Core->IsCoreReady() || !Store || !Store->IsOpen() || !Session || !Session->IsBoundToStoredRuler())
    {
        Panel->SetVisibility(ESlateVisibility::Collapsed);
        CurrentReport = FOGEntityId();
        CurrentOwner = FOGEntityId();
        bExpanded = false;
        return;
    }

    FString Error;
    TArray<FOGReportRecord> Reports;
    if (!Store->ListUnreadReportsByOwner(Session->BoundRulerId, FOGReportService::UrgentPriority, Reports, Error))
    {
        Panel->SetVisibility(ESlateVisibility::Collapsed);
        CurrentReport=FOGEntityId(); CurrentOwner=FOGEntityId(); bExpanded=false;
        return;
    }
    for (const FOGReportRecord& Report : Reports)
    {
        FOGReportPresentation View;
        const bool bSame = CurrentReport == Report.ReportId && CurrentOwner == Session->BoundRulerId;
        if (!FOGReportPresentation::Read(*Store, Session->BoundRulerId, Report, Core->GetCanonicalWorldTick(),
            bExpanded && bSame, View, Error) || !View.bUrgent) continue;
        bExpanded &= bSame;
        CurrentReport = Report.ReportId;
        CurrentOwner = Session->BoundRulerId;
        Summary->SetText(FText::FromString(View.Summary));
        Deadline->SetVisibility(View.DeadlineWorldTick >= 0 ? ESlateVisibility::HitTestInvisible : ESlateVisibility::Collapsed);
        if (View.DeadlineWorldTick >= 0)
            Deadline->SetText(FText::FromString(FString::Printf(TEXT("Reclaim by World tick %lld"),
                static_cast<long long>(View.DeadlineWorldTick))));
        ExpandLabel->SetText(FText::FromString(bExpanded ? TEXT("Close analysis") : TEXT("Analysis")));
        Analysis->SetVisibility(bExpanded ? ESlateVisibility::HitTestInvisible : ESlateVisibility::Collapsed);
        if (bExpanded)
            Analysis->SetText(FText::FromString(View.Analysis.IsEmpty() ? TEXT("No further information is known.") :
                FString::Join(View.Analysis, TEXT("\n"))));
        Panel->SetVisibility(ESlateVisibility::SelfHitTestInvisible);
        return;
    }
    CurrentReport = FOGEntityId();
    CurrentOwner = Session->BoundRulerId;
    bExpanded = false;
    Panel->SetVisibility(ESlateVisibility::Collapsed);
}

void UOGUrgentReportWidget::ToggleAnalysis()
{
    if (!CurrentReport.IsValid()) return;
    bExpanded = !bExpanded;
    Refresh();
}

void UOGUrgentReportWidget::Acknowledge()
{
    auto* Game = GetGameInstance();
    auto* Session = Game ? Game->GetSubsystem<UOGGate12RulerSessionSubsystem>() : nullptr;
    if (!Session || Session->BoundRulerId != CurrentOwner || !CurrentReport.IsValid()) return;
    FString Error;
    if (Session->AcknowledgeOwnedReport(CurrentReport, Error)) Refresh();
    else
    {
        Analysis->SetVisibility(ESlateVisibility::HitTestInvisible);
        Analysis->SetText(FText::FromString(Error));
    }
}
