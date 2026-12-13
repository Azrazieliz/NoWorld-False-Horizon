#include "Narrative/OGNarrativeChronicle.h"

#include "Engine/GameInstance.h"
#include "Narrative/OGNarrativeJson.h"
#include "Narrative/OGNarrativeSessionSubsystem.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "Runtime/OGGate12RulerSessionSubsystem.h"

namespace
{
const TCHAR* GetMemoryAction(const FString& Kind)
{
    if (Kind == TEXT("quest_failed")) return TEXT("Quest failed");
    if (Kind == TEXT("quest_missed")) return TEXT("Quest missed");
    if (Kind == TEXT("quest_resolved_by_world") || Kind == TEXT("quest_opportunity_resolved_by_world"))
        return TEXT("Quest resolved in the World");
    const int32 Value = FCString::Atoi(*Kind);
    if (Kind != LexToString(Value)) return nullptr;

    switch (Value)
    {
    case static_cast<int32>(EOGNarrativeCommand::AcceptQuest): return TEXT("Quest accepted");
    case static_cast<int32>(EOGNarrativeCommand::AdvanceQuest): return TEXT("Quest progress recorded");
    case static_cast<int32>(EOGNarrativeCommand::CompleteQuest): return TEXT("Quest completed");
    case static_cast<int32>(EOGNarrativeCommand::StartDialogue): return TEXT("Conversation started");
    case static_cast<int32>(EOGNarrativeCommand::ChooseDialogue): return TEXT("Dialogue choice made");
    case static_cast<int32>(EOGNarrativeCommand::ResolveQuestOutcome): return TEXT("Quest outcome resolved");
    case static_cast<int32>(EOGNarrativeCommand::AbandonQuest): return TEXT("Quest abandoned");
    case static_cast<int32>(EOGNarrativeCommand::ResolveDialogueDecision): return TEXT("Participant decision resolved");
    case static_cast<int32>(EOGNarrativeCommand::InterruptDialogue): return TEXT("Conversation interrupted");
    default: return nullptr;
    }
}
}

bool OGNarrative::DescribeMemoryReceipt(const TSharedPtr<FJsonObject>& Receipt,FString& Out)
{
    Out.Reset(); FString Schema,Kind;
    if (!Receipt || !Receipt->TryGetStringField(TEXT("schema"),Schema) || !IsNarrativeReceiptSchema(Schema) ||
        !Receipt->TryGetStringField(TEXT("kind"),Kind)) return false;
    const TCHAR* Action=GetMemoryAction(Kind); if (!Action) return false;
    Out=Action;
    FString DisplayName;
    if (Receipt->TryGetStringField(TEXT("display_name"), DisplayName) && !DisplayName.IsEmpty())
        Out += FString(TEXT(" / ")) + DisplayName;

    FString ChoiceText;
    if ((Kind == LexToString(static_cast<int32>(EOGNarrativeCommand::ChooseDialogue)) ||
        Kind==LexToString(static_cast<int32>(EOGNarrativeCommand::ResolveDialogueDecision))) &&
        Receipt->TryGetStringField(TEXT("choice_text"), ChoiceText) && !ChoiceText.IsEmpty())
        Out += FString(TEXT(" / ")) + ChoiceText;
    FString OutcomeSummary;
    if (Receipt->TryGetStringField(TEXT("outcome_summary"),OutcomeSummary) && !OutcomeSummary.IsEmpty())
        Out+=FString(TEXT(" / "))+OutcomeSummary;

    const FArray* BranchChanges = nullptr;
    if (Receipt->TryGetArrayField(TEXT("branch_changes"), BranchChanges) &&
        BranchChanges && !BranchChanges->IsEmpty())
        Out += TEXT(" / Story branch recorded");

    return true;
}

bool UOGNarrativeSessionSubsystem::ReadRecentMemories(
    TArray<FOGNarrativeMemoryEntry>& Out, FString& Error) const
{
    FOGWorldEventCursor Next;
    return ReadMemoryPage(FOGWorldEventCursor(),Out,Next,Error);
}

bool UOGNarrativeSessionSubsystem::ReadMemoryPage(const FOGWorldEventCursor& Before,
    TArray<FOGNarrativeMemoryEntry>& Out, FOGWorldEventCursor& Next, FString& Error) const
{
    using namespace OGNarrative;
    Out.Reset();
    Next = FOGWorldEventCursor();
    Error.Reset();
    const UGameInstance* Game = GetGameInstance();
    const UOGGameCoreSubsystem* Core = BoundCore.Get();
    const auto* Ruler = Game ? Game->GetSubsystem<UOGGate12RulerSessionSubsystem>() : nullptr;
    IOGWorldStore* Store = Core ? Core->GetWorldStore() : nullptr;
    if (!Core || !Core->IsCoreReady() || !Store || !Store->IsOpen() ||
        Store->IsWriteTransactionActive() || !Ruler || !Ruler->IsBoundToStoredRuler())
    {
        Error = TEXT("Canonical narrative history is unavailable.");
        return false;
    }

    constexpr int32 PageSize = 12;
    constexpr int32 ReadBatch = 64;
    const int64 Now = Core->GetCanonicalWorldTick();
    if (Now < 0)
    {
        Error = TEXT("Canonical narrative history time is unavailable.");
        return false;
    }
    TArray<FOGNarrativeMemoryEntry> Visible;
    FOGWorldEventCursor Scan = Before, LastVisible;
    while (true)
    {
        TArray<FOGWorldEvent> Events;
        FOGWorldEventCursor BackendNext;
        if (!Store->ListWorldEventsPage(Ruler->BoundRulerId,NarrativeReceiptType,true,ReadBatch,
            Scan,Events,BackendNext,Error)) return false;
        for (const FOGWorldEvent& Event : Events)
        {
            // A related event or a receipt from a later world tick does not
            // belong in this Ruler's personal story at the current time.
            if (Event.PrimaryEntity != Ruler->BoundRulerId || !Event.EventId.IsValid() ||
                Event.WorldTick < 0 || Event.WorldTick > Now) continue;

            FObject Receipt;
            FString ParseError,Summary;
            if (!ReadObject(Event.PayloadJson,Receipt,ParseError) || !DescribeMemoryReceipt(Receipt,Summary)) continue;
            FOGNarrativeMemoryEntry Entry;
            Entry.WorldTick=Event.WorldTick; Entry.Summary=MoveTemp(Summary);

            // Continue only if a further *visible* receipt exists. Its own
            // row belongs to the next page, not this page's continuation key.
            if (Visible.Num() == PageSize)
            {
                Next = LastVisible;
                Out = MoveTemp(Visible);
                return true;
            }
            Visible.Add(MoveTemp(Entry));
            LastVisible = {Event.WorldTick, Event.EventId};
        }
        if (!BackendNext.EventId.IsValid()) break;
        if (Scan.EventId.IsValid() && (BackendNext.WorldTick > Scan.WorldTick ||
            (BackendNext.WorldTick == Scan.WorldTick && BackendNext.EventId.ToString() >= Scan.EventId.ToString())))
        {
            Error = TEXT("Canonical narrative history did not advance its page cursor.");
            return false;
        }
        Scan = BackendNext;
    }
    Out = MoveTemp(Visible);
    return true;
}
