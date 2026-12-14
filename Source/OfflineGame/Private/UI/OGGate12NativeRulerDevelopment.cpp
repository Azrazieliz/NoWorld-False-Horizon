#include "UI/OGGate12NativeRulerWidget.h"

#include "Blueprint/WidgetTree.h"
#include "Components/Border.h"
#include "Components/Overlay.h"
#include "Components/OverlaySlot.h"
#include "Components/VerticalBox.h"
#include "Components/VerticalBoxSlot.h"
#include "Engine/GameInstance.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "Runtime/OGGate12RulerSessionSubsystem.h"
#include "UI/OGGate12GothicChromeWidget.h"
#include "UI/OGUiViewModelService.h"
#include "UI/OGNativeUiContent.h"
#include "UI/OGNativeUiStyle.h"
#include "Components/EditableTextBox.h"
#include "Components/WrapBox.h"
#include "Components/HorizontalBox.h"
#include "Components/HorizontalBoxSlot.h"

namespace
{
const FLinearColor DevelopmentGold(.72f, .62f, .44f, 1.f);
const FLinearColor DevelopmentText(.90f, .90f, .89f, 1.f);
const FLinearColor DevelopmentMuted(.55f, .58f, .61f, 1.f);
const FLinearColor DevelopmentWarning(.88f, .57f, .43f, 1.f);
const FLinearColor DevelopmentSuccess(.60f, .79f, .65f, 1.f);

FString DevelopmentLabel(FName Kind,const FOGContentId& Id,const TCHAR* Fallback)
{
    return UOGNativeUiContentDefinition::LabelOr(Kind,Id,FText::FromString(Fallback)).ToString();
}
FString DevelopmentStateName(FName State)
{
    if (State.IsNone()) return TEXT("Not recorded");
    if (State==TEXT("N")||State==TEXT("R")||State==TEXT("SR")||State==TEXT("SSR")||
        State==TEXT("UR")||State==TEXT("HR")||State==TEXT("LR")) return State.ToString();
    if (State==TEXT("completed")||State==TEXT("complete")) return TEXT("Complete");
    if (State==TEXT("active")) return TEXT("Active");
    if (State==TEXT("unlocked")) return TEXT("Unlocked");
    if (State==TEXT("entered")) return TEXT("Entered");
    if (State==TEXT("learned")) return TEXT("Learned");
    return DevelopmentLabel(TEXT("development_state"),FOGContentId(State.ToString()),TEXT("Recorded state"));
}
FString DevelopmentTitle(const FOGCharacterDevelopmentPreview& Option)
{
    return !Option.DisplayName.IsEmpty()&&Option.DisplayName!=Option.DevelopmentId.ToString()?Option.DisplayName:
        DevelopmentLabel(TEXT("development"),Option.DevelopmentId,TEXT("Development option"));
}
FString RequirementText(const FString& Requirement,const TArray<FOGDevelopmentCostPreview>& Costs)
{
    const auto Mapped=[&](const TCHAR* Prefix,FName Kind,const TCHAR* Missing)
    {
        const FString Key=Requirement.Mid(FCString::Strlen(Prefix));
        return FString(Prefix)+DevelopmentLabel(Kind,FOGContentId(Key),Missing);
    };
    if (Requirement.StartsWith(TEXT("Required item definition unavailable: ")))
        return TEXT("Required item information is unavailable. Check the installed content.");
    if (Requirement.StartsWith(TEXT("Requires attained Rank ")))
        return Mapped(TEXT("Requires attained Rank "),TEXT("rank"),TEXT("not currently named"));
    if (Requirement.StartsWith(TEXT("Requires development stage ")))
        return Mapped(TEXT("Requires development stage "),TEXT("development_state"),TEXT("not currently named"));
    if (Requirement.StartsWith(TEXT("Complete ")) && Requirement.Contains(TEXT(":")))
        return Mapped(TEXT("Complete "),TEXT("development"),TEXT("an earlier development choice"));
    if (Requirement.StartsWith(TEXT("Incompatible with completed choice ")))
        return Mapped(TEXT("Incompatible with completed choice "),TEXT("development"),TEXT("already recorded"));
    if (Requirement.StartsWith(TEXT("Requires route ")))
    {
        FString Node,State;
        if (Requirement.Mid(15).Split(TEXT(" / "),&Node,&State))
            return TEXT("Requires ")+DevelopmentLabel(TEXT("route_node"),FOGContentId(Node),TEXT("a development milestone"))+
                TEXT(" · ")+DevelopmentStateName(FName(*State));
    }
    for (const auto& Cost:Costs)
        if (Requirement.StartsWith(Cost.Cost.ResourceId.ToString()+TEXT(":")))
            return DevelopmentLabel(TEXT("resource"),Cost.Cost.ResourceId,TEXT("Required resource"))+
                Requirement.Mid(Cost.Cost.ResourceId.ToString().Len());
    return Requirement;
}
FString DevelopmentFailure(const FString& Error)
{
    if (!Error.IsEmpty()) UE_LOG(LogTemp,Warning,TEXT("Development: %s"),*Error);
    return TEXT("Development is unavailable right now. Check the selected character, requirements and installed content.");
}
constexpr int32 DevelopmentPageSize=12;

FString DevelopmentReinforcementName(FName State, bool bComplete)
{
    return DevelopmentStateName(State) + (bComplete ? TEXT(" (complete)") : TEXT(""));
}

FString DevelopmentNumber(int64 Value)
{
    return FText::AsNumber(Value).ToString();
}
}

void UOGGate12NativeRulerWidget::ClearDevelopmentReview()
{
    DirectedDevelopment.Reset();
    PendingDevelopmentReview = FOGCharacterDevelopmentPreview();
    PendingDevelopmentRequestId = FOGEntityId();
}

void UOGGate12NativeRulerWidget::ResetCharacterDevelopment()
{
    ClearDevelopmentReview();
    DevelopmentContextRulerId = FOGEntityId();
    DevelopmentContextIdentityId = FOGContentId();
    DevelopmentContextManifestationId = FOGEntityId();
    DevelopmentSessionIdentityId = FOGContentId();
    DevelopmentSessionManifestationId = FOGEntityId();
    DevelopmentFeedback.Reset();
    DevelopmentRefreshWarning.Reset();
    ExpandedDevelopmentOption=FOGContentId(); DevelopmentSearch.Reset();
    DevelopmentStatusFilter=0; DevelopmentPage=0; DevelopmentSearchEditor=nullptr;
    bDevelopmentFeedbackError = false;
}

bool UOGGate12NativeRulerWidget::SynchronizeDevelopmentContext(
    const UOGGate12RulerSessionSubsystem* Session)
{
    FOGEntityId RulerId;
    FOGContentId IdentityId;
    FOGEntityId ManifestationId;
    const FOGContentId SelectedIdentity = Session
        ? Session->SelectedIdentityId : FOGContentId();
    const FOGEntityId SelectedManifestation = Session
        ? Session->SelectedManifestationId : FOGEntityId();
    if (Session && Session->IsBoundToStoredRuler() &&
        Session->CurrentDestination == EOGRulerPrimaryDestination::Characters &&
        Session->OwnedRoster.IsValidIndex(OpenIdentityIndex))
    {
        const FOGRosterIdentityViewModel& Identity = Session->OwnedRoster[OpenIdentityIndex];
        RulerId = Session->BoundRulerId;
        IdentityId = Identity.IdentityId;
        ManifestationId = ViewedManifestation(Identity);
    }

    const bool bChanged = RulerId != DevelopmentContextRulerId ||
        IdentityId != DevelopmentContextIdentityId ||
        ManifestationId != DevelopmentContextManifestationId ||
        SelectedIdentity != DevelopmentSessionIdentityId ||
        SelectedManifestation != DevelopmentSessionManifestationId;
    const bool bHasReviewOrFeedback = DirectedDevelopment.IsValid() ||
        !PendingDevelopmentReview.ConfirmationToken.IsEmpty() ||
        !DevelopmentFeedback.IsEmpty() || !DevelopmentRefreshWarning.IsEmpty();
    if (bChanged)
    {
        ResetCharacterDevelopment();
        DevelopmentContextRulerId = RulerId;
        DevelopmentContextIdentityId = IdentityId;
        DevelopmentContextManifestationId = ManifestationId;
        DevelopmentSessionIdentityId = SelectedIdentity;
        DevelopmentSessionManifestationId = SelectedManifestation;
        return bHasReviewOrFeedback;
    }
    return false;
}

void UOGGate12NativeRulerWidget::AddDevelopmentPreview(
    UVerticalBox* Parent, const FOGCharacterDevelopmentPreview& Preview)
{
    AddMessage(Parent,DevelopmentTitle(Preview),21,DevelopmentGold);
    if (!Preview.Description.IsEmpty())
        AddMessage(Parent, Preview.Description, 16, DevelopmentText);
    auto* Comparison=WidgetTree->ConstructWidget<UHorizontalBox>();
    const auto AddState=[&](const TCHAR* Caption,int32 Level,FName Rarity,FName Reinforcement,bool bComplete,bool bResult)
    {
        auto* Column=WidgetTree->ConstructWidget<UVerticalBox>();
        AddMessage(Column,Caption,15,DevelopmentMuted);
        AddMessage(Column,FString::Printf(TEXT("Lv. %d  ·  %s"),Level,*DevelopmentStateName(Rarity)),24,bResult?DevelopmentSuccess:DevelopmentText);
        AddMessage(Column,DevelopmentReinforcementName(Reinforcement,bComplete),16,DevelopmentText);
        auto* Padding=WidgetTree->ConstructWidget<UBorder>();
        Padding->SetBrushColor(FLinearColor::Transparent); Padding->SetPadding(FMargin(9)); Padding->AddChild(Column);
        auto* Slot=Comparison->AddChildToHorizontalBox(FOGNativeUiStyle::Surface(*WidgetTree,Padding,EOGNativeSurface::Panel,bResult));
        Slot->SetSize(FSlateChildSize(ESlateSizeRule::Fill)); Slot->SetPadding(FMargin(0,3,5,3));
    };
    AddState(TEXT("CURRENT"),Preview.Current.Level,Preview.Current.CurrentRarity,Preview.CurrentReinforcementState,Preview.bCurrentlyMaxReinforced,false);
    AddState(TEXT("AFTER DEVELOPMENT"),Preview.Result.Level,Preview.Result.CurrentRarity,Preview.ResultReinforcementState,Preview.bResultMaxReinforced,true);
    Parent->AddChildToVerticalBox(Comparison)->SetPadding(FMargin(0,7));

    AddMessage(Parent, TEXT("RESOURCE COSTS"), 18, DevelopmentGold);
    if (Preview.Costs.IsEmpty())
        AddMessage(Parent, TEXT("No resource payment is required."),
            15, DevelopmentMuted);
    for (const FOGDevelopmentCostPreview& Cost : Preview.Costs)
    {
        const FString ResourceName = Cost.Cost.DisplayName.IsEmpty()
            ? DevelopmentLabel(TEXT("resource"),Cost.Cost.ResourceId,TEXT("Required resource")) : Cost.Cost.DisplayName;
        const int64 Shortage = Cost.Cost.Amount > Cost.Balance
            ? Cost.Cost.Amount - FMath::Max<int64>(0, Cost.Balance) : 0;
        AddMessage(Parent, FString::Printf(TEXT("%s: cost %s  /  balance %s  /  short %s  /  remaining %s"),
            *ResourceName, *DevelopmentNumber(Cost.Cost.Amount),
            *DevelopmentNumber(Cost.Balance), *DevelopmentNumber(Shortage),
            *DevelopmentNumber(Shortage > 0 ? 0 : Cost.Balance - Cost.Cost.Amount)),
            16, Shortage > 0 ? DevelopmentWarning : DevelopmentText);
    }

    AddMessage(Parent, TEXT("INVENTORY COSTS"), 18, DevelopmentGold);
    if (Preview.ItemCosts.IsEmpty())
        AddMessage(Parent, TEXT("No inventory instances are required."), 15, DevelopmentMuted);
    for (const auto& Input : Preview.ItemCosts)
    {
        AddMessage(Parent, FString::Printf(TEXT("%s: use %d / available %d / remaining %d"),
            *Input.DisplayName, Input.Cost.InstanceCount, Input.AvailableInstances,
            FMath::Max(0, Input.AvailableInstances - Input.Cost.InstanceCount)), 16,
            Input.AvailableInstances < Input.Cost.InstanceCount ? DevelopmentWarning : DevelopmentText);
        AddMessage(Parent,TEXT("Rank: ")+DevelopmentLabel(TEXT("item_rank"),Input.Cost.RankId,TEXT("Unranked or unavailable"))+
            TEXT(" · Quality: ")+DevelopmentLabel(TEXT("item_quality"),Input.Cost.QualityId,TEXT("Ungraded or unavailable")),
            15, DevelopmentMuted);
    }

    AddMessage(Parent, TEXT("EARNED STAT INCREASES"), 18, DevelopmentGold);
    if (Preview.StatGrants.IsEmpty())
        AddMessage(Parent, TEXT("No stat increases are authored for this option."),
            15, DevelopmentMuted);
    else
    {
        TArray<FName> StatNames;
        Preview.StatGrants.GetKeys(StatNames);
        StatNames.Sort([](FName A, FName B) { return A.ToString() < B.ToString(); });
        for (FName StatName : StatNames)
        {
            const FOGLargeNumber& Gain = Preview.StatGrants.FindChecked(StatName);
            const FString FormattedGain = FOGUiNumberFormatter::Format(Gain, true, false);
            AddMessage(Parent,DevelopmentLabel(TEXT("stat"),FOGContentId(StatName.ToString()),TEXT("Stat increase"))+
                TEXT("  +")+FormattedGain,
                16, DevelopmentSuccess);
        }
        AddMessage(Parent, TEXT("Gains from this development choice, not total combat attributes."),
            15, DevelopmentMuted);
    }

    for (const auto& Route : Preview.GrantedRoutes)
        AddMessage(Parent,DevelopmentLabel(TEXT("route"),Route.RouteId,TEXT("Development route"))+TEXT(" · ")+
            DevelopmentLabel(TEXT("route_node"),Route.NodeId,TEXT("Milestone"))+TEXT(" · ")+DevelopmentStateName(Route.State),
            16, DevelopmentSuccess);
    for (const auto& Form : Preview.GrantedForms)
        AddMessage(Parent, TEXT("Unlock form: ")+DevelopmentLabel(TEXT("form"),Form,TEXT("Form details unavailable")), 16, DevelopmentSuccess);

    AddMessage(Parent, TEXT("REQUIREMENTS"), 18, DevelopmentGold);
    if (Preview.bAlreadyCompleted)
        AddMessage(Parent, TEXT("Already completed for this Manifestation."),
            16, DevelopmentMuted);
    else if (Preview.bCanApply && Preview.MissingRequirements.IsEmpty())
        AddMessage(Parent, TEXT("All requirements met."), 16, DevelopmentSuccess);
    else if (Preview.MissingRequirements.IsEmpty())
        AddMessage(Parent, TEXT("This choice is currently unavailable."),
            16, DevelopmentWarning);
    for (const FString& Requirement : Preview.MissingRequirements)
        AddMessage(Parent,RequirementText(Requirement,Preview.Costs),16,DevelopmentWarning);
}

void UOGGate12NativeRulerWidget::BuildCharacterDevelopment(
    const FOGRosterIdentityViewModel& Identity,
    const FOGRosterManifestationViewModel* Manifestation,UVerticalBox* Parent)
{
    if (!Parent || !WidgetTree) return;
    UGameInstance* GI = GetGameInstance();
    UOGGate12RulerSessionSubsystem* Session = GI
        ? GI->GetSubsystem<UOGGate12RulerSessionSubsystem>() : nullptr;
    SynchronizeDevelopmentContext(Session);

    // Share the existing native dark surface, typography and ornamental chrome.
    UOverlay* Layers = WidgetTree->ConstructWidget<UOverlay>(UOverlay::StaticClass());
    UBorder* Surface = WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass());
    Surface->SetBrushColor(FLinearColor(.010f, .010f, .014f, .97f));
    Surface->SetPadding(FMargin(12.f, 18.f));
    UVerticalBox* Section = WidgetTree->ConstructWidget<UVerticalBox>(UVerticalBox::StaticClass());
    Surface->AddChild(Section);
    UOverlaySlot* SurfaceSlot = Layers->AddChildToOverlay(Surface);
    SurfaceSlot->SetHorizontalAlignment(HAlign_Fill);
    SurfaceSlot->SetVerticalAlignment(VAlign_Fill);
    UOGGate12GothicChromeWidget* Chrome =
        WidgetTree->ConstructWidget<UOGGate12GothicChromeWidget>(
            UOGGate12GothicChromeWidget::StaticClass());
    Chrome->Configure(DevelopmentGold, INDEX_NONE, false);
    Chrome->SetVisibility(ESlateVisibility::HitTestInvisible);
    UOverlaySlot* ChromeSlot = Layers->AddChildToOverlay(Chrome);
    ChromeSlot->SetHorizontalAlignment(HAlign_Fill);
    ChromeSlot->SetVerticalAlignment(VAlign_Fill);
    Parent->AddChildToVerticalBox(Layers)->SetPadding(FMargin(4.f, 10.f, 4.f, 14.f));

    AddMessage(Section, TEXT("CHARACTER DEVELOPMENT"), 24, DevelopmentGold);
    if (!DevelopmentFeedback.IsEmpty())
        AddMessage(Section, DevelopmentFeedback, 18,
            bDevelopmentFeedbackError ? DevelopmentWarning : DevelopmentSuccess);
    if (!DevelopmentRefreshWarning.IsEmpty())
        AddMessage(Section, DevelopmentRefreshWarning, 16, DevelopmentWarning);
    if (!Session || !Manifestation)
    {
        ClearDevelopmentReview();
        AddMessage(Section, TEXT("Select an owned Manifestation above to see its development."),
            17, DevelopmentMuted);
        return;
    }

    FOGCharacterManifestationRecord Current;
    FName Reinforcement;
    bool bMaxReinforced = false;
    FString Error;
    if (!Session->ReadOwnedDevelopmentState(Identity.IdentityId,
            Manifestation->ManifestationId, Current, Reinforcement, bMaxReinforced, Error))
    {
        ClearDevelopmentReview();
        AddMessage(Section,DevelopmentFailure(Error),
            17, DevelopmentWarning);
        return;
    }
    const int32 Individual=Identity.Manifestations.IndexOfByPredicate([&](const auto& Copy){return Copy.ManifestationId==Current.ManifestationId;});
    AddMessage(Section,Current.BuildLabel.IsEmpty()?FString::Printf(TEXT("Manifestation %d"),Individual+1):Current.BuildLabel,19,DevelopmentText);
    AddMessage(Section, FString::Printf(TEXT("Current level %d   /   Rarity %s"),
        Current.Level, *DevelopmentStateName(Current.CurrentRarity)), 18, DevelopmentText);
    AddMessage(Section, TEXT("Current reinforcement: ") +
        DevelopmentReinforcementName(Reinforcement, bMaxReinforced), 17, DevelopmentText);

    // Earned experience has its own immutable causes and actual build
    // choices, independent of the optional ordinary level-up catalogue.
    if (BuildDirectedDevelopment(Section,*Session)) return;

    // Saved progression is visible independently of which offers are installed.
    const UOGGameCoreSubsystem* Core = GI->GetSubsystem<UOGGameCoreSubsystem>();
    IOGWorldStore* Store = Core ? Core->GetWorldStore() : nullptr;
    if (Store && Store->IsOpen())
    {
        const FOGEntityId& Copy = Current.ManifestationId;
        FOGEntityRankStateRecord Rank;
        bool bRankFound = false;
        if (!Store->TryReadEntityRankState(Copy,bRankFound,Rank,Error))
            AddMessage(Section,DevelopmentFailure(Error),16,DevelopmentWarning);
        else if (bRankFound)
        {
            AddMessage(Section,FString::Printf(TEXT("Attained Rank %s / level %d"),
                *DevelopmentLabel(TEXT("rank"),Rank.AttainedRankId,TEXT("Rank unavailable")),Rank.AttainedLevel),17,DevelopmentText);
            if (Rank.EffectiveRankId.IsValid())
                AddMessage(Section,FString::Printf(TEXT("Effective Rank %s / level %d"),
                    *DevelopmentLabel(TEXT("rank"),Rank.EffectiveRankId,TEXT("Rank unavailable")),Rank.EffectiveLevel),17,DevelopmentText);
            if (Rank.PeakRankId.IsValid() &&
                (Rank.PeakRankId != Rank.AttainedRankId || Rank.PeakLevel != Rank.AttainedLevel))
                AddMessage(Section,FString::Printf(TEXT("Peak Rank %s / level %d"),
                    *DevelopmentLabel(TEXT("rank"),Rank.PeakRankId,TEXT("Rank unavailable")),Rank.PeakLevel),16,DevelopmentMuted);
        }

        FOGManifestationDetailViewModel Detail;
        if (FOGUiViewModelService(*Store).BuildManifestationDetail(Session->BoundRulerId,Copy,
            FString(),4,FOGResolvedStatsProjectionResolver(),Detail,Error,Core->GetCanonicalWorldTick()))
        {
            AddMessage(Section,FString::Printf(TEXT("Learned techniques: %d"),Detail.TotalLearnedSkillCount),
                17,DevelopmentText);
            for (const FOGSkillViewModel& Skill : Detail.Skills)
                AddMessage(Section,DevelopmentLabel(TEXT("ability"),Skill.SkillId,TEXT("Learned technique"))+TEXT(" · ")+DevelopmentStateName(Skill.CurrentState),
                    15,DevelopmentMuted);
            for (const FOGRouteNodeViewModel& Route : Detail.RouteNodes)
                if (Route.bEntered || Route.bCompleted)
                    AddMessage(Section,DevelopmentLabel(TEXT("route_node"),Route.NodeId,TEXT("Milestone"))+TEXT(" · ")+DevelopmentStateName(Route.State),
                        16,DevelopmentText);
            for (const FOGFormViewModel& Form : Detail.Forms)
                if (Form.State == TEXT("unlocked") || Form.State == TEXT("active"))
                    AddMessage(Section,TEXT("Form: ")+DevelopmentLabel(TEXT("form"),Form.FormId,TEXT("Form details unavailable")),16,DevelopmentText);

            if (!Detail.Proficiencies.IsEmpty())
                AddMessage(Section,TEXT("EQUIPMENT PROFICIENCY"),18,DevelopmentGold);
            for (const FOGEquipmentProficiencySummaryViewModel& Proficiency : Detail.Proficiencies)
            {
                const FString Grade = Proficiency.GradeId.IsValid()
                    ? DevelopmentLabel(TEXT("proficiency_grade"),Proficiency.GradeId,TEXT("Grade unavailable")) : TEXT("No grade recorded");
                AddMessage(Section,DevelopmentLabel(TEXT("proficiency"),Proficiency.ProficiencyId,TEXT("Proficiency"))+TEXT(" · ")+Grade,16,DevelopmentText);
            }
            for (const FOGEquipmentSlotViewModel& Equipment : Detail.Equipment)
                if (Equipment.bAffinityKnown && Equipment.AffinityMilestoneId.IsValid())
                    AddMessage(Section,TEXT("Affinity: ")+DevelopmentLabel(TEXT("object"),Equipment.DefinitionId,TEXT("Equipped item"))+
                        TEXT(" · ")+DevelopmentLabel(TEXT("affinity"),Equipment.AffinityMilestoneId,TEXT("Recorded milestone")),16,DevelopmentText);
        }
        else
            AddMessage(Section,DevelopmentFailure(Error),16,DevelopmentWarning);

        FOGCharacterDevelopmentService Development(*Store);
        TMap<FName,FOGLargeNumber> EarnedStats;
        if (!Development.ReadEarnedStats(Copy,EarnedStats,Error))
            AddMessage(Section,DevelopmentFailure(Error),16,DevelopmentWarning);
        else if (!EarnedStats.IsEmpty())
        {
            AddMessage(Section,TEXT("EARNED DEVELOPMENT BONUSES"),18,DevelopmentGold);
            TArray<FName> Names;
            EarnedStats.GetKeys(Names);
            Names.Sort(FNameLexicalLess());
            for (FName Name : Names)
                AddMessage(Section,DevelopmentLabel(TEXT("stat"),FOGContentId(Name.ToString()),TEXT("Attribute bonus"))+TEXT("  +")+
                    FOGUiNumberFormatter::Format(EarnedStats.FindChecked(Name),true,false),16,DevelopmentText);
        }

        TArray<FOGDevelopmentHistoryEntry> History;
        if (!Development.ReadAppliedHistory(Session->BoundRulerId,Copy,8,History,Error))
            AddMessage(Section,DevelopmentFailure(Error),16,DevelopmentWarning);
        else if (!History.IsEmpty())
        {
            AddMessage(Section,TEXT("RECENT DEVELOPMENT"),18,DevelopmentGold);
            for (const FOGDevelopmentHistoryEntry& Entry : History)
            {
                AddMessage(Section,Entry.DisplayName.IsEmpty()?FString(TEXT("Development recorded")):Entry.DisplayName,16,DevelopmentText);
                if (Entry.PreviousLevel != Entry.ResultLevel)
                    AddMessage(Section,FString::Printf(TEXT("Level %d to %d"),Entry.PreviousLevel,Entry.ResultLevel),
                        15,DevelopmentMuted);
                if (Entry.PreviousRarity != Entry.ResultRarity)
                    AddMessage(Section,DevelopmentStateName(Entry.PreviousRarity) + TEXT(" to ") +
                        DevelopmentStateName(Entry.ResultRarity),15,DevelopmentMuted);
                if (Entry.bCompletedCeiling || Entry.bReopenedCeiling)
                    AddMessage(Section,Entry.bCompletedCeiling ? TEXT("Reinforcement ceiling reached") :
                        TEXT("Further reinforcement opened"),15,DevelopmentSuccess);
            }
        }
    }

    TArray<FOGCharacterDevelopmentPreview> Options;
    if (!Session->ReadOwnedDevelopmentOptions(Identity.IdentityId,
            Manifestation->ManifestationId, Options, Error))
    {
        ClearDevelopmentReview();
        AddMessage(Section,DevelopmentFailure(Error),
            17, DevelopmentWarning);
        return;
    }
    if (Options.IsEmpty())
    {
        ClearDevelopmentReview();
        AddMessage(Section,
            TEXT("No other development choices are available for this character's current form."),
            17, DevelopmentMuted);
        return;
    }

    const bool bExactSelection = Session->SelectedIdentityId == Identity.IdentityId &&
        Session->SelectedManifestationId == Manifestation->ManifestationId;
    if (!bExactSelection)
        AddMessage(Section, TEXT("Take control of this Manifestation to review its development choices."),
            17, DevelopmentMuted);

    if (!PendingDevelopmentReview.ConfirmationToken.IsEmpty())
    {
        const FOGCharacterDevelopmentPreview* Fresh = Options.FindByPredicate(
            [&](const FOGCharacterDevelopmentPreview& Option)
            {
                return Option.DevelopmentId == PendingDevelopmentReview.DevelopmentId;
            });
        if (!bExactSelection || !Fresh || !Fresh->bCanApply ||
            Fresh->ConfirmationToken != PendingDevelopmentReview.ConfirmationToken)
        {
            ClearDevelopmentReview();
            AddMessage(Section,
                TEXT("Development details or requirements changed. Review an available choice again."),
                17, DevelopmentWarning);
        }
        else
        {
            AddMessage(Section, TEXT("REVIEW DEVELOPMENT"), 23, DevelopmentGold);
            AddDevelopmentPreview(Section, PendingDevelopmentReview);
            AddMessage(Section,
                TEXT("Confirm applies this choice to the copy shown above and spends the listed resources and inventory instances."),
                17, DevelopmentText);
            AddAction(Section, TEXT("CONFIRM DEVELOPMENT"), TEXT("development/confirm"));
            AddAction(Section, TEXT("CANCEL"), TEXT("development/cancel"));
            return;
        }
    }

    AddMessage(Section,TEXT("DEVELOPMENT CHOICES"),21,DevelopmentGold);
    DevelopmentSearchEditor=WidgetTree->ConstructWidget<UEditableTextBox>();
    FOGNativeUiStyle::StyleSearch(*DevelopmentSearchEditor);
    DevelopmentSearchEditor->SetHintText(NSLOCTEXT("NoWorld","DevelopmentSearch","Find a development choice"));
    DevelopmentSearchEditor->SetText(FText::FromString(DevelopmentSearch));
    DevelopmentSearchEditor->OnTextCommitted.AddDynamic(this,&ThisClass::CommitDevelopmentSearch);
    Section->AddChildToVerticalBox(DevelopmentSearchEditor);
    auto* Filters=WidgetTree->ConstructWidget<UWrapBox>(); Section->AddChildToVerticalBox(Filters);
    AddCompactAction(Filters,TEXT("Search"),TEXT("development/search"));
    const TCHAR* Captions[]={TEXT("All"),TEXT("Available"),TEXT("Requirements unmet"),TEXT("Completed")};
    for (int32 I=0;I<4;++I) AddCompactAction(Filters,Captions[I],FString::Printf(TEXT("development/filter/%d"),I),DevelopmentStatusFilter==I);
    Options.Sort([](const auto& A,const auto& B)
    {
        if (A.bCanApply!=B.bCanApply) return A.bCanApply;
        if (A.bAlreadyCompleted!=B.bAlreadyCompleted) return !A.bAlreadyCompleted;
        return DevelopmentTitle(A).Compare(DevelopmentTitle(B),ESearchCase::IgnoreCase)<0;
    });
    TArray<const FOGCharacterDevelopmentPreview*> Matching;
    const FString Query=DevelopmentSearch.TrimStartAndEnd();
    for (const auto& Option:Options)
    {
        if (DevelopmentStatusFilter==1 && !Option.bCanApply) continue;
        if (DevelopmentStatusFilter==2 && (Option.bCanApply || Option.bAlreadyCompleted)) continue;
        if (DevelopmentStatusFilter==3 && !Option.bAlreadyCompleted) continue;
        if (!Query.IsEmpty() && !DevelopmentTitle(Option).Contains(Query,ESearchCase::IgnoreCase) &&
            !Option.Description.Contains(Query,ESearchCase::IgnoreCase)) continue;
        Matching.Add(&Option);
    }
    const int32 Pages=FMath::Max(1,FMath::DivideAndRoundUp(Matching.Num(),DevelopmentPageSize));
    DevelopmentPage=FMath::Clamp(DevelopmentPage,0,Pages-1);
    if (Matching.IsEmpty()) AddMessage(Section,TEXT("No choices match these filters."),17,DevelopmentMuted);
    for (int32 I=DevelopmentPage*DevelopmentPageSize;I<Matching.Num() && I<(DevelopmentPage+1)*DevelopmentPageSize;++I)
    {
        const auto& Option=*Matching[I]; const bool Expanded=ExpandedDevelopmentOption==Option.DevelopmentId;
        auto* Details=WidgetTree->ConstructWidget<UVerticalBox>();
        auto* Choice=WidgetTree->ConstructWidget<UBorder>();
        Choice->SetBrushColor(FLinearColor::Transparent); Choice->SetPadding(FMargin(11,8)); Choice->AddChild(Details);
        Section->AddChildToVerticalBox(FOGNativeUiStyle::Surface(*WidgetTree,Choice,EOGNativeSurface::Panel,Expanded))->SetPadding(FMargin(0,5));
        AddMessage(Details,DevelopmentTitle(Option),21,DevelopmentGold);
        AddMessage(Details,Option.bAlreadyCompleted?TEXT("Completed"):Option.bCanApply?TEXT("Available"):TEXT("Requirements unmet"),16,
            Option.bCanApply?DevelopmentSuccess:DevelopmentMuted);
        AddAction(Details,Expanded?TEXT("CLOSE DETAILS"):TEXT("VIEW REQUIREMENTS AND GAINS"),
            TEXT("development/details/")+Option.DevelopmentId.ToString());
        if (!Expanded) continue;
        AddDevelopmentPreview(Details,Option);
        if (bExactSelection && Option.bCanApply && !Option.ConfirmationToken.IsEmpty())
            AddAction(Details,TEXT("REVIEW DEVELOPMENT"),TEXT("development/review/")+Option.DevelopmentId.ToString());
    }
    if (Pages>1)
    {
        auto* Paging=WidgetTree->ConstructWidget<UWrapBox>(); Section->AddChildToVerticalBox(Paging);
        if (DevelopmentPage>0) AddCompactAction(Paging,TEXT("Previous"),TEXT("development/previous"));
        if (DevelopmentPage+1<Pages) AddCompactAction(Paging,TEXT("Next"),TEXT("development/next"));
        AddMessage(Section,FString::Printf(TEXT("Page %d of %d"),DevelopmentPage+1,Pages),16,DevelopmentMuted);
    }
}

void UOGGate12NativeRulerWidget::CommitDevelopmentSearch(const FText& Search,ETextCommit::Type Method)
{
    if (Method==ETextCommit::OnEnter && DevelopmentSearchEditor && DevelopmentSearchEditor->GetText().EqualTo(Search))
        InvokeAction(TEXT("development/search"));
}

void UOGGate12NativeRulerWidget::HandleDevelopmentAction(
    const FString& Action, UOGGate12RulerSessionSubsystem& Session)
{
    if (bDevelopmentCommandInFlight) return;
    TGuardValue<bool> CommandGuard(bDevelopmentCommandInFlight, true);
    SynchronizeDevelopmentContext(&Session);
    if (Action.StartsWith(TEXT("development/earned/")))
    {
        if (!DirectedDevelopment && Action!=TEXT("development/earned/open")) { BuildCurrentPage(); return; }
        LastUiError.Reset(); DevelopmentFeedback.Reset(); DevelopmentRefreshWarning.Reset(); bDevelopmentFeedbackError=false;
        HandleDirectedDevelopment(Action,Session);
        if (IsValid(&Session) && Session.IsBoundToStoredRuler()) BuildCurrentPage();
        return;
    }
    if (DirectedDevelopment) return;
    // A second queued tap must not replace a saved result with a purchase error.
    if (Action == TEXT("development/confirm") &&
        PendingDevelopmentReview.ConfirmationToken.IsEmpty() && !DevelopmentFeedback.IsEmpty()) return;
    LastUiError.Reset();
    DevelopmentFeedback.Reset();
    DevelopmentRefreshWarning.Reset();
    bDevelopmentFeedbackError = false;
    FString Error;
    if (Action == TEXT("development/cancel"))
    {
        ClearDevelopmentReview();
        DevelopmentFeedback = TEXT("Development review closed.");
    }
    else if (!Session.IsBoundToStoredRuler() ||
        Session.CurrentDestination != EOGRulerPrimaryDestination::Characters ||
        !DevelopmentContextIdentityId.IsValid() ||
        !DevelopmentContextManifestationId.IsValid() ||
        ((Action==TEXT("development/confirm") || Action.StartsWith(TEXT("development/review/"))) &&
            (Session.SelectedIdentityId != DevelopmentContextIdentityId ||
             Session.SelectedManifestationId != DevelopmentContextManifestationId)))
        Error = TEXT("Character selection changed. Select this Manifestation and review again.");
    else if (Action==TEXT("development/search") || Action.StartsWith(TEXT("development/filter/")) ||
        Action==TEXT("development/next") || Action==TEXT("development/previous"))
    {
        ClearDevelopmentReview(); ExpandedDevelopmentOption=FOGContentId();
        if (Action==TEXT("development/search") && DevelopmentSearchEditor)
        { DevelopmentSearch=DevelopmentSearchEditor->GetText().ToString(); DevelopmentPage=0; }
        else if (Action.StartsWith(TEXT("development/filter/")))
        {
            const FString IndexText=Action.Mid(FString(TEXT("development/filter/")).Len());
            const int32 Index=FCString::Atoi(*IndexText);
            if (IndexText==FString::FromInt(Index) && Index>=0 && Index<4)
            { DevelopmentStatusFilter=Index; DevelopmentPage=0; }
        }
        else DevelopmentPage=FMath::Max(0,DevelopmentPage+(Action==TEXT("development/next")?1:-1));
    }
    else if (Action.StartsWith(TEXT("development/details/")))
    {
        ClearDevelopmentReview();
        const FOGContentId ChoiceId(Action.Mid(FString(TEXT("development/details/")).Len()));
        TArray<FOGCharacterDevelopmentPreview> Options;
        if (Session.ReadOwnedDevelopmentOptions(DevelopmentContextIdentityId,DevelopmentContextManifestationId,Options,Error) &&
            Options.ContainsByPredicate([&](const auto& Option){return Option.DevelopmentId==ChoiceId;}))
            ExpandedDevelopmentOption=ExpandedDevelopmentOption==ChoiceId?FOGContentId():ChoiceId;
    }
    else if (Action.StartsWith(TEXT("development/review/")))
    {
        ClearDevelopmentReview();
        const FOGContentId ChoiceId(Action.Mid(FString(TEXT("development/review/")).Len()));
        TArray<FOGCharacterDevelopmentPreview> Options;
        if (Session.ReadOwnedDevelopmentOptions(DevelopmentContextIdentityId,
                DevelopmentContextManifestationId, Options, Error))
        {
            const FOGCharacterDevelopmentPreview* Choice = Options.FindByPredicate(
                [&](const FOGCharacterDevelopmentPreview& Option)
                {
                    return Option.DevelopmentId == ChoiceId;
                });
            if (!Choice || !Choice->bCanApply || Choice->ConfirmationToken.IsEmpty())
                Error = TEXT("This development choice is no longer available. Check its requirements.");
            else
            {
                PendingDevelopmentReview = *Choice;
                PendingDevelopmentRequestId = FOGEntityId::NewId();
            }
        }
    }
    else if (Action == TEXT("development/confirm"))
    {
        // Copy the reviewed command before notifications can rebuild this widget.
        const FOGCharacterDevelopmentPreview Review = PendingDevelopmentReview;
        const FOGEntityId RequestId = PendingDevelopmentRequestId;
        const FOGContentId IdentityId = DevelopmentContextIdentityId;
        const FOGEntityId ManifestationId = DevelopmentContextManifestationId;
        ClearDevelopmentReview();
        if (Review.ConfirmationToken.IsEmpty() || !RequestId.IsValid() ||
            Review.ManifestationId != ManifestationId ||
            Review.Current.IdentityId != IdentityId ||
            Review.Current.OwningRulerId != Session.BoundRulerId)
            Error = TEXT("Review an available development choice before confirming.");
        else if (Session.ConfirmOwnedDevelopment(IdentityId, ManifestationId,
                Review.DevelopmentId, Review.ConfirmationToken, RequestId, Error))
        {
            // A true command result is canonical success. Display refresh problems
            // remain separate, and must never offer to repeat the transaction.
            DevelopmentRefreshWarning=Error.IsEmpty()?FString():DevelopmentFailure(Error);
            Error.Reset();
            DevelopmentFeedback=DevelopmentTitle(Review)+TEXT(" saved for this Manifestation.");
            for (const auto& Cost : Review.Costs)
                DevelopmentFeedback += TEXT(" Spent ") + DevelopmentNumber(Cost.Cost.Amount) + TEXT(" ") +
                    (Cost.Cost.DisplayName.IsEmpty()?DevelopmentLabel(TEXT("resource"),Cost.Cost.ResourceId,TEXT("resource")):Cost.Cost.DisplayName) + TEXT(".");
            for (const auto& Cost : Review.ItemCosts)
                DevelopmentFeedback += FString::Printf(TEXT(" Consumed %d %s."), Cost.Cost.InstanceCount, *Cost.DisplayName);
            FOGCharacterManifestationRecord Current;
            FName Reinforcement;
            bool bComplete = false;
            FString ReadError;
            if (Session.ReadOwnedDevelopmentState(IdentityId, ManifestationId,
                    Current, Reinforcement, bComplete, ReadError))
                DevelopmentFeedback += FString::Printf(
                    TEXT(" Now level %d, rarity %s; reinforcement %s."), Current.Level,
                    *DevelopmentStateName(Current.CurrentRarity),
                    *DevelopmentReinforcementName(Reinforcement, bComplete));
            else
                DevelopmentRefreshWarning+=TEXT(" Saved development is not yet reflected in this view. ")+DevelopmentFailure(ReadError);
        }
        ClearDevelopmentReview();
    }
    else
        Error = TEXT("Unrecognized development action. Review an available choice again.");

    if (!Error.IsEmpty())
    {
        ClearDevelopmentReview();
        DevelopmentFeedback=DevelopmentFailure(Error);
        bDevelopmentFeedbackError = true;
    }
    BuildCurrentPage();
}
