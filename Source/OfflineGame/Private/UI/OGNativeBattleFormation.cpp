#include "UI/OGNativeBattleWidget.h"

#include "Blueprint/WidgetTree.h"
#include "Combat/OGTurnBattle.h"
#include "Components/Border.h"
#include "Components/ProgressBar.h"
#include "Components/ScrollBox.h"
#include "Components/SizeBox.h"
#include "Components/TextBlock.h"
#include "Components/WrapBox.h"
#include "Engine/GameInstance.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "Runtime/OGGate12RulerSessionSubsystem.h"
#include "Styling/CoreStyle.h"
#include "UI/OGUiViewModelService.h"
#include "UI/OGNativeUiContent.h"
#include "World/OGStartingRegionPresentation.h"

namespace
{
FString FormationName(const FOGCombatUnitState& Unit, const UOGGate12RulerSessionSubsystem& Session)
{
    if (Unit.UnitEntityId == Session.BoundRulerId) return TEXT("Ruler");
    const auto* Identity = Session.OwnedRoster.FindByPredicate([&](const auto& Row) { return Row.IdentityId == Unit.IdentityId; });
    if (!Identity) return TEXT("Ally");
    const int32 Copy = Identity->Manifestations.IndexOfByPredicate(
        [&](const auto& Row) { return Row.ManifestationId == Unit.UnitEntityId; });
    if (Copy == INDEX_NONE) return TEXT("Ally");
    FString Name = Identity->DisplayNameKey.IsEmpty() ? FString(TEXT("Manifestation")) : Identity->DisplayNameKey;
    const FString& Build = Identity->Manifestations[Copy].BuildLabel;
    if (!Build.IsEmpty()) Name += TEXT(" · ") + Build;
    else if (Identity->Manifestations.Num() > 1) Name += FString::Printf(TEXT(" · %d"), Copy + 1);
    return Name;
}

const FOGCombatUnitState* FindUnit(const FOGTurnBattleState& State, const FOGEntityId& Unit)
{
    return State.Units.FindByPredicate([&](const auto& Row) { return Row.UnitEntityId == Unit; });
}

const TCHAR* PresenceName(EOGCombatPresence Presence)
{
    switch (Presence)
    {
    case EOGCombatPresence::Active: return TEXT("Active");
    case EOGCombatPresence::Reserve: return TEXT("Reserve");
    case EOGCombatPresence::Defeated: return TEXT("Defeated");
    default: return TEXT("Withdrawn");
    }
}
}

FString UOGNativeBattleWidget::ReadImmediateSuccessor(const FOGTurnBattleState& State,
    const FOGCombatUnitState& Unit, const UOGGate12RulerSessionSubsystem& Session) const
{
    const auto* Team = State.Teams.FindByPredicate([&](const auto& Row) { return Row.TeamIndex == Unit.TeamIndex; });
    if (!Team) return FString();
    const auto* Lane = Team->Lanes.FindByPredicate([&](const auto& Row) { return Row.LaneIndex == Unit.OccupiedLaneIndex; });
    if (!Lane) return FString();
    const int32 At = Lane->OrderedUnitIds.IndexOfByKey(Unit.UnitEntityId);
    if (At == INDEX_NONE) return FString();
    for (int32 Pos = At + 1; Pos < Lane->OrderedUnitIds.Num(); ++Pos)
        if (const auto* Next = FindUnit(State, Lane->OrderedUnitIds[Pos]);
            Next && Next->Presence == EOGCombatPresence::Reserve && Next->IsAlive())
            return FormationName(*Next, Session);
    return FString();
}

void UOGNativeBattleWidget::CloseTurnInspection()
{
    if (!InspectedBattle.IsValid()) return;
    if (auto* Core = GetGameInstance() ? GetGameInstance()->GetSubsystem<UOGGameCoreSubsystem>() : nullptr)
    {
        FString Error;
        Core->SetNativeTurnInspection(this, false, Error);
    }
    InspectedBattle = FOGEntityId();
    InspectedUnit = FOGEntityId();
    InspectedTeam = INDEX_NONE;
    bInspectDeepReserves = false;
    Signature.Reset();
    if (auto* Body = Character.Get()) Body->RefreshFoundationInputState();
}

void UOGNativeBattleWidget::ActivateFormationInspection(FName Command, int32 UnitIndex)
{
    auto* Body = Character.Get();
    auto* Core = GetGameInstance() ? GetGameInstance()->GetSubsystem<UOGGameCoreSubsystem>() : nullptr;
    const auto* Battle = Core ? Core->GetOwnedLuminousTurnBattle() : nullptr;
    if (Command == TEXT("formation_close"))
    {
        CloseTurnInspection();
        LastActionMessage.Reset();
        return;
    }
    if (!Body || !Battle) return;

    const auto& State = Battle->GetState();
    if (Command == TEXT("formation_open"))
    {
        FString Error;
        FOGEntityId Controlled;
        AActor* Actual = nullptr;
        if (!Body->ReadPlayerBattleCommandSource(Controlled, Actual, Error))
        {
            LastActionMessage = CombatFailure(Error);
            return;
        }
        const auto* Unit = FindUnit(State, Controlled);
        if (!Unit || !Core->SetNativeTurnInspection(this, true, Error))
        {
            LastActionMessage = CombatFailure(Error);
            return;
        }
        InspectedBattle = State.BattleId;
        InspectedTeam = Unit->TeamIndex;
        InspectedUnit = Unit->UnitEntityId;
        LastActionMessage.Reset();
        ActionScroll->SetScrollOffset(0.f);
        Body->RefreshFoundationInputState();
        return;
    }
    if (InspectedBattle != State.BattleId || !Core->IsNativeTurnInspectionPaused()) return;
    if (Command == TEXT("formation_deep")) bInspectDeepReserves = !bInspectDeepReserves;
    if (Command == TEXT("formation_unit") && State.Units.IsValidIndex(UnitIndex) &&
        State.Units[UnitIndex].TeamIndex == InspectedTeam)
    {
        bool bOwned = false;
        FString Error;
        const auto& Unit = State.Units[UnitIndex];
        if (Core->TryIsPlayerBattleParticipant(Unit.UnitEntityId, bOwned, Error) && bOwned)
        {
            InspectedUnit = Unit.UnitEntityId;
            ActionScroll->SetScrollOffset(0.f);
        }
    }
}

void UOGNativeBattleWidget::RenderFormationInspection(const FOGTurnBattle& Battle,
    const UOGGate12RulerSessionSubsystem& Session, const UOGGameCoreSubsystem& Core)
{
    const auto& State = Battle.GetState();
    const FString Key = TEXT("formation/") + State.BattleId.ToString() + InspectedUnit.ToString() +
        LexToString(Battle.GetLog().GetNextSequence()) + (bInspectDeepReserves ? TEXT("/deep") : TEXT("/next")) +
        LexToString(FMath::RoundToInt(ViewWidth))+TEXT("x")+LexToString(FMath::RoundToInt(ViewHeight));
    if (Signature == Key) return;
    Signature = Key;
    LiveButtons.Reset();
    Targets->ClearChildren();
    Commands->ClearChildren();
    SetVisibility(ESlateVisibility::SelfHitTestInvisible);
    Heading->SetText(FText::FromString(TEXT("TURN FORMATION")));
    Resources->SetText(FText::FromString(TEXT("Turn decisions are paused.")));
    Feedback->SetText(FText::GetEmpty());
    if (HealthBar) HealthBar->SetVisibility(ESlateVisibility::Collapsed);
    if (UltimateBar) UltimateBar->SetVisibility(ESlateVisibility::Collapsed);
    if (TimelineFrame) TimelineFrame->SetVisibility(ESlateVisibility::Collapsed);

    const float Width=CommandContentWidth;
    Commands->SetWrapSize(Width);
    AddButton(Commands, TEXT("Return to battle"), FString(), TEXT("formation_close"), INDEX_NONE, true, false, Width);
    AddButton(Commands, bInspectDeepReserves ? TEXT("Show immediate reserves") : TEXT("Show all reserves"),
        FString(), TEXT("formation_deep"), INDEX_NONE, true, bInspectDeepReserves, Width);

    const auto* Team = State.Teams.FindByPredicate([&](const auto& Row) { return Row.TeamIndex == InspectedTeam; });
    if (Team)
        for (const auto& Lane : Team->Lanes)
        {
            int32 ShownReserves = 0;
            for (const FOGEntityId& Id : Lane.OrderedUnitIds)
            {
                const int32 Index = State.Units.IndexOfByPredicate([&](const auto& Row) { return Row.UnitEntityId == Id; });
                if (!State.Units.IsValidIndex(Index)) continue;
                const auto& Unit = State.Units[Index];
                if (!bInspectDeepReserves && Unit.Presence != EOGCombatPresence::Active &&
                    (Unit.Presence != EOGCombatPresence::Reserve || ShownReserves > 0)) continue;
                if (Unit.Presence == EOGCombatPresence::Reserve) ++ShownReserves;
                bool bOwned = false;
                FString Error;
                if (!Core.TryIsPlayerBattleParticipant(Unit.UnitEntityId, bOwned, Error)) continue;
                const FString Leading = Unit.UnitEntityId == Team->LeaderUnitId ? TEXT(" · Leader") : TEXT("");
                const FString Label = FString::Printf(TEXT("Lane %d · %s%s\n%s"), Lane.LaneIndex + 1,
                    PresenceName(Unit.Presence), *Leading, *FormationName(Unit, Session));
                AddButton(Targets, Label, TEXT("Inspect this owned participant's battle kit."),
                    TEXT("formation_unit"), Index, bOwned, Unit.UnitEntityId == InspectedUnit, 178.f);
            }
        }

    const auto* Unit = FindUnit(State, InspectedUnit);
    bool bOwned = false;
    FString Error;
    if (!Unit || Unit->TeamIndex != InspectedTeam ||
        !Core.TryIsPlayerBattleParticipant(InspectedUnit, bOwned, Error) || !bOwned) return;
    const auto AddLine = [&](const FString& Text)
    {
        auto* Row = WidgetTree->ConstructWidget<USizeBox>();
        Row->SetWidthOverride(Width);
        auto* Label = WidgetTree->ConstructWidget<UTextBlock>();
        Label->SetAutoWrapText(true);
        Label->SetFont(FCoreStyle::GetDefaultFontStyle(TEXT("Regular"), 17));
        Label->SetText(FText::FromString(Text));
        Row->AddChild(Label);
        Commands->AddChildToWrapBox(Row);
    };
    AddLine(FormationName(*Unit, Session));
    AddLine(FString::Printf(TEXT("HP %s / %s"),
        *FOGUiNumberFormatter::Format(Unit->CurrentHp, true, true),
        *FOGUiNumberFormatter::Format(Unit->Stats.MaxHp, true, true)));
    const FString Status = OwnedEffects(Battle,*Unit);
    if (!Status.IsEmpty()) AddLine(Status);
    FOGNativeBattleCommandSet Kit;
    if (FOGNativeBattleCommands::BuildFor(*Unit, Kit, Error))
        for (const auto& Command : Kit.Commands)
            AddLine(Command.Hint.IsEmpty() ? Command.Label : Command.Label + TEXT("\n") + Command.Hint);
    else
    {
        for (const auto& Skill : Unit->SkillSet.ActiveSkills) AddLine(TEXT("Skill · ") + UOGNativeUiContentDefinition::LabelOr(TEXT("ability"),Skill,FText::FromString(TEXT("Details unavailable"))).ToString());
        for (const auto& Skill : Unit->SkillSet.GetUltimateSkills()) AddLine(TEXT("Ultimate · ") + UOGNativeUiContentDefinition::LabelOr(TEXT("ability"),Skill,FText::FromString(TEXT("Details unavailable"))).ToString());
    }
    auto* Library = UOGDefinitionLibrary::Get();
    for (const auto& Skill : Unit->SkillSet.PassiveSkills)
    {
        const auto* Passive = Library ? Cast<UOGNativeCombatPassive>(Library->Resolve(TEXT("passive"), Skill)) : nullptr;
        AddLine(TEXT("Passive · ") + (Passive&&!Passive->DisplayName.IsEmpty()?Passive->DisplayName.ToString():
            UOGNativeUiContentDefinition::LabelOr(TEXT("passive"),Skill,FText::FromString(TEXT("Details unavailable"))).ToString()));
        if (!Passive || !Passive->Specification.MatchesSource(*Unit)) continue;
        for (const auto& Reaction : Passive->Specification.Triggers)
        {
            FString Line=UOGNativeUiContentDefinition::LabelOr(TEXT("trigger"),Reaction.Trigger.TriggerId,
                FText::FromString(TEXT("Conditional reaction"))).ToString();
            if (Reaction.bRequiresTeamLeader) Line += TEXT(" · Leader effect");
            if (Reaction.bAllowReserveSource || Reaction.bRequiresTeamLeader) Line += TEXT(" · Can activate in reserve");
            for (const FOGContentId& Ability : Reaction.Trigger.ActionIds)
            {
                const auto* Command = Kit.Commands.FindByPredicate([&](const auto& Row) { return Row.SkillId == Ability; });
                Line += TEXT("\n") + (Command && Command->Label!=Ability.ToString()?Command->Label:
                    UOGNativeUiContentDefinition::LabelOr(TEXT("ability"),Ability,FText::FromString(TEXT("Reaction details unavailable"))).ToString());
            }
            AddLine(Line);
        }
    }
}
