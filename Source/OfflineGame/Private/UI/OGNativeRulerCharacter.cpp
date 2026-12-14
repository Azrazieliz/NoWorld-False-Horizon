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
#include "Progression/OGCharacterProgressionService.h"
#include "Progression/OGCharacterSkillSynthesisService.h"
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
#include "Components/ScrollBox.h"
#include "Components/TextBlock.h"
#include "Components/VerticalBox.h"
#include "Components/VerticalBoxSlot.h"
#include "Components/WrapBox.h"
#include "Engine/GameInstance.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

namespace
{
const FLinearColor CharacterInk(.92f,.92f,.94f,1),CharacterQuiet(.65f,.67f,.72f,1),CharacterAccent(.74f,.64f,.45f,1);
FString ContentCaption(FName Kind,const FOGContentId& Id,const TCHAR* Fallback)
{
    return UOGNativeUiContentDefinition::LabelOr(Kind,Id,FText::FromString(Fallback)).ToString();
}
FString TechniqueState(FName State)
{
    if (State.IsNone()) return TEXT("State unavailable");
    if (State==TEXT("lost")) return TEXT("Lost");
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
    if (Type==TEXT("character_development_applied") || Type==TEXT("character.development_applied")) return TEXT("Development completed");
    if (Type==TEXT("character.grand_convergence")) return TEXT("Grand Convergence completed");
    if (Type==TEXT("progression.world_fantasm_unlocked")) return TEXT("World Fantasm unlocked");
    if (Type==TEXT("progression.world_fantasm_evolved")) return TEXT("World Fantasm evolved");
    if (Type==TEXT("progression.personal_world_unlocked")) return TEXT("Personal World unlocked");
    if (Type==TEXT("progression.personal_world_evolved")) return TEXT("Personal World evolved");
    if (Type==TEXT("progression.transcended")) return TEXT("Transcendence attained");
    if (Type==TEXT("factor.acquired")) return TEXT("Factor acquired");
    if (Type==TEXT("factor.expression_changed")) return TEXT("Factor expression changed");
    if (Type==TEXT("dispatch.gathering_started") || Type==TEXT("dispatch.authored_started")) return TEXT("Dispatched with a party");
    if (Type==TEXT("dispatch.authored_resolved") || Type==TEXT("dispatch.gathering_resolved")) return TEXT("Dispatch resolved");
    if (Type==TEXT("equipment_changed")) return TEXT("Equipment changed");
    if (Type==TEXT("skill_learned") || Type==TEXT("character.skill_learned")) return TEXT("Technique learned");
    if (Type==TEXT("character_converged") || Type==TEXT("grand_convergence")) return TEXT("Grand Convergence completed");
    if (Type==TEXT("rank_changed") || Type==TEXT("character.rank_changed")) return TEXT("Rank changed");
    if (Type==TEXT("manifestation_presentation_changed")) return TEXT("Appearance changed");
    if (Type==TEXT("character.form_changed") || Type==TEXT("character.version_transition")) return TEXT("Form changed");
    if (Type==TEXT("character_injured")) return TEXT("Injury recorded");
    if (Type==TEXT("character_healed")) return TEXT("Recovery recorded");
    if (Type==TEXT("character.skill_selection_changed")) return TEXT("Learned techniques changed");
    if (Type==TEXT("character.advancement_applied")) return TEXT("A new development was attained");
    if (Type==TEXT("class.recognized")) return TEXT("Class mastery recognized");
    if (Type==TEXT("class.grand_appointed")) return TEXT("Grand mandate attained");
    if (Type==TEXT("class.grand_vacated")) return TEXT("Grand mandate relinquished");
    if (Type==TEXT("class.grand_mandate_updated")) return TEXT("Grand mandate changed");
    if (Type==TEXT("class.grand_competition_opened")) return TEXT("Grand contest begun");
    if (Type==TEXT("class.grand_competition_resolved")) return TEXT("Grand contest concluded");
    if (Type==TEXT("individual.died")) return TEXT("Physical death recorded");
    if (Type==TEXT("individual.revived")) return TEXT("Restoration recorded");
    if (Type==TEXT("individual.regressed") || Type==TEXT("individual.reincarnated")) return TEXT("New incarnation begun");
    return {};
}

// Present only specifically witnessed fields of the subject's own receipt.
// A Chronicle label does not authorize displaying arbitrary payload strings.
FString CharacterReceiptDetail(const FOGWorldEvent& Event,const FOGEntityId& Subject,const FOGEntityId& Ruler)
{
    if (Event.PrimaryEntity!=Subject || !Event.RelatedEntities.Contains(Ruler) || Event.PayloadJson.IsEmpty()) return {};
    if (Event.EventType!=TEXT("character.version_transition") && Event.EventType!=TEXT("character.development_applied") &&
        Event.EventType!=TEXT("character.grand_convergence") && Event.EventType!=TEXT("character.skill_selection_changed")) return {};
    TSharedPtr<FJsonObject> Data;
    if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Event.PayloadJson),Data) || !Data) return {};
    if (Event.EventType==TEXT("character.version_transition"))
    {
        FString From,To;
        if (!Data->TryGetStringField(TEXT("from_version"),From) || !Data->TryGetStringField(TEXT("to_version"),To) ||
            !FOGContentId(From).IsValid() || !FOGContentId(To).IsValid()) return {};
        const FString Left=ContentCaption(TEXT("version"),FOGContentId(From),TEXT(""));
        const FString Right=ContentCaption(TEXT("version"),FOGContentId(To),TEXT(""));
        if (Left.IsEmpty() || Right.IsEmpty() || Left==From || Right==To) return {};
        return Left+TEXT("  →  ")+Right;
    }
    if (Event.EventType==TEXT("character.skill_selection_changed"))
    {
        const TArray<TSharedPtr<FJsonValue>>* List=nullptr;
        if (!Data->TryGetArrayField(TEXT("selections"),List) || !List) return {};
        int32 Selected=0,Withdrawn=0;
        for (const auto& Item:*List)
        {
            const TSharedPtr<FJsonObject>* Row=nullptr;
            const TSharedPtr<FJsonObject>* Choice=nullptr;
            bool WasChosen=false,NowChosen=false;
            if (!Item || !Item->TryGetObject(Row) || !Row || !*Row ||
                !(*Row)->TryGetBoolField(TEXT("previously_selected"),WasChosen) ||
                !(*Row)->TryGetObjectField(TEXT("selection"),Choice) || !Choice || !*Choice ||
                !(*Choice)->TryGetBoolField(TEXT("selected"),NowChosen)) return {};
            if (WasChosen!=NowChosen) { if (NowChosen) ++Selected; else ++Withdrawn; }
        }
        if (Selected || Withdrawn) return FString::Printf(TEXT("Selected: %d  ·  Set aside: %d"),Selected,Withdrawn);
        return {};
    }
    if (Event.EventType==TEXT("character.grand_convergence"))
    {
        int32 Sources=0;
        if (Data->TryGetNumberField(TEXT("source_count"),Sources) && Sources>0 && Sources<=Event.RelatedEntities.Num())
            return FString::Printf(TEXT("Contributing Manifestations: %d"),Sources);
        return {};
    }
    int32 Before=0,After=0;
    if (Data->TryGetNumberField(TEXT("previous_level"),Before) && Data->TryGetNumberField(TEXT("result_level"),After) &&
        Before>0 && After>0 && Before!=After) return FString::Printf(TEXT("Level %d  →  %d"),Before,After);
    return {};
}
FString ManifestationCaption(const FOGRosterIdentityViewModel& Identity,const FOGEntityId& Id)
{
    const int32 Index=Identity.Manifestations.IndexOfByPredicate([&](const auto& M){return M.ManifestationId==Id;});
    if (Index==INDEX_NONE) return TEXT("Manifestation");
    const auto& M=Identity.Manifestations[Index];
    return M.BuildLabel.IsEmpty()?FString::Printf(TEXT("Manifestation %d"),Index+1):M.BuildLabel;
}
}

// A short-lived, read-only index of learned rows for this exact open copy.
// The rows contain display values only, not the retained source payloads.
struct FOGCharacterTechniqueIndex
{
    struct FRow
    {
        FOGContentId Id,Native;
        FName State,Role;
        FString Name,Description;
        bool bSelected=false,bSelectable=false;
        FString Explain() const
        {
            FString Result=TechniqueState(State);
            if (Role==TEXT("passive")) Result+=TEXT("  ·  Passive");
            else if (Role==TEXT("ultimate")) Result+=TEXT("  ·  Ultimate");
            else if (Role==TEXT("active")) Result+=TEXT("  ·  Active ability");
            if (bSelected) Result+=TEXT("  ·  Selected");
            else if (bSelectable) Result+=TEXT("  ·  Set aside");
            return Result;
        }
    };
    TArray<FRow> Rows;
    TArray<FName> States;
    FOGCanonicalReadStamp Stamp;
    const IOGWorldStore* Store=nullptr;
    FOGEntityId Actor,Subject;
    FOGContentId Identity,Version;
    int64 Revision=-1,Tick=-1;

    bool Read(UOGGameCoreSubsystem& Core,const FOGEntityId& Owner,const FOGContentId& IdentityId,
        const FOGEntityId& CopyId,const FOGContentId& VersionId)
    {
        auto* Current=Core.GetWorldStore();
        auto* Library=UOGDefinitionLibrary::Get();
        FOGCanonicalReadStamp Before,After;
        if (!Current || !Core.IsCoreReady() || !Current->IsOpen() || Current->IsWriteTransactionActive() ||
            !Current->TryGetCanonicalReadStamp(Before) || !Owner.IsValid() || !IdentityId.IsValid() ||
            !CopyId.IsValid() || !VersionId.IsValid()) return false;
        const int64 Now=Core.GetCanonicalWorldTick();
        const int64 CurrentRevision=Library?Library->GetRevision():-1;
        if (Store==Current && Actor==Owner && Subject==CopyId && Identity==IdentityId && Version==VersionId &&
            Revision==CurrentRevision && Tick==Now && Stamp==Before) return true;
        Store=nullptr; Rows.Reset(); States.Reset();
        FOGCharacterManifestationRecord Copy; bool Found=false,Commandable=false;
        FString Error;
        if (!Current->TryReadCharacterManifestation(CopyId,Found,Copy,Error) || !Found ||
            Copy.OwningRulerId!=Owner || Copy.ManifestationId!=CopyId || Copy.IdentityId!=IdentityId ||
            Copy.ActiveVersionId!=VersionId || !FOGCharacterProgressionService::ValidateCurrentVersionAt(*Current,Copy,Now,Error) ||
            !FOGSovereigntyService(*Current).CanCommandManifestation(Owner,CopyId,Now,NAME_None,Commandable,Error) ||
            !Commandable) return false;
        TArray<FOGEntitySkillRecord> Learned;
        if (!Current->ListEntitySkills(CopyId,Learned,Error)) return false;
        TSet<FOGContentId> Visible;
        for (const auto& Skill:Learned)
        {
            if (Skill.OwnerEntityId!=CopyId || !Skill.SkillId.IsValid() || Skill.LearnedWorldTick<0 ||
                Skill.LearnedWorldTick>Now) continue;
            auto& Row=Rows.AddDefaulted_GetRef();
            Row.Id=Skill.SkillId; Visible.Add(Row.Id);
            bool bKnown=false;
            if (!FOGCharacterProgressionService::ReadSkillStateAt(*Current,Skill,Skill.CurrentState,Now,bKnown,Error) || !bKnown)
                continue; // An acquired technique is not proof of its later state.
            Row.State=Skill.CurrentState;
            States.AddUnique(Row.State);
            if (FOGCharacterSkillSynthesisService::IsSynthesisRecord(Skill))
            {
                FOGSynthesizedSkillProjection Invented;
                if (FOGCharacterSkillSynthesisService::ReadRecord(*Current,Skill,Now,Core.GetOptionalPackageHost(),Invented,Error) &&
                    Invented.GetSkillId().IsValid())
                {
                    Row.Name=Invented.DisplayName.ToString();
                    Row.Description=Invented.Description.ToString();
                    Row.Native=Invented.GetSkillId(); Row.Role=Invented.Role;
                    Row.bSelected=Invented.bSelected; Row.bSelectable=Invented.bOwnerSelectable;
                }
            }
            else
            {
                FOGNativeLearnedSkillIntegration Known;
                if (FOGCharacterAdvancementService::ReadNativeSkillIntegration(*Current,Skill,Now,Known,Error) &&
                    Known.Definition.Id.IsValid())
                {
                    Row.Native=Known.Definition.Id; Row.Role=Known.Role;
                    Row.bSelected=Known.bSelected; Row.bSelectable=Known.bOwnerSelectable;
                }
            }
            if (Row.Native.IsValid()) Visible.Add(Row.Native);
        }

        TMap<FOGContentId,FOGNativeUiLabel> Skills,Abilities,Passives;
        UOGNativeUiContentDefinition::FindVisibleLabels(TEXT("skill"),Visible,Skills);
        UOGNativeUiContentDefinition::FindVisibleLabels(TEXT("ability"),Visible,Abilities);
        UOGNativeUiContentDefinition::FindVisibleLabels(TEXT("passive"),Visible,Passives);
        for (auto& Row:Rows)
        {
            const auto& NativeId=Row.Native.IsValid()?Row.Native:Row.Id;
            if (Row.Name.IsEmpty())
            {
                const auto* Label=Skills.Find(Row.Id);
                if (!Label) Label=Row.Role==TEXT("passive")?Passives.Find(NativeId):Abilities.Find(NativeId);
                if (Label) { Row.Name=Label->Label.ToString(); Row.Description=Label->Description.ToString(); }
                else if (Library && Row.Role!=TEXT("passive"))
                    if (const auto* Ability=Cast<UOGNativeCombatAbility>(Library->Resolve(TEXT("ability"),NativeId)))
                    { Row.Name=Ability->DisplayName.ToString(); Row.Description=Ability->Description.ToString(); }
            }
            if (Row.Name.IsEmpty() || Row.Name==Row.Id.ToString() || Row.Name==NativeId.ToString())
                Row.Name=TEXT("Technique name unavailable");
        }
        Rows.Sort([](const auto& A,const auto& B)
        {
            const int32 Result=A.Name.Compare(B.Name,ESearchCase::IgnoreCase);
            return Result!=0?Result<0:A.Id.Value<B.Id.Value;
        });
        States.Sort(FNameLexicalLess());
        if (Core.GetWorldStore()!=Current || Core.GetCanonicalWorldTick()!=Now || !Current->TryGetCanonicalReadStamp(After) ||
            After!=Before || Library!=UOGDefinitionLibrary::Get() || (Library && CurrentRevision!=Library->GetRevision())) return false;
        Stamp=After; Tick=Now; Store=Current; Actor=Owner; Subject=CopyId;
        Identity=IdentityId; Version=VersionId; Revision=CurrentRevision;
        return true;
    }
};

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
        CharacterSkillPage=CharacterSkillLastPage=ComparisonPage=ComparisonLastPage=0;
        CharacterContestFirst={}; CharacterContestBack.Reset();
        CharacterSkillQuery.Reset(); CharacterSkillState=NAME_None;
        ComparedManifestation=FOGEntityId();
    }
    CharacterContestNext={}; DisplayedLiveContest={}; DisplayedContestHistory.Reset();
    CharacterSkillRows=nullptr; CharacterSkillSummary=nullptr;
    const bool bControlled=Session->SelectedIdentityId==Identity.IdentityId &&
        Session->SelectedManifestationId==Selected.ManifestationId;
    FOGCharacterManifestationRecord Available;
    FString AvailabilityError;
    const bool bSelectable=!Selected.bLocked && FOGGate12LocalRulerBootstrap::ReadSelectableWorldManifestation(
        *Store,Session->BoundRulerId,Identity.IdentityId,Selected.ManifestationId,Core->GetCanonicalWorldTick(),Available,AvailabilityError) &&
        Available.ActiveVersionId==Selected.ActiveVersionId;
    AddMessage(Parent,ManifestationCaption(Identity,Selected.ManifestationId),22,CharacterAccent);
    if (Selected.OwningRulerId!=Session->BoundRulerId)
    {
        // A contract can grant command. It never grants access to the owner's
        // private choices, equipment management or progression records.
        AddMessage(Parent,TEXT("Under contract"),18,CharacterAccent);
        AddMessage(Parent,FString::Printf(TEXT("Level %d  ·  %s"),Selected.Level,*Selected.CurrentRarity.ToString()),18,CharacterInk);
        if (bSelectable && !bControlled)
            AddAction(Parent,TEXT("CONTROL IN WORLD"),TEXT("select/")+Selected.ManifestationId.ToString());
        else AddMessage(Parent,bSelectable?TEXT("Selected for World control"):
            TEXT("World control is unavailable right now."),17,CharacterQuiet);
        AddMessage(Parent,TEXT("Equipment, development and appearance remain with the owning Ruler."),17,CharacterQuiet);
        for (const auto& Other:Identity.Manifestations)
            if (Other.ManifestationId!=Selected.ManifestationId)
                AddAction(Parent,TEXT("INSPECT ")+ManifestationCaption(Identity,Other.ManifestationId),
                    TEXT("character/inspect/")+Other.ManifestationId.ToString());
        return;
    }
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
        CharacterSkillSearchField=Search;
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
            if (Copy.OwningRulerId!=Session->BoundRulerId)
            { AddMessage(Parent,TEXT("Under contract"),16,CharacterQuiet); continue; }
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
        bool bShownClass=false;
        for (const auto& Class:Classes)
        {
            if (Class.OwnerEntityId!=Selected.ManifestationId || Class.RecognizedWorldTick<0 || Class.RecognizedWorldTick>Tick ||
                Class.UpdatedWorldTick<Class.RecognizedWorldTick || Class.UpdatedWorldTick>Tick) continue;
            bShownClass=true;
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
        if (!bShownClass) AddMessage(Parent,TEXT("No Class mastery is recorded for this Manifestation yet."),17,CharacterQuiet);
        auto* ContestHeading=WidgetTree->ConstructWidget<UVerticalBox>();
        Parent->AddChildToVerticalBox(ContestHeading);
        AddMessage(ContestHeading,TEXT("GRAND COMPETITIONS"),22,CharacterAccent);
        if (CharacterContestFirst.IsValid()) PageSectionAnchor=ContestHeading;
        TArray<FOGGrandCompetitionView> Contests;
        if (!FOGGrandCompetitionService(*Store).List(Selected.ManifestationId,Contests,Error))
        { AddMessage(Parent,FOGNativeUiStyle::ActionFailure(TEXT("Grand competitions"),Error).ToString(),17,CharacterQuiet); return; }
        // A joined copy does not entitle us to a former Ruler's matches.
        // Look up only exact contenders, through the same history reader as
        // the replay screen, stopping after the visible page and one witness.
        const auto* CurrentBattle=Core->GetOwnedNativeEncounter();
        int32 First=0;
        if (CharacterContestFirst.IsValid())
        {
            First=Contests.IndexOfByPredicate([&](const auto& Row){return Row.BattleId==CharacterContestFirst;});
            if (First==INDEX_NONE)
            {
                CharacterContestFirst={}; CharacterContestBack.Reset(); First=0;
                AddMessage(Parent,TEXT("The contests have changed. Showing your latest entries."),16,CharacterQuiet);
            }
        }
        TArray<int32> Visible;
        for (int32 Index=First;Index<Contests.Num();++Index)
        {
            const auto& Contest=Contests[Index];
            if (!Contest.BattleId.IsValid() || Contest.UpdatedWorldTick<Selected.AcquisitionWorldTick ||
                Contest.UpdatedWorldTick>Tick || !Contest.Contenders.Contains(Selected.ManifestationId)) continue;
            const bool bLive=CurrentBattle && CurrentBattle->GetState().BattleId==Contest.BattleId &&
                CurrentBattle->GetState().Status==EOGTurnBattleStatus::Running && Core->GetOwnedBattleRulerId()==Session->BoundRulerId;
            FOGCombatHistoryView Historical; FString HistoryError;
            const bool bRecorded=Core->ReadCombatHistoryEntry(Contest.BattleId,Historical,HistoryError) &&
                Historical.BattleId==Contest.BattleId;
            if (!bLive && !bRecorded) continue;
            if (Visible.Num()==12) { CharacterContestNext=Contest.BattleId; break; }
            if (bLive) DisplayedLiveContest=Contest.BattleId;
            if (bRecorded) DisplayedContestHistory.Add(Contest.BattleId);
            Visible.Add(Index);
        }
        const auto ClaimantName=[&](const FOGEntityId& Claimant)
        {
            for (const auto& Known:Session->OwnedRoster)
                if (Known.Manifestations.ContainsByPredicate([&](const auto& Copy){return Copy.ManifestationId==Claimant;}))
                    return Known.DisplayNameKey.IsEmpty()?ManifestationCaption(Known,Claimant):
                        Known.DisplayNameKey+TEXT(" · ")+ManifestationCaption(Known,Claimant);
            return FString(TEXT("Competing claimant"));
        };
        for (const int32 Index:Visible)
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
            if (DisplayedLiveContest==Contest.BattleId)
                AddAction(Parent,TEXT("RETURN TO THE CONTEST"),TEXT("character/contest-world/")+Contest.BattleId.ToString());
            if (DisplayedContestHistory.Contains(Contest.BattleId))
                AddAction(Parent,TEXT("OPEN CONTEST HISTORY"),TEXT("character/contest-history/")+Contest.BattleId.ToString());
        }
        if (Visible.IsEmpty()) AddMessage(Parent,TEXT("No further contests are available to this Ruler."),17,CharacterQuiet);
        auto* Paging=WidgetTree->ConstructWidget<UWrapBox>(); Parent->AddChildToVerticalBox(Paging);
        if (!CharacterContestBack.IsEmpty()) AddCompactAction(Paging,TEXT("More recent"),TEXT("character/contests-newer"));
        if (CharacterContestNext.IsValid()) AddCompactAction(Paging,TEXT("Earlier contests"),TEXT("character/contests-older"));
    }
    else if (CharacterSection==6)
    {
        AddMessage(Parent,TEXT("CHARACTER HISTORY"),22,CharacterAccent);
        AddMessage(Parent,ManifestationCaption(Identity,Selected.ManifestationId),18,CharacterInk);
        const int64 Now=Core->GetCanonicalWorldTick();
        CharacterHistoryNext={};
        FOGCanonicalReadStamp Before,After;
        bool Found=false;
        FOGCharacterManifestationRecord Current;
        TArray<FOGWorldEvent> Events;
        FOGWorldEventCursor BackendNext;
        if (!Store->TryGetCanonicalReadStamp(Before) ||
            !Store->TryReadCharacterManifestation(Selected.ManifestationId,Found,Current,Error) || !Found ||
            Current.ManifestationId!=Selected.ManifestationId || Current.OwningRulerId!=Session->BoundRulerId ||
            Current.IdentityId!=Identity.IdentityId || Current.AcquisitionWorldTick!=Selected.AcquisitionWorldTick ||
            Current.AcquisitionWorldTick<0 || Current.AcquisitionWorldTick>Now ||
            !Store->ListWorldEventsPage(Selected.ManifestationId,NAME_None,true,96,CharacterHistoryBefore,Events,BackendNext,Error) ||
            !Store->TryGetCanonicalReadStamp(After) || Before!=After || Now!=Core->GetCanonicalWorldTick())
            AddMessage(Parent,FOGNativeUiStyle::ActionFailure(TEXT("history"),Error).ToString(),17,CharacterQuiet);
        else
        {
            // The ledger is newest first. Stop at acquisition even if this
            // individual lived under another Ruler before joining the roster.
            CharacterHistoryNext=BackendNext;
            int32 Shown=0;
            FOGWorldEventCursor LastShown;
            for (const auto& Event:Events)
            {
                if (Event.WorldTick<Current.AcquisitionWorldTick) { CharacterHistoryNext={}; break; }
                if (!Event.EventId.IsValid() || !Event.bChronicleEligible || Event.WorldTick>Now) continue;
                const bool bSubject=Event.PrimaryEntity==Current.ManifestationId;
                const bool bRuler=Event.PrimaryEntity==Session->BoundRulerId || Event.RelatedEntities.Contains(Session->BoundRulerId);
                if (!bSubject && !(bRuler && Event.RelatedEntities.Contains(Current.ManifestationId))) continue;
                if (!bRuler && Event.WorldTick==Current.AcquisitionWorldTick) continue;
                const FString Title=HistoryCaption(Event.EventType);
                if (Title.IsEmpty()) continue;
                if (Shown==16) { CharacterHistoryNext=LastShown; break; }
                if (!Shown || Event.WorldTick!=LastShown.WorldTick)
                    AddMessage(Parent,!Shown && !CharacterHistoryBefore.EventId.IsValid()?TEXT("Most recent recorded moment"):
                        TEXT("Earlier recorded moment"),15,CharacterQuiet);
                LastShown={Event.WorldTick,Event.EventId}; ++Shown;
                AddMessage(Parent,Title,18,CharacterInk);
                const FString DetailText=CharacterReceiptDetail(Event,Current.ManifestationId,Session->BoundRulerId);
                if (!DetailText.IsEmpty()) AddMessage(Parent,DetailText,17,CharacterAccent);
                if (!bRuler) continue;
                TArray<FString> Participants;
                for (const auto& Id:Event.RelatedEntities)
                    if (Id!=Current.ManifestationId && Identity.Manifestations.ContainsByPredicate([&](const auto& M)
                    { return M.ManifestationId==Id && M.OwningRulerId==Session->BoundRulerId && M.AcquisitionWorldTick<=Event.WorldTick; }))
                        Participants.AddUnique(ManifestationCaption(Identity,Id));
                if (!Participants.IsEmpty()) AddMessage(Parent,FString::Join(Participants,TEXT("  ·  ")),16,CharacterQuiet);
            }
            if (CharacterHistoryNext.EventId.IsValid() && CharacterHistoryBefore.EventId.IsValid() &&
                (CharacterHistoryNext.WorldTick>CharacterHistoryBefore.WorldTick ||
                (CharacterHistoryNext.WorldTick==CharacterHistoryBefore.WorldTick &&
                 CharacterHistoryNext.EventId.ToString()>=CharacterHistoryBefore.EventId.ToString())))
                CharacterHistoryNext={};
            if (!Shown) AddMessage(Parent,CharacterHistoryNext.EventId.IsValid()?
                TEXT("No visible milestones in this interval. Earlier events are available."):
                TEXT("No further character milestones are recorded."),17,CharacterQuiet);
        }
        auto* Paging=WidgetTree->ConstructWidget<UWrapBox>(); Parent->AddChildToVerticalBox(Paging);
        if (!CharacterHistoryBack.IsEmpty()) AddCompactAction(Paging,TEXT("More recent"),TEXT("character/history-previous"));
        if (CharacterHistoryNext.EventId.IsValid()) AddCompactAction(Paging,TEXT("Earlier events"),TEXT("character/history-next"));
    }
}

void UOGGate12NativeRulerWidget::HandleCharacterSkillSearch(const FText& Search)
{
    auto* Field=CharacterSkillSearchField.Get();
    if (!Field || !AcceptsActionFrom(*Field) || !Field->GetText().EqualTo(Search) || !CharacterSkillRows ||
        !CharacterSkillSummary || CharacterSection!=1 || TechniqueSheet || Search.ToString()==CharacterSkillQuery) return;
    CharacterSkillQuery=Search.ToString();
    CharacterSkillPage=0;
    CurrentPageKey=NavigationKey();
    CharacterSkillSearchDelay=.16f;
    CharacterSkillRows->SetIsEnabled(false);
    CharacterSkillSummary->SetText(NSLOCTEXT("NoWorld","CharacterSkillsSearching","Searching…"));
}

void UOGGate12NativeRulerWidget::BuildCharacterSkillRows()
{
    if (!CharacterSkillRows || !CharacterSkillSummary) return;
    CharacterSkillRows->ClearChildren();
    CharacterSkillRows->SetIsEnabled(true);
    CharacterSkillLastPage=0;
    auto* Game=GetGameInstance();
    auto* Session=Game?Game->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
    auto* Core=Game?Game->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
    if (!CharacterSkillIndex) CharacterSkillIndex=MakeShared<FOGCharacterTechniqueIndex>();
    if (!Core || !Session || !Session->IsBoundToStoredRuler() ||
        Session->CurrentDestination!=EOGRulerPrimaryDestination::Characters || CharacterSection!=1 ||
        CharacterSectionManifestation!=DisplayedDetailManifestation || TechniqueSheet ||
        !CharacterSkillIndex->Read(*Core,Session->BoundRulerId,OpenIdentityStableId,CharacterSectionManifestation,DisplayedDetailVersion))
    {
        CharacterSkillIndex.Reset();
        CharacterSkillSummary->SetText(NSLOCTEXT("NoWorld","CharacterSkillsUnavailable",
            "The techniques of this Manifestation are not available to you right now."));
        return;
    }
    const auto Pinned=CharacterSkillIndex;
    const auto& Data=*Pinned;
    const FString Query=CharacterSkillQuery.TrimStartAndEnd();
    TArray<const FOGCharacterTechniqueIndex::FRow*> Matches;
    for (const auto& Row:Data.Rows)
    {
        if (!CharacterSkillState.IsNone() && Row.State!=CharacterSkillState) continue;
        if (!Query.IsEmpty() && !Row.Name.Contains(Query,ESearchCase::IgnoreCase) &&
            !Row.Description.Contains(Query,ESearchCase::IgnoreCase)) continue;
        Matches.Add(&Row);
    }
    constexpr int32 PageSize=16;
    CharacterSkillLastPage=Matches.IsEmpty()?0:(Matches.Num()-1)/PageSize;
    CharacterSkillPage=FMath::Clamp(CharacterSkillPage,0,CharacterSkillLastPage);
    const int32 First=CharacterSkillPage*PageSize;
    const int32 Count=FMath::Min(PageSize,Matches.Num()-First);
    CharacterSkillSummary->SetText(Count?FText::Format(
        NSLOCTEXT("NoWorld","LearnedRange","{0} learned  ·  Showing {1}–{2} of {3} matches"),
        FText::AsNumber(Data.Rows.Num()),FText::AsNumber(First+1),FText::AsNumber(First+Count),FText::AsNumber(Matches.Num())):
        FText::Format(NSLOCTEXT("NoWorld","LearnedCount","{0} learned"),FText::AsNumber(Data.Rows.Num())));
    auto Paging=[this]()
    {
        if (!CharacterSkillLastPage) return;
        auto* Buttons=WidgetTree->ConstructWidget<UWrapBox>();
        CharacterSkillRows->AddChildToVerticalBox(Buttons);
        if (CharacterSkillPage>1) AddCompactAction(Buttons,TEXT("First"),TEXT("character/skills-first"));
        if (CharacterSkillPage>0) AddCompactAction(Buttons,TEXT("Previous"),TEXT("character/skills-previous"));
        if (CharacterSkillPage<CharacterSkillLastPage) AddCompactAction(Buttons,TEXT("Next"),TEXT("character/skills-next"));
        if (CharacterSkillPage+1<CharacterSkillLastPage) AddCompactAction(Buttons,TEXT("Last"),TEXT("character/skills-last"));
    };
    Paging();
    for (int32 I=First;I<First+Count;++I)
    {
        const auto& Row=*Matches[I];
        auto* Card=WidgetTree->ConstructWidget<UBorder>();
        Card->SetBrushColor(FLinearColor(.015,.018,.028,.97)); Card->SetPadding(FMargin(14,14));
        auto* Lines=WidgetTree->ConstructWidget<UVerticalBox>(); Card->AddChild(Lines);
        CharacterSkillRows->AddChildToVerticalBox(Card)->SetPadding(FMargin(0,4));
        AddMessage(Lines,Row.Name,21,CharacterInk);
        AddMessage(Lines,Row.Explain(),16,CharacterAccent);
        if (!Row.Description.IsEmpty()) AddMessage(Lines,Row.Description,17,CharacterQuiet);
        TArray<FOGSkillProvenanceRecord> Provenance;
        FString Error;
        if (Core->GetWorldStore()==Data.Store && Data.Store->ListSkillProvenance(Data.Subject,Row.Id,Provenance,Error))
        {
            TArray<FString> Sources;
            for (const auto& Receipt:Provenance)
                if (Receipt.OwnerEntityId==Data.Subject && Receipt.SkillId==Row.Id &&
                    Receipt.SourceKind!=TEXT("native_skill_selection") && Receipt.SourceWorldTick>=0 &&
                    Receipt.SourceWorldTick<=Data.Tick)
                    Sources.AddUnique(SourceCaption(Receipt.SourceKind,Receipt.SourceContentOrEntityId));
            if (!Sources.IsEmpty()) AddMessage(Lines,TEXT("Learned through ")+FString::Join(Sources,TEXT("  ·  ")),16,CharacterQuiet);
        }
    }
    Paging();
    if (Matches.IsEmpty()) AddMessage(CharacterSkillRows,Data.Rows.IsEmpty()?TEXT("No learned techniques are recorded yet."):
        TEXT("No techniques match these filters."),17,CharacterQuiet);
    if (!CharacterSkillQuery.IsEmpty() || !CharacterSkillState.IsNone())
        AddAction(CharacterSkillRows,TEXT("CLEAR SEARCH AND FILTERS"),TEXT("character/skills-clear"));
    if (auto* Style=UOGReactiveUiSubsystem::Find(this)) Style->TrackTree(this);
}

void UOGGate12NativeRulerWidget::BuildCharacterComparison(UVerticalBox* Parent,
    const FOGRosterIdentityViewModel& Identity,const FOGRosterManifestationViewModel& Selected)
{
    if (!ComparedManifestation.IsValid()) return;
    const auto* Other=Identity.Manifestations.FindByPredicate([&](const auto& M){return M.ManifestationId==ComparedManifestation;});
    auto* Session=GetGameInstance()->GetSubsystem<UOGGate12RulerSessionSubsystem>();
    auto* Core=GetGameInstance()->GetSubsystem<UOGGameCoreSubsystem>();
    auto* Store=Core?Core->GetWorldStore():nullptr;
    FOGManifestationComparisonViewModel Comparison; FString Error;
    ComparisonLastPage=0;
    if (!Session || !Store || !Other || Other->ManifestationId==Selected.ManifestationId ||
        Selected.OwningRulerId!=Session->BoundRulerId || Other->OwningRulerId!=Session->BoundRulerId ||
        !FOGUiViewModelService(*Store).BuildManifestationComparison(Session->BoundRulerId,
            Selected.ManifestationId,ComparedManifestation,1,FOGResolvedStatsProjectionResolver(),Comparison,Error,Core->GetCanonicalWorldTick()) ||
        Comparison.Left.ManifestationId!=Selected.ManifestationId || Comparison.Right.ManifestationId!=ComparedManifestation ||
        Comparison.Left.IdentityId!=Identity.IdentityId || Comparison.Right.IdentityId!=Identity.IdentityId)
    {
        AddMessage(Parent,TEXT("These Manifestations can no longer be compared. Return to your roster and choose them again."),17,CharacterQuiet);
        AddAction(Parent,TEXT("CLOSE COMPARISON"),TEXT("character/compare-clear"));
        return;
    }
    AddMessage(Parent,TEXT("COMPARE MANIFESTATIONS"),22,CharacterAccent);
    auto* Columns=WidgetTree->ConstructWidget<UHorizontalBox>(); Parent->AddChildToVerticalBox(Columns);
    PageSectionAnchor=Columns;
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
    // Differences are a union of witnessed rows, not a catalogue walk:
    // comparing two copies must not reveal unexplored branches of either.
    struct FDifference
    {
        int32 Group=0;
        FString Key,Name;
        FString Sides[2];
    };
    TArray<FDifference> Changes;
    TMap<FString,int32> ByKey;
    auto Record=[&](int32 Side,int32 Group,const FString& Key,const FString& Name,const FString& State)
    {
        int32& Index=ByKey.FindOrAdd(Key,INDEX_NONE);
        if (Index==INDEX_NONE)
        {
            Index=Changes.AddDefaulted();
            Changes[Index].Group=Group; Changes[Index].Key=Key; Changes[Index].Name=Name;
        }
        Changes[Index].Sides[Side]=State;
    };
    const int64 Tick=Core->GetCanonicalWorldTick();
    for (int32 Side=0;Side<2;++Side)
    {
        for (const auto& Form:Values[Side]->Forms)
            if (Form.FormId.IsValid() && Form.UnlockedWorldTick>=0 && Form.UnlockedWorldTick<=Tick &&
                (Form.State==TEXT("unlocked") || Form.State==TEXT("active")))
                Record(Side,0,TEXT("form:")+Form.FormId.ToString(),
                    ContentCaption(TEXT("form"),Form.FormId,TEXT("Known form")),TechniqueState(Form.State));
        for (const auto& Node:Values[Side]->RouteNodes)
            if (Node.RouteId.IsValid() && Node.NodeId.IsValid() && (Node.bEntered || Node.bCompleted))
            {
                const FString Route=Node.RouteId.ToString();
                Record(Side,1,FString::Printf(TEXT("path:%d:"),Route.Len())+Route+Node.NodeId.ToString(),
                    ContentCaption(TEXT("route_node"),Node.NodeId,TEXT("Known development path")),
                    Node.bCompleted?TEXT("Completed"):TEXT("In progress"));
            }
    }
    FOGCharacterTechniqueIndex Skills[2];
    const bool bTechniques=Skills[0].Read(*Core,Session->BoundRulerId,Identity.IdentityId,Selected.ManifestationId,Selected.ActiveVersionId) &&
        Skills[1].Read(*Core,Session->BoundRulerId,Identity.IdentityId,Other->ManifestationId,Other->ActiveVersionId) &&
        Skills[0].Stamp==Skills[1].Stamp && Skills[0].Revision==Skills[1].Revision && Skills[0].Tick==Tick && Skills[1].Tick==Tick;
    bool bIncomplete=!bTechniques;
    if (bTechniques)
        for (int32 Side=0;Side<2;++Side)
            for (const auto& Skill:Skills[Side].Rows)
            {
                if (Skill.State.IsNone()) bIncomplete=true;
                Record(Side,2,TEXT("skill:")+Skill.Id.ToString(),Skill.Name,Skill.Explain());
            }
    Changes.RemoveAll([](const FDifference& Change){return Change.Sides[0]==Change.Sides[1];});
    Changes.Sort([](const FDifference& A,const FDifference& B)
    {
        if (A.Group!=B.Group) return A.Group<B.Group;
        const int32 Result=A.Name.Compare(B.Name,ESearchCase::IgnoreCase);
        return Result!=0?Result<0:A.Key<B.Key;
    });
    auto* Differences=WidgetTree->ConstructWidget<UVerticalBox>();
    Parent->AddChildToVerticalBox(Differences)->SetPadding(FMargin(0,12));
    constexpr int32 PageSize=12;
    ComparisonLastPage=Changes.IsEmpty()?0:(Changes.Num()-1)/PageSize;
    ComparisonPage=FMath::Clamp(ComparisonPage,0,ComparisonLastPage);
    if (ComparisonPage>0) PageSectionAnchor=Differences;
    if (bIncomplete) AddMessage(Differences,TEXT("Some technique states are unavailable. Only recorded differences are shown."),16,CharacterQuiet);
    if (Changes.IsEmpty() && !bIncomplete)
        AddMessage(Differences,TEXT("No differences in known forms, paths or learned technique states."),17,CharacterQuiet);
    const int32 First=ComparisonPage*PageSize;
    const int32 Count=FMath::Min(PageSize,Changes.Num()-First);
    if (Count)
    {
        AddMessage(Differences,FString::Printf(TEXT("DIFFERENCES  ·  %d–%d of %d"),First+1,First+Count,Changes.Num()),20,CharacterAccent);
        auto* Headings=WidgetTree->ConstructWidget<UHorizontalBox>();
        Differences->AddChildToVerticalBox(Headings);
        for (const auto* Value:Values)
        {
            auto* Side=WidgetTree->ConstructWidget<UVerticalBox>();
            Headings->AddChildToHorizontalBox(Side)->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
            AddMessage(Side,ManifestationCaption(Identity,Value->ManifestationId),18,CharacterAccent);
        }
    }
    for (int32 Index=First;Index<First+Count;++Index)
    {
        const auto& Change=Changes[Index];
        const TCHAR* Group=Change.Group==0?TEXT("Form"):Change.Group==1?TEXT("Path"):TEXT("Technique");
        AddMessage(Differences,FString(Group)+TEXT("  ·  ")+Change.Name,17,CharacterInk);
        auto* Row=WidgetTree->ConstructWidget<UHorizontalBox>(); Differences->AddChildToVerticalBox(Row);
        for (const auto& State:Change.Sides)
        {
            auto* Side=WidgetTree->ConstructWidget<UVerticalBox>();
            auto* Slot=Row->AddChildToHorizontalBox(Side);
            Slot->SetSize(FSlateChildSize(ESlateSizeRule::Fill)); Slot->SetPadding(FMargin(6,4));
            AddMessage(Side,State.IsEmpty()?FString(Change.Group==2?TEXT("Not learned"):TEXT("Not recorded")):State,16,CharacterQuiet);
        }
    }
    if (ComparisonLastPage>0)
    {
        auto* Paging=WidgetTree->ConstructWidget<UWrapBox>(); Differences->AddChildToVerticalBox(Paging);
        if (ComparisonPage>0) AddCompactAction(Paging,TEXT("Previous"),TEXT("character/comparison-previous"));
        if (ComparisonPage<ComparisonLastPage) AddCompactAction(Paging,TEXT("Next"),TEXT("character/comparison-next"));
    }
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
    else if (Action==TEXT("character/contests-newer") || Action==TEXT("character/contests-older"))
    {
        if (CharacterSection!=7 || CharacterSectionManifestation!=ViewedManifestation(Identity)) return true;
        if (Action==TEXT("character/contests-newer"))
        {
            if (CharacterContestBack.IsEmpty()) return true;
            CharacterContestFirst=CharacterContestBack.Pop(EAllowShrinking::No);
        }
        else
        {
            if (!CharacterContestNext.IsValid()) return true;
            CharacterContestBack.Add(CharacterContestFirst);
            CharacterContestFirst=CharacterContestNext;
        }
    }
    else if (Action.StartsWith(TEXT("character/contest-world/")) || Action.StartsWith(TEXT("character/contest-history/")))
    {
        const bool World=Action.StartsWith(TEXT("character/contest-world/")); int32 Slash=INDEX_NONE; FGuid Guid;
        Action.FindLastChar(TEXT('/'),Slash);
        if (CharacterSection!=7 || CharacterSectionManifestation!=ViewedManifestation(Identity) ||
            Slash==INDEX_NONE || !FGuid::Parse(Action.Mid(Slash+1),Guid) || !Guid.IsValid()) return true;
        auto* Core=GetGameInstance()->GetSubsystem<UOGGameCoreSubsystem>(); auto* Store=Core?Core->GetWorldStore():nullptr;
        bool Found=false; FOGGrandCompetitionView Contest; FString Error; const FOGEntityId BattleId(Guid);
        if (World?DisplayedLiveContest!=BattleId:!DisplayedContestHistory.Contains(BattleId)) return true;
        FOGCharacterManifestationRecord Copy;
        if (!Store || !Store->IsOpen() || Store->IsWriteTransactionActive() ||
            !Store->TryReadCharacterManifestation(CharacterSectionManifestation,Found,Copy,Error) || !Found ||
            Copy.OwningRulerId!=Session->BoundRulerId || Copy.ManifestationId!=CharacterSectionManifestation ||
            Copy.IdentityId!=Identity.IdentityId || Copy.AcquisitionWorldTick<0 ||
            !FOGGrandCompetitionService(*Store).Read(BattleId,Found,Contest,Error) || !Found || Contest.BattleId!=BattleId ||
            Contest.UpdatedWorldTick<Copy.AcquisitionWorldTick || Contest.UpdatedWorldTick>Core->GetCanonicalWorldTick() ||
            !Contest.Contenders.Contains(CharacterSectionManifestation))
        { ShowHistoryUnavailable(); return true; }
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
            FOGCombatHistoryView History;
            auto* Player=GetOwningPlayer();
            auto* Hud=Player?Cast<AOGWorldPresentationHud>(Player->GetHUD()):nullptr;
            if (!Hud || !Core->ReadCombatHistoryEntry(BattleId,History,Error) || History.BattleId!=BattleId)
            { ShowHistoryUnavailable(); return true; }
            Hud->OpenPlayerHistory(true,BattleId);
            return true;
        }
    }
    else if (Action.StartsWith(TEXT("character/skills-")) || Action==TEXT("character/skill-state"))
    {
        if (CharacterSection!=1 || !CharacterSkillRows || !CharacterSkillSummary || !CharacterSkillIndex ||
            CharacterSkillSearchDelay>0.f || CharacterSkillIndex->Subject!=ViewedManifestation(Identity) ||
            CharacterSkillIndex->Actor!=Session->BoundRulerId || CharacterSkillIndex->Version!=DisplayedDetailVersion) return true;
        if (Action==TEXT("character/skill-state") || Action==TEXT("character/skills-clear"))
        {
            const auto& States=CharacterSkillIndex->States;
            const int32 Next=States.IndexOfByKey(CharacterSkillState)+1;
            if (Action==TEXT("character/skills-clear"))
            { CharacterSkillState=NAME_None; CharacterSkillQuery.Reset(); }
            else CharacterSkillState=States.IsValidIndex(Next)?States[Next]:NAME_None;
            CharacterSkillPage=0;
            BuildCurrentPage();
        }
        else
        {
            int32 Next=CharacterSkillPage;
            if (Action==TEXT("character/skills-first")) Next=0;
            else if (Action==TEXT("character/skills-last")) Next=CharacterSkillLastPage;
            else if (Action==TEXT("character/skills-previous")) --Next;
            else if (Action==TEXT("character/skills-next")) ++Next;
            if (Next<0 || Next==CharacterSkillPage || Next>CharacterSkillLastPage) return true;
            CharacterSkillPage=Next;
            BuildCharacterSkillRows();
            CurrentPageKey=NavigationKey();
            if (PageScroll) PageScroll->ScrollWidgetIntoView(CharacterSkillSummary,false,EDescendantScrollDestination::TopOrLeft,8.f);
            if (auto* Player=GetOwningPlayer()) SetUserFocus(Player);
        }
        return true;
    }
    else if (Action==TEXT("character/comparison-previous") || Action==TEXT("character/comparison-next"))
    {
        if (CharacterSection!=5 || !ComparedManifestation.IsValid()) return true;
        const int32 Next=ComparisonPage+(Action==TEXT("character/comparison-next")?1:-1);
        if (Next<0 || Next>ComparisonLastPage) return true;
        ComparisonPage=Next;
        PageScrollOffsets.Remove(NavigationKey());
        PageScrollRecency.RemoveSingle(NavigationKey());
    }
    else if (Action.StartsWith(TEXT("character/compare/")) || Action.StartsWith(TEXT("character/lock/")))
    {
        const bool Lock=Action.StartsWith(TEXT("character/lock/"));
        FGuid Guid;
        if (!FGuid::Parse(Action.Mid(Lock?15:18),Guid)) return true;
        const FOGEntityId Id(Guid);
        const auto* Copy=Identity.Manifestations.FindByPredicate([&](const auto& M){return M.ManifestationId==Id;});
        if (!Copy || Copy->OwningRulerId!=Session->BoundRulerId) return true;
        if (Lock)
        {
            FString Error;
            if (!Session->SetOwnedManifestationFlag(Identity.IdentityId,Id,TEXT("locked"),!Copy->bLocked,Error)) LastUiError=Error;
            else if (!Error.IsEmpty()) UE_LOG(LogTemp,Warning,TEXT("Manifestation lock saved; refresh pending: %s"),*Error);
        }
        else if (Copy->OwningRulerId==Session->BoundRulerId && Id!=ViewedManifestation(Identity))
        { ComparedManifestation=Id; ComparisonPage=ComparisonLastPage=0; }
    }
    else if (Action==TEXT("character/compare-clear")) ComparedManifestation=FOGEntityId();
    else if (Action==TEXT("character/history-next") && CharacterSection==6 && CharacterHistoryNext.EventId.IsValid())
    { CharacterHistoryBack.Add(CharacterHistoryBefore); CharacterHistoryBefore=CharacterHistoryNext; }
    else if (Action==TEXT("character/history-previous") && CharacterSection==6 && !CharacterHistoryBack.IsEmpty())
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
