#include "UI/OGGate12NativeRulerWidget.h"

#include "Blueprint/WidgetTree.h"
#include "Components/Border.h"
#include "Components/ComboBoxString.h"
#include "Components/EditableTextBox.h"
#include "Components/Overlay.h"
#include "Components/OverlaySlot.h"
#include "Components/VerticalBox.h"
#include "Components/VerticalBoxSlot.h"
#include "Engine/GameInstance.h"
#include "Narrative/OGNarrativeSessionSubsystem.h"
#include "Runtime/OGGate12RulerSessionSubsystem.h"
#include "UI/OGGate12GothicChromeWidget.h"
#include "UI/OGUiViewModelService.h"
#include "UI/OGNativeRecordsPresentation.h"
#include "UI/OGNativeUiStyle.h"
#include "UI/OGReactiveUiSubsystem.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "UI/OGReportPresentation.h"

namespace
{
const FLinearColor JournalSilver(.82f, .79f, .89f, 1.f);
const FLinearColor JournalMuted(.57f, .56f, .63f, 1.f);
const FLinearColor JournalGold(.76f, .65f, .46f, 1.f);
const FLinearColor JournalWarning(.88f, .58f, .43f, 1.f);
const TCHAR* QuestPhase(EOGNarrativeJournalState State)
{
    using E=EOGNarrativeJournalState;
    switch (State)
    {
    case E::Available: return TEXT("AVAILABLE");
    case E::Reviewed: return TEXT("OFFER REMEMBERED");
    case E::Active: return TEXT("IN PROGRESS");
    case E::Closing: return TEXT("OUTCOME PENDING");
    case E::Completed: return TEXT("COMPLETED");
    case E::Failed: return TEXT("FAILED");
    case E::Missed: return TEXT("OFFER MISSED");
    case E::Abandoned: return TEXT("ABANDONED");
    case E::WorldResolved: return TEXT("RESOLVED IN THE WORLD");
    case E::EditionUnavailable: return TEXT("SAVED EDITION UNAVAILABLE");
    }
    return TEXT("UNAVAILABLE");
}

FString JournalObjectiveText(const FOGNarrativeJournalObjective& Objective)
{
    return FString::Printf(TEXT("%s%s   %d / %d"),Objective.bOptional?TEXT("Optional · "):TEXT(""),
        *Objective.Text,Objective.Recorded,Objective.Required);
}
const TCHAR* AllCodexCategories = TEXT("All categories");
}

void UOGGate12NativeRulerWidget::ClearNarrativeReview()
{
    QuestConfirmationKey.Reset();
    PendingNarrativePreview = FOGNarrativePreview();
    PendingNarrativeRequestId = FOGEntityId();
    if (UOGNarrativeSessionSubsystem* Narrative = GetGameInstance()
        ? GetGameInstance()->GetSubsystem<UOGNarrativeSessionSubsystem>() : nullptr) Narrative->ClearReview();
}

void UOGGate12NativeRulerWidget::ResetNarrativePage()
{
    ClearNarrativeReview();
    if (UOGNarrativeSessionSubsystem* Narrative = GetGameInstance()
        ? GetGameInstance()->GetSubsystem<UOGNarrativeSessionSubsystem>() : nullptr) Narrative->CloseSubject();
    VisibleQuestActions.Reset(); QuestJournalPage=0; bQuestArchive=false;
    bNarrativeJournalOpen = false;
    bNarrativeCodexOpen = false;
    NarrativeCodexSearch.Reset();
    NarrativeCodexCategory = NAME_None;
    NarrativeCodexRows.Reset(); CodexRulerId={}; ExpandedCodexEntry={}; VisibleCodexEntries.Reset(); CodexPage=0;
    NarrativeMemoryBefore = FOGWorldEventCursor();
    NarrativeMemoryNext = FOGWorldEventCursor();
    OpenNarrativeQuestId = FOGContentId();
    OpenNarrativeDialogueId = FOGContentId();
    NarrativePageRulerId = FOGEntityId();
    NarrativeFeedback.Reset();
}

void UOGGate12NativeRulerWidget::BuildNarrativeJournal()
{
    VisibleQuestActions.Reset();
    if (!Content || !WidgetTree) return;
    UOGNarrativeSessionSubsystem* Narrative = GetGameInstance()
        ? GetGameInstance()->GetSubsystem<UOGNarrativeSessionSubsystem>() : nullptr;
    AddAction(Content, TEXT("BACK TO RECORDS"), TEXT("narrative/close"));
    if (!Narrative) { AddMessage(Content, TEXT("The journal is unavailable."), 18, JournalMuted); return; }
    const auto* Ruler=GetGameInstance()->GetSubsystem<UOGGate12RulerSessionSubsystem>();
    if (!Ruler || !Ruler->IsBoundToStoredRuler())
    {
        ResetNarrativePage(); AddMessage(Content,TEXT("Choose a Ruler to read this journal."),18,JournalMuted); return;
    }
    if (NarrativePageRulerId.IsValid() && NarrativePageRulerId!=Ruler->BoundRulerId)
    {
        ResetNarrativePage(); bNarrativeJournalOpen=true;
    }
    NarrativePageRulerId=Ruler->BoundRulerId;
    UOverlay* Layers = WidgetTree->ConstructWidget<UOverlay>();
    UBorder* Surface = WidgetTree->ConstructWidget<UBorder>();
    Surface->SetBrushColor(FLinearColor(.010f, .008f, .018f, .97f));
    Surface->SetPadding(FMargin(16.f, 22.f));
    UVerticalBox* Body = WidgetTree->ConstructWidget<UVerticalBox>();
    Surface->AddChild(Body);
    UOverlaySlot* SurfaceSlot = Layers->AddChildToOverlay(Surface);
    SurfaceSlot->SetHorizontalAlignment(HAlign_Fill);
    SurfaceSlot->SetVerticalAlignment(VAlign_Fill);
    UOGGate12GothicChromeWidget* Chrome = WidgetTree->ConstructWidget<UOGGate12GothicChromeWidget>();
    Chrome->Configure(JournalSilver, INDEX_NONE, false);
    Chrome->SetVisibility(ESlateVisibility::HitTestInvisible);
    UOverlaySlot* ChromeSlot = Layers->AddChildToOverlay(Chrome);
    ChromeSlot->SetHorizontalAlignment(HAlign_Fill);
    ChromeSlot->SetVerticalAlignment(VAlign_Fill);
    Content->AddChildToVerticalBox(Layers)->SetPadding(FMargin(4.f, 8.f));
    if (bNarrativeCodexOpen)
    {
        AddAction(Body, TEXT("BACK TO JOURNAL"), TEXT("narrative/list"));
        AddMessage(Body, TEXT("CODEX"), 30, JournalSilver);
        BuildNarrativeCodex(Body);
        return;
    }
    AddMessage(Body, TEXT("JOURNAL"), 30, JournalSilver);
    if (!NarrativeFeedback.IsEmpty()) AddMessage(Body, NarrativeFeedback, 18, JournalGold);

    if (!PendingNarrativePreview.ConfirmationToken.IsEmpty())
    {
        AddMessage(Body,PendingNarrativePreview.DisplayName,24,JournalGold);
        if (!PendingNarrativePreview.ReviewedAction.IsEmpty())
            AddMessage(Body,PendingNarrativePreview.ReviewedAction,20,JournalSilver);
        for (const auto& Change:PendingNarrativePreview.ReviewedProgress)
            AddMessage(Body,Change,18,JournalSilver);
        for (const FOGNarrativeResourcePreview& Resource : PendingNarrativePreview.Resources)
            AddMessage(Body, FString::Printf(TEXT("%s  /  owned %s  /  cost %s  /  reward %s  /  after %s"),
                *Resource.DisplayName, *FText::AsNumber(Resource.BalanceBefore).ToString(),
                *FText::AsNumber(Resource.Cost).ToString(), *FText::AsNumber(Resource.Reward).ToString(),
                *FText::AsNumber(Resource.BalanceAfter).ToString()), 17, JournalSilver);
        for (const FString& Missing : PendingNarrativePreview.MissingRequirements)
            AddMessage(Body, Missing, 17, JournalWarning);
        if (PendingNarrativePreview.bCanApply && PendingNarrativeRequestId.IsValid())
        {
            const bool Leaving=OpenNarrativeQuestId.IsValid() && PendingNarrativePreview.Quest.bAbandoned;
            AddMessage(Body,Leaving?TEXT("Abandoning closes this quest. You cannot accept it again."):
                TEXT("Confirm to save this decision and its consequences."),16,Leaving?JournalWarning:JournalMuted);
            QuestConfirmationKey=TEXT("narrative/confirm/")+PendingNarrativeRequestId.ToString();
            AddAction(Body,Leaving?TEXT("CONFIRM ABANDONMENT"):TEXT("CONFIRM CHOICE"),QuestConfirmationKey);
        }
        AddAction(Body, TEXT("CANCEL"), TEXT("narrative/cancel"));
        return;
    }

    FString Error;
    if (OpenNarrativeDialogueId.IsValid())
    {
        AddAction(Body, TEXT("BACK TO JOURNAL"), TEXT("narrative/list"));
        FOGNarrativeConversationView Conversation;
        if (!Narrative->ReadConversation(OpenNarrativeDialogueId, Conversation, Error))
        {
            AddMessage(Body, Error.IsEmpty() ? TEXT("This conversation is currently unavailable.") : Error, 18, JournalMuted);
            return;
        }
        if (!Conversation.State.bExists)
        {
            FOGNarrativePreview Start;
            if (Narrative->ReviewDialogue(OpenNarrativeDialogueId, FOGContentId(), Start, Error) && Start.bCanApply)
            {
                AddMessage(Body, Start.DisplayName, 24, JournalGold);
                AddAction(Body, TEXT("BEGIN CONVERSATION"), TEXT("narrative/start"));
            }
            else AddMessage(Body, Error.IsEmpty() ? TEXT("This conversation is currently unavailable.") : Error, 18, JournalMuted);
            return;
        }
        AddMessage(Body, Conversation.DisplayName, 24, JournalGold);
        AddMessage(Body, Conversation.Text, 21, JournalSilver);
        for (const FOGNarrativeChoiceView& Choice : Conversation.Choices)
        {
            AddAction(Body, Choice.Text, TEXT("narrative/choice/") + Choice.ChoiceId.ToString(), Choice.bEligible);
            if (!Choice.bEligible)
                for (const FString& Requirement : Choice.MissingRequirements) AddMessage(Body, Requirement, 15, JournalMuted);
        }
        if (Conversation.State.bCompleted) AddMessage(Body, TEXT("Conversation complete."), 16, JournalMuted);
        return;
    }

    TArray<FOGNarrativeJournalEntry> Quests;
    const bool bJournalAvailable=Narrative->ReadJournal(Quests,Error,OpenNarrativeQuestId);
    if (!bJournalAvailable)
        AddMessage(Body,TEXT("The quest journal is unavailable. Reopen it to try again."),18,JournalWarning);
    if (OpenNarrativeQuestId.IsValid())
    {
        AddAction(Body, TEXT("BACK TO JOURNAL"), TEXT("narrative/list"));
        if (!bJournalAvailable) return;
        const auto* Quest=Quests.FindByPredicate(
            [this](const FOGNarrativeJournalEntry& Q) { return Q.QuestId==OpenNarrativeQuestId; });
        if (!Quest) { AddMessage(Body,TEXT("This opportunity is no longer available here."),18,JournalMuted); return; }
        AddMessage(Body,Quest->Title,26,JournalGold);
        AddMessage(Body,QuestPhase(Quest->State),17,JournalMuted);
        if (!Quest->Result.IsEmpty()) AddMessage(Body,Quest->Result,20,JournalSilver);
        if (!Quest->Description.IsEmpty()) AddMessage(Body,Quest->Description,19,JournalSilver);
        if (Quest->State==EOGNarrativeJournalState::Reviewed)
            AddMessage(Body,TEXT("You reviewed this offer but did not accept it. It is not available here right now."),17,JournalMuted);
        if (Quest->State==EOGNarrativeJournalState::EditionUnavailable)
            AddMessage(Body,TEXT("The saved version of this quest is unavailable. Your history is unchanged."),17,JournalMuted);
        if (Quest->State==EOGNarrativeJournalState::Closing)
            AddMessage(Body,TEXT("The situation has changed. Its outcome is still being recorded."),17,JournalMuted);
        if (!Quest->GuidanceText.IsEmpty())
            AddMessage(Body,(Quest->bKnownLocation?FString(TEXT("Known location: ")):FString(TEXT("Clue: ")))+
                Quest->GuidanceText,18,JournalSilver);
        const bool Active=Quest->State==EOGNarrativeJournalState::Active;
        if (Quest->bSubjectHere) AddMessage(Body,TEXT("You are speaking with this quest’s contact."),16,JournalSilver);
        else if (Quest->bReturnToContact) AddMessage(Body,TEXT("Return to the contact to review completion."),16,JournalMuted);
        for (const auto& Objective:Quest->Objectives)
        {
            const bool Done=Objective.Recorded>=Objective.Required;
            AddMessage(Body,JournalObjectiveText(Objective),19,Done?JournalGold:JournalSilver);
        }
        if (Quest->bAutomaticProgress)
            AddMessage(Body,TEXT("Progress is recorded as events unfold."),16,JournalMuted);
        for (const auto& Option:Quest->Actions)
        {
            if (Option.Kind==EOGNarrativeCommand::AbandonQuest) continue;
            const FString Handle=TEXT("narrative/review/")+FOGEntityId::NewId().ToString();
            VisibleQuestActions.Add(Handle,Option);
            AddAction(Body,TEXT("Review · ")+Option.Text,Handle);
        }
        if (Active)
        {
            const FString Tracking=Quest->bTracked?TEXT("narrative/untrack/"):TEXT("narrative/track/");
            AddAction(Body,Quest->bTracked?TEXT("STOP TRACKING"):TEXT("TRACK QUEST"),
                Tracking+NarrativePageRulerId.ToString()+TEXT("|")+Quest->QuestId.ToString());
            AddAction(Body,TEXT("RETURN TO WORLD"),TEXT("world"));
            for (const auto& Option:Quest->Actions)
            {
                if (Option.Kind!=EOGNarrativeCommand::AbandonQuest) continue;
                const FString Handle=TEXT("narrative/review/")+FOGEntityId::NewId().ToString();
                VisibleQuestActions.Add(Handle,Option);
                AddAction(Body,TEXT("Review · ")+Option.Text,Handle);
            }
        }
        return;
    }

    AddAction(Body,TEXT("OPEN CODEX"),TEXT("narrative/codex"));
    if (bJournalAvailable)
    {
        if (const auto* Tracked=Quests.FindByPredicate([](const auto& Row){return Row.bTracked;}))
        {
            AddMessage(Body,TEXT("TRACKED QUEST"),19,JournalGold);
            AddAction(Body,Tracked->Title,TEXT("narrative/quest/")+Tracked->QuestId.ToString());
            const auto* Next=Tracked->Objectives.FindByPredicate([](const auto& O){return !O.bOptional && O.Recorded<O.Required;});
            if (!Next) Next=Tracked->Objectives.FindByPredicate([](const auto& O){return O.Recorded<O.Required;});
            if (Next) AddMessage(Body,JournalObjectiveText(*Next),17,JournalSilver);
            if (Tracked->bSubjectHere) AddMessage(Body,TEXT("You are speaking with this quest’s contact."),16,JournalSilver);
            else if (Tracked->bReturnToContact) AddMessage(Body,TEXT("Return to the contact."),16,JournalMuted);
            else if (!Tracked->GuidanceText.IsEmpty()) AddMessage(Body,Tracked->GuidanceText,16,JournalSilver);
        }
        if (Narrative->HasOpenSubject())
        {
            TArray<FOGNarrativeDialogueMenuEntry> Dialogues;
            if (!Narrative->ReadSubjectDialogues(Dialogues,Error)) AddMessage(Body,TEXT("Conversation is unavailable here."),18,JournalWarning);
            for (const auto& Dialogue:Dialogues)
                AddAction(Body,Dialogue.DisplayName,TEXT("narrative/dialogue/")+Dialogue.DialogueId.ToString());
        }
        if (Quests.IsEmpty()) AddMessage(Body,TEXT("No quest offers or records are known here."),19,JournalMuted);
        TArray<const FOGNarrativeJournalEntry*> Current,Closed;
        for (const auto& Quest:Quests)
        {
            if (Quest.bTracked) continue;
            if (Quest.State==EOGNarrativeJournalState::Active || Quest.State==EOGNarrativeJournalState::Closing) Current.Add(&Quest);
            else if (Quest.State!=EOGNarrativeJournalState::Available && Quest.State!=EOGNarrativeJournalState::Reviewed)
                Closed.Add(&Quest);
        }
        for (auto Phase:{EOGNarrativeJournalState::Available,EOGNarrativeJournalState::Reviewed})
            for (const auto& Quest:Quests) if (Quest.State==Phase) Current.Add(&Quest);
        if (Closed.IsEmpty()) bQuestArchive=false;
        if (!Closed.IsEmpty())
            AddAction(Body,bQuestArchive?TEXT("CURRENT QUESTS"):TEXT("PAST QUESTS"),TEXT("narrative/quests/toggle"));
        const auto& Rows=bQuestArchive?Closed:Current;
        if (!Rows.IsEmpty())
        {
            constexpr int32 PageSize=12;
            QuestJournalPage=FMath::Clamp(QuestJournalPage,0,(Rows.Num()-1)/PageSize);
            const int32 First=QuestJournalPage*PageSize,End=FMath::Min(Rows.Num(),First+PageSize);
            AddMessage(Body,bQuestArchive?TEXT("PAST QUESTS"):TEXT("QUESTS & OFFERS"),19,JournalGold);
            if (First>0) AddAction(Body,TEXT("PREVIOUS QUESTS"),TEXT("narrative/quests/previous"));
            for (int32 Index=First;Index<End;++Index)
            {
                const auto& Quest=*Rows[Index];
                AddAction(Body,Quest.Title+TEXT("  ·  ")+QuestPhase(Quest.State),TEXT("narrative/quest/")+Quest.QuestId.ToString());
            }
            if (End<Rows.Num()) AddAction(Body,TEXT("MORE QUESTS"),TEXT("narrative/quests/next"));
        }
    }

    AddMessage(Body, TEXT("STORY HISTORY"), 22, JournalGold);
    TArray<FOGNarrativeMemoryEntry> Memories;
    if (!Narrative->ReadMemoryPage(NarrativeMemoryBefore, Memories, NarrativeMemoryNext, Error))
        AddMessage(Body, Error, 18, JournalWarning);
    else if (Memories.IsEmpty())
        AddMessage(Body, TEXT("No story decisions have been recorded yet."), 18, JournalMuted);
    for (const FOGNarrativeMemoryEntry& Memory : Memories)
        AddMessage(Body, FString::Printf(TEXT("%s  /  world tick %lld"), *Memory.Summary, Memory.WorldTick),
            18, JournalSilver);
    if (NarrativeMemoryBefore.EventId.IsValid())
        AddAction(Body, TEXT("LATEST HISTORY"), TEXT("narrative/history/latest"));
    if (NarrativeMemoryNext.EventId.IsValid())
        AddAction(Body, TEXT("OLDER HISTORY"), TEXT("narrative/history/older"));
}

void UOGGate12NativeRulerWidget::BuildNarrativeCodex(UVerticalBox* Parent)
{
    if (!Parent || !WidgetTree) return;
    const auto* Session=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
    if (!Session || !Session->IsBoundToStoredRuler()) return;
    if (CodexRulerId!=Session->BoundRulerId)
    { CodexRulerId=Session->BoundRulerId; CodexPage=0; ExpandedCodexEntry={}; VisibleCodexEntries.Reset();
        NarrativeCodexSearch.Reset(); NarrativeCodexCategory=NAME_None; }
    AddMessage(Parent,TEXT("Discovered knowledge belongs to your current Ruler. Unverified or unrevealed details remain unknown."),17,JournalMuted);
    UEditableTextBox* Search = WidgetTree->ConstructWidget<UEditableTextBox>();
    Search->SetHintText(FText::FromString(TEXT("Search discovered entries")));
    Search->SetText(FText::FromString(NarrativeCodexSearch)); FOGNativeUiStyle::StyleSearch(*Search);
    Search->OnTextChanged.AddDynamic(this,&ThisClass::HandleNarrativeCodexSearch);
    Parent->AddChildToVerticalBox(Search);

    UComboBoxString* Categories = WidgetTree->ConstructWidget<UComboBoxString>();
    Categories->AddOption(AllCodexCategories);
    for (FName Category : FOGUiViewModelService::BuildCodex({},FString(),NAME_None).Categories)
        Categories->AddOption(Category.ToString().Replace(TEXT("_"),TEXT(" ")));
    Categories->SetSelectedOption(NarrativeCodexCategory.IsNone() ? FString(AllCodexCategories) :
        NarrativeCodexCategory.ToString().Replace(TEXT("_"),TEXT(" ")));
    Categories->OnSelectionChanged.AddDynamic(this,&ThisClass::HandleNarrativeCodexCategory);
    Parent->AddChildToVerticalBox(Categories);

    UVerticalBox* Rows = WidgetTree->ConstructWidget<UVerticalBox>();
    Parent->AddChildToVerticalBox(Rows);
    NarrativeCodexRows = Rows;
    RebuildNarrativeCodexRows();
}

void UOGGate12NativeRulerWidget::HandleNarrativeCodexSearch(const FText& Search)
{
    NarrativeCodexSearch = Search.ToString(); CodexPage=0; ExpandedCodexEntry={};
    RebuildNarrativeCodexRows();
}

void UOGGate12NativeRulerWidget::HandleNarrativeCodexCategory(FString Selected, ESelectInfo::Type)
{
    NarrativeCodexCategory = Selected == AllCodexCategories ? NAME_None : FName(*Selected.Replace(TEXT(" "),TEXT("_"))); CodexPage=0; ExpandedCodexEntry={};
    RebuildNarrativeCodexRows();
}

void UOGGate12NativeRulerWidget::RebuildNarrativeCodexRows()
{
    UVerticalBox* Parent = NarrativeCodexRows.Get();
    if (!Parent) return;
    Parent->ClearChildren(); VisibleCodexEntries.Reset();
    const UGameInstance* Game = GetGameInstance();
    const auto* Narrative = Game ? Game->GetSubsystem<UOGNarrativeSessionSubsystem>() : nullptr;
    const auto* Session=Game?Game->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
    auto* Core=Game?Game->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
    auto* Store=Core && Core->IsCoreReady()?Core->GetWorldStore():nullptr;
    if (!Store || !Session || !Session->IsBoundToStoredRuler() || Session->BoundRulerId!=CodexRulerId ||
        Session->CurrentDestination!=EOGRulerPrimaryDestination::Records || (!bNarrativeCodexOpen && RecordsSection!=2)) return;
    TArray<FOGNarrativeCodexEntry> Entries;
    FString Error;
    if (!Narrative || !Narrative->ReadCodexDiscoveries(NarrativeCodexSearch,NarrativeCodexCategory,Entries,Error))
    {
        AddMessage(Parent, Error.IsEmpty() ? TEXT("Codex knowledge is unavailable.") : Error, 18, JournalWarning);
        return;
    }
    if (Entries.IsEmpty())
    {
        AddMessage(Parent, TEXT("No discovered entries match this view."), 18, JournalMuted);
        return;
    }

    constexpr int32 PageSize=20;
    const int32 Pages=FMath::Max(1,FMath::DivideAndRoundUp(Entries.Num(),PageSize));
    CodexPage=FMath::Clamp(CodexPage,0,Pages-1);
    const int32 First=CodexPage*PageSize,End=FMath::Min(Entries.Num(),First+PageSize);
    AddMessage(Parent,FString::Printf(TEXT("Discoveries %d–%d of %d"),First+1,End,Entries.Num()),17,JournalMuted);
    for (int32 I=First;I<End;++I)
    {
        const auto& Discovery=Entries[I]; VisibleCodexEntries.Add(Discovery.Entry.EntryId);
        const bool Expanded=ExpandedCodexEntry==Discovery.Entry.EntryId;
        auto* Card=WidgetTree->ConstructWidget<UVerticalBox>();
        Parent->AddChildToVerticalBox(FOGNativeUiStyle::Surface(*WidgetTree,Card,EOGNativeSurface::Panel,Expanded))->SetPadding(FMargin(0,5));
        AddMessage(Card,Discovery.Entry.DisplayNameKey,21,JournalSilver);
        AddMessage(Card,FOGReportPresentation::KnowledgeStateLabel(Discovery.Entry.KnowledgeState)+TEXT(" · Confidence ")+
            FText::AsPercent(Discovery.ConfidenceBps/10000.0).ToString(),16,JournalMuted);
        AddAction(Card,Expanded?TEXT("CLOSE ENTRY"):TEXT("READ ENTRY"),TEXT("codex/detail/")+Discovery.Entry.EntryId.ToString());
        if (!Expanded) continue;
        AddMessage(Card,Discovery.Summary.IsEmpty()?FString(TEXT("Further details have not been established.")):Discovery.Summary,18,JournalSilver);
        if (Discovery.SourceEventId.IsValid())
        {
            FOGNativeRecordRow Source; bool Visible=false; FString SourceError;
            if (FOGNativeRecordsPresentation::ReadEvent(*Store,CodexRulerId,Core->GetCanonicalWorldTick(),
                Discovery.SourceEventId,Visible,Source,SourceError) && Visible)
            {
                AddMessage(Card,TEXT("DISCOVERY SOURCE"),17,JournalGold); AddMessage(Card,Source.Title,18);
                if (!Source.Subject.IsEmpty()) AddMessage(Card,Source.Subject,16,JournalMuted);
                if (!Source.Body.IsEmpty()) AddMessage(Card,Source.Body,17,JournalMuted);
            }
            else AddMessage(Card,TEXT("The original source is not available in your known Chronicle."),16,JournalMuted);
        }
    }
    if (CodexPage>0) AddAction(Parent,TEXT("PREVIOUS DISCOVERIES"),TEXT("codex/previous"));
    if (CodexPage+1<Pages) AddAction(Parent,TEXT("NEXT DISCOVERIES"),TEXT("codex/next"));
    if (auto* Theme=UOGReactiveUiSubsystem::Find(this)) Theme->TrackTree(this);
}

void UOGGate12NativeRulerWidget::HandleCodexAction(const FString& Action)
{
    const auto* Session=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
    if (!Session || !Session->IsBoundToStoredRuler() || Session->BoundRulerId!=CodexRulerId ||
        Session->CurrentDestination!=EOGRulerPrimaryDestination::Records ||
        (!bNarrativeCodexOpen && RecordsSection!=2) || !NarrativeCodexRows.IsValid()) return;
    if (Action==TEXT("codex/previous")) { CodexPage=FMath::Max(0,CodexPage-1); ExpandedCodexEntry={}; }
    else if (Action==TEXT("codex/next")) { ++CodexPage; ExpandedCodexEntry={}; }
    else if (Action.StartsWith(TEXT("codex/detail/")))
    {
        const FOGContentId Entry(Action.Mid(13));
        if (!VisibleCodexEntries.Contains(Entry)) return;
        ExpandedCodexEntry=ExpandedCodexEntry==Entry?FOGContentId():Entry;
    }
    else return;
    RebuildNarrativeCodexRows();
}

void UOGGate12NativeRulerWidget::HandleNarrativeAction(const FString& Action)
{
    UOGNarrativeSessionSubsystem* Narrative = GetGameInstance()
        ? GetGameInstance()->GetSubsystem<UOGNarrativeSessionSubsystem>() : nullptr;
    if (!Narrative) return;
    bNarrativeJournalOpen = true;
    NarrativeFeedback.Reset();
    FString Error;
    if (Action.StartsWith(TEXT("narrative/confirm/")))
    {
        if (QuestConfirmationKey.IsEmpty() || QuestConfirmationKey!=Action || !PendingNarrativeRequestId.IsValid())
        { NarrativeFeedback=TEXT("This review is no longer current."); BuildCurrentPage(); return; }
        // Consume this exact review handle before dispatch so stale input
        // cannot confirm a later option on a rebuilt journal.
        QuestConfirmationKey.Reset();
        if (Narrative->ConfirmReview(PendingNarrativePreview.ConfirmationToken, PendingNarrativeRequestId, Error))
            NarrativeFeedback = TEXT("Your choice has been saved.");
        else NarrativeFeedback=(OpenNarrativeQuestId.IsValid() || Error.IsEmpty())?
            TEXT("The choice could not be saved. Check the current options."):Error;
        ClearNarrativeReview();
    }
    else
    {
        ClearNarrativeReview();
        if (Action == TEXT("narrative/close"))
        {
            Narrative->CloseSubject();
            ResetNarrativePage();
            RecordsSection = -1;
        }
        else if (Action == TEXT("narrative/list"))
        {
            bNarrativeCodexOpen = false;
            OpenNarrativeQuestId = FOGContentId();
            OpenNarrativeDialogueId = FOGContentId();
        }
        else if (Action==TEXT("narrative/quests/toggle"))
        { bQuestArchive=!bQuestArchive; QuestJournalPage=0; }
        else if (Action==TEXT("narrative/quests/next") && QuestJournalPage<MAX_int32) ++QuestJournalPage;
        else if (Action==TEXT("narrative/quests/previous") && QuestJournalPage>0) --QuestJournalPage;
        else if (Action == TEXT("narrative/codex"))
            bNarrativeCodexOpen = true;
        else if (Action == TEXT("narrative/history/latest"))
            NarrativeMemoryBefore = FOGWorldEventCursor();
        else if (Action == TEXT("narrative/history/older") && NarrativeMemoryNext.EventId.IsValid())
            NarrativeMemoryBefore = NarrativeMemoryNext;
        else if (Action.StartsWith(TEXT("narrative/quest/")))
        { OpenNarrativeQuestId = FOGContentId(*Action.Mid(16)); OpenNarrativeDialogueId = FOGContentId(); }
        else if (Action.StartsWith(TEXT("narrative/dialogue/")))
        { OpenNarrativeDialogueId = FOGContentId(*Action.Mid(19)); OpenNarrativeQuestId = FOGContentId(); }
        else if (Action.StartsWith(TEXT("narrative/track/")) || Action.StartsWith(TEXT("narrative/untrack/")))
        {
            const bool bTrack = Action.StartsWith(TEXT("narrative/track/"));
            const FString Prefix = bTrack ? TEXT("narrative/track/") : TEXT("narrative/untrack/");
            FString RulerText, QuestText;
            FGuid RulerGuid;
            if (bNarrativeCodexOpen || OpenNarrativeDialogueId.IsValid() ||
                !Action.Mid(Prefix.Len()).Split(TEXT("|"), &RulerText, &QuestText) ||
                !FGuid::Parse(RulerText, RulerGuid) || !RulerGuid.IsValid() ||
                FOGEntityId(RulerGuid) != NarrativePageRulerId ||
                !OpenNarrativeQuestId.IsValid() || OpenNarrativeQuestId != FOGContentId(QuestText))
            {
                Error = TEXT("The journal selection changed. Open the quest again.");
            }
            else if (Narrative->SetQuestTracking(FOGEntityId(RulerGuid), OpenNarrativeQuestId, bTrack, Error))
                NarrativeFeedback = bTrack ? TEXT("Quest tracked.") : TEXT("Quest tracking cleared.");
        }
        else if (Action.StartsWith(TEXT("narrative/review/")))
        {
            const auto* Visible=VisibleQuestActions.Find(Action);
            if (!Visible || Visible->QuestId!=OpenNarrativeQuestId || Visible->RulerId!=NarrativePageRulerId ||
                bNarrativeCodexOpen || OpenNarrativeDialogueId.IsValid())
                Error=TEXT("The journal selection changed. Open the quest again.");
            else
            {
                const auto Selected=*Visible;
                VisibleQuestActions.Reset();
                if (!Narrative->ReviewQuest(Selected.QuestId,Selected.Kind,PendingNarrativePreview,Error,Selected.OutcomeId,&Selected))
                {
                    PendingNarrativePreview={};
                    Error=TEXT("This option changed. Review the current quest.");
                }
            }
        }
        else if (Action == TEXT("narrative/start") || Action.StartsWith(TEXT("narrative/choice/")))
        {
            const FOGContentId Choice = Action == TEXT("narrative/start") ? FOGContentId() : FOGContentId(*Action.Mid(17));
            Narrative->ReviewDialogue(OpenNarrativeDialogueId, Choice, PendingNarrativePreview, Error);
        }
        if (!PendingNarrativePreview.ConfirmationToken.IsEmpty()) PendingNarrativeRequestId = FOGEntityId::NewId();
        if (!Error.IsEmpty()) NarrativeFeedback = Error;
    }
    BuildCurrentPage();
}
