#include "UI/OGGate12NativeRulerWidget.h"

#include "Blueprint/WidgetTree.h"
#include "Characters/OGCharacterEffectiveKit.h"
#include "Combat/OGNativeCombatAbility.h"
#include "Components/EditableTextBox.h"
#include "Components/VerticalBox.h"
#include "Components/VerticalBoxSlot.h"
#include "Components/WrapBox.h"
#include "Dom/JsonObject.h"
#include "Engine/GameInstance.h"
#include "Persistence/OGWorldStore.h"
#include "Progression/OGCharacterSkillSelectionService.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "Runtime/OGGate12RulerSessionSubsystem.h"
#include "Runtime/OGWorldStrategicRuntime.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "UI/OGNativeUiStyle.h"

// Disposable UI state only. The command service, not this sheet, resolves
// replacements, membership, physical boundaries and installed source grants.
struct FOGPlayerTechniqueSheet
{
    FOGPlayerTechniqueReview Review;
    const IOGWorldStore* Store=nullptr;
    uint64 Epoch=0;
    FGuid Surface=FGuid::NewGuid();
    FOGEntityId Request;
    TMap<FOGContentId,bool> Edits;
    TMap<FString,FOGContentId> VisibleActions;
    TMap<FOGContentId,FString> Names,Descriptions,ReplacementNames;
    TWeakObjectPtr<UEditableTextBox> Search;
    FString Query;
    int32 Filter=0,Page=0,LastPage=0,EditingPage=0;
    bool bCanSubmit=false;
};

namespace OGTechniqueSheet
{
const FLinearColor TechniqueGold(.81f,.71f,.49f,1.f),TechniquePale(.91f,.92f,.95f,1.f),TechniqueMuted(.65f,.68f,.75f,1.f);
constexpr int32 TechniquePageSize=10;
enum ETechniqueFilter { ShowAll,ShowSelected,ShowNotSelected,ShowChanges,ShowActive,ShowPassive,ShowUltimate,ShowInvented,TechniqueFilterCount };
const TCHAR* TechniqueFilterLabels[]={TEXT("All"),TEXT("Selected"),TEXT("Not selected"),TEXT("Changes"),
    TEXT("Active"),TEXT("Passive"),TEXT("Ultimate"),TEXT("Invented")};

FString TechniqueRoleText(FName Role)
{
    if (Role==TEXT("active")) return TEXT("Active");
    if (Role==TEXT("passive")) return TEXT("Passive");
    if (Role==TEXT("ultimate")) return TEXT("Ultimate");
    return TEXT("Technique");
}

// Accept only actual public names. Fallback captions are for viewing, not
// permission to submit a change against an unintelligible row.
struct FTechniqueNames
{
    TMap<FOGContentId,FOGNativeUiLabel> Labels,Actions,Passives;
    void Load(const TSet<FOGContentId>& Allowed)
    {
        UOGNativeUiContentDefinition::FindVisibleLabels(TEXT("skill"),Allowed,Labels);
        UOGNativeUiContentDefinition::FindVisibleLabels(TEXT("ability"),Allowed,Actions);
        UOGNativeUiContentDefinition::FindVisibleLabels(TEXT("passive"),Allowed,Passives);
    }
    FString Get(const FOGContentId& Id,bool bPassive,FString* Description=nullptr) const
    {
        if (Description) Description->Reset();
        const auto* Label=Labels.Find(Id);
        if (!Label) Label=bPassive?Passives.Find(Id):Actions.Find(Id);
        if (Label)
        {
            if (Description) *Description=Label->Description.ToString();
            return Label->Label.ToString();
        }
        auto* Library=UOGDefinitionLibrary::Get();
        if (!bPassive && Library && Id.IsValid())
            if (const auto* Ability=Cast<UOGNativeCombatAbility>(Library->Resolve(TEXT("ability"),Id)))
            {
                const FString Text=Ability->DisplayName.ToString().TrimStartAndEnd();
                if (Text.IsEmpty() || Text==Id.ToString()) return {};
                if (Description) *Description=Ability->Description.ToString();
                return Text;
            }
        return {};
    }
};

void TechniqueProjectLabels(FOGPlayerTechniqueSheet& Sheet)
{
    TSet<FOGContentId> Allowed;
    for (const auto& Row:Sheet.Review.Choices)
    {
        Allowed.Add(Row.SkillId); Allowed.Add(Row.NativeId);
        if (Row.Replaces.IsValid() && (Sheet.Review.Active.Contains(Row.Replaces) ||
            Sheet.Review.Passive.Contains(Row.Replaces) || Sheet.Review.Ultimates.Contains(Row.Replaces)))
            Allowed.Add(Row.Replaces);
    }
    FTechniqueNames Names;
    Names.Load(Allowed);
    for (const auto& Row:Sheet.Review.Choices)
    {
        const bool bPassive=Row.Role==TEXT("passive");
        FString Name=Row.InventedName.ToString().TrimStartAndEnd(),Description=Row.InventedDescription.ToString();
        if (Name.IsEmpty()) Name=Names.Get(Row.SkillId,bPassive,&Description);
        if (Name.IsEmpty() && Row.SkillId!=Row.NativeId) Name=Names.Get(Row.NativeId,bPassive,&Description);
        if (!Name.IsEmpty() && Name!=Row.NativeId.ToString() && Name!=Row.SkillId.ToString())
        {
            Sheet.Names.Add(Row.SkillId,Name);
            Sheet.Descriptions.Add(Row.SkillId,Description);
        }
        if (Row.Replaces.IsValid() && Row.Replaces!=Row.NativeId && Allowed.Contains(Row.Replaces))
            Sheet.ReplacementNames.Add(Row.SkillId,Names.Get(Row.Replaces,bPassive));
    }
}

bool TechniqueMatchesSheet(const FOGPlayerTechniqueSheet& Sheet,const UOGGate12RulerSessionSubsystem& Session,
    const FOGRosterIdentityViewModel& Identity,const FOGEntityId& Viewed,const UOGGameCoreSubsystem& Core)
{
    const auto& Review=Sheet.Review;
    const auto* Library=UOGDefinitionLibrary::Get();
    const auto* Store=Core.GetWorldStore();
    FOGCanonicalReadStamp Stamp;
    return Session.IsBoundToStoredRuler() && Session.CurrentDestination==EOGRulerPrimaryDestination::Characters &&
        Session.BoundRulerId==Review.Actor && Session.SelectedManifestationId==Review.Subject &&
        Session.SelectedIdentityId==Review.Identity && Viewed==Review.Subject && Identity.IdentityId==Review.Identity &&
        Core.IsCoreReady() && Library && Library->GetRevision()==Review.LibraryRevision && Store && Store==Sheet.Store &&
        Store->IsOpen() && !Store->IsWriteTransactionActive() && Store->TryGetCanonicalReadStamp(Stamp) &&
        Stamp.DatabaseEpoch==Sheet.Epoch && Identity.Manifestations.ContainsByPredicate([&](const auto& Copy)
        {
            return Copy.ManifestationId==Review.Subject && Copy.OwningRulerId==Review.Actor &&
                Copy.ActiveVersionId==Review.Version && !Copy.bLocked;
        });
}

bool TechniqueReadCurrent(UOGGameCoreSubsystem& Core,const FOGEntityId& Owner,const FOGEntityId& Copy,
    FOGPlayerTechniqueReview& Out,FString& Error)
{
    auto* Store=Core.GetWorldStore();
    FOGCanonicalReadStamp Before,After;
    if (!Core.IsCoreReady() || !Store || !Store->IsOpen() || Store->IsWriteTransactionActive() ||
        !Store->TryGetCanonicalReadStamp(Before)) return false;
    const int64 Tick=Core.GetCanonicalWorldTick();
    return FOGCharacterSkillSelectionService(*Store,Core.GetOptionalPackageHost()).ReadPlayerReview(
        Owner,Copy,Tick,Out,Error) && Core.GetWorldStore()==Store && Core.GetCanonicalWorldTick()==Tick &&
        Store->TryGetCanonicalReadStamp(After) && Before==After;
}
}

void UOGGate12NativeRulerWidget::ResetTechniqueReview()
{
    TechniqueSheet.Reset();
    TechniqueFeedbackCopy={};
    TechniqueFeedback.Reset();
    bTechniqueInterrupted=false;
}

void UOGGate12NativeRulerWidget::InterruptTechniqueReview()
{
    if (!TechniqueSheet.IsValid() || bApplyingTechniques) return;
    TechniqueFeedbackCopy=TechniqueSheet->Review.Subject;
    TechniqueFeedback=TEXT("The review closed while you were away. Your draft was not applied.");
    TechniqueSheet.Reset();
    bTechniqueInterrupted=true;
}

FString UOGGate12NativeRulerWidget::TechniquePageKey() const
{
    if (!TechniqueSheet) return {};
    const auto& Sheet=*TechniqueSheet;
    return TEXT("/techniques/")+Sheet.Surface.ToString(EGuidFormats::Digits)+TEXT("/")+
        (Sheet.Request.IsValid()?Sheet.Request.ToString():LexToString(Sheet.Filter))+TEXT("/")+LexToString(Sheet.Page);
}

void UOGGate12NativeRulerWidget::BuildTechniqueKit(UVerticalBox& Parent,const FOGRosterIdentityViewModel& Identity,
    const FOGRosterManifestationViewModel& Copy,bool bControllable)
{
    using namespace OGTechniqueSheet;
    auto* Game=GetGameInstance();
    auto* Session=Game?Game->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
    auto* Core=Game?Game->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
    auto* Store=Core?Core->GetWorldStore():nullptr;
    if (!Session || !Core || !Store || !Session->IsBoundToStoredRuler() ||
        Session->BoundRulerId!=Copy.OwningRulerId || Copy.ManifestationId!=DisplayedDetailManifestation) return;
    AddMessage(&Parent,TEXT("CURRENT TECHNIQUES"),22,TechniqueGold);
    if (TechniqueFeedbackCopy==Copy.ManifestationId && !TechniqueFeedback.IsEmpty())
        AddMessage(&Parent,TechniqueFeedback,18,TechniqueGold);

    FOGCharacterEffectiveKitProjection Kit;
    FString Error;
    if (!FOGCharacterEffectiveKit::Resolve(*Store,Copy.ManifestationId,Identity.IdentityId,Copy.ActiveVersionId,
        Core->GetCanonicalWorldTick(),Core->GetOptionalPackageHost(),Kit,Error))
    {
        AddMessage(&Parent,TEXT("The current techniques could not be resolved. Check your character's installed content."),17,TechniqueMuted);
        return;
    }
    const auto Ultimates=Kit.Skills.GetUltimateSkills();
    TSet<FOGContentId> Visible;
    for (const auto& Id:Kit.Skills.ActiveSkills) Visible.Add(Id);
    for (const auto& Id:Kit.Skills.PassiveSkills) Visible.Add(Id);
    for (const auto& Id:Ultimates) Visible.Add(Id);
    FTechniqueNames Labels; Labels.Load(Visible);
    auto Group=[&](const TCHAR* Title,const TArray<FOGContentId>& Ids,bool bPassive)
    {
        if (!Ids.Num()) return;
        TArray<FString> Names;
        for (const auto& Id:Ids)
        {
            const auto* Created=Kit.Synthesized.FindByPredicate([&](const auto& Source){return Source.GetSkillId()==Id;});
            FString Label=Created?Created->DisplayName.ToString():Labels.Get(Id,bPassive);
            if (Label.IsEmpty() || Label==Id.ToString()) Label=TEXT("Name unavailable");
            Names.Add(MoveTemp(Label));
        }
        AddMessage(&Parent,FString(Title)+TEXT("  ·  ")+FString::Join(Names,TEXT("  /  ")),18,TechniquePale);
    };
    Group(TEXT("Active"),Kit.Skills.ActiveSkills,false);
    Group(TEXT("Ultimate"),Ultimates,false);
    Group(TEXT("Passive"),Kit.Skills.PassiveSkills,true);
    if (Visible.IsEmpty()) AddMessage(&Parent,TEXT("No techniques are currently equipped."),17,TechniqueMuted);
    if (bControllable && !Copy.bLocked && SourceRecordAction.IsEmpty())
        AddAction(&Parent,TEXT("CHOOSE LEARNED TECHNIQUES"),TEXT("techniques/open"));
    else if (!bControllable)
        AddMessage(&Parent,TEXT("Take control of this Manifestation to change its learned techniques."),16,TechniqueMuted);
}

bool UOGGate12NativeRulerWidget::BuildTechniqueEditor(const FOGRosterIdentityViewModel& Identity)
{
    using namespace OGTechniqueSheet;
    if (!TechniqueSheet) return false;
    const auto Pinned=TechniqueSheet;
    auto& Sheet=*Pinned;
    auto* Game=GetGameInstance();
    auto* Session=Game?Game->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
    auto* Core=Game?Game->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
    const auto Subject=ViewedManifestation(Identity);
    if (!Session || !Core || CharacterSection!=1 || !SourceRecordAction.IsEmpty() ||
        !TechniqueMatchesSheet(Sheet,*Session,Identity,Subject,*Core))
    {
        ResetTechniqueReview();
        TechniqueFeedbackCopy=Subject;
        TechniqueFeedback=TEXT("Your selection changed. Review the current techniques again.");
        return false;
    }
    const bool bReview=Sheet.Request.IsValid();
    Sheet.VisibleActions.Reset(); Sheet.Search.Reset(); Sheet.bCanSubmit=false;
    const int32 CopyIndex=Identity.Manifestations.IndexOfByPredicate([&](const auto& Row){return Row.ManifestationId==Subject;});
    const auto& Copy=Identity.Manifestations[CopyIndex];
    const FString CopyName=Copy.BuildLabel.IsEmpty()?FString::Printf(TEXT("Manifestation %d"),CopyIndex+1):Copy.BuildLabel;
    AddAction(Content,bReview?TEXT("BACK TO CHOICES"):TEXT("CLOSE WITHOUT APPLYING"),TEXT("techniques/back"));
    AddMessage(Content,bReview?TEXT("REVIEW TECHNIQUE CHANGES"):TEXT("LEARNED TECHNIQUES"),24,TechniqueGold);
    AddMessage(Content,Identity.DisplayNameKey.IsEmpty()?CopyName:Identity.DisplayNameKey+TEXT("  ·  ")+CopyName,20,TechniquePale);
    if (bReview)
        AddMessage(Content,TEXT("Apply all changes together. Setting a technique aside does not erase it. Other sources may still grant it. Changes that cannot work together will not be saved."),17,TechniqueMuted);
    else
    {
        AddMessage(Content,TEXT("Choose which learned techniques to use. You can combine changes before applying them."),17,TechniqueMuted);
        auto* Search=WidgetTree->ConstructWidget<UEditableTextBox>();
        Sheet.Search=Search;
        Search->SetText(FText::FromString(Sheet.Query));
        Search->SetHintText(NSLOCTEXT("NoWorld","TechniqueChoiceSearch","Search name or description"));
        FOGNativeUiStyle::StyleSearch(*Search);
        Content->AddChildToVerticalBox(Search)->SetPadding(FMargin(0.f,8.f));
        auto* Controls=WidgetTree->ConstructWidget<UWrapBox>(); Content->AddChildToVerticalBox(Controls);
        AddCompactAction(Controls,TEXT("Search"),TEXT("techniques/search"));
        AddCompactAction(Controls,FString(TEXT("Show: "))+TechniqueFilterLabels[Sheet.Filter],TEXT("techniques/filter"));
        if (!Sheet.Query.IsEmpty() || Sheet.Filter) AddCompactAction(Controls,TEXT("Clear filters"),TEXT("techniques/clear"));
        if (Sheet.Edits.Num()) AddAction(Content,FString::Printf(TEXT("REVIEW CHANGES  ·  %d"),Sheet.Edits.Num()),TEXT("techniques/review"));
    }
    TArray<const FOGPlayerTechniqueChoice*> Rows;
    for (const auto& Row:Sheet.Review.Choices)
    {
        if (!Row.bSelectable) continue;
        const bool bChanged=Sheet.Edits.Contains(Row.SkillId);
        if (bReview && !bChanged) continue;
        if (!bReview)
        {
            if ((Sheet.Filter==ShowSelected && !Row.bSelected) || (Sheet.Filter==ShowNotSelected && Row.bSelected) ||
                (Sheet.Filter==ShowChanges && !bChanged) || (Sheet.Filter==ShowActive && Row.Role!=TEXT("active")) ||
                (Sheet.Filter==ShowUltimate && Row.Role!=TEXT("ultimate")) || (Sheet.Filter==ShowPassive && Row.Role!=TEXT("passive")) ||
                (Sheet.Filter==ShowInvented && !Row.bInvented)) continue;
            if (!Sheet.Query.IsEmpty() && !Sheet.Names.FindRef(Row.SkillId).Contains(Sheet.Query,ESearchCase::IgnoreCase) &&
                !Sheet.Descriptions.FindRef(Row.SkillId).Contains(Sheet.Query,ESearchCase::IgnoreCase)) continue;
        }
        Rows.Add(&Row);
    }
    Sheet.LastPage=Rows.IsEmpty()?0:(Rows.Num()-1)/TechniquePageSize;
    Sheet.Page=FMath::Clamp(Sheet.Page,0,Sheet.LastPage);
    const int32 First=Sheet.Page*TechniquePageSize;
    const int32 Count=FMath::Min(TechniquePageSize,Rows.Num()-First);
    if (!Count) AddMessage(Content,TEXT("No selectable techniques match these filters."),17,TechniqueMuted);
    else AddMessage(Content,FString::Printf(TEXT("Showing %d–%d of %d"),First+1,First+Count,Rows.Num()),16,TechniqueMuted);
    auto PageButtons=[&]()
    {
        if (Sheet.LastPage==0) return;
        auto* Controls=WidgetTree->ConstructWidget<UWrapBox>(); Content->AddChildToVerticalBox(Controls);
        if (Sheet.Page>0) AddCompactAction(Controls,TEXT("Previous"),TEXT("techniques/previous"));
        if (Sheet.Page<Sheet.LastPage) AddCompactAction(Controls,TEXT("Next"),TEXT("techniques/next"));
    };
    PageButtons();
    for (int32 Index=First;Index<First+Count;++Index)
    {
        const auto& Row=*Rows[Index];
        const FString Name=Sheet.Names.FindRef(Row.SkillId);
        const FString Description=Sheet.Descriptions.FindRef(Row.SkillId);
        const bool* Next=Sheet.Edits.Find(Row.SkillId);
        auto* Lines=WidgetTree->ConstructWidget<UVerticalBox>();
        Content->AddChildToVerticalBox(Lines)->SetPadding(FMargin(8.f,10.f));
        AddMessage(Lines,Name.IsEmpty()?FString(TEXT("Technique name unavailable")):Name,20,TechniquePale);
        FString State=TechniqueRoleText(Row.Role);
        if (Row.bInvented) State+=TEXT("  ·  Invented");
        State+=Row.bSelected?TEXT("  ·  Selected"):TEXT("  ·  Not selected");
        if (Next) State+=*Next?TEXT("  →  Use"):TEXT("  →  Set aside");
        AddMessage(Lines,State,17,Next?TechniqueGold:TechniqueMuted);
        if (!Description.IsEmpty()) AddMessage(Lines,Description,16,TechniqueMuted);
        if (Row.Replaces.IsValid() && Row.Replaces!=Row.NativeId)
        {
            const FString Replacement=Sheet.ReplacementNames.FindRef(Row.SkillId);
            AddMessage(Lines,Replacement.IsEmpty()?FString(TEXT("This technique can replace another technique.")):
                TEXT("Replacement for  ·  ")+Replacement,16,TechniqueMuted);
        }
        if (bReview || Name.IsEmpty()) continue;
        const FString Action=TEXT("techniques/change/")+Row.SkillId.ToString();
        Sheet.VisibleActions.Add(Action,Row.SkillId);
        AddAction(Lines,Next?TEXT("UNDO CHANGE"):Row.bSelected?TEXT("SET ASIDE"):TEXT("USE THIS TECHNIQUE"),Action);
    }
    PageButtons();
    if (bReview && Sheet.Page==Sheet.LastPage && Count>0 && Rows.Num()==Sheet.Edits.Num())
    {
        Sheet.bCanSubmit=true;
        AddAction(Content,TEXT("APPLY REVIEWED CHANGES"),TEXT("techniques/confirm/")+Sheet.Request.ToString());
    }
    else if (!bReview && !Sheet.Edits.IsEmpty()) AddAction(Content,TEXT("REVIEW CHANGES"),TEXT("techniques/review"));
    return true;
}

bool UOGGate12NativeRulerWidget::HandleTechniqueAction(const FString& Action)
{
    using namespace OGTechniqueSheet;
    if (!Action.StartsWith(TEXT("techniques/"))) return TechniqueSheet.IsValid() || bTechniqueInterrupted;
    if (bApplyingTechniques || bTechniqueInterrupted) return true;
    auto* Game=GetGameInstance();
    auto* Core=Game?Game->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
    auto* Session=Game?Game->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
    const auto* Identity=Session && Session->IsBoundToStoredRuler() &&
        Session->CurrentDestination==EOGRulerPrimaryDestination::Characters && CharacterSection==1 &&
        !bInventoryOpen && !bTurnFormationOpen && SourceRecordAction.IsEmpty()
        ?Session->OwnedRoster.FindByPredicate([&](const auto& Row){return Row.IdentityId==OpenIdentityStableId;}):nullptr;
    const auto Subject=Identity?ViewedManifestation(*Identity):FOGEntityId();
    auto Finish=[&](const FString& Text)
    {
        TechniqueSheet.Reset();
        TechniqueFeedbackCopy=Subject;
        TechniqueFeedback=Text;
        BuildCurrentPage();
        return true;
    };
    LastUiError.Reset();
    if (!Core || !Core->IsCoreReady() || !Identity || Subject!=CharacterSectionManifestation ||
        !Subject.IsValid() || Session->SelectedManifestationId!=Subject || Session->SelectedIdentityId!=Identity->IdentityId)
        return Finish(TEXT("Your selection changed. Open the current character to try again."));
    const auto Owner=Session->BoundRulerId;
    const auto IdentityId=Identity->IdentityId;
    if (!TechniqueSheet)
    {
        if (Action!=TEXT("techniques/open") || DisplayedDetailManifestation!=Subject ||
            !DisplayedDetailVersion.IsValid()) return true;
        TGuardValue<bool> Busy(bApplyingTechniques,true);
        auto Fresh=MakeShared<FOGPlayerTechniqueSheet>();
        FString Error; FOGCanonicalReadStamp Stamp;
        Fresh->Store=Core->GetWorldStore();
        if (!Fresh->Store || !Fresh->Store->TryGetCanonicalReadStamp(Stamp) ||
            !TechniqueReadCurrent(*Core,Owner,Subject,Fresh->Review,Error) ||
            Fresh->Review.Identity!=IdentityId || Fresh->Review.Version!=DisplayedDetailVersion ||
            Core->GetWorldStore()!=Fresh->Store)
            return Finish(TEXT("Your techniques could not be opened. Check your selected character, equipment and installed content."));
        if (!Fresh->Review.Choices.ContainsByPredicate([](const auto& Row){return Row.bSelectable;}))
            return Finish(TEXT("No learned technique can be changed for this Manifestation right now."));
        Fresh->Epoch=Stamp.DatabaseEpoch;
        TechniqueProjectLabels(*Fresh);
        TechniqueSheet=Fresh;
        TechniqueFeedback.Reset();
        BuildCurrentPage();
        return true;
    }
    const auto Pinned=TechniqueSheet;
    auto& Sheet=*Pinned;
    if (Action==TEXT("techniques/back") && !Sheet.Request.IsValid()) return Finish(FString());
    if (!TechniqueMatchesSheet(Sheet,*Session,*Identity,Subject,*Core))
        return Finish(TEXT("Your character or kit changed. Open the current choices to review them again."));
    const bool bReview=Sheet.Request.IsValid();
    if (Action==TEXT("techniques/back"))
    {
        Sheet.Request={};
        Sheet.Page=Sheet.EditingPage;
        Sheet.bCanSubmit=false;
    }
    else if (Action==TEXT("techniques/next") || Action==TEXT("techniques/previous"))
    {
        const int32 Next=Sheet.Page+(Action==TEXT("techniques/next")?1:-1);
        if (Next<0 || Next>Sheet.LastPage) return true;
        Sheet.Page=Next;
    }
    else if (bReview)
    {
        if (!Sheet.bCanSubmit || Sheet.Page!=Sheet.LastPage || Sheet.Edits.IsEmpty() ||
            Action!=TEXT("techniques/confirm/")+Sheet.Request.ToString()) return true;

        // Consume this exact confirmation before any command or callback.
        // Old buttons cannot create a fresh intent by repeating a pointer-up.
        TGuardValue<bool> Busy(bApplyingTechniques,true);
        FOGWorldStrategicCommand Command;
        Command.Action=EOGWorldStrategicAction::CharacterSkillSelection;
        Command.Operation=TEXT("reviewed_skill_selection");
        Command.SubjectId=Sheet.Review.Subject;
        Command.RequestId=Sheet.Request;
        Sheet.Request={}; Sheet.bCanSubmit=false;
        auto Payload=MakeShared<FJsonObject>();
        auto Selections=MakeShared<FJsonObject>();
        for (const auto& Choice:Sheet.Review.Choices)
        {
            const bool* Next=Sheet.Edits.Find(Choice.SkillId);
            if (!Next) continue;
            if (!Choice.bSelectable || *Next==Choice.bSelected || !Sheet.Names.Contains(Choice.SkillId))
                return Finish(TEXT("Review the current techniques before applying changes."));
            Selections->SetBoolField(Choice.SkillId.ToString(),*Next);
        }
        if (Selections->Values.Num()!=Sheet.Edits.Num()) return Finish(TEXT("Reopen the technique choices to try again."));
        Payload->SetObjectField(TEXT("selections"),Selections);
        Payload->SetStringField(TEXT("selection_review_witness"),Sheet.Review.Witness);
        if (!FJsonSerializer::Serialize(Payload,TJsonWriterFactory<>::Create(&Command.PayloadJson)))
            return Finish(TEXT("The changes could not be prepared. Reopen the technique choices to try again."));

        FString Error;
        FOGWorldStrategicCommandResult Result;
        const bool bAccepted=Core->ExecuteWorldStrategicCommand(Command,Result,Error);
        // The command can publish World events or even release the surface.
        // Do not write old feedback into a replacement World or resubmit.
        FOGCanonicalReadStamp CurrentStamp;
        if (!IsInViewport() || TechniqueSheet!=Pinned || !IsValid(Core) || !IsValid(Session) ||
            Core->GetWorldStore()!=Sheet.Store || !Sheet.Store->TryGetCanonicalReadStamp(CurrentStamp) ||
            CurrentStamp.DatabaseEpoch!=Sheet.Epoch || !Session->IsBoundToStoredRuler() || Session->BoundRulerId!=Owner)
        {
            if (TechniqueSheet==Pinned)
            {
                ResetTechniqueReview();
                if (IsInViewport()) BuildCurrentPage();
            }
            return true;
        }
        bool Found=false;
        FOGWorldEvent Event;
        const bool bChecked=Sheet.Store->TryReadWorldEvent(Command.RequestId,Found,Event,Error);
        const bool bRecorded=bChecked && Found && Event.EventId==Command.RequestId &&
            Event.PrimaryEntity==Subject && Event.EventType==TEXT("character.skill_selection_changed");
        if (!bAccepted || !bRecorded || !Result.ReceiptId.IsValid() || Result.EntityId!=Subject)
        {
            if (bAccepted || !bChecked || Found)
                return Finish(TEXT("The result could not be confirmed. Reopen this character and check the saved choices before trying again."));
            FOGPlayerTechniqueReview Reopened;
            if (!TechniqueReadCurrent(*Core,Owner,Subject,Reopened,Error) || Reopened.Witness!=Sheet.Review.Witness)
                return Finish(TEXT("The current techniques changed before the review finished. Your draft was not applied. Review the current choices."));
            return Finish(TEXT("This combination could not be applied. Check the current form, equipment and encounter, then choose again."));
        }
        FOGPlayerTechniqueReview Saved;
        bool bConfirmed=Session->RefreshCanonicalProjections(Error) && Session->BoundRulerId==Owner &&
            TechniqueReadCurrent(*Core,Owner,Subject,Saved,Error) && Saved.Identity==IdentityId && Saved.Version==Sheet.Review.Version;
        for (const auto& Change:Sheet.Edits)
        {
            if (!bConfirmed) break;
            const auto* Row=Saved.Choices.FindByPredicate([&](const auto& Item){return Item.SkillId==Change.Key;});
            bConfirmed=Row && Row->bSelected==Change.Value;
        }
        return Finish(bConfirmed?TEXT("Technique choices saved. The current list shows the resulting kit."):
            TEXT("The changes were saved. Reopen this character to refresh the current techniques."));
    }
    else if (Action==TEXT("techniques/review"))
    {
        if (Sheet.Edits.IsEmpty()) return true;
        FOGPlayerTechniqueReview Current;
        FString Error;
        if (!TechniqueReadCurrent(*Core,Owner,Subject,Current,Error) || Current.Witness!=Sheet.Review.Witness)
            return Finish(TEXT("Your techniques changed. Open the current choices before applying changes."));
        Sheet.EditingPage=Sheet.Page;
        Sheet.Page=0;
        Sheet.Request=FOGEntityId::NewId();
    }
    else if (Action==TEXT("techniques/search") || Action==TEXT("techniques/filter") || Action==TEXT("techniques/clear"))
    {
        if (Action==TEXT("techniques/clear")) { Sheet.Query.Reset(); Sheet.Filter=ShowAll; }
        else
        {
            if (auto* Search=Sheet.Search.Get()) Sheet.Query=Search->GetText().ToString().TrimStartAndEnd();
            if (Action==TEXT("techniques/filter")) Sheet.Filter=(Sheet.Filter+1)%TechniqueFilterCount;
        }
        Sheet.Page=0;
        Sheet.Surface=FGuid::NewGuid();
    }
    else if (const auto* Id=Sheet.VisibleActions.Find(Action))
    {
        const auto* Choice=Sheet.Review.Choices.FindByPredicate([&](const auto& Row){return Row.SkillId==*Id;});
        if (!Choice || !Choice->bSelectable || !Sheet.Names.Contains(*Id)) return true;
        if (!Sheet.Edits.Remove(*Id)) Sheet.Edits.Add(*Id,!Choice->bSelected);
    }
    else return true;
    BuildCurrentPage();
    return true;
}
