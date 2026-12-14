#include "UI/OGGate12NativeRulerWidget.h"

#include "UI/OGNativeUiStyle.h"
#include "UI/OGUiViewModelService.h"
#include "UI/OGReactiveUiSubsystem.h"
#include "Runtime/OGGate12RulerSessionSubsystem.h"
#include "Runtime/OGGate12LocalRulerBootstrap.h"
#include "World/OGSovereigntyService.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "Combat/OGNativeCombatAbility.h"
#include "Progression/OGClassRecognitionService.h"
#include "Progression/OGGrandCompetition.h"
#include "World/OGExistentialContinuity.h"
#include "GameFramework/PlayerController.h"
#include "World/OGStartingRegionPresentation.h"
#include "Objects/OGObjectActionDefinition.h"
#include "Blueprint/WidgetTree.h"
#include "Components/Border.h"
#include "Components/EditableTextBox.h"
#include "Components/HorizontalBox.h"
#include "Components/HorizontalBoxSlot.h"
#include "Components/TextBlock.h"
#include "Components/VerticalBox.h"
#include "Components/VerticalBoxSlot.h"
#include "Components/WrapBox.h"
#include "Engine/GameInstance.h"

namespace
{
const FLinearColor CharacterInk(.92f,.92f,.94f,1),CharacterQuiet(.65f,.67f,.72f,1),CharacterAccent(.74f,.64f,.45f,1);
FString ContentCaption(FName Kind,const FOGContentId& Id,const TCHAR* Fallback)
{
    return UOGNativeUiContentDefinition::LabelOr(Kind,Id,FText::FromString(Fallback)).ToString();
}
FString TechniqueCaption(const FOGContentId& Id,FString* Description=nullptr)
{
    if (Description) Description->Reset();
    FOGNativeUiLabel Label;
    if (UOGNativeUiContentDefinition::FindLabel(TEXT("skill"),Id,Label))
    { if (Description) *Description=Label.Description.ToString(); return Label.Label.ToString(); }
    if (auto* Library=UOGDefinitionLibrary::Get())
        if (const auto* Ability=Cast<UOGNativeCombatAbility>(Library->Resolve(TEXT("ability"),Id)))
        {
            if (Description) *Description=Ability->Description.ToString();
            if (!Ability->DisplayName.IsEmpty()) return Ability->DisplayName.ToString();
        }
    return TEXT("Unnamed technique");
}
FString TechniqueState(FName State)
{
    if (State==TEXT("active")) return TEXT("Active");
    if (State==TEXT("integrated")) return TEXT("Integrated");
    if (State==TEXT("learned")) return TEXT("Learned");
    if (State==TEXT("unlocked")) return TEXT("Unlocked");
    if (State==TEXT("sealed")) return TEXT("Sealed");
    if (State==TEXT("suppressed")) return TEXT("Suppressed");
    if (State==TEXT("dormant")) return TEXT("Dormant");
    return TEXT("Recorded");
}
FString SourceCaption(FName Kind,const FString& Source)
{
    FOGNativeUiLabel Label;
    if (UOGNativeUiContentDefinition::FindLabel(Kind,FOGContentId(Source),Label)) return Label.Label.ToString();
    if (Kind==TEXT("class")) return TEXT("Class learning");
    if (Kind==TEXT("factor")) return TEXT("Factor inheritance");
    if (Kind==TEXT("equipment")) return TEXT("Equipment");
    if (Kind==TEXT("training")) return TEXT("Training");
    if (Kind==TEXT("convergence")) return TEXT("Grand Convergence");
    if (Kind==TEXT("synthesis") || Kind==TEXT("invention")) return TEXT("Invented technique");
    if (Kind==TEXT("route")) return TEXT("Development path");
    return TEXT("Recorded learning");
}
FString HistoryCaption(FName Type)
{
    FOGNativeUiLabel Label;
    if (UOGNativeUiContentDefinition::FindLabel(TEXT("event"),FOGContentId(Type.ToString()),Label)) return Label.Label.ToString();
    if (Type==TEXT("dispatch.return_ordered")) return TEXT("Ordered to return from Dispatch");
    if (Type==TEXT("dispatch.participants_recovered")) return TEXT("Dispatch recovery interval ended");
    if (Type==TEXT("character_acquired") || Type==TEXT("gacha_pull")) return TEXT("Manifestation acquired");
    if (Type==TEXT("character_development_applied")) return TEXT("Development completed");
    if (Type==TEXT("equipment_changed")) return TEXT("Equipment changed");
    if (Type==TEXT("skill_learned") || Type==TEXT("character.skill_learned")) return TEXT("Technique learned");
    if (Type==TEXT("character_converged") || Type==TEXT("grand_convergence")) return TEXT("Grand Convergence completed");
    if (Type==TEXT("rank_changed") || Type==TEXT("character.rank_changed")) return TEXT("Rank changed");
    if (Type==TEXT("manifestation_presentation_changed")) return TEXT("Appearance changed");
    if (Type==TEXT("character.form_changed") || Type==TEXT("character.version_transition")) return TEXT("Form changed");
    if (Type==TEXT("character_injured")) return TEXT("Injury recorded");
    if (Type==TEXT("character_healed")) return TEXT("Recovery recorded");
    if (Type==TEXT("class.recognized")) return TEXT("Class mastery recognized");
    if (Type==TEXT("class.grand_appointed")) return TEXT("Grand mandate attained");
    if (Type==TEXT("class.grand_vacated")) return TEXT("Grand mandate relinquished");
    if (Type==TEXT("class.grand_mandate_updated")) return TEXT("Grand mandate changed");
    if (Type==TEXT("class.grand_competition_opened")) return TEXT("Grand contest begun");
    if (Type==TEXT("class.grand_competition_resolved")) return TEXT("Grand contest concluded");
    if (Type==TEXT("individual.died")) return TEXT("Physical death recorded");
    if (Type==TEXT("individual.revived")) return TEXT("Restoration recorded");
    if (Type==TEXT("individual.regressed") || Type==TEXT("individual.reincarnated")) return TEXT("New incarnation begun");
    return TEXT("Character event recorded");
}
FString ManifestationCaption(const FOGRosterIdentityViewModel& Identity,const FOGEntityId& Id)
{
    const int32 Index=Identity.Manifestations.IndexOfByPredicate([&](const auto& M){return M.ManifestationId==Id;});
    if (Index==INDEX_NONE) return TEXT("Manifestation");
    const auto& M=Identity.Manifestations[Index];
    return M.BuildLabel.IsEmpty()?FString::Printf(TEXT("Manifestation %d"),Index+1):M.BuildLabel;
}
}

FOGEntityId UOGGate12NativeRulerWidget::ViewedManifestation(const FOGRosterIdentityViewModel& Identity) const
{
    return OpenIdentityStableId==Identity.IdentityId && InspectedManifestation.IsValid()
        ? InspectedManifestation : Identity.SelectedManifestationId;
}

void UOGGate12NativeRulerWidget::BuildCharacterSections(UVerticalBox* Parent,
    const FOGRosterIdentityViewModel& Identity,const FOGRosterManifestationViewModel& Selected)
{
    auto* Session=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
    auto* Core=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
    auto* Store=Core?Core->GetWorldStore():nullptr;
    if (!Parent || !Session || !Session->IsBoundToStoredRuler() || !Store || !Store->IsOpen() || Store->IsWriteTransactionActive()) return;
    if (CharacterSectionManifestation!=Selected.ManifestationId)
    {
        ResetVersionChoices();
        CharacterSectionManifestation=Selected.ManifestationId;
        CharacterHistoryBefore=CharacterHistoryNext=FOGWorldEventCursor();
        CharacterHistoryBack.Reset();
        CharacterSkillVisibleCount=24;
        CharacterContestVisibleCount=12;
        CharacterSkillQuery.Reset(); CharacterSkillState=NAME_None;
        ComparedManifestation=FOGEntityId();
    }
    CharacterSkillRows=nullptr; CharacterSkillSummary=nullptr;
    const bool bControlled=Session->SelectedIdentityId==Identity.IdentityId &&
        Session->SelectedManifestationId==Selected.ManifestationId;
    FOGCharacterManifestationRecord Available;
    FString AvailabilityError;
    const bool bSelectable=!Selected.bLocked && FOGGate12LocalRulerBootstrap::ReadSelectableWorldManifestation(
        *Store,Session->BoundRulerId,Identity.IdentityId,Selected.ManifestationId,Core->GetCanonicalWorldTick(),Available,AvailabilityError) &&
        Available.ActiveVersionId==Selected.ActiveVersionId;
    AddMessage(Parent,ManifestationCaption(Identity,Selected.ManifestationId),22,CharacterAccent);
    if (Selected.bLocked) AddAction(Parent,TEXT("UNLOCK THIS MANIFESTATION"),TEXT("character/lock/")+Selected.ManifestationId.ToString());
    else if (!bSelectable) AddMessage(Parent,TEXT("This Manifestation cannot take control in the World right now."),17,CharacterQuiet);
    else if (bControlled) AddMessage(Parent,TEXT("Selected for World control"),17,CharacterAccent);
    else AddAction(Parent,TEXT("CONTROL IN WORLD"),TEXT("select/")+Selected.ManifestationId.ToString());
    auto* Tabs=WidgetTree->ConstructWidget<UWrapBox>();
    Tabs->SetExplicitWrapSize(false);
    if (CharacterSection!=0 && GetCachedGeometry().GetLocalSize().X<=GetCachedGeometry().GetLocalSize().Y)
        PageSectionAnchor=Parent;
    Parent->AddChildToVerticalBox(Tabs)->SetPadding(FMargin(0,0,0,8));
    static const TCHAR* Names[]={TEXT("Overview"),TEXT("Skills / World Fantasm"),TEXT("Equipment"),TEXT("Progression")};
    for (int32 I=0;I<4;++I)
        AddCompactAction(Tabs,Names[I],FString::Printf(TEXT("character/section/%d"),I),CharacterSection==I);
    auto* Utilities=WidgetTree->ConstructWidget<UWrapBox>();
    Parent->AddChildToVerticalBox(Utilities)->SetPadding(FMargin(0,0,0,16));
    static const TCHAR* More[]={TEXT("Forms"),TEXT("Manifestations"),TEXT("History")};
    for (int32 I=0;I<3;++I)
        AddCompactAction(Utilities,More[I],FString::Printf(TEXT("character/section/%d"),I+4),CharacterSection==I+4);
    AddCompactAction(Utilities,TEXT("Classes & Grand"),TEXT("character/section/7"),CharacterSection==7);
    AddCompactAction(Utilities,TEXT("World interactions"),TEXT("interaction/open"));
    FOGManifestationDetailViewModel Detail;
    FString Error;
    if (!FOGUiViewModelService(*Store).BuildManifestationDetail(Session->BoundRulerId,Selected.ManifestationId,
        FString(),1,FOGResolvedStatsProjectionResolver(),Detail,Error,Core->GetCanonicalWorldTick()))
    { AddMessage(Parent,FOGNativeUiStyle::ActionFailure(TEXT("character"),Error).ToString(),17,CharacterQuiet); return; }
    if (Detail.IdentityId!=Identity.IdentityId) return;
    if (CharacterSection==0)
    {
        AddMessage(Parent,FString::Printf(TEXT("Level %d  ·  %s"),Detail.Level,*Detail.CurrentRarity.ToString()),20,CharacterInk);
        if (Detail.RankId.IsValid()) AddMessage(Parent,TEXT("Rank  ·  ")+ContentCaption(TEXT("rank"),Detail.RankId,TEXT("Recorded rank")),19,CharacterInk);
        for (const auto& Class:Detail.ClassIds) AddMessage(Parent,ContentCaption(TEXT("class"),Class,TEXT("Recognized class")),18,CharacterQuiet);
        FOGExistentialContinuityView Continuity;
        if (FOGExistentialContinuityService(*Store).Read(Selected.ManifestationId,Core->GetCanonicalWorldTick(),Continuity,Error,Core->GetOptionalPackageHost()))
        {
            if (Continuity.Status==TEXT("alive"))
                AddMessage(Parent,Detail.WorldModeAnchorTerritoryId.IsValid()?TEXT("Anchored in a territory"):TEXT("Alive"),17,CharacterQuiet);
            else
            {
                AddMessage(Parent,Continuity.LifeState==TEXT("dead")?TEXT("PHYSICAL DEATH"):
                    Continuity.Status==TEXT("terminal")?TEXT("CONCLUDED LIFE"):TEXT("LIFE & RECOVERY"),21,CharacterAccent);
                AddMessage(Parent,Continuity.Description.ToString(),17,CharacterQuiet);
            }
        }
        else AddMessage(Parent,FOGNativeUiStyle::ActionFailure(TEXT("individual recovery"),Error).ToString(),17,CharacterQuiet);
        AddMessage(Parent,TEXT("STATISTICS"),22,CharacterAccent);
        FOGCombatStats Stats;
        if (Session->ReadOwnedManifestationStats(Identity.IdentityId,Selected.ManifestationId,Stats,Error))
        {
            auto Stat=[&](const TCHAR* Name,const FOGLargeNumber& Value)
            { AddMessage(Parent,FString(Name)+TEXT("  ")+FOGUiNumberFormatter::Format(Value,true,false),19,CharacterInk); };
            Stat(TEXT("Maximum HP"),Stats.MaxHp); Stat(TEXT("Attack"),Stats.Attack); Stat(TEXT("Defense"),Stats.Defense);
            Stat(TEXT("Speed"),FOGLargeNumber::FromInt64(Stats.Speed));
            AddMessage(Parent,FString::Printf(TEXT("Critical chance  %.2f%%  ·  Critical bonus  %.2f%%"),Stats.CritRateBps/100.f,Stats.CritDamageBonusBps/100.f),17,CharacterQuiet);
            AddMessage(Parent,FString::Printf(TEXT("Hit  %.2f%%  ·  Dodge  %.2f%%  ·  Block  %.2f%%"),Stats.HitBps/100.f,Stats.DodgeBps/100.f,Stats.BlockRateBps/100.f),17,CharacterQuiet);
        }
        else
        {
            UE_LOG(LogTemp,Verbose,TEXT("Owned character statistics unavailable: %s"),*Error);
            AddMessage(Parent,TEXT("Statistics become available when this Manifestation's World abilities and equipment are ready."),17,CharacterQuiet);
        }
        BuildManifestationManagement(Identity,Selected,Parent);
    }
    else if (CharacterSection==1)
    {
        BuildTechniqueKit(*Parent,Identity,Selected,bSelectable && bControlled);
        AddMessage(Parent,TEXT("WORLD FANTASM"),22,CharacterAccent);
        AddMessage(Parent,Detail.WorldFantasmGradeId.IsValid()?ContentCaption(TEXT("world_fantasm"),Detail.WorldFantasmGradeId,TEXT("Unlocked World Fantasm")):
            FString(TEXT("No World Fantasm is recorded for this Manifestation.")),18,CharacterInk);
        auto* Search=WidgetTree->ConstructWidget<UEditableTextBox>();
        Search->SetHintText(NSLOCTEXT("NoWorld","SkillSearch","Search learned techniques"));
        Search->SetText(FText::FromString(CharacterSkillQuery));
        FOGNativeUiStyle::StyleSearch(*Search);
        Search->OnTextChanged.AddDynamic(this,&ThisClass::HandleCharacterSkillSearch);
        Parent->AddChildToVerticalBox(Search)->SetPadding(FMargin(0,12));
        auto* Filters=WidgetTree->ConstructWidget<UWrapBox>();
        Parent->AddChildToVerticalBox(Filters);
        AddCompactAction(Filters,CharacterSkillState.IsNone()?TEXT("State: All"):TEXT("State: ")+TechniqueState(CharacterSkillState),TEXT("character/skill-state"));
        CharacterSkillSummary=WidgetTree->ConstructWidget<UTextBlock>();
        FOGNativeUiStyle::StyleText(*CharacterSkillSummary,EOGNativeTextRole::Caption);
        Parent->AddChildToVerticalBox(CharacterSkillSummary)->SetPadding(FMargin(0,10));
        CharacterSkillRows=WidgetTree->ConstructWidget<UVerticalBox>();
        Parent->AddChildToVerticalBox(CharacterSkillRows);
        BuildCharacterSkillRows();
    }
    else if (CharacterSection==2)
    {
        AddMessage(Parent,TEXT("EQUIPMENT"),22,CharacterAccent);
        if (Detail.Equipment.IsEmpty()) AddMessage(Parent,TEXT("No equipment is worn by this Manifestation."),18,CharacterQuiet);
        for (const auto& Item:Detail.Equipment)
        {
            FString Name=ContentCaption(TEXT("item"),Item.DefinitionId,TEXT("Equipped item"));
            if (auto* Library=UOGDefinitionLibrary::Get())
                if (const auto* Object=Cast<UOGObjectDefinition>(Library->Resolve(TEXT("object"),Item.DefinitionId)))
                    if (!Object->DisplayName.IsEmpty()) Name=Object->DisplayName.ToString();
            AddMessage(Parent,ContentCaption(TEXT("equipment_slot"),Item.SlotId,TEXT("Equipment slot"))+TEXT("  ·  ")+Name,20,CharacterInk);
            if (Item.ItemRankId.IsValid()) AddMessage(Parent,ContentCaption(TEXT("item_rank"),Item.ItemRankId,TEXT("Rank recorded")),17,CharacterQuiet);
            if (Item.QualityId.IsValid()) AddMessage(Parent,ContentCaption(TEXT("item_quality"),Item.QualityId,TEXT("Quality recorded")),17,CharacterQuiet);
            if (Item.bAffinityKnown&&Item.AffinityMilestoneId.IsValid())
                AddMessage(Parent,TEXT("Affinity  ·  ")+ContentCaption(TEXT("affinity"),Item.AffinityMilestoneId,TEXT("A bond has developed")),17,CharacterQuiet);
        }
        for (const auto& Proficiency:Detail.Proficiencies)
            AddMessage(Parent,ContentCaption(TEXT("proficiency"),Proficiency.ProficiencyId,TEXT("Equipment proficiency"))+TEXT("  ·  ")+
                ContentCaption(TEXT("proficiency_grade"),Proficiency.GradeId,TEXT("Practiced")),17,CharacterQuiet);
        if (bSelectable && bControlled) AddAction(Parent,TEXT("MANAGE EQUIPMENT"),TEXT("character/equipment"));
        else AddMessage(Parent,TEXT("Take control of this Manifestation before changing its equipment."),17,CharacterQuiet);
    }
    else if (CharacterSection==3) BuildCharacterDevelopment(Identity,&Selected,Parent);
    else if (CharacterSection==4)
    {
        AddMessage(Parent,TEXT("KNOWN FORMS & PATHS"),22,CharacterAccent);
        AddMessage(Parent,ContentCaption(TEXT("version"),Selected.ActiveVersionId,TEXT("Current form")),20,CharacterInk);
        BuildVersionChoices(*Parent,Identity,Selected,Detail);
        const int64 Now=Core->GetCanonicalWorldTick();
        for (const auto& Form:Detail.Forms)
            if (Form.UnlockedWorldTick>=0 && Form.UnlockedWorldTick<=Now &&
                (Form.State==TEXT("unlocked") || Form.State==TEXT("active")))
                AddMessage(Parent,ContentCaption(TEXT("form"),Form.FormId,TEXT("Unlocked form"))+TEXT("  ·  ")+TechniqueState(Form.State),18,CharacterInk);
        for (const auto& Node:Detail.RouteNodes)
            if (Node.bEntered || Node.bCompleted)
                AddMessage(Parent,ContentCaption(TEXT("route_node"),Node.NodeId,TEXT("Known development path"))+
                    (Node.bCompleted?TEXT("  ·  Completed"):TEXT("  ·  In progress")),18,CharacterQuiet);
        if (Detail.Forms.IsEmpty()&&Detail.RouteNodes.IsEmpty()) AddMessage(Parent,TEXT("Further forms and paths appear as they are discovered."),17,CharacterQuiet);
    }
    else if (CharacterSection==5)
    {
        AddMessage(Parent,TEXT("MANIFESTATIONS"),22,CharacterAccent);
        for (int32 Index=0;Index<Identity.Manifestations.Num();++Index)
        {
            const auto& Copy=Identity.Manifestations[Index];
            AddMessage(Parent,ManifestationCaption(Identity,Copy.ManifestationId),20,CharacterInk);
            AddMessage(Parent,FString::Printf(TEXT("Level %d  ·  %s%s%s"),Copy.Level,*Copy.CurrentRarity.ToString(),
                Copy.bProtected?TEXT("  ·  Protected"):TEXT(""),Copy.bLocked?TEXT("  ·  Locked"):TEXT("")),16,CharacterQuiet);
            auto* Tools=WidgetTree->ConstructWidget<UWrapBox>(); Parent->AddChildToVerticalBox(Tools);
            if (Copy.ManifestationId!=Selected.ManifestationId)
                AddCompactAction(Tools,TEXT("Inspect"),TEXT("character/inspect/")+Copy.ManifestationId.ToString());
            else AddMessage(Parent,TEXT("Viewing this Manifestation"),16,CharacterAccent);
            if (Copy.ManifestationId==Session->SelectedManifestationId)
                AddMessage(Parent,TEXT("Selected for World control"),16,CharacterQuiet);
            AddCompactAction(Tools,Copy.bLocked?TEXT("Unlock"):TEXT("Lock"),TEXT("character/lock/")+Copy.ManifestationId.ToString(),Copy.bLocked);
            if (Copy.ManifestationId!=Selected.ManifestationId)
                AddCompactAction(Tools,TEXT("Compare"),TEXT("character/compare/")+Copy.ManifestationId.ToString(),Copy.ManifestationId==ComparedManifestation);
        }
        BuildCharacterComparison(Parent,Identity,Selected);
        BuildManifestationManagement(Identity,Selected,Parent);
    }
    else if (CharacterSection==7)
    {
        const int64 Tick=Core->GetCanonicalWorldTick();
        AddMessage(Parent,TEXT("CLASSES & GRAND MANDATES"),22,CharacterAccent);
        AddMessage(Parent,TEXT("An attained Crown and an appointed Grand mandate are distinct. A change of Grand bearer does not erase earned Crown mastery."),17,CharacterQuiet);
        TArray<FOGEntityClassRecord> Classes;
        if (!Store->ListEntityClasses(Selected.ManifestationId,Classes,Error))
        { AddMessage(Parent,FOGNativeUiStyle::ActionFailure(TEXT("class mastery"),Error).ToString(),17,CharacterQuiet); return; }
        Classes.Sort([](const auto& A,const auto& B){return A.ClassId.ToString()<B.ClassId.ToString();});
        for (const auto& Class:Classes)
        {
            if (Class.OwnerEntityId!=Selected.ManifestationId || Class.RecognizedWorldTick>Tick || Class.UpdatedWorldTick>Tick) continue;
            AddMessage(Parent,ContentCaption(TEXT("class"),Class.ClassId,TEXT("Recognized Class")),21,CharacterAccent);
            AddMessage(Parent,Class.AttainedTier==TEXT("crown")?TEXT("Crown mastery attained"):
                Class.AttainedTier==TEXT("normal")?TEXT("Class mastery recognized"):
                ContentCaption(TEXT("class_tier"),FOGContentId(Class.AttainedTier.ToString()),TEXT("Recorded mastery")),18,CharacterInk);
            const FName Expression=Class.CurrentExpressionState;
            const FString ExpressionText=Expression==TEXT("expressible")?TEXT("Class powers may be expressed"):
                Expression==TEXT("suppressed")?TEXT("Class expression is suppressed"):
                Expression==TEXT("sealed")?TEXT("Class expression is sealed"):
                Expression==TEXT("dormant")?TEXT("Class expression is dormant"):
                ContentCaption(TEXT("class_expression"),FOGContentId(Expression.ToString()),TEXT("Class expression recorded"));
            AddMessage(Parent,ExpressionText,17,CharacterQuiet);
            bool Active=false;
            if (!FOGClassRecognitionService::ReadActiveMandateAt(*Store,Class.ClassId,Selected.ManifestationId,Tick,Active,Error))
                AddMessage(Parent,FOGNativeUiStyle::ActionFailure(TEXT("Grand mandate"),Error).ToString(),17,CharacterQuiet);
            else AddMessage(Parent,Active?TEXT("GRAND BEARER · Current mandate"):TEXT("No active Grand mandate held by this Manifestation"),18,Active?CharacterAccent:CharacterQuiet);
        }
        if (Classes.IsEmpty()) AddMessage(Parent,TEXT("No Class mastery is recorded for this Manifestation yet."),17,CharacterQuiet);
        AddMessage(Parent,TEXT("GRAND COMPETITIONS"),22,CharacterAccent);
        TArray<FOGGrandCompetitionView> Contests;
        if (!FOGGrandCompetitionService(*Store).List(Selected.ManifestationId,Contests,Error))
        { AddMessage(Parent,FOGNativeUiStyle::ActionFailure(TEXT("Grand competitions"),Error).ToString(),17,CharacterQuiet); return; }
        Contests.RemoveAll([&](const auto& Contest){return Contest.UpdatedWorldTick>Tick || !Contest.Contenders.Contains(Selected.ManifestationId);});
        const auto* CurrentBattle=Core->GetOwnedNativeEncounter();
        TArray<FOGCombatHistoryView> History;
        if (!Core->ReadCombatHistory(History,Error)) { FOGNativeUiStyle::ActionFailure(TEXT("combat history"),Error); History.Reset(); }
        // A newly acquired individual does not disclose another Ruler's
        // private battle history merely by becoming selectable here.
        Contests.RemoveAll([&](const auto& Contest)
        {
            return Contest.UpdatedWorldTick<Selected.AcquisitionWorldTick ||
                (!History.ContainsByPredicate([&](const auto& Row){return Row.BattleId==Contest.BattleId;}) &&
                 (!CurrentBattle || CurrentBattle->GetState().BattleId!=Contest.BattleId || Core->GetOwnedBattleRulerId()!=Session->BoundRulerId));
        });
        const auto ClaimantName=[&](const FOGEntityId& Claimant)
        {
            for (const auto& Known:Session->OwnedRoster)
                if (Known.Manifestations.ContainsByPredicate([&](const auto& Copy){return Copy.ManifestationId==Claimant;}))
                    return ContentCaption(TEXT("identity"),Known.IdentityId,TEXT("Owned individual"))+TEXT(" · ")+ManifestationCaption(Known,Claimant);
            return FString(TEXT("Competing claimant"));
        };
        for (int32 Index=0;Index<FMath::Min(CharacterContestVisibleCount,Contests.Num());++Index)
        {
            const auto& Contest=Contests[Index];
            AddMessage(Parent,ContentCaption(TEXT("class"),Contest.ClassId,TEXT("Recorded Class")),20,CharacterAccent);
            const FString Status=Contest.State==TEXT("active")?TEXT("Awaiting the contest's conclusion"):
                Contest.State==TEXT("incumbent_retained")?TEXT("The incumbent prevailed and retained the mandate"):
                Contest.State==TEXT("appointed")?TEXT("A Grand bearer was appointed through this contest"):
                Contest.State==TEXT("superseded")?TEXT("The seat changed during the contest; this result made no new appointment"):
                TEXT("The contest concluded without a qualified successor");
            AddMessage(Parent,Status,18,CharacterInk);
            if (Contest.Winner.IsValid()) AddMessage(Parent,TEXT("Victorious claimant · ")+ClaimantName(Contest.Winner),17,CharacterQuiet);
            for (const auto& Claimant:Contest.Contenders) AddMessage(Parent,ClaimantName(Claimant),16,CharacterQuiet);
            if (CurrentBattle && CurrentBattle->GetState().BattleId==Contest.BattleId &&
                CurrentBattle->GetState().Status==EOGTurnBattleStatus::Running && Core->GetOwnedBattleRulerId()==Session->BoundRulerId)
                AddAction(Parent,TEXT("RETURN TO THE CONTEST"),TEXT("character/contest-world/")+Contest.BattleId.ToString());
            if (History.ContainsByPredicate([&](const auto& Row){return Row.BattleId==Contest.BattleId;}))
                AddAction(Parent,TEXT("OPEN CONTEST HISTORY"),TEXT("character/contest-history/")+Contest.BattleId.ToString());
        }
        if (Contests.IsEmpty()) AddMessage(Parent,TEXT("This Manifestation has no recorded Grand contests."),17,CharacterQuiet);
        if (CharacterContestVisibleCount<Contests.Num()) AddAction(Parent,TEXT("EARLIER CONTESTS"),TEXT("character/class-contests-more"));
    }
    else if (CharacterSection==6)
    {
        AddMessage(Parent,TEXT("CHARACTER HISTORY"),22,CharacterAccent);
        AddMessage(Parent,ManifestationCaption(Identity,Selected.ManifestationId),18,CharacterInk);
        TArray<FOGWorldEvent> Events;
        CharacterHistoryNext=FOGWorldEventCursor();
        // Cursor-based navigation covers the real ledger without a lifetime cap.
        // Only this currently owned Manifestation's receipts are exposed.
        if (!Store->ListWorldEventsPage(Selected.ManifestationId,NAME_None,true,24,CharacterHistoryBefore,Events,CharacterHistoryNext,Error))
            AddMessage(Parent,FOGNativeUiStyle::ActionFailure(TEXT("history"),Error).ToString(),17,CharacterQuiet);
        else
        {
            if (Events.IsEmpty()) AddMessage(Parent,TEXT("No further character events are recorded."),17,CharacterQuiet);
            for (const auto& Event:Events)
            {
                if (Event.WorldTick<Selected.AcquisitionWorldTick || Event.WorldTick>Core->GetCanonicalWorldTick()) continue;
                AddMessage(Parent,HistoryCaption(Event.EventType),18,CharacterInk);
                // Event identity and raw payload stay in diagnostics. Known owned
                // participants provide useful lineage without exposing other owners.
                TArray<FString> Participants;
                for (const auto& Id:Event.RelatedEntities)
                    if (Id!=Selected.ManifestationId&&Identity.Manifestations.ContainsByPredicate([&](const auto& M){return M.ManifestationId==Id;}))
                        Participants.AddUnique(ManifestationCaption(Identity,Id));
                if (!Participants.IsEmpty()) AddMessage(Parent,FString::Join(Participants,TEXT("  ·  ")),16,CharacterQuiet);
            }
            auto* Paging=WidgetTree->ConstructWidget<UWrapBox>(); Parent->AddChildToVerticalBox(Paging);
            if (!CharacterHistoryBack.IsEmpty()) AddCompactAction(Paging,TEXT("More recent"),TEXT("character/history-previous"));
            if (CharacterHistoryNext.EventId.IsValid()) AddCompactAction(Paging,TEXT("Earlier events"),TEXT("character/history-next"));
        }
    }
}

void UOGGate12NativeRulerWidget::HandleCharacterSkillSearch(const FText& Search)
{
    CharacterSkillQuery=Search.ToString(); CharacterSkillVisibleCount=24;
    BuildCharacterSkillRows(); // Keep the search field and keyboard focus alive.
}
void UOGGate12NativeRulerWidget::BuildCharacterSkillRows()
{
    if (!CharacterSkillRows || !CharacterSkillSummary) return;
    auto* Session=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
    auto* Core=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
    auto* Store=Core?Core->GetWorldStore():nullptr;
    if (!Session || !Session->IsBoundToStoredRuler() || !Store || !Store->IsOpen() || Store->IsWriteTransactionActive()) return;
    CharacterSkillRows->ClearChildren();
    FOGCharacterManifestationRecord Copy; bool Found=false; FString Error;
    bool Commandable=false;
    if (!Store->TryReadCharacterManifestation(CharacterSectionManifestation,Found,Copy,Error) || !Found ||
        !Copy.IsLiveLifecycle() || Copy.IdentityId!=OpenIdentityStableId || Copy.ActiveVersionId!=DisplayedDetailVersion ||
        !FOGSovereigntyService(*Store).CanCommandManifestation(Session->BoundRulerId,CharacterSectionManifestation,
            Core->GetCanonicalWorldTick(),NAME_None,Commandable,Error) || !Commandable)
    {
        CharacterSkillSummary->SetText(NSLOCTEXT("NoWorld","CharacterSkillsUnavailable",
            "The techniques of this Manifestation are not available to you right now."));
        return;
    }
    TArray<FOGEntitySkillRecord> Learned;
    if (!Store->ListEntitySkills(CharacterSectionManifestation,Learned,Error))
    {
        CharacterSkillSummary->SetText(NSLOCTEXT("NoWorld","CharacterSkillsReadFailed","Reopen this character to refresh learned techniques."));
        return;
    }
    struct FRow { FOGEntitySkillRecord Skill; FString Name,Description; };
    TArray<FRow> Matches;
    for (const auto& Skill:Learned)
    {
        if (!CharacterSkillState.IsNone() && Skill.CurrentState!=CharacterSkillState) continue;
        FRow Row; Row.Skill=Skill; Row.Name=TechniqueCaption(Skill.SkillId,&Row.Description);
        if (CharacterSkillQuery.IsEmpty() || Row.Name.Contains(CharacterSkillQuery,ESearchCase::IgnoreCase) ||
            Row.Description.Contains(CharacterSkillQuery,ESearchCase::IgnoreCase)) Matches.Add(MoveTemp(Row));
    }
    Matches.Sort([](const auto& A,const auto& B)
    { const int32 Compare=A.Name.Compare(B.Name,ESearchCase::IgnoreCase); return Compare?Compare<0:A.Skill.SkillId.ToString()<B.Skill.SkillId.ToString(); });
    const int32 Visible=FMath::Min(CharacterSkillVisibleCount,Matches.Num());
    CharacterSkillSummary->SetText(FText::FromString(FString::Printf(TEXT("%d learned  ·  %d matching  ·  %d shown"),Learned.Num(),Matches.Num(),Visible)));
    for (int32 I=0;I<Visible;++I)
    {
        const auto& Row=Matches[I];
        auto* Card=WidgetTree->ConstructWidget<UBorder>(); Card->SetBrushColor(FLinearColor(.015,.018,.028,.97)); Card->SetPadding(FMargin(14,14));
        auto* Lines=WidgetTree->ConstructWidget<UVerticalBox>(); Card->AddChild(Lines);
        CharacterSkillRows->AddChildToVerticalBox(Card)->SetPadding(FMargin(0,4));
        AddMessage(Lines,Row.Name,21,CharacterInk);
        AddMessage(Lines,TechniqueState(Row.Skill.CurrentState),16,CharacterAccent);
        if (!Row.Description.IsEmpty()) AddMessage(Lines,Row.Description,17,CharacterQuiet);
        TArray<FOGSkillProvenanceRecord> Provenance;
        if (Store->ListSkillProvenance(CharacterSectionManifestation,Row.Skill.SkillId,Provenance,Error))
        {
            TArray<FString> Sources;
            for (const auto& Receipt:Provenance)
                if (Receipt.OwnerEntityId==CharacterSectionManifestation && Receipt.SkillId==Row.Skill.SkillId &&
                    Receipt.SourceWorldTick<=Core->GetCanonicalWorldTick())
                    Sources.AddUnique(SourceCaption(Receipt.SourceKind,Receipt.SourceContentOrEntityId));
            if (!Sources.IsEmpty()) AddMessage(Lines,TEXT("Learned through ")+FString::Join(Sources,TEXT("  ·  ")),16,CharacterQuiet);
        }
    }
    if (Visible<Matches.Num()) AddAction(CharacterSkillRows,TEXT("SHOW MORE TECHNIQUES"),TEXT("character/skills-more"));
    if (Matches.IsEmpty()) AddMessage(CharacterSkillRows,Learned.IsEmpty()?TEXT("No learned techniques are recorded yet."):TEXT("No techniques match these filters."),17,CharacterQuiet);
    if (auto* Style=UOGReactiveUiSubsystem::Find(this)) Style->TrackTree(this);
}

void UOGGate12NativeRulerWidget::BuildCharacterComparison(UVerticalBox* Parent,
    const FOGRosterIdentityViewModel& Identity,const FOGRosterManifestationViewModel& Selected)
{
    if (!ComparedManifestation.IsValid() || ComparedManifestation==Selected.ManifestationId ||
        !Identity.Manifestations.ContainsByPredicate([&](const auto& M){return M.ManifestationId==ComparedManifestation;})) return;
    auto* Session=GetGameInstance()->GetSubsystem<UOGGate12RulerSessionSubsystem>();
    auto* Core=GetGameInstance()->GetSubsystem<UOGGameCoreSubsystem>();
    auto* Store=Core?Core->GetWorldStore():nullptr;
    FOGManifestationComparisonViewModel Comparison; FString Error;
    if (!Session || !Store || !FOGUiViewModelService(*Store).BuildManifestationComparison(Session->BoundRulerId,
        Selected.ManifestationId,ComparedManifestation,1,FOGResolvedStatsProjectionResolver(),Comparison,Error,Core->GetCanonicalWorldTick())) return;
    AddMessage(Parent,TEXT("COMPARE MANIFESTATIONS"),22,CharacterAccent);
    auto* Columns=WidgetTree->ConstructWidget<UHorizontalBox>(); Parent->AddChildToVerticalBox(Columns);
    const FOGManifestationDetailViewModel* Values[]={&Comparison.Left,&Comparison.Right};
    for (const auto* Value:Values)
    {
        auto* Panel=WidgetTree->ConstructWidget<UVerticalBox>();
        auto* Slot=Columns->AddChildToHorizontalBox(Panel); Slot->SetSize(FSlateChildSize(ESlateSizeRule::Fill)); Slot->SetPadding(FMargin(8,10));
        AddMessage(Panel,ManifestationCaption(Identity,Value->ManifestationId),20,CharacterAccent);
        AddMessage(Panel,FString::Printf(TEXT("Level %d  ·  %s"),Value->Level,*Value->CurrentRarity.ToString()),18,CharacterInk);
        AddMessage(Panel,ContentCaption(TEXT("rank"),Value->RankId,TEXT("Rank not recorded")),17,CharacterQuiet);
        AddMessage(Panel,ContentCaption(TEXT("world_fantasm"),Value->WorldFantasmGradeId,TEXT("No recorded World Fantasm")),17,CharacterQuiet);
        AddMessage(Panel,FString::Printf(TEXT("%d learned techniques  ·  %d equipped items"),Value->TotalLearnedSkillCount,Value->Equipment.Num()),17,CharacterQuiet);
        const auto* Copy=Identity.Manifestations.FindByPredicate([&](const auto& Row){return Row.ManifestationId==Value->ManifestationId;});
        if (Copy) AddMessage(Panel,ContentCaption(TEXT("version"),Copy->ActiveVersionId,TEXT("Current form")),16,CharacterQuiet);
        AddMessage(Panel,TEXT("CLASSES"),16,CharacterAccent);
        if (Value->ClassIds.IsEmpty()) AddMessage(Panel,TEXT("None recognized"),16,CharacterQuiet);
        for (const auto& Class:Value->ClassIds) AddMessage(Panel,ContentCaption(TEXT("class"),Class,TEXT("Recognized class")),16,CharacterInk);
        FOGCombatStats Stats;
        if (Session->ReadOwnedManifestationStats(Identity.IdentityId,Value->ManifestationId,Stats,Error))
        {
            AddMessage(Panel,TEXT("HP  ")+FOGUiNumberFormatter::Format(Stats.MaxHp,true,false),18,CharacterInk);
            AddMessage(Panel,TEXT("Attack  ")+FOGUiNumberFormatter::Format(Stats.Attack,true,false),18,CharacterInk);
            AddMessage(Panel,TEXT("Defense  ")+FOGUiNumberFormatter::Format(Stats.Defense,true,false),18,CharacterInk);
            AddMessage(Panel,FString::Printf(TEXT("Speed  %d"),Stats.Speed),18,CharacterInk);
            AddMessage(Panel,FString::Printf(TEXT("Critical %.2f%%"),Stats.CritRateBps/100.f),16,CharacterQuiet);
            AddMessage(Panel,FString::Printf(TEXT("Critical bonus %.2f%%"),Stats.CritDamageBonusBps/100.f),16,CharacterQuiet);
            AddMessage(Panel,FString::Printf(TEXT("Hit %.2f%% · Dodge %.2f%%"),Stats.HitBps/100.f,Stats.DodgeBps/100.f),16,CharacterQuiet);
            AddMessage(Panel,FString::Printf(TEXT("Block %.2f%%"),Stats.BlockRateBps/100.f),16,CharacterQuiet);
        }
        else AddMessage(Panel,TEXT("Statistics unavailable"),17,CharacterQuiet);
    }
    // Real equipped instances and learned states; same definition does not
    // imply that the two independent Manifestations share the same item.
    TArray<FOGContentId> Slots;
    for (const auto* Value:Values) for (const auto& Item:Value->Equipment) Slots.AddUnique(Item.SlotId);
    if (!Slots.IsEmpty()) AddMessage(Parent,TEXT("EQUIPMENT BY SLOT"),20,CharacterAccent);
    for (const auto& SlotId:Slots)
    {
        AddMessage(Parent,ContentCaption(TEXT("equipment_slot"),SlotId,TEXT("Equipment slot")),18,CharacterAccent);
        auto* Row=WidgetTree->ConstructWidget<UHorizontalBox>(); Parent->AddChildToVerticalBox(Row);
        for (const auto* Value:Values)
        {
            auto* Side=WidgetTree->ConstructWidget<UVerticalBox>();
            auto* Slot=Row->AddChildToHorizontalBox(Side); Slot->SetSize(FSlateChildSize(ESlateSizeRule::Fill)); Slot->SetPadding(FMargin(8,4));
            const auto* Item=Value->Equipment.FindByPredicate([&](const auto& E){return E.SlotId==SlotId;});
            if (!Item) { AddMessage(Side,TEXT("Not equipped"),16,CharacterQuiet); continue; }
            FString Name=ContentCaption(TEXT("item"),Item->DefinitionId,TEXT("Equipped item"));
            if (auto* Library=UOGDefinitionLibrary::Get())
                if (const auto* Object=Cast<UOGObjectDefinition>(Library->Resolve(TEXT("object"),Item->DefinitionId)))
                    if (!Object->DisplayName.IsEmpty()) Name=Object->DisplayName.ToString();
            AddMessage(Side,Name,17,CharacterInk);
            if (Item->ItemRankId.IsValid()) AddMessage(Side,ContentCaption(TEXT("item_rank"),Item->ItemRankId,TEXT("Rank recorded")),15,CharacterQuiet);
            if (Item->QualityId.IsValid()) AddMessage(Side,ContentCaption(TEXT("item_quality"),Item->QualityId,TEXT("Quality recorded")),15,CharacterQuiet);
            if (Item->bAffinityKnown && Item->AffinityMilestoneId.IsValid())
                AddMessage(Side,ContentCaption(TEXT("affinity"),Item->AffinityMilestoneId,TEXT("Affinity recorded")),15,CharacterQuiet);
        }
    }
    TArray<FOGEntitySkillRecord> LeftSkills,RightSkills;
    if (Store->ListEntitySkills(Selected.ManifestationId,LeftSkills,Error) &&
        Store->ListEntitySkills(ComparedManifestation,RightSkills,Error))
    {
        AddMessage(Parent,TEXT("TECHNIQUE DIFFERENCES"),20,CharacterAccent);
        TMap<FOGContentId,FName> Left,Right;
        for (const auto& Skill:LeftSkills) Left.Add(Skill.SkillId,Skill.CurrentState);
        for (const auto& Skill:RightSkills) Right.Add(Skill.SkillId,Skill.CurrentState);
        TArray<FOGContentId> Ids;
        Left.GetKeys(Ids); for (const auto& Entry:Right) Ids.AddUnique(Entry.Key);
        Ids.Sort([](const auto& A,const auto& B){return TechniqueCaption(A).Compare(TechniqueCaption(B),ESearchCase::IgnoreCase)<0;});
        int32 Differences=0;
        for (const auto& Id:Ids)
        {
            const auto* A=Left.Find(Id); const auto* B=Right.Find(Id);
            if (A && B && *A==*B) continue;
            if (++Differences>24) continue; // bounded presentation, not a learned-skill limit
            AddMessage(Parent,TechniqueCaption(Id),17,CharacterInk);
            AddMessage(Parent,(A?TechniqueState(*A):FString(TEXT("Not learned")))+TEXT("     /     ")+
                (B?TechniqueState(*B):FString(TEXT("Not learned"))),16,CharacterQuiet);
        }
        if (!Differences) AddMessage(Parent,TEXT("No difference in recorded technique states."),16,CharacterQuiet);
        else if (Differences>24) AddMessage(Parent,FString::Printf(TEXT("Showing 24 of %d differences. Full learned techniques remain in each skill screen."),Differences),16,CharacterQuiet);
    }
    else AddMessage(Parent,TEXT("Technique comparison is currently unavailable."),16,CharacterQuiet);
    AddAction(Parent,TEXT("CLOSE COMPARISON"),TEXT("character/compare-clear"));
}

bool UOGGate12NativeRulerWidget::HandleCharacterSectionAction(const FString& Action)
{
    if (!Action.StartsWith(TEXT("character/"))) return false;
    auto* Session=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
    if (!Session || !Session->IsBoundToStoredRuler() || Session->CurrentDestination!=EOGRulerPrimaryDestination::Characters ||
        !OpenIdentityStableId.IsValid() || bTurnFormationOpen) return true;
    OpenIdentityIndex=Session->OwnedRoster.IndexOfByPredicate([&](const auto& Row){return Row.IdentityId==OpenIdentityStableId;});
    if (OpenIdentityIndex==INDEX_NONE) { BuildCurrentPage(); return true; }
    const auto& Identity=Session->OwnedRoster[OpenIdentityIndex];
    SavePageScroll();
    LastUiError.Reset();
    PlayerActionContext=TEXT("character");
    if (Action.StartsWith(TEXT("character/inspect/")))
    {
        const auto* Copy=Identity.Manifestations.FindByPredicate([&](const auto& Row)
        { return Row.ManifestationId.IsValid() && Action==TEXT("character/inspect/")+Row.ManifestationId.ToString(); });
        if (!Copy) { PlayerActionContext=TEXT("selection-changed"); LastUiError=TEXT("Inspected copy unavailable."); }
        else
        {
            InspectedManifestation=Copy->ManifestationId;
            CharacterSection=0;
            LoadSelectedPresentationPreference(Session,LastUiError);
        }
    }
    else if (Action.StartsWith(TEXT("character/section/")))
    {
        const FString Index=Action.Mid(FString(TEXT("character/section/")).Len());
        if (Index.Len()!=1 || Index[0]<TEXT('0') || Index[0]>TEXT('7')) return true;
        CharacterSection=Index[0]-TEXT('0');
        if (CharacterSection!=3) ClearDevelopmentReview();
    }
    else if (Action==TEXT("character/class-contests-more"))
    { CharacterContestVisibleCount=static_cast<int32>(FMath::Min<int64>(MAX_int32,static_cast<int64>(CharacterContestVisibleCount)+12)); }
    else if (Action.StartsWith(TEXT("character/contest-world/")) || Action.StartsWith(TEXT("character/contest-history/")))
    {
        const bool World=Action.StartsWith(TEXT("character/contest-world/")); int32 Slash=INDEX_NONE; FGuid Guid;
        Action.FindLastChar(TEXT('/'),Slash);
        if (Slash==INDEX_NONE || !FGuid::Parse(Action.Mid(Slash+1),Guid) || !Guid.IsValid() ||
            !Identity.Manifestations.ContainsByPredicate([&](const auto& Copy){return Copy.ManifestationId==CharacterSectionManifestation;})) return true;
        auto* Core=GetGameInstance()->GetSubsystem<UOGGameCoreSubsystem>(); auto* Store=Core?Core->GetWorldStore():nullptr;
        bool Found=false; FOGGrandCompetitionView Contest; FString Error; const FOGEntityId BattleId(Guid);
        if (!Store || !FOGGrandCompetitionService(*Store).Read(BattleId,Found,Contest,Error) || !Found ||
            !Contest.Contenders.Contains(CharacterSectionManifestation)) return true;
        if (World)
        {
            const auto* Battle=Core->GetOwnedNativeEncounter();
            if (!Battle || Battle->GetState().BattleId!=BattleId || Battle->GetState().Status!=EOGTurnBattleStatus::Running ||
                Core->GetOwnedBattleRulerId()!=Session->BoundRulerId) return true;
            // The common World transition owns retained participant checks,
            // possession, orientation and failure rollback; changing mode alone
            // leaves the contest behind the Ruler surface.
            InvokeAction(TEXT("world"));
            return true;
        }
        else
        {
            TArray<FOGCombatHistoryView> History;
            auto* Player=GetOwningPlayer();
            auto* Hud=Player?Cast<AOGWorldPresentationHud>(Player->GetHUD()):nullptr;
            if (!Hud || !Core->ReadCombatHistory(History,Error) ||
                !History.ContainsByPredicate([&](const auto& Row){return Row.BattleId==BattleId;}))
            { ShowHistoryUnavailable(); return true; }
            Hud->OpenPlayerHistory(true,BattleId);
            return true;
        }
    }
    else if (Action==TEXT("character/skills-more"))
    { CharacterSkillVisibleCount=static_cast<int32>(FMath::Min<int64>(MAX_int32,static_cast<int64>(CharacterSkillVisibleCount)+24)); BuildCharacterSkillRows(); return true; }
    else if (Action==TEXT("character/skill-state"))
    {
        const auto* Core=GetGameInstance()->GetSubsystem<UOGGameCoreSubsystem>();
        auto* Store=Core?Core->GetWorldStore():nullptr;
        TArray<FOGEntitySkillRecord> Skills; TArray<FName> States; FString Error;
        if (Store && Store->ListEntitySkills(CharacterSectionManifestation,Skills,Error))
            for (const auto& Skill:Skills) if (!Skill.CurrentState.IsNone()) States.AddUnique(Skill.CurrentState);
        States.Sort(FNameLexicalLess());
        const int32 Index=States.IndexOfByKey(CharacterSkillState)+1;
        CharacterSkillState=States.IsValidIndex(Index)?States[Index]:NAME_None;
        CharacterSkillVisibleCount=24;
    }
    else if (Action.StartsWith(TEXT("character/compare/")) || Action.StartsWith(TEXT("character/lock/")))
    {
        const bool Lock=Action.StartsWith(TEXT("character/lock/"));
        FGuid Guid;
        if (!FGuid::Parse(Action.Mid(Lock?15:18),Guid)) return true;
        const FOGEntityId Id(Guid);
        const auto* Copy=Identity.Manifestations.FindByPredicate([&](const auto& M){return M.ManifestationId==Id;});
        if (!Copy) return true;
        if (Lock)
        {
            FString Error;
            if (!Session->SetOwnedManifestationFlag(Identity.IdentityId,Id,TEXT("locked"),!Copy->bLocked,Error)) LastUiError=Error;
            else if (!Error.IsEmpty()) UE_LOG(LogTemp,Warning,TEXT("Manifestation lock saved; refresh pending: %s"),*Error);
        }
        else ComparedManifestation=Id;
    }
    else if (Action==TEXT("character/compare-clear")) ComparedManifestation=FOGEntityId();
    else if (Action==TEXT("character/history-next") && CharacterHistoryNext.EventId.IsValid())
    { CharacterHistoryBack.Add(CharacterHistoryBefore); CharacterHistoryBefore=CharacterHistoryNext; }
    else if (Action==TEXT("character/history-previous") && !CharacterHistoryBack.IsEmpty())
    { CharacterHistoryBefore=CharacterHistoryBack.Pop(EAllowShrinking::No); }
    else if (Action==TEXT("character/equipment"))
    {
        if (CharacterSection!=2 || Identity.IdentityId!=Session->SelectedIdentityId ||
            ViewedManifestation(Identity)!=Session->SelectedManifestationId ||
            DisplayedDetailManifestation!=Session->SelectedManifestationId || !DisplayedDetailManifestation.IsValid())
        { PlayerActionContext=TEXT("selection-changed"); LastUiError=TEXT("Equipment target changed."); }
        else
        {
            FString Error;
            const auto Copy=DisplayedDetailManifestation;
            if (!Session->Navigate(EOGRulerPrimaryDestination::Home,Error) || Session->SelectedManifestationId!=Copy)
            {
                PlayerActionContext=TEXT("selection-changed");
                LastUiError=Error.IsEmpty()?TEXT("Equipment target changed."):Error;
            }
            else
            {
                ResetInventoryUi(); bInventoryOpen=true; SynchronizeInventoryContext(Session);
                InventorySection=1;
                InventorySourceIdentity=OpenIdentityStableId;
                InventorySourceManifestation=Copy;
            }
        }
    }
    BuildCurrentPage();
    return true;
}
