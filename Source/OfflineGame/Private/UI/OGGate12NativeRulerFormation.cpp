#include "UI/OGGate12NativeRulerWidget.h"

#include "Blueprint/WidgetTree.h"
#include "Combat/OGTurnBattle.h"
#include "Content/OGDefinitionLibrary.h"
#include "Combat/OGRulerTurnCommand.h"
#include "Components/EditableTextBox.h"
#include "Components/Image.h"
#include "Components/ScaleBox.h"
#include "Components/SizeBox.h"
#include "Components/TextBlock.h"
#include "Components/UniformGridPanel.h"
#include "Components/VerticalBox.h"
#include "Components/VerticalBoxSlot.h"
#include "Engine/GameInstance.h"
#include "Engine/Texture2D.h"
#include "Misc/LexFromString.h"
#include "Persistence/OGWorldStore.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "Runtime/OGGate12RulerSessionSubsystem.h"
#include "Runtime/OGPlayerProfileSettings.h"
#include "Styling/CoreStyle.h"
#include "UI/OGGate12CharacterVisualCatalog.h"

namespace
{
struct FFormationCandidate
{
    FOGEntityId Id;
    FOGContentId Identity, Version;
    FString Name;
};

TArray<FFormationCandidate> ListFormationCandidates(const UOGGate12RulerSessionSubsystem& Session)
{
    TArray<FFormationCandidate> Rows;
    Rows.Add({Session.BoundRulerId, {}, {}, TEXT("Ruler")});
    for (const auto& Identity : Session.OwnedRoster)
        for (int32 Index = 0; Index < Identity.Manifestations.Num(); ++Index)
        {
            const auto& Copy = Identity.Manifestations[Index];
            if (Copy.bLocked) continue;
            FString Name = Identity.DisplayNameKey.IsEmpty() ? Identity.IdentityId.ToString() : Identity.DisplayNameKey;
            if (Identity.Manifestations.Num() > 1)
                Name += FString::Printf(TEXT(" · %d"), Index + 1);
            Rows.Add({Copy.ManifestationId, Identity.IdentityId, Copy.ActiveVersionId, MoveTemp(Name)});
        }
    return Rows;
}

FOGTurnFormationPreset NewFormation(const FOGTurnFormationPresets& Library)
{
    FOGTurnFormationPreset Draft;
    Draft.Name = FString::Printf(TEXT("Formation %d"), Library.Presets.Num() + 1);
    Draft.Slots.SetNum(FOGTurnTeamState::MaxRosterSize);
    return Draft;
}
}

void UOGGate12NativeRulerWidget::ReleaseTurnFormationArtwork()
{
    for (const auto& Image:LeasedTurnFormationArtwork)
        if (auto* Widget=Image.Get()) Widget->SetBrush(FSlateBrush());
    LeasedTurnFormationArtwork.Reset();
    TurnFormationArtworkLeases.Reset();
}

void UOGGate12NativeRulerWidget::ResetTurnFormationEditor()
{
    ReleaseTurnFormationArtwork();
    bTurnFormationOpen = false;
    FormationRuler = FOGEntityId();
    FormationLibrary = FOGTurnFormationPresets();
    FormationDraft = FOGTurnFormationPreset();
    FormationSlot = INDEX_NONE;
    FormationFeedback.Reset();
    bEditingRulerCommandLoadout = false;
    CommandLoadoutDraft.Reset();
    CommandLoadoutSlot = INDEX_NONE;
}

void UOGGate12NativeRulerWidget::UpdateFormationName(const FText& Name)
{
    if (bTurnFormationOpen) FormationDraft.Name = Name.ToString();
}

void UOGGate12NativeRulerWidget::BuildTurnFormationEditor(const UOGGate12RulerSessionSubsystem& Session)
{
    AddAction(Content, TEXT("BACK TO CHARACTERS"), TEXT("formation/close"));
    if (FormationRuler != Session.BoundRulerId) return;
    if (!FormationFeedback.IsEmpty()) AddMessage(Content, FormationFeedback, 17);
    if (bEditingRulerCommandLoadout)
    {
        BuildRulerCommandLoadout(Session);
        return;
    }
    AddAction(Content, TEXT("RULER COMMAND LOADOUT"), TEXT("formation/commands/open"));
    AddAction(Content, TEXT("NEW FORMATION"), TEXT("formation/new"));
    for (const auto& Preset : FormationLibrary.Presets)
    {
        const FString Label = Preset.Name + (Preset.Id == FormationLibrary.Active ? TEXT(" · In use") : TEXT(""));
        AddAction(Content, Label, TEXT("formation/edit/") + Preset.Id.ToString());
    }
    if (FormationLibrary.Active.IsValid())
        AddAction(Content, TEXT("USE ENCOUNTER FORMATION"), TEXT("formation/default"));
    if (FormationDraft.Slots.Num() != FOGTurnTeamState::MaxRosterSize) return;

    auto* Name = WidgetTree->ConstructWidget<UEditableTextBox>();
    Name->SetHintText(FText::FromString(TEXT("Formation name")));
    Name->SetText(FText::FromString(FormationDraft.Name));
    Name->OnTextChanged.AddDynamic(this, &UOGGate12NativeRulerWidget::UpdateFormationName);
    Content->AddChildToVerticalBox(Name);
    AddMessage(Content, TEXT("Opening line, then two reserve lines. Each column is a succession lane."), 17);

    const auto Candidates = ListFormationCandidates(Session);
    FOGPlayerProfileSettings Profile;
    FString ProfileError;
    const bool bSafeArt = !FOGPlayerProfileSettingsService::Load(FOGPlayerProfileSettingsService::DefaultProfilePath(),
        Profile, ProfileError) || Profile.bSfwPresentation;

    const auto LoadArtwork=[this,bSafeArt](const FOGGate12CharacterVisualEntry& Entry,
        const FFormationCandidate& Owner,TUniquePtr<FOGDefinitionConsumerLease>& Lease)->UTexture2D*
    {
        const auto& Artwork=bSafeArt?Entry.ApprovedSfwArtwork2D:Entry.OriginalArtwork2D;
        if (Artwork.IsNull()) return nullptr;
        const FSoftObjectPath TexturePath=Artwork.ToSoftObjectPath();
        if (auto* Library=UOGDefinitionLibrary::Get())
            if (auto* Published=Cast<UOGGate12CharacterVisualCatalog>(
                    Library->Resolve(TEXT("character_visual"),Owner.Version)))
            {
                const auto* GI=GetGameInstance();
                const auto* Core=GI?GI->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
                if (!Core || Published->Entries.Num()!=1 || &Published->Entries[0]!=&Entry ||
                    Entry.IdentityId!=Owner.Identity || Entry.VersionId!=Owner.Version) return nullptr;
                FString Error;
                Lease=Library->AcquireConsumer(TEXT("character_visual"),Owner.Version,Published,
                    Core->GetOptionalPackageHost(),Error);
                if (!Lease || !Lease->ValidateAsset(TexturePath,Error)) return nullptr;
            }
        auto* Texture=Artwork.LoadSynchronous();
        return Texture && FSoftObjectPath(Texture)==TexturePath?Texture:nullptr;
    };
    auto* Grid = WidgetTree->ConstructWidget<UUniformGridPanel>();
    Grid->SetSlotPadding(FMargin(2.f));
    Grid->SetMinDesiredSlotWidth(68.f);
    Grid->SetMinDesiredSlotHeight(104.f);
    auto* Fit = WidgetTree->ConstructWidget<UScaleBox>();
    Fit->SetStretch(EStretch::ScaleToFit);
    Fit->SetStretchDirection(EStretchDirection::DownOnly);
    Fit->AddChild(Grid);
    Content->AddChildToVerticalBox(Fit);

    for (int32 Index = 0; Index < FormationDraft.Slots.Num(); ++Index)
    {
        const auto& Id = FormationDraft.Slots[Index];
        const auto* Owner = Candidates.FindByPredicate([&](const auto& Row) { return Row.Id == Id; });
        auto* Button = WidgetTree->ConstructWidget<UOGGate12RulerActionButton>();
        Button->RulerWidget = this;
        Button->ActionId = FString::Printf(TEXT("formation/slot/%d"), Index);
        Button->OnClicked.AddDynamic(Button, &UOGGate12RulerActionButton::InvokeAction);

        auto* Body = WidgetTree->ConstructWidget<UVerticalBox>();
        Body->SetVisibility(ESlateVisibility::HitTestInvisible);
        Button->AddChild(Body);
        const int32 Depth = Index / FOGTurnTeamState::MaxLaneCount;
        const int32 Lane = Index % FOGTurnTeamState::MaxLaneCount;
        const FString Position = FString::Printf(TEXT("%c%d"), static_cast<TCHAR>(TEXT('A') + Depth), Lane + 1);
        auto* SlotName = WidgetTree->ConstructWidget<UTextBlock>();
        SlotName->SetFont(FCoreStyle::GetDefaultFontStyle(TEXT("Bold"), 14));
        SlotName->SetColorAndOpacity(Index == FormationSlot ? FLinearColor(1.f, .88f, .55f) : FLinearColor(.78f, .75f, .82f));
        SlotName->SetText(FText::FromString(Id.IsValid() && Id == FormationDraft.Leader ? Position + TEXT(" ★") : Position));
        SlotName->SetJustification(ETextJustify::Center);
        Body->AddChildToVerticalBox(SlotName);

        if (Owner && VisualCatalog)
            if (const auto* Entry = VisualCatalog->FindExact(Owner->Identity, Owner->Version))
            {
                TUniquePtr<FOGDefinitionConsumerLease> Lease;
                if (auto* Texture = LoadArtwork(*Entry,*Owner,Lease))
                {
                    auto* Portrait = WidgetTree->ConstructWidget<UImage>();
                    Portrait->SetBrushFromTexture(Texture, false);
                    if (Lease)
                    {
                        LeasedTurnFormationArtwork.Add(Portrait);
                        TurnFormationArtworkLeases.Add(MoveTemp(Lease));
                    }
                    auto* Crop = WidgetTree->ConstructWidget<USizeBox>();
                    Crop->SetWidthOverride(54.f);
                    Crop->SetHeightOverride(65.f);
                    Crop->AddChild(Portrait);
                    Body->AddChildToVerticalBox(Crop)->SetHorizontalAlignment(HAlign_Center);
                }
            }
        auto* Caption = WidgetTree->ConstructWidget<UTextBlock>();
        Caption->SetFont(FCoreStyle::GetDefaultFontStyle(TEXT("Regular"), 11));
        Caption->SetText(FText::FromString(Owner ? Owner->Name : FString(Id.IsValid() ? TEXT("Unavailable") : TEXT("Empty"))));
        Caption->SetWrapTextAt(60.f);
        Caption->SetJustification(ETextJustify::Center);
        Body->AddChildToVerticalBox(Caption);
        Grid->AddChildToUniformGrid(Button, Depth, Lane);
    }

    AddAction(Content, TEXT("SAVE AND USE"), TEXT("formation/save"));
    if (!FormationDraft.Slots.IsValidIndex(FormationSlot)) return;
    if (const auto& Unit = FormationDraft.Slots[FormationSlot]; Unit.IsValid())
    {
        const bool bLeader = Unit == FormationDraft.Leader;
        AddAction(Content, bLeader ? TEXT("CLEAR LEADER") : TEXT("MAKE LEADER"), TEXT("formation/leader"));
        AddAction(Content, TEXT("CLEAR SELECTED SLOT"), TEXT("formation/clear"));
    }
    for (const auto& Candidate : Candidates)
        AddAction(Content, Candidate.Name, TEXT("formation/assign/") + Candidate.Id.ToString());
}

void UOGGate12NativeRulerWidget::BuildRulerCommandLoadout(const UOGGate12RulerSessionSubsystem& Session)
{
    AddAction(Content, TEXT("BACK TO FORMATIONS"), TEXT("formation/commands/close"));
    AddMessage(Content, TEXT("Each encounter admits its own set of commands."), 17);
    const auto* Library = UOGDefinitionLibrary::Get();
    if (CommandLoadoutDraft.Num() != UOGRulerTurnCommand::SlotCount) return;
    for (int32 Slot = 0; Slot < CommandLoadoutDraft.Num(); ++Slot)
    {
        const auto& Id = CommandLoadoutDraft[Slot];
        const auto* Command = Library && Id.IsValid() ?
            Cast<UOGRulerTurnCommand>(Library->Resolve(UOGRulerTurnCommand::SystemId(), Id)) : nullptr;
        const FString Name = Command ? Command->DisplayName.ToString() :
            FString(Id.IsValid() ? TEXT("Unavailable command") : TEXT("Empty slot"));
        const FString Prefix = Slot == CommandLoadoutSlot ? TEXT("Editing ") : TEXT("");
        AddAction(Content, Prefix + FString::Printf(TEXT("%d · %s"), Slot + 1, *Name),
            FString::Printf(TEXT("formation/commands/slot/%d"), Slot));
    }
    AddAction(Content, TEXT("SAVE COMMAND LOADOUT"), TEXT("formation/commands/save"));
    if (!FormationLibrary.CommandSlots.IsEmpty())
        AddAction(Content, TEXT("USE ENCOUNTER DEFAULTS"), TEXT("formation/commands/default"));

    if (!Library || !CommandLoadoutDraft.IsValidIndex(CommandLoadoutSlot)) return;
    AddAction(Content, TEXT("CLEAR SELECTED COMMAND SLOT"), TEXT("formation/commands/clear"));
    const auto* Core = GetGameInstance() ? GetGameInstance()->GetSubsystem<UOGGameCoreSubsystem>() : nullptr;
    const auto* Store = Core ? Core->GetWorldStore() : nullptr;
    if (!Store || !Store->IsOpen() || Store->IsWriteTransactionActive()) return;

    TArray<UDataAsset*> Assets;
    Library->List(UOGRulerTurnCommand::SystemId(), UOGRulerTurnCommand::StaticClass(), Assets);
    for (const auto* Asset : Assets)
    {
        const auto* Command = Cast<UOGRulerTurnCommand>(Asset);
        FString Error;
        bool bKnown = false;
        if (!Command || !Command->ValidateDefinition(Error) || !Command->IsKnownTo(*Store, Session.BoundRulerId, bKnown, Error) ||
            !bKnown) continue;
        AddAction(Content, Command->DisplayName.ToString(), TEXT("formation/commands/assign/") + Command->DefinitionId.ToString());
    }
}

void UOGGate12NativeRulerWidget::HandleTurnFormationAction(const FString& Action, UOGGate12RulerSessionSubsystem& Session)
{
    const FString Prefix(TEXT("formation/"));
    const FString Command = Action.RightChop(Prefix.Len());
    if (Command == TEXT("close"))
    {
        ResetTurnFormationEditor();
        BuildCurrentPage();
        return;
    }
    if (Session.CurrentDestination != EOGRulerPrimaryDestination::Characters || !Session.IsBoundToStoredRuler()) return;
    auto* Core = GetGameInstance() ? GetGameInstance()->GetSubsystem<UOGGameCoreSubsystem>() : nullptr;
    auto* Store = Core && Core->IsCoreReady() ? Core->GetWorldStore() : nullptr;
    if (!Store || !Store->IsOpen() || Store->IsWriteTransactionActive()) return;

    FString Error;
    if (Command == TEXT("open"))
    {
        ResetTurnFormationEditor();
        bTurnFormationOpen = true;
        FormationRuler = Session.BoundRulerId;
        if (FOGTurnFormationPresets::Read(*Store, FormationRuler, FormationLibrary, Error))
        {
            const auto* Active = FormationLibrary.Presets.FindByPredicate(
                [&](const auto& Preset) { return Preset.Id == FormationLibrary.Active; });
            FormationDraft = Active ? *Active : NewFormation(FormationLibrary);
        }
    }
    else if (!bTurnFormationOpen || FormationRuler != Session.BoundRulerId) return;
    else if (Command.StartsWith(TEXT("commands/")))
    {
        const FString Loadout = Command.RightChop(9);
        if (Loadout == TEXT("open"))
        {
            bEditingRulerCommandLoadout = true;
            CommandLoadoutSlot = INDEX_NONE;
            CommandLoadoutDraft = FormationLibrary.CommandSlots;
            CommandLoadoutDraft.SetNum(UOGRulerTurnCommand::SlotCount);
        }
        else if (!bEditingRulerCommandLoadout) return;
        else if (Loadout == TEXT("close")) bEditingRulerCommandLoadout = false;
        else if (Loadout.StartsWith(TEXT("slot/")))
        {
            int32 Slot = INDEX_NONE;
            if (LexTryParseString(Slot, *Loadout.RightChop(5)) && CommandLoadoutDraft.IsValidIndex(Slot))
                CommandLoadoutSlot = Slot;
        }
        else if (Loadout == TEXT("save") || Loadout == TEXT("default"))
        {
            FOGTurnFormationPresets Saved;
            const bool bDefault = Loadout == TEXT("default");
            if (FOGTurnFormationPresets::SaveCommandSlots(*Store, FormationRuler, FormationLibrary.Revision,
                bDefault ? TArray<FOGContentId>() : CommandLoadoutDraft, Core->GetCanonicalWorldTick(), Saved, Error))
            {
                FormationLibrary = MoveTemp(Saved);
                if (bDefault) CommandLoadoutDraft.Init(FOGContentId(), UOGRulerTurnCommand::SlotCount);
                Error = bDefault ? TEXT("Using encounter defaults.") : TEXT("Ruler Command loadout saved.");
            }
        }
        else if (CommandLoadoutDraft.IsValidIndex(CommandLoadoutSlot))
        {
            if (Loadout == TEXT("clear")) CommandLoadoutDraft[CommandLoadoutSlot] = FOGContentId();
            else if (Loadout.StartsWith(TEXT("assign/")))
            {
                const FOGContentId Id(Loadout.RightChop(7));
                const auto* Library = UOGDefinitionLibrary::Get();
                const auto* Definition = Library ? Cast<UOGRulerTurnCommand>(Library->Resolve(UOGRulerTurnCommand::SystemId(), Id)) : nullptr;
                bool bKnown = false;
                if (Definition && Definition->ValidateDefinition(Error) &&
                    Definition->IsKnownTo(*Store, FormationRuler, bKnown, Error) && bKnown)
                {
                    const int32 Existing = CommandLoadoutDraft.IndexOfByKey(Id);
                    if (Existing == INDEX_NONE) CommandLoadoutDraft[CommandLoadoutSlot] = Id;
                    else CommandLoadoutDraft.Swap(Existing, CommandLoadoutSlot);
                }
                else if (Error.IsEmpty()) Error = TEXT("The Ruler does not have this command available.");
            }
        }
    }
    else if (Command == TEXT("new"))
    {
        FormationDraft = NewFormation(FormationLibrary);
        FormationSlot = INDEX_NONE;
    }
    else if (Command == TEXT("save") || Command == TEXT("default"))
    {
        const bool bUseDraft = Command == TEXT("save");
        if (bUseDraft) FormationDraft.Name.TrimStartAndEndInline();
        FOGTurnFormationPresets Saved;
        if (FOGTurnFormationPresets::Save(*Store, FormationRuler, FormationLibrary.Revision,
            bUseDraft ? &FormationDraft : nullptr, Core->GetCanonicalWorldTick(), Saved, Error))
        {
            FormationLibrary = MoveTemp(Saved);
            if (bUseDraft) FormationDraft.Id = FormationLibrary.Active;
            Error = bUseDraft ? TEXT("Saved for encounters with this exact team.") : TEXT("Following each encounter's formation.");
        }
    }
    else if (Command.StartsWith(TEXT("edit/")))
    {
        const FString Id = Command.RightChop(5);
        if (const auto* Preset = FormationLibrary.Presets.FindByPredicate(
            [&](const auto& Row) { return Row.Id.ToString() == Id; }))
        {
            FormationDraft = *Preset;
            FormationSlot = INDEX_NONE;
        }
    }
    else if (Command.StartsWith(TEXT("slot/")))
    {
        int32 Slot = INDEX_NONE;
        if (LexTryParseString(Slot, *Command.RightChop(5)) && FormationDraft.Slots.IsValidIndex(Slot))
            FormationSlot = Slot;
    }
    else if (FormationDraft.Slots.IsValidIndex(FormationSlot))
    {
        if (Command == TEXT("leader"))
        {
            const auto& Unit = FormationDraft.Slots[FormationSlot];
            FormationDraft.Leader = Unit == FormationDraft.Leader ? FOGEntityId() : Unit;
        }
        else if (Command == TEXT("clear")) FormationDraft.Slots[FormationSlot] = FOGEntityId();
        else if (Command.StartsWith(TEXT("assign/")))
        {
            const FString Id = Command.RightChop(7);
            const auto Candidates = ListFormationCandidates(Session);
            if (const auto* Candidate = Candidates.FindByPredicate([&](const auto& Row) { return Row.Id.ToString() == Id; }))
            {
                const int32 Existing = FormationDraft.Slots.IndexOfByKey(Candidate->Id);
                if (Existing == INDEX_NONE) FormationDraft.Slots[FormationSlot] = Candidate->Id;
                else FormationDraft.Slots.Swap(Existing, FormationSlot);
            }
        }
    }

    if (FormationDraft.Leader.IsValid() && !FormationDraft.Slots.Contains(FormationDraft.Leader))
        FormationDraft.Leader = FOGEntityId();
    FormationFeedback = MoveTemp(Error);
    BuildCurrentPage();
}
