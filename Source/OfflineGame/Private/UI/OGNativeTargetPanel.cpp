#include "UI/OGNativeTargetPanel.h"
#include "Blueprint/WidgetTree.h"
#include "Combat/OGTurnBattle.h"
#include "Components/Border.h"
#include "Components/Button.h"
#include "Components/CanvasPanel.h"
#include "Components/CanvasPanelSlot.h"
#include "Components/HorizontalBox.h"
#include "Components/HorizontalBoxSlot.h"
#include "Components/Overlay.h"
#include "Components/SafeZone.h"
#include "Components/ScrollBox.h"
#include "Components/SizeBox.h"
#include "Components/TextBlock.h"
#include "Components/VerticalBox.h"
#include "Components/VerticalBoxSlot.h"
#include "Engine/GameInstance.h"
#include "GameFramework/PlayerController.h"
#include "InputCoreTypes.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "Runtime/OGGate12RulerSessionSubsystem.h"
#include "UI/OGNativeTargetObservation.h"
#include "UI/OGNativeUiContent.h"
#include "UI/OGNativeUiStyle.h"
#include "UI/OGReactiveUiSubsystem.h"
#include "World/OGStartingRegionPresentation.h"

namespace
{
constexpr int32 ObservationsPerPage=5;
FString PersonalEffectText(const FOGTurnBattle& Encounter,const FOGNativeEffectInstance& Effect)
{
    const auto* Rule=Encounter.FindNativeEffectDefinition(Effect.EffectId);
    if (!Rule) return TEXT("Effect details unavailable");
    FOGNativeUiLabel Record;
    UOGNativeUiContentDefinition::FindLabel(TEXT("effect"),Effect.EffectId,Record);
    FString Label=Rule->DisplayName.IsEmpty()?Record.Label.ToString():Rule->DisplayName.ToString();
    if (Label.IsEmpty() || Label==Effect.EffectId.ToString()) Label=TEXT("Active effect");
    Label+=FString::Printf(TEXT(" ×%d"),Effect.Stacks);
    const auto& State=Encounter.GetState();
    if (State.ExecutionMode==EOGCombatExecutionMode::World && Effect.ExpiresAtWorldMilliseconds>=0)
        Label+=FString::Printf(TEXT(" · %.1f s"),FMath::Max<int64>(0,
            Effect.ExpiresAtWorldMilliseconds-State.WorldElapsedMilliseconds)/1000.);
    else if ((State.ExecutionMode==EOGCombatExecutionMode::Turn && Effect.RemainingActions>=0) ||
        (State.ExecutionMode==EOGCombatExecutionMode::World && Effect.ExpiresAtWorldMilliseconds<0 &&
            Effect.RemainingActions>0))
        Label+=FString::Printf(TEXT(" · %lld eligible %s actions"),static_cast<long long>(Effect.RemainingActions),
            Rule->Clock==EOGNativeEffectClock::SourceActions?TEXT("source"):TEXT("target"));
    const TCHAR* Mechanic=TEXT("");
    switch (Rule->Mechanic)
    {
        case EOGNativeEffectMechanic::Barrier:
        case EOGNativeEffectMechanic::OverhealBarrier: Mechanic=TEXT("Barrier"); break;
        case EOGNativeEffectMechanic::OverflowHp: Mechanic=TEXT("Extra vitality"); break;
        case EOGNativeEffectMechanic::PeriodicDamage: Mechanic=TEXT("Periodic damage"); break;
        case EOGNativeEffectMechanic::PeriodicHealing: Mechanic=TEXT("Periodic healing"); break;
        case EOGNativeEffectMechanic::StatModifier: Mechanic=TEXT("Attribute change"); break;
        case EOGNativeEffectMechanic::RuleModifier: Mechanic=TEXT("Rule change"); break;
        case EOGNativeEffectMechanic::ClockIsolation: Mechanic=TEXT("Independent timing"); break;
        default: break;
    }
    if (*Mechanic) { Label+=TEXT("\n"); Label+=Mechanic; }
    if (Rule->Mechanic==EOGNativeEffectMechanic::Barrier || Rule->Mechanic==EOGNativeEffectMechanic::OverhealBarrier ||
        Rule->Mechanic==EOGNativeEffectMechanic::OverflowHp)
        Label+=TEXT(" ")+FOGUiNumberFormatter::Format(Effect.BarrierRemaining,true,false);
    if (!Record.Description.IsEmpty() && Record.Description.ToString()!=Effect.EffectId.ToString())
        Label+=TEXT("\n")+Record.Description.ToString();
    return Label;
}
}

UButton* UOGNativeTargetPanel::MakeButton(UHorizontalBox& Row,const FString& Title)
{
    auto* Control=WidgetTree->ConstructWidget<UButton>();
    FOGNativeUiStyle::SkinButton(*Control);
    Control->SetTouchMethod(EButtonTouchMethod::PreciseTap);
    auto* Name=WidgetTree->ConstructWidget<UTextBlock>();
    Name->SetText(FText::FromString(Title));
    FOGNativeUiStyle::StyleText(*Name,EOGNativeTextRole::Body,true);
    Name->SetJustification(ETextJustify::Center);
    auto* Bounds=WidgetTree->ConstructWidget<USizeBox>();
    Bounds->SetMinDesiredHeight(48.f); Bounds->SetMinDesiredWidth(80.f);
    Bounds->AddChild(Name); Control->AddChild(Bounds);
    Row.AddChildToHorizontalBox(FOGNativeUiStyle::Surface(*WidgetTree,Control,
        EOGNativeSurface::Action))->SetVerticalAlignment(VAlign_Center);
    return Control;
}

void UOGNativeTargetPanel::NativeOnInitialized()
{
    Super::NativeOnInitialized();
    if (!WidgetTree) return;
    SetIsFocusable(true);
    auto* Veil=WidgetTree->ConstructWidget<UBorder>();
    Veil->SetBrushColor(FLinearColor(.004f,.003f,.009f,.46f));
    Veil->SetPadding(FMargin(0.f)); WidgetTree->RootWidget=Veil;
    auto* Safe=WidgetTree->ConstructWidget<USafeZone>(); Veil->AddChild(Safe);
    SafeCanvas=WidgetTree->ConstructWidget<UCanvasPanel>(); Safe->AddChild(SafeCanvas);
    auto* Margin=WidgetTree->ConstructWidget<UBorder>();
    Margin->SetPadding(FMargin(16.f)); Margin->SetBrushColor(FLinearColor(.008f,.009f,.018f,.97f));
    Placement=SafeCanvas->AddChildToCanvas(FOGNativeUiStyle::Surface(*WidgetTree,Margin,EOGNativeSurface::Panel));
    Placement->SetAnchors(FAnchors(.05f,.09f,.95f,.91f)); Placement->SetOffsets(FMargin(0));
    auto* Column=WidgetTree->ConstructWidget<UVerticalBox>(); Margin->AddChild(Column);
    auto* Header=WidgetTree->ConstructWidget<UHorizontalBox>();
    Column->AddChildToVerticalBox(Header)->SetPadding(FMargin(0,0,0,10));
    auto* Title=WidgetTree->ConstructWidget<UTextBlock>();
    FOGNativeUiStyle::StyleText(*Title,EOGNativeTextRole::Heading,true);
    Title->SetText(NSLOCTEXT("OGObservation","Heading","Status"));
    auto* Heading=Header->AddChildToHorizontalBox(Title);
    Heading->SetSize(FSlateChildSize(ESlateSizeRule::Fill)); Heading->SetVerticalAlignment(VAlign_Center);
    MakeButton(*Header,TEXT("Back"))->OnClicked.AddDynamic(this,&ThisClass::Close);
    Scroll=WidgetTree->ConstructWidget<UScrollBox>();
    Column->AddChildToVerticalBox(Scroll)->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
    Body=WidgetTree->ConstructWidget<UVerticalBox>(); Scroll->AddChild(Body);
    Footer=WidgetTree->ConstructWidget<UHorizontalBox>();
    Column->AddChildToVerticalBox(Footer)->SetPadding(FMargin(0,10,0,0));
    Earlier=MakeButton(*Footer,TEXT("Previous")); Earlier->OnClicked.AddDynamic(this,&ThisClass::Previous);
    PageLabel=WidgetTree->ConstructWidget<UTextBlock>();
    FOGNativeUiStyle::StyleText(*PageLabel,EOGNativeTextRole::Caption);
    PageLabel->SetJustification(ETextJustify::Center);
    auto* Counter=Footer->AddChildToHorizontalBox(PageLabel);
    Counter->SetSize(FSlateChildSize(ESlateSizeRule::Fill)); Counter->SetVerticalAlignment(VAlign_Center);
    Later=MakeButton(*Footer,TEXT("Next")); Later->OnClicked.AddDynamic(this,&ThisClass::Next);
}

void UOGNativeTargetPanel::NativeTick(const FGeometry& Geometry,float DeltaSeconds)
{
    Super::NativeTick(Geometry,DeltaSeconds);
    if (!SafeCanvas || !Placement) return;
    const FVector2D Size=SafeCanvas->GetCachedGeometry().GetLocalSize();
    if (Size.X<=0. || Size.Y<=0. || Size.Equals(AppliedSize,1.)) return;
    AppliedSize=Size;
    const float Side=FMath::Max(.045f,(1.f-610.f/static_cast<float>(Size.X))*.5f);
    const float Y=Size.X>=Size.Y?.055f:.14f;
    Placement->SetAnchors(FAnchors(Side,Y,1.f-Side,1.f-Y));
    Placement->SetOffsets(FMargin(0));
}

void UOGNativeTargetPanel::Show(const TArray<FString>& Lines,int32 Count)
{
    PageCount=1+FMath::Max(0,Count-1)/ObservationsPerPage;
    Footer->SetVisibility(PageCount>1?ESlateVisibility::SelfHitTestInvisible:ESlateVisibility::Collapsed);
    Earlier->SetIsEnabled(Page>0); Later->SetIsEnabled(Page+1<PageCount);
    const FString Counter=FString::Printf(TEXT("%d / %d"),Page+1,PageCount);
    if (PageLabel->GetText().ToString()!=Counter) PageLabel->SetText(FText::FromString(Counter));
    if (Lines==Displayed && Page==DisplayedPage) return;
    const float Offset=DisplayedPage==Page?Scroll->GetScrollOffset():0.f;
    const bool bNewLayout=Body->GetChildrenCount()!=Lines.Num();
    if (bNewLayout) Body->ClearChildren();
    for (int32 I=0;I<Lines.Num();++I)
    {
        auto* Label=bNewLayout?WidgetTree->ConstructWidget<UTextBlock>():Cast<UTextBlock>(Body->GetChildAt(I));
        if (!Label) continue;
        if (bNewLayout)
        {
            FOGNativeUiStyle::StyleText(*Label,I==0?EOGNativeTextRole::Heading:EOGNativeTextRole::Body,I==0);
            Label->SetAutoWrapText(true); Label->SetWrappingPolicy(ETextWrappingPolicy::AllowPerCharacterWrapping);
            Body->AddChildToVerticalBox(Label)->SetPadding(FMargin(0,6,0,7));
        }
        if (bNewLayout || !Displayed.IsValidIndex(I) || Displayed[I]!=Lines[I])
            Label->SetText(FText::FromString(Lines[I]));
    }
    Displayed=Lines; DisplayedPage=Page;
    Scroll->SetScrollOffset(Offset);
    if (bNewLayout) if (auto* Theme=UOGReactiveUiSubsystem::Find(this)) Theme->TrackTree(this);
}

bool UOGNativeTargetPanel::Open(AOGWorldPrototypeCharacter& Character,const FOGEntityId& BattleId,
    const FOGEntityId& SubjectId,int32 EffectIndex)
{
    const auto* GI=GetGameInstance();
    const auto* Session=GI?GI->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
    if (!Body || !Session || !Session->IsBoundToStoredRuler() || !SubjectId.IsValid()) return false;
    Observer=&Character; Owner=Session->BoundRulerId; Subject=SubjectId; Battle=BattleId;
    if (!Battle.IsValid()) Locked=Character.GetHardLockedTarget();
    if (EffectIndex!=INDEX_NONE)
    {
        const auto* View=Character.ObservedTargetForHud(Battle,Subject);
        if (!View || !View->StatusEffects.IsValidIndex(EffectIndex) ||
            !View->StatusEffects[EffectIndex].bTapForDetails) return false;
        Selected=EffectIndex; PinnedEffect=View->StatusEffects[Selected];
        Page=Selected/ObservationsPerPage;
    }
    return Synchronize(Character);
}

bool UOGNativeTargetPanel::Synchronize(AOGWorldPrototypeCharacter& Character)
{
    auto* PC=GetOwningPlayer();
    const auto* GI=GetGameInstance();
    const auto* Core=GI?GI->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
    const auto* Session=GI?GI->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
    if (!PC || PC->GetPawn()!=&Character || Observer.Get()!=&Character || !IsInViewport() || !IsVisible() ||
        !Session || !Session->IsBoundToStoredRuler() || Owner!=Session->BoundRulerId ||
        !Core || !Core->IsCoreReady() || Core->IsNativeTurnInspectionPaused()) return false;

    const auto* View=Character.ObservedTargetForHud(Battle,Subject);
    const auto* Encounter=Battle.IsValid()?Core->GetOwnedLuminousTurnBattle():nullptr;
    const FOGCombatUnitState* Personal=nullptr;
    int64 Sequence=-1,Quarter=-1;
    if (Battle.IsValid())
    {
        if (!Encounter || Core->GetOwnedBattleRulerId()!=Owner) return false;
        const auto& State=Encounter->GetState();
        if (State.BattleId!=Battle || State.Status!=EOGTurnBattleStatus::Running) return false;
        const auto* Unit=State.Units.FindByPredicate([&](const auto& Row){return Row.UnitEntityId==Subject;});
        if (!Unit || Unit->Presence!=EOGCombatPresence::Active) return false;
        Sequence=Encounter->GetLog().GetNextSequence();
        if (State.ExecutionMode==EOGCombatExecutionMode::World) Quarter=State.WorldElapsedMilliseconds/250;
        const int64 Tick=Core->GetCanonicalWorldTick();
        if (Tick<0 || Sequence<0) return false;
        if (OwnershipTick!=Tick || OwnershipSequence!=Sequence)
        {
            // Allied placement alone does not grant access to a private effect ledger.
            bool bOwned=false; FString Error;
            if (!Core->TryIsPlayerBattleParticipant(Subject,bOwned,Error) ||
                (OwnershipTick>=0 && bOwned!=bPersonal)) return false;
            bPersonal=bOwned; OwnershipTick=Tick; OwnershipSequence=Sequence;
        }
        if (bPersonal) Personal=Unit;
    }
    else if (!Locked.IsValid() || Locked.Get()!=Character.GetHardLockedTarget() ||
        Character.HasNativeOwnedLuminousEncounter()) return false;
    if (!Personal && !View) return false;
    if (Selected!=INDEX_NONE && (!View || !View->StatusEffects.IsValidIndex(Selected) ||
        !FOGNativeTargetObservation::SameStatus(PinnedEffect,View->StatusEffects[Selected]))) return false;
    if (Page==DisplayedPage && ReadoutSequence==Sequence && ReadoutQuarter==Quarter &&
        ReadoutRevision==Character.TargetObservationRevisionForHud()) return true;

    const int32 Effects=Personal?Personal->NativeEffects.Num():View->StatusEffects.Num();
    const int32 Resources=Personal?Personal->BattleResources.Num():0;
    if (Resources>MAX_int32-Effects) return false;
    const int32 Count=Effects+Resources;
    Page=FMath::Clamp(Page,0,FMath::Max(0,Count-1)/ObservationsPerPage);
    const int32 First=Page*ObservationsPerPage;
    const int32 End=First+FMath::Min(ObservationsPerPage,Count-First);
    TArray<FString> Lines;
    if (Personal)
    {
        const FText Name=UOGNativeUiContentDefinition::LabelOr(TEXT("identity"),Personal->IdentityId,
            FText::FromString(Subject==Owner?TEXT("Ruler"):TEXT("Your combatant")));
        Lines.Add(Name.ToString()+TEXT(" · HP ")+FOGUiNumberFormatter::Format(Personal->CurrentHp,true,true)+
            TEXT(" / ")+FOGUiNumberFormatter::Format(Personal->Stats.MaxHp,true,true));
    }
    else
    {
        Lines.Add(TEXT("Observed · HP ")+FOGUiNumberFormatter::CombatHpText(View->HpDisplay));
        const FString Phase=FOGNativeTargetObservation::Known(View->Phase);
        const FString Resource=FOGNativeTargetObservation::Known(View->ResourceState);
        if (!Phase.IsEmpty()) Lines.Add(TEXT("Phase · ")+Phase);
        if (!Resource.IsEmpty()) Lines.Add(TEXT("Resource · ")+Resource);
    }
    if (!Battle.IsValid() || (Encounter && Encounter->GetState().ExecutionMode==EOGCombatExecutionMode::World))
        Lines.Add(TEXT("The World continues while you look."));
    else if (Core->IsPlayerTurnAutoEnabled()) Lines.Add(TEXT("Auto combat continues."));
    if (!Effects) Lines.Add(Personal?TEXT("No active effects."):TEXT("No effects observed."));
    auto Describe=[&](int32 I)
    {
        if (Personal)
        {
            if (I<Effects) Lines.Add(PersonalEffectText(*Encounter,Personal->NativeEffects[I]));
            else
            {
                const auto& Pool=Personal->BattleResources[I-Effects];
                FString Name=Pool.DisplayName.ToString();
                if (Name.IsEmpty() || Name==Pool.ResourceId.ToString()) Name=TEXT("Resource");
                Lines.Add(FString::Printf(TEXT("%s · %lld / %lld"),*Name,static_cast<long long>(Pool.Value),
                    static_cast<long long>(Pool.Maximum)));
            }
            return;
        }
        const auto& Entry=View->StatusEffects[I];
        FString Detail;
        const FString Name=FOGNativeTargetObservation::Status(Entry,Detail);
        if (Name.IsEmpty()) return;
        FString Row=Name+TEXT(" ")+FOGNativeTargetObservation::Timing(Entry);
        if (Entry.bTapForDetails && !Detail.IsEmpty()) Row+=TEXT("\n")+Detail;
        Lines.Add(MoveTemp(Row));
    };
    // A directly tapped status is first on its page. No searching by an effect
    // id that could occur twice with different sources or clocks.
    if (Selected>=First && Selected<End) Describe(Selected);
    for (int32 I=First;I<End;++I) if (I!=Selected) Describe(I);
    Show(Lines,Count);
    ReadoutRevision=Character.TargetObservationRevisionForHud();
    ReadoutSequence=Sequence; ReadoutQuarter=Quarter;
    return true;
}

void UOGNativeTargetPanel::Step(int32 Delta)
{
    if (!IsInViewport() || !Observer.IsValid()) return;
    Page=FMath::Clamp(Page+Delta,0,PageCount-1);
    if (!Synchronize(*Observer.Get())) Close();
}

void UOGNativeTargetPanel::Previous() { Step(-1); }
void UOGNativeTargetPanel::Next() { Step(1); }
void UOGNativeTargetPanel::Close()
{
    auto* PC=GetOwningPlayer();
    if (auto* HUD=PC?Cast<AOGWorldPresentationHud>(PC->GetHUD()):nullptr)
        HUD->DismissTargetInspection(this);
    else RemoveFromParent();
}

FReply UOGNativeTargetPanel::NativeOnKeyDown(const FGeometry& Geometry,const FKeyEvent& Key)
{
    if (Key.GetKey()==EKeys::Android_Back || Key.GetKey()==EKeys::Escape ||
        Key.GetKey()==EKeys::Gamepad_FaceButton_Right)
    {
        if (!Key.IsRepeat()) Close();
        return FReply::Handled();
    }
    return Super::NativeOnKeyDown(Geometry,Key);
}
