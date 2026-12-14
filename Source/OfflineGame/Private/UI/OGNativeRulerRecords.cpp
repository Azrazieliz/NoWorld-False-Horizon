#include "UI/OGGate12NativeRulerWidget.h"

#include "Blueprint/WidgetTree.h"
#include "Components/ComboBoxString.h"
#include "Components/EditableTextBox.h"
#include "Components/VerticalBox.h"
#include "Components/VerticalBoxSlot.h"
#include "Components/Border.h"
#include "Components/HorizontalBox.h"
#include "Components/HorizontalBoxSlot.h"
#include "Engine/GameInstance.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "Runtime/OGGate12RulerSessionSubsystem.h"
#include "UI/OGNativeUiStyle.h"
#include "UI/OGReactiveUiSubsystem.h"
#include "UI/OGReportPresentation.h"
#include "GameFramework/PlayerController.h"
#include "World/OGStartingRegionPresentation.h"

namespace
{
const FLinearColor RecordGold(.78f,.68f,.47f,1.f),RecordMuted(.63f,.65f,.70f,1.f),RecordWarning(.9f,.63f,.44f,1.f);
const TCHAR* ReportStates[]={TEXT("All reports"),TEXT("Unread"),TEXT("Urgent"),TEXT("Read")};
const TCHAR* BeliefStates[]={TEXT("All knowledge states"),TEXT("Confirmed"),TEXT("Estimated"),TEXT("Rumor"),TEXT("Contradicted"),TEXT("Outdated")};
bool IsRecordsDetail(int32 Section) { return Section==0 || Section==1 || Section==3; }
bool HasHolding(FName State) { return State==TEXT("controlled") || State==TEXT("effective") || State==TEXT("displaced"); }
bool TextMatches(const FOGNativeRecordRow& Row,const FOGNativeRecordsQuery& Query)
{
    if (!Query.Category.IsNone() && Query.Category!=Row.Category) return false;
    const FString Search=Query.Search.TrimStartAndEnd();
    return Search.IsEmpty() || Row.Title.Contains(Search,ESearchCase::IgnoreCase) ||
        Row.Body.Contains(Search,ESearchCase::IgnoreCase) || Row.Subject.Contains(Search,ESearchCase::IgnoreCase) ||
        Row.Source.Contains(Search,ESearchCase::IgnoreCase) ||
        FOGNativeRecordsPresentation::CategoryTitle(Row.Category).Contains(Search,ESearchCase::IgnoreCase);
}
}

void UOGGate12NativeRulerWidget::ResetNativeRecordPage()
{
    NativeRecordsBefore=NativeRecordsNext=FOGWorldEventCursor(); NativeRecordsBack.Reset();
    NativeKnowledgeBefore=NativeKnowledgeNext=FOGKnowledgeFactCursor(); NativeKnowledgeBack.Reset();
    NativeRecordEntries.Reset(); NativeRecordReports.Reset(); NativeRecordsVisibleLimit=24;
    OpenNativeRecordKey.Reset(); OpenNativeSourceEvent=FOGEntityId(); NativeRecordsFeedback.Reset();
}
void UOGGate12NativeRulerWidget::ResetNativeRecords()
{
    ResetNativeRecordPage(); NativeRecordsRuler=FOGEntityId(); NativeRecordsQueries.Reset();
    NativeReportStatus=0; NativeRecordsSection=-1; NativeRecordFocusAction.Reset(); SourceRecordAction.Reset();
    if (auto* Rows=NativeRecordRows.Get()) Rows->ClearChildren();
    NativeRecordRows.Reset(); NativeRecordSearchWidget.Reset();
}
bool UOGGate12NativeRulerWidget::ReturnToSourceRecord(UOGGate12RulerSessionSubsystem& Session)
{
    if (SourceRecordAction.IsEmpty()) return false;
    const bool bLinked=Session.IsBoundToStoredRuler() && NativeRecordsRuler==Session.BoundRulerId &&
        IsRecordsDetail(NativeRecordsSection) &&
        ((Session.CurrentDestination==EOGRulerPrimaryDestination::Characters &&
          SourceRecordAction.StartsWith(TEXT("record-view/character/"))) ||
         (Session.CurrentDestination==EOGRulerPrimaryDestination::Territory &&
          SourceRecordAction.StartsWith(TEXT("record-view/territory/"))));
    if (!bLinked) { SourceRecordAction.Reset(); return false; }
    SavePageScroll();
    FString Error;
    NativeRecordFocusAction=MoveTemp(SourceRecordAction);
    SourceRecordAction.Reset();
    OpenIdentityIndex=INDEX_NONE; OpenIdentityStableId={}; InspectedManifestation={};
    ResetCharacterDevelopment();
    RecordsSection=NativeRecordsSection;
    PlayerActionContext=TEXT("records");
    if (!Session.Navigate(EOGRulerPrimaryDestination::Records,Error) || NativeRecordsRuler!=Session.BoundRulerId)
    {
        NativeRecordFocusAction.Reset();
        LastUiError=Error.IsEmpty()?TEXT("The original records could not be reopened."):Error;
    }
    else LastUiError.Reset();
    // Rows are re-read with current knowledge and control checks. Only the
    // filter, cursor and focus are remembered, never the prior row contents.
    BuildCurrentPage();
    return true;
}

void UOGGate12NativeRulerWidget::RestoreNativeRecordFocus()
{
    if (NativeRecordFocusAction.IsEmpty() || !NativeRecordRows.IsValid() || !WidgetTree) return;
    const auto* Player=GetOwningPlayer();
    const auto* Hud=Player?Cast<AOGWorldPresentationHud>(Player->GetHUD()):nullptr;
    if (Hud && Hud->HasPlayerHistory()) return;
    UOGGate12RulerActionButton* Found=nullptr;
    WidgetTree->ForEachWidget([&](UWidget* Widget)
    {
        auto* Button=Cast<UOGGate12RulerActionButton>(Widget);
        if (Button && Button->ActionId==NativeRecordFocusAction && Button->GetIsEnabled()) Found=Button;
    });
    if (Found) Found->SetKeyboardFocus();
    else if (auto* Search=NativeRecordSearchWidget.Get()) Search->SetKeyboardFocus();
    NativeRecordFocusAction.Reset();
}
void UOGGate12NativeRulerWidget::HandleNativeRecordSearch(const FText& Search)
{
    if (!IsRecordsDetail(RecordsSection)) return;
    auto& Query=NativeRecordsQueries.FindOrAdd(RecordsSection); if (Query.Search==Search.ToString()) return;
    Query.Search=Search.ToString(); ResetNativeRecordPage(); RebuildNativeRecordRows();
}
void UOGGate12NativeRulerWidget::HandleNativeRecordCategory(FString Selected,ESelectInfo::Type)
{
    if (!IsRecordsDetail(RecordsSection)) return;
    for (const auto& Pair:FOGNativeRecordsPresentation::Categories())
        if (Pair.Value==Selected)
        {
            auto& Query=NativeRecordsQueries.FindOrAdd(RecordsSection); if (Query.Category==Pair.Key) return;
            Query.Category=Pair.Key; ResetNativeRecordPage(); RebuildNativeRecordRows(); return;
        }
}
void UOGGate12NativeRulerWidget::HandleNativeRecordState(FString Selected,ESelectInfo::Type)
{
    if (RecordsSection==0)
        for (int32 I=0;I<UE_ARRAY_COUNT(ReportStates);++I)
            if (Selected==ReportStates[I] && NativeReportStatus!=I)
            { NativeReportStatus=I; ResetNativeRecordPage(); RebuildNativeRecordRows(); return; }
    if (RecordsSection==3)
        for (int32 I=0;I<UE_ARRAY_COUNT(BeliefStates);++I)
            if (Selected==BeliefStates[I])
            {
                auto& Query=NativeRecordsQueries.FindOrAdd(RecordsSection); if (Query.KnowledgeState==I) return;
                Query.KnowledgeState=I; ResetNativeRecordPage(); RebuildNativeRecordRows(); return;
            }
}

void UOGGate12NativeRulerWidget::BuildNativeRecords(UVerticalBox* Parent,UOGGate12RulerSessionSubsystem& Session)
{
    if (!Parent || !WidgetTree || !Session.IsBoundToStoredRuler() || !IsRecordsDetail(RecordsSection)) return;
    if (NativeRecordsRuler!=Session.BoundRulerId)
    { ResetNativeRecords(); NativeRecordsRuler=Session.BoundRulerId; }
    if (NativeRecordsSection!=RecordsSection)
    { ResetNativeRecordPage(); NativeRecordsSection=RecordsSection; }
    const auto& Query=NativeRecordsQueries.FindOrAdd(RecordsSection);
    AddMessage(Parent,RecordsSection==0?TEXT("Reports delivered to your Ruler."):
        RecordsSection==1?TEXT("Your known history, ordered from most recent to oldest."):
        TEXT("What your Ruler knows or believes. Confidence describes the belief, not certainty about the World."),17,RecordMuted);
    auto* Search=WidgetTree->ConstructWidget<UEditableTextBox>(); NativeRecordSearchWidget=Search;
    Search->SetHintText(FText::FromString(RecordsSection==0?TEXT("Search report summaries"):RecordsSection==1?
        TEXT("Search your Chronicle"):TEXT("Search known intelligence")));
    Search->SetText(FText::FromString(Query.Search)); FOGNativeUiStyle::StyleSearch(*Search);
    Search->OnTextChanged.AddDynamic(this,&ThisClass::HandleNativeRecordSearch); Parent->AddChildToVerticalBox(Search);
    auto* Category=WidgetTree->ConstructWidget<UComboBoxString>(); FString SelectedCategory;
    for (const auto& Pair:FOGNativeRecordsPresentation::Categories())
    { Category->AddOption(Pair.Value); if (Pair.Key==Query.Category) SelectedCategory=Pair.Value; }
    Category->SetSelectedOption(SelectedCategory); Category->OnSelectionChanged.AddDynamic(this,&ThisClass::HandleNativeRecordCategory);
    Parent->AddChildToVerticalBox(Category);
    if (RecordsSection!=1)
    {
        auto* State=WidgetTree->ConstructWidget<UComboBoxString>();
        if (RecordsSection==0)
        {
            for (const TCHAR* Label:ReportStates) State->AddOption(Label);
            State->SetSelectedOption(ReportStates[FMath::Clamp(NativeReportStatus,0,UE_ARRAY_COUNT(ReportStates)-1)]);
        }
        else
        {
            for (const TCHAR* Label:BeliefStates) State->AddOption(Label);
            State->SetSelectedOption(BeliefStates[FMath::Clamp(Query.KnowledgeState,0,UE_ARRAY_COUNT(BeliefStates)-1)]);
        }
        State->OnSelectionChanged.AddDynamic(this,&ThisClass::HandleNativeRecordState); Parent->AddChildToVerticalBox(State);
    }
    AddAction(Parent,TEXT("REFRESH RECORDS"),TEXT("record-view/refresh"));
    AddAction(Parent,TEXT("COMBAT HISTORY & REPLAY"),TEXT("record-view/combat-history"));
    AddAction(Parent,TEXT("CONCLUDED WORLDS"),TEXT("record-view/concluded-worlds"));
    auto* Rows=WidgetTree->ConstructWidget<UVerticalBox>(); Parent->AddChildToVerticalBox(Rows); NativeRecordRows=Rows;
    RebuildNativeRecordRows();
}

void UOGGate12NativeRulerWidget::RebuildNativeRecordRows()
{
    auto* Rows=NativeRecordRows.Get(); if (!Rows) return;
    Rows->ClearChildren(); NativeRecordEntries.Reset(); NativeRecordReports.Reset();
    auto* GI=GetGameInstance(); auto* Session=GI?GI->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
    auto* Core=GI?GI->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
    auto* Store=Core && Core->IsCoreReady()?Core->GetWorldStore():nullptr;
    if (!Store || !Session || !Session->IsBoundToStoredRuler() || Session->BoundRulerId!=NativeRecordsRuler ||
        Session->CurrentDestination!=EOGRulerPrimaryDestination::Records || !IsRecordsDetail(RecordsSection)) return;
    const int64 Tick=Core->GetCanonicalWorldTick(); FString Error;
    const auto& Query=NativeRecordsQueries.FindOrAdd(RecordsSection);
    if (!NativeRecordsFeedback.IsEmpty()) AddMessage(Rows,NativeRecordsFeedback,17,RecordGold);
    if (OpenNativeSourceEvent.IsValid())
    {
        FOGNativeRecordRow Source; bool Visible=false;
        if (FOGNativeRecordsPresentation::ReadEvent(*Store,Session->BoundRulerId,Tick,OpenNativeSourceEvent,Visible,Source,Error) && Visible)
        {
            AddMessage(Rows,TEXT("SOURCE EVENT"),21,RecordGold); AddMessage(Rows,Source.Title,20);
            if (!Source.Subject.IsEmpty()) AddMessage(Rows,Source.Subject,17,RecordMuted);
            if (!Source.Body.IsEmpty()) AddMessage(Rows,Source.Body,18);
            else AddMessage(Rows,TEXT("No further public detail is recorded for this event."),16,RecordMuted);
        }
        else
        {
            OpenNativeSourceEvent=FOGEntityId();
            AddMessage(Rows,TEXT("This source event is not available in your current known history."),17,RecordMuted);
            if (!Error.IsEmpty()) FOGNativeUiStyle::ActionFailure(TEXT("records"),Error);
        }
        AddAction(Rows,TEXT("CLOSE SOURCE EVENT"),TEXT("record-view/close-source"));
    }
    if (RecordsSection==0)
    {
        TArray<FOGReportRecord> Reports;
        if (!Store->ListReportsByOwner(Session->BoundRulerId,Reports,Error))
        { AddMessage(Rows,FOGNativeUiStyle::ActionFailure(TEXT("records"),Error).ToString(),17,RecordWarning); return; }
        Reports.Sort([Tick](const auto& A,const auto& B)
        {
            const bool ReadA=A.bAcknowledged && A.AcknowledgedWorldTick<=Tick,ReadB=B.bAcknowledged && B.AcknowledgedWorldTick<=Tick;
            if (ReadA!=ReadB) return !ReadA;
            if (A.Priority!=B.Priority) return A.Priority>B.Priority;
            return A.CreatedWorldTick!=B.CreatedWorldTick?A.CreatedWorldTick>B.CreatedWorldTick:A.ReportId.ToString()<B.ReportId.ToString();
        });
        int32 UnreadCount=0,UrgentCount=0;
        for (const auto& Report:Reports)
        {
            if (Report.OwnerEntityId!=Session->BoundRulerId || Report.CreatedWorldTick>Tick) continue;
            FOGReportPresentation View; FString Problem;
            if (!FOGReportPresentation::Read(*Store,Session->BoundRulerId,Report,Tick,false,View,Problem))
            { FOGNativeUiStyle::ActionFailure(TEXT("records"),Problem); continue; }
            const bool Read=Report.bAcknowledged && Report.AcknowledgedWorldTick<=Tick;
            if (!Read) ++UnreadCount;
            if (View.bUrgent && !Read) ++UrgentCount;
            if ((NativeReportStatus==1 && Read) || (NativeReportStatus==2 && (!View.bUrgent || Read)) || (NativeReportStatus==3 && !Read)) continue;
            FOGNativeRecordRow Row; Row.Key=Report.ReportId.ToString(); Row.EventId=Report.ReportId;
            Row.SourceEventId=Report.SourceWorldEventId; Row.WorldTick=Report.CreatedWorldTick;
            Row.Category=FOGNativeRecordsPresentation::Classify(FName(*(Report.Category.ToString()+TEXT("."))));
            Row.Title=View.Summary; Row.Source=View.bUrgent?(Read?TEXT("Urgent · Read"):TEXT("Urgent · Unread")):(Read?TEXT("Read"):TEXT("Unread"));
            if (View.bUrgent) Row.Importance=TEXT("critical");
            // Include only the report's authorized analysis when searching.
            // Never search its private payload or an unrelated subject.
            if (!Query.Search.TrimStartAndEnd().IsEmpty() && !TextMatches(Row,Query))
            {
                FOGReportPresentation Detail; FString DetailError;
                if (FOGReportPresentation::Read(*Store,Session->BoundRulerId,Report,Tick,true,Detail,DetailError))
                    Row.Body=FString::Join(Detail.Analysis,TEXT("\n"));
            }
            if (!TextMatches(Row,Query)) continue;
            NativeRecordReports.Add(Report.ReportId,Report); NativeRecordEntries.Add(MoveTemp(Row));
        }
        AddMessage(Rows,FString::Printf(TEXT("%d unread  |  %d urgent and unread"),UnreadCount,UrgentCount),18,
            UrgentCount>0?RecordWarning:RecordGold);
    }
    else if (RecordsSection==1)
    {
        if (!FOGNativeRecordsPresentation::ReadChroniclePage(*Store,Session->BoundRulerId,Tick,NativeRecordsBefore,Query,
            NativeRecordEntries,NativeRecordsNext,Error))
        { AddMessage(Rows,FOGNativeUiStyle::ActionFailure(TEXT("records"),Error).ToString(),17,RecordWarning); return; }
    }
    else if (!FOGNativeRecordsPresentation::ReadIntelligencePage(*Store,Session->BoundRulerId,Tick,NativeKnowledgeBefore,Query,
        NativeRecordEntries,NativeKnowledgeNext,Error))
    { AddMessage(Rows,FOGNativeUiStyle::ActionFailure(TEXT("records"),Error).ToString(),17,RecordWarning); return; }

    if (NativeRecordEntries.IsEmpty()) AddMessage(Rows,RecordsSection==1 && NativeRecordsNext.EventId.IsValid()?
        TEXT("No matching events in this part of your history. Continue to search older events."):
        RecordsSection==3 && NativeKnowledgeNext.IsValid()?
        TEXT("No matching knowledge in this part of your records. Continue to search older knowledge."):
        Query.Search.IsEmpty() && Query.Category.IsNone()?TEXT("No records are available in this view."):TEXT("No records match these filters."),17,RecordMuted);
    const int32 Count=FMath::Min(NativeRecordsVisibleLimit,NativeRecordEntries.Num());
    for (int32 I=0;I<Count;++I)
    {
        auto& Entry=NativeRecordEntries[I]; const bool Expanded=OpenNativeRecordKey==Entry.Key;
        if (RecordsSection==1 && (I==0 || Entry.WorldTick!=NativeRecordEntries[I-1].WorldTick))
        {
            // Different realities do not share an assumed calendar. Only actual saved
            // chronological ordering is asserted, and co-occurring events share a group.
            AddMessage(Rows,I==0&&!NativeRecordsBefore.EventId.IsValid()?TEXT("Most recent recorded moment"):
                TEXT("Earlier recorded moment"),15,RecordMuted);
        }
        auto* Card=WidgetTree->ConstructWidget<UVerticalBox>();
        auto* Frame=WidgetTree->ConstructWidget<UHorizontalBox>();
        auto* Marker=WidgetTree->ConstructWidget<UBorder>();
        Marker->SetBrushColor(Entry.Importance==TEXT("critical")?RecordWarning:RecordGold);
        Frame->AddChildToHorizontalBox(Marker)->SetPadding(FMargin(0,5,8,5));
        Marker->SetPadding(FMargin(2,0));
        auto* Interior=Frame->AddChildToHorizontalBox(Card);
        Interior->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
        Interior->SetPadding(FMargin(7,4,8,8));
        Rows->AddChildToVerticalBox(FOGNativeUiStyle::Surface(*WidgetTree,Frame,EOGNativeSurface::Panel,Expanded))->SetPadding(FMargin(0,3,0,7));
        AddMessage(Card,FOGNativeRecordsPresentation::CategoryTitle(Entry.Category),15,RecordMuted);
        AddMessage(Card,Entry.Title,21,Entry.Importance==TEXT("critical")?RecordWarning:RecordGold);
        if (!Entry.Subject.IsEmpty()) AddMessage(Card,Entry.Subject,17,RecordMuted);
        if (RecordsSection==3)
        {
            AddMessage(Card,FOGReportPresentation::KnowledgeStateLabel(Entry.KnowledgeState)+TEXT(" · Confidence ")+
                FText::AsNumber(Entry.ConfidenceBps/100.0).ToString()+TEXT("%"),17,RecordMuted);
            if (!Entry.Body.IsEmpty()) AddMessage(Card,Entry.Body,18);
            if (Expanded) AddMessage(Card,TEXT("Source · ")+Entry.Source,17,RecordMuted);
        }
        else if (RecordsSection==0) AddMessage(Card,Entry.Source,17,RecordMuted);
        else if (!Entry.Body.IsEmpty()) AddMessage(Card,Entry.Body,18);
        AddAction(Card,Expanded?TEXT("CLOSE DETAILS"):TEXT("DETAILS"),TEXT("record-view/details/")+Entry.Key);
        if (!Expanded) continue;
        if (RecordsSection==0)
        {
            const auto* Report=NativeRecordReports.Find(Entry.EventId); if (!Report) continue;
            FOGReportPresentation Detail;
            if (!FOGReportPresentation::Read(*Store,Session->BoundRulerId,*Report,Tick,true,Detail,Error))
            { AddMessage(Card,FOGNativeUiStyle::ActionFailure(TEXT("records"),Error).ToString(),17,RecordWarning); continue; }
            for (const auto& Line:Detail.Analysis) AddMessage(Card,Line,17);
            if (Detail.Analysis.IsEmpty()) AddMessage(Card,TEXT("No further information is known."),16,RecordMuted);
            if (Detail.DeadlineWorldTick>=Tick)
                AddMessage(Card,TEXT("A reclamation window remains open for this holding. Review its current control in Territory."),17,RecordWarning);
            if (!Report->bAcknowledged || Report->AcknowledgedWorldTick>Tick)
                AddAction(Card,TEXT("MARK AS READ"),TEXT("record-view/ack/")+Entry.EventId.ToString(),!bNativeRecordCommandBusy);
            if (Entry.SourceEventId.IsValid())
            {
                bool Visible=false; FOGNativeRecordRow Source;
                if (FOGNativeRecordsPresentation::ReadEvent(*Store,Session->BoundRulerId,Tick,Entry.SourceEventId,Visible,Source,Error) && Visible)
                { Entry.bHasAccessibleSource=true; Entry.SubjectId=Source.SubjectId; }
            }
        }
        else if (RecordsSection==1 && Entry.Body.IsEmpty()) AddMessage(Card,TEXT("No further public detail is recorded for this event."),16,RecordMuted);
        if (Entry.bHasAccessibleSource && Entry.SourceEventId.IsValid())
            AddAction(Card,TEXT("VIEW SOURCE EVENT"),TEXT("record-view/source/")+Entry.SourceEventId.ToString());
        for (const auto& Identity:Session->OwnedRoster)
            if (Identity.Manifestations.ContainsByPredicate([&](const auto& M){return M.ManifestationId==Entry.SubjectId;}))
            { AddAction(Card,TEXT("OPEN CHARACTER"),TEXT("record-view/character/")+Entry.SubjectId.ToString()); break; }
        for (const auto& Holding:Session->TerritoryProjection.Territories)
            if (HasHolding(Holding.ControlState) && (Holding.TerritoryId==Entry.SubjectId || Holding.RootLocationId==Entry.SubjectId))
            { AddAction(Card,TEXT("OPEN TERRITORY"),TEXT("record-view/territory/")+Holding.TerritoryId.ToString()); break; }
    }
    if (RecordsSection==1)
    {
        if (!NativeRecordsBack.IsEmpty()) AddAction(Rows,TEXT("NEWER HISTORY"),TEXT("record-view/newer"));
        if (NativeRecordsNext.EventId.IsValid()) AddAction(Rows,NativeRecordEntries.IsEmpty()?TEXT("CONTINUE SEARCHING OLDER HISTORY"):
            TEXT("OLDER HISTORY"),TEXT("record-view/older"));
        if (NativeRecordsBefore.EventId.IsValid()) AddAction(Rows,TEXT("MOST RECENT HISTORY"),TEXT("record-view/latest"));
    }
    else if (RecordsSection==3)
    {
        if (!NativeKnowledgeBack.IsEmpty()) AddAction(Rows,TEXT("NEWER KNOWLEDGE"),TEXT("record-view/newer"));
        if (NativeKnowledgeNext.IsValid()) AddAction(Rows,NativeRecordEntries.IsEmpty()?TEXT("CONTINUE SEARCHING OLDER KNOWLEDGE"):
            TEXT("OLDER KNOWLEDGE"),TEXT("record-view/older"));
        if (NativeKnowledgeBefore.IsValid()) AddAction(Rows,TEXT("MOST RECENT KNOWLEDGE"),TEXT("record-view/latest"));
    }
    else if (Count<NativeRecordEntries.Num()) AddAction(Rows,TEXT("SHOW MORE RECORDS"),TEXT("record-view/more"));
    if (auto* Theme=UOGReactiveUiSubsystem::Find(this)) Theme->TrackTree(this);
}

void UOGGate12NativeRulerWidget::HandleNativeRecordAction(const FString& Action,UOGGate12RulerSessionSubsystem& Session)
{
    if (bNativeRecordCommandBusy || !Session.IsBoundToStoredRuler() || NativeRecordsRuler!=Session.BoundRulerId ||
        Session.CurrentDestination!=EOGRulerPrimaryDestination::Records || !IsRecordsDetail(RecordsSection)) return;
    const auto BoundRuler=Session.BoundRulerId;
    NativeRecordsFeedback.Reset(); NativeRecordFocusAction=Action;
    if (Action==TEXT("record-view/combat-history") || Action==TEXT("record-view/concluded-worlds"))
    {
        auto* Player=GetOwningPlayer();
        auto* Hud=Player?Cast<AOGWorldPresentationHud>(Player->GetHUD()):nullptr;
        if (!Hud || !Hud->OpenPlayerHistory(Action==TEXT("record-view/combat-history")))
        {
            NativeRecordsFeedback=TEXT("This history could not be opened. Refresh Records and try again.");
            RebuildNativeRecordRows();
        }
        return;
    }
    if (Action==TEXT("record-view/refresh") || Action==TEXT("record-view/latest")) ResetNativeRecordPage();
    else if (Action==TEXT("record-view/older") && RecordsSection==1 && NativeRecordsNext.EventId.IsValid())
    { NativeRecordsBack.Add(NativeRecordsBefore); NativeRecordsBefore=NativeRecordsNext; OpenNativeRecordKey.Reset(); OpenNativeSourceEvent=FOGEntityId(); }
    else if (Action==TEXT("record-view/newer") && RecordsSection==1 && !NativeRecordsBack.IsEmpty())
    {
        NativeRecordsBefore=NativeRecordsBack.Last(); NativeRecordsBack.RemoveAt(NativeRecordsBack.Num()-1);
        OpenNativeRecordKey.Reset(); OpenNativeSourceEvent=FOGEntityId();
    }
    else if (Action==TEXT("record-view/older") && RecordsSection==3 && NativeKnowledgeNext.IsValid())
    {
        NativeKnowledgeBack.Add(NativeKnowledgeBefore); NativeKnowledgeBefore=NativeKnowledgeNext;
        OpenNativeRecordKey.Reset(); OpenNativeSourceEvent=FOGEntityId();
    }
    else if (Action==TEXT("record-view/newer") && RecordsSection==3 && !NativeKnowledgeBack.IsEmpty())
    {
        NativeKnowledgeBefore=NativeKnowledgeBack.Last(); NativeKnowledgeBack.RemoveAt(NativeKnowledgeBack.Num()-1);
        OpenNativeRecordKey.Reset(); OpenNativeSourceEvent=FOGEntityId();
    }
    else if (Action==TEXT("record-view/more") && NativeRecordsVisibleLimit<=MAX_int32-24) NativeRecordsVisibleLimit+=24;
    else if (Action==TEXT("record-view/close-source")) OpenNativeSourceEvent=FOGEntityId();
    else if (Action.StartsWith(TEXT("record-view/details/")))
    {
        const FString Key=Action.Mid(FString(TEXT("record-view/details/")).Len());
        if (!NativeRecordEntries.ContainsByPredicate([&](const auto& Row){return Row.Key==Key;})) return;
        OpenNativeRecordKey=OpenNativeRecordKey==Key?FString():Key;
    }
    else
    {
        int32 LastSlash=INDEX_NONE; Action.FindLastChar(TEXT('/'),LastSlash); FGuid Guid;
        if (LastSlash==INDEX_NONE || !FGuid::Parse(Action.Mid(LastSlash+1),Guid) || !Guid.IsValid()) return;
        const FOGEntityId Id(Guid); FString Error;
        if (Action.StartsWith(TEXT("record-view/source/")))
        {
            if (!NativeRecordEntries.ContainsByPredicate([&](const auto& Row){return Row.SourceEventId==Id && Row.bHasAccessibleSource;})) return;
            OpenNativeSourceEvent=Id;
        }
        else if (Action.StartsWith(TEXT("record-view/ack/")) && RecordsSection==0)
        {
            if (!NativeRecordReports.Contains(Id)) return;
            auto* OriginalCore=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
            const auto* OriginalStore=OriginalCore?OriginalCore->GetWorldStore():nullptr;
            bool Applied=false;
            { TGuardValue<bool> Busy(bNativeRecordCommandBusy,true); Applied=Session.AcknowledgeOwnedReport(Id,Error); }
            if (!IsValid(OriginalCore) || OriginalCore->GetWorldStore()!=OriginalStore ||
                !Session.IsBoundToStoredRuler() || Session.BoundRulerId!=BoundRuler || NativeRecordsRuler!=BoundRuler ||
                Session.CurrentDestination!=EOGRulerPrimaryDestination::Records || RecordsSection!=0) return;
            if (!Applied)
            {
                // The existing session may report a projection-refresh error
                // after the acknowledgement committed. Read its saved state
                // before telling the player that the action failed.
                bool Found=false; FOGReportRecord Saved; FString VerifyError;
                Applied=OriginalStore && OriginalCore->IsCoreReady() &&
                    OriginalStore->TryReadReport(Id,Found,Saved,VerifyError) && Found &&
                    Saved.OwnerEntityId==BoundRuler && Saved.bAcknowledged && Saved.CreatedWorldTick>=0 &&
                    Saved.AcknowledgedWorldTick>=Saved.CreatedWorldTick && Saved.AcknowledgedWorldTick<=OriginalCore->GetCanonicalWorldTick();
                if (Applied && !Error.IsEmpty()) FOGNativeUiStyle::ActionFailure(TEXT("records"),Error);
            }
            NativeRecordsFeedback=Applied?TEXT("Report marked as read."):FOGNativeUiStyle::ActionFailure(TEXT("records"),Error).ToString();
        }
        else if (Action.StartsWith(TEXT("record-view/character/")))
        {
            if (!NativeRecordEntries.ContainsByPredicate([&](const auto& Row){return Row.SubjectId==Id;})) return;
            const int32 Index=Session.OwnedRoster.IndexOfByPredicate([&](const auto& Identity)
                {return Identity.Manifestations.ContainsByPredicate([&](const auto& M){return M.ManifestationId==Id;});});
            if (Index==INDEX_NONE) return;
            const auto Identity=Session.OwnedRoster[Index].IdentityId;
            // Opening a record is inspection, not permission to change
            // control of the World or rewrite the last-used copy.
            if (!Session.Navigate(EOGRulerPrimaryDestination::Characters,Error))
            { LastUiError=Error; BuildCurrentPage(); return; }
            else
            {
                if (!Session.IsBoundToStoredRuler() || Session.BoundRulerId!=BoundRuler ||
                    Session.CurrentDestination!=EOGRulerPrimaryDestination::Characters) return;
                OpenIdentityIndex=Session.OwnedRoster.IndexOfByPredicate([&](const auto& Value)
                { return Value.IdentityId==Identity && Value.Manifestations.ContainsByPredicate([&](const auto& Copy){return Copy.ManifestationId==Id;}); });
                SourceRecordAction=Action;
                if (OpenIdentityIndex==INDEX_NONE)
                {
                    NativeRecordsFeedback=TEXT("This Manifestation is no longer available. The record remains in your history.");
                    ReturnToSourceRecord(Session); return;
                }
                OpenIdentityStableId=Identity; InspectedManifestation=Id; CharacterSection=0;
                bTurnFormationOpen=false; bInventoryOpen=false; LoadSelectedPresentationPreference(&Session,Error);
                NativeRecordFocusAction.Reset(); BuildCurrentPage(); return;
            }
        }
        else if (Action.StartsWith(TEXT("record-view/territory/")))
        {
            const auto* Holding=Session.TerritoryProjection.Territories.FindByPredicate([&](const auto& H)
                {return H.TerritoryId==Id && HasHolding(H.ControlState);});
            if (!Holding || !NativeRecordEntries.ContainsByPredicate([&](const auto& Row)
                {return Row.SubjectId==Id || Row.SubjectId==Holding->RootLocationId;})) return;
            if (!Session.Navigate(EOGRulerPrimaryDestination::Territory,Error))
            { LastUiError=Error; BuildCurrentPage(); return; }
            else
            {
                if (!Session.IsBoundToStoredRuler() || Session.BoundRulerId!=BoundRuler ||
                    Session.CurrentDestination!=EOGRulerPrimaryDestination::Territory) return;
                SourceRecordAction=Action;
                const auto* Current=Session.TerritoryProjection.Territories.FindByPredicate([&](const auto& H)
                    { return H.TerritoryId==Id && HasHolding(H.ControlState); });
                if (!Current)
                {
                    NativeRecordsFeedback=TEXT("This holding is no longer under your control.");
                    ReturnToSourceRecord(Session); return;
                }
                if (TerritoryStrategyRuler!=Session.BoundRulerId) ResetTerritoryStrategy();
                TerritoryStrategyRuler=Session.BoundRulerId; SelectedTerritoryId=Id; TerritorySection=0;
                AtlasSite=Current->RootLocationId; AtlasPage=0; AtlasTrail.Reset(); bAtlasTrail=false; AtlasSearch.Reset();
                ClearTerritoryStrategyReview(); SelectedDomainCore=SelectedDomainTarget=FOGEntityId();
                bInventoryOpen=false; NativeRecordFocusAction.Reset(); BuildCurrentPage(); return;
            }
        }
        else return;
    }
    RebuildNativeRecordRows();
}
