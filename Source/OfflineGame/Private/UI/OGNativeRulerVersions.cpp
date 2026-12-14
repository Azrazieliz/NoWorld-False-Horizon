#include "UI/OGGate12NativeRulerWidget.h"
#include "UI/OGGate12CharacterVisualCatalog.h"
#include "Characters/OGCharacterVersionPresentation.h"
#include "Characters/OGCharacterGameplayDefinition.h"
#include "Progression/OGCharacterVersionTransitionDefinition.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "Runtime/OGGate12RulerSessionSubsystem.h"
#include "Components/VerticalBox.h"
#include "Engine/GameInstance.h"

namespace OGVersionSheet
{
constexpr int32 FormSheetPageSize=5;
const FLinearColor FormSheetGold(.81f,.69f,.45f,1.f);
const FLinearColor FormSheetQuiet(.71f,.72f,.77f,1.f);

FString VersionName(const FOGContentId& Version,const FString& Fallback)
{
    return UOGNativeUiContentDefinition::LabelOr(TEXT("version"),Version,FText::FromString(Fallback)).ToString();
}

FString TargetName(const FOGCharacterVersionReview& Review,int32 Ordinal)
{
    const FString Form=UOGNativeUiContentDefinition::LabelOr(TEXT("form"),Review.RequiredFormId,
        FText::FromString(FString::Printf(TEXT("Acquired form %d"),Ordinal))).ToString();
    return VersionName(Review.ToVersionId,Form);
}

FString WardrobeName(const FOGCharacterVersionReview& Review,const UOGGate12CharacterVisualCatalog* Catalog,
    FOGOptionalPackageHost* Host)
{
    if (Review.TargetWardrobe.IsNone()) return TEXT("This form's default appearance");
    const auto* Art=Catalog?Catalog->FindExact(Review.IdentityId,Review.ToVersionId,Host):nullptr;
    const int32 Index=Art?Art->ApprovedWardrobeChoices.IndexOfByKey(Review.TargetWardrobe):INDEX_NONE;
    const FString Default=Index==INDEX_NONE?FString(TEXT("This form's approved outfit")):
        FString::Printf(TEXT("Outfit %d"),Index+1);
    return UOGNativeUiContentDefinition::LabelOr(TEXT("appearance"),FOGContentId(Review.TargetWardrobe.ToString()),
        FText::FromString(Default)).ToString();
}

bool MatchesSubject(const FOGCharacterVersionReview& Review,const UOGGate12RulerSessionSubsystem& Session,
    const FOGRosterIdentityViewModel& Identity,const FOGEntityId& Viewed)
{
    return Review.bAvailable && Review.Owner==Session.BoundRulerId && Review.IdentityId==Identity.IdentityId &&
        Review.Manifestation==Viewed && Identity.Manifestations.ContainsByPredicate([&](const auto& Row)
        { return Row.ManifestationId==Viewed && Row.ActiveVersionId==Review.FromVersionId; });
}
}

void UOGGate12NativeRulerWidget::ResetVersionChoices()
{
    DisplayedVersions.Reset();
    DisplayedVersionNames.Reset();
    PendingVersion.Reset();
    VersionConfirmation.Reset();
    ReviewedVersionName.Reset();
    VersionFeedback.Reset();
    VersionPage=VersionLastPage=0;
    VersionLibraryRevision=-1;
    bVersionInterrupted=false;
    bVersionRefreshPending=false;
}

void UOGGate12NativeRulerWidget::InterruptVersionReview()
{
    if (!PendingVersion.IsValid() || bChangingVersion) return;
    PendingVersion.Reset();
    VersionConfirmation.Reset();
    VersionFeedback=TEXT("Review closed while the game was away. Select a form to review it again.");
    bVersionInterrupted=true;
}

void UOGGate12NativeRulerWidget::BuildVersionChoices(UVerticalBox& Parent,const FOGRosterIdentityViewModel& Identity,
    const FOGRosterManifestationViewModel& Copy,const FOGManifestationDetailViewModel& Detail)
{
    using namespace OGVersionSheet;
    if (!VersionFeedback.IsEmpty()) AddMessage(&Parent,VersionFeedback,18,FormSheetGold);
    auto* Game=GetGameInstance();
    auto* Core=Game?Game->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
    const auto* Session=Game?Game->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
    auto* Library=UOGDefinitionLibrary::Get();
    if (!Core || !Core->IsCoreReady() || !Session || !Session->IsBoundToStoredRuler() || !Library ||
        Copy.ManifestationId!=Detail.ManifestationId || Identity.IdentityId!=Detail.IdentityId) return;

    // Installed rules are not discoveries. Consider only unlocked forms of
    // this particular copy, never another copy's form or a future unlock.
    const int64 Now=Core->GetCanonicalWorldTick();
    TSet<FOGContentId> Acquired;
    for (const auto& Form:Detail.Forms)
        if (Form.State==TEXT("unlocked") && Form.UnlockedWorldTick>=0 && Form.UnlockedWorldTick<=Now)
            Acquired.Add(Form.FormId);
    if (Acquired.IsEmpty()) return;
    TArray<UDataAsset*> Source;
    Library->List(TEXT("character_version_transition"),UOGCharacterVersionTransitionDefinition::StaticClass(),Source);
    VersionLibraryRevision=Library->GetRevision();
    TArray<FOGContentId> Choices;
    for (const auto* Asset:Source)
    {
        const auto* Rule=Cast<UOGCharacterVersionTransitionDefinition>(Asset);
        if (!Rule || Rule->IdentityId!=Identity.IdentityId || Rule->FromVersionId!=Copy.ActiveVersionId ||
            !Acquired.Contains(Rule->RequiredFormId) || !Rule->DefinitionId.IsValid()) continue;
        Choices.Add(Rule->DefinitionId);
    }
    if (Choices.IsEmpty()) return;
    Choices.Sort([](const auto& A,const auto& B){return A.ToString()<B.ToString();});
    VersionLastPage=(Choices.Num()-1)/FormSheetPageSize;
    VersionPage=FMath::Clamp(VersionPage,0,VersionLastPage);
    if (VersionPage>0) AddAction(&Parent,TEXT("PREVIOUS FORMS"),TEXT("version/previous"));
    const int32 First=VersionPage*FormSheetPageSize;
    bool bUnavailable=false;
    TSet<FName> Reported;
    for (int32 I=First;I<Choices.Num() && I-First<FormSheetPageSize;++I)
    {
        auto Reviewed=MakeShared<FOGCharacterVersionReview>();
        FString Error;
        if (!FOGCharacterVersionPresentation::Review(*Core,Session->BoundRulerId,Copy.ManifestationId,
                Choices[I],*Reviewed,Error) || Library->GetRevision()!=VersionLibraryRevision)
        { bUnavailable=true; continue; }
        if (!Reviewed->bAvailable)
        {
            // A form may have a stronger source association than a generic
            // rule. Do not reveal an inapplicable destination or hidden path.
            if (Reviewed->ReasonKey==TEXT("RequiresForm") || Reported.Contains(Reviewed->ReasonKey)) continue;
            Reported.Add(Reviewed->ReasonKey);
            if (Reviewed->Reason.IsEmpty()) bUnavailable=true;
            else AddMessage(&Parent,Reviewed->Reason,17,FormSheetQuiet);
            continue;
        }
        if (!MatchesSubject(*Reviewed,*Session,Identity,Copy.ManifestationId) || Reviewed->RuleId!=Choices[I] ||
            !Acquired.Contains(Reviewed->RequiredFormId) || !Reviewed->ToVersionId.IsValid())
        { bUnavailable=true; continue; }
        const FString Action=TEXT("version/review/")+Reviewed->RuleId.ToString();
        const FString Label=TargetName(*Reviewed,I+1);
        DisplayedVersions.Add(Action,Reviewed);
        DisplayedVersionNames.Add(Action,Label);
        AddAction(&Parent,TEXT("Review form  ·  ")+Label,Action);
    }
    if (bUnavailable) AddMessage(&Parent,TEXT("Some form changes could not be reviewed. Reopen this character to try again."),17,FormSheetQuiet);
    if (VersionPage<VersionLastPage) AddAction(&Parent,TEXT("MORE FORMS"),TEXT("version/next"));
}

bool UOGGate12NativeRulerWidget::BuildVersionReview(const FOGRosterIdentityViewModel& Identity)
{
    using namespace OGVersionSheet;
    if (bVersionRefreshPending)
    {
        AddMessage(Content,TEXT("FORM SAVED"),23,FormSheetGold);
        AddMessage(Content,TEXT("The change is already saved. Refresh this character before reviewing another form."),18);
        AddAction(Content,TEXT("REFRESH CHARACTERS"),TEXT("refresh-session"));
        AddAction(Content,SourceRecordAction.IsEmpty()?TEXT("BACK TO ROSTER"):TEXT("BACK TO RECORD"),TEXT("back"));
        return true;
    }
    if (!PendingVersion.IsValid()) return false;
    const auto* Game=GetGameInstance();
    const auto* Session=Game?Game->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
    const auto* Library=UOGDefinitionLibrary::Get();
    if (!Session || !Library || VersionLibraryRevision!=Library->GetRevision() ||
        !MatchesSubject(*PendingVersion,*Session,Identity,ViewedManifestation(Identity)))
    {
        ResetVersionChoices();
        VersionFeedback=TEXT("The character or available forms changed. Review the current choices.");
        return false;
    }

    const auto Pinned=PendingVersion;
    const auto& Review=*Pinned;
    const int32 Index=Identity.Manifestations.IndexOfByPredicate([&](const auto& M){return M.ManifestationId==Review.Manifestation;});
    const auto& Copy=Identity.Manifestations[Index];
    const FString CopyName=Copy.BuildLabel.IsEmpty()?FString::Printf(TEXT("Manifestation %d"),Index+1):Copy.BuildLabel;
    AddAction(Content,TEXT("KEEP CURRENT FORM"),TEXT("version/cancel"));
    AddMessage(Content,TEXT("CHANGE FORM"),24,FormSheetGold);
    AddMessage(Content,CopyName,20);
    AddMessage(Content,VersionName(Review.FromVersionId,TEXT("Current form"))+TEXT("  →  ")+ReviewedVersionName,21,FormSheetGold);
    FOGNativeUiLabel Target;
    if (UOGNativeUiContentDefinition::FindLabel(TEXT("version"),Review.ToVersionId,Target) && !Target.Description.IsEmpty())
        AddMessage(Content,Target.Description.ToString(),17,FormSheetQuiet);
    AddMessage(Content,TEXT("This changes only this Manifestation. It does not create another copy or change the others."),17);
    if (Review.bChangesWardrobe)
        AddMessage(Content,TEXT("The current outfit cannot carry over. New appearance: ")+
            WardrobeName(Review,VisualCatalog,GetVisualPackageHost()),18,FormSheetGold);
    if (Review.bHasLiveBody) AddMessage(Content,TEXT("The character in the World will also change form."),17,FormSheetQuiet);

    // These are the effects of the actual reviewed transition. Base kit
    // numbers below cannot predict the retained body's vitality or charges.
    const auto& Terms=Review.Mechanics;
    const auto Incomplete=[&]()
    {
        AddMessage(Content,TEXT("The full cost or equipment changes could not be shown. Keep the current form and review again."),18,FormSheetGold);
        return true; // No confirm control for a partial or unnamed obligation.
    };
    bool bMoves=false;
    for (const auto& Row:Terms.Equipment)
    {
        if (Row.FromSlot==Row.ToSlot) continue;
        if (Row.DisplayName.TrimStartAndEnd().IsEmpty() || Row.FromSlotDisplay.TrimStartAndEnd().IsEmpty() ||
            Row.ToSlotDisplay.TrimStartAndEnd().IsEmpty()) return Incomplete();
        if (!bMoves)
        {
            AddMessage(Content,TEXT("EQUIPMENT MOVES"),20,FormSheetGold);
            AddMessage(Content,TEXT("These items stay with this Manifestation. Only their slots change."),17,FormSheetQuiet);
            bMoves=true;
        }
        AddMessage(Content,Row.DisplayName+TEXT("   ·   ")+Row.FromSlotDisplay+TEXT("  →  ")+Row.ToSlotDisplay,18);
    }
    if (!Terms.Battle.IsValid() && !Terms.Costs.IsEmpty()) return Incomplete();
    if (Terms.Battle.IsValid())
    {
        if (!Terms.CurrentHp.HasValidExactEncoding() || !Terms.PreviousMaximum.HasValidExactEncoding() ||
            !Terms.NextMaximum.HasValidExactEncoding() || Terms.PreviousMaximum.GetSign()<=0 ||
            Terms.NextMaximum.GetSign()<=0 || Terms.CurrentHp.GetSign()<0) return Incomplete();
        AddMessage(Content,TEXT("THIS ENCOUNTER"),20,FormSheetGold);
        const auto Vitality=[](const FOGLargeNumber& Value)
        {
            int64 Exact=0;
            return Value.TryToInt64Exact(Exact)?FText::AsNumber(Exact).ToString():FOGUiNumberFormatter::Format(Value,true,false);
        };
        const bool bReduced=FOGLargeNumber::Compare(Terms.CurrentHp,Terms.NextMaximum)>0;
        const auto& Remaining=bReduced?Terms.NextMaximum:Terms.CurrentHp;
        AddMessage(Content,TEXT("HP   ")+Vitality(Terms.CurrentHp)+TEXT(" / ")+Vitality(Terms.PreviousMaximum)+
            TEXT("  →  ")+Vitality(Remaining)+TEXT(" / ")+Vitality(Terms.NextMaximum),19);
        if (bReduced)
            AddMessage(Content,TEXT("Current HP will fall to the new maximum. Changing back will not restore the lost HP."),18,FormSheetGold);
        else
            AddMessage(Content,TEXT("Current HP stays the same. Changing forms does not heal."),17,FormSheetQuiet);
        if (Terms.Costs.IsEmpty()) AddMessage(Content,TEXT("No battle resource cost."),17,FormSheetQuiet);
        for (const auto& Cost:Terms.Costs)
        {
            if (Cost.DisplayName.TrimStartAndEnd().IsEmpty() || Cost.Amount<=0 || Cost.Before<Cost.Amount)
                return Incomplete();
            AddMessage(Content,TEXT("Spend ")+FText::AsNumber(Cost.Amount).ToString()+TEXT(" ")+Cost.DisplayName+
                TEXT("   ·   ")+FText::AsNumber(Cost.Before).ToString()+TEXT("  →  ")+
                FText::AsNumber(Cost.Before-Cost.Amount).ToString(),18,FormSheetGold);
        }
    }

    FOGCombatStats Before,After;
    FString Error;
    if (UOGCharacterGameplayDefinition::ResolveInstalledBaseStats(Review.IdentityId,Review.FromVersionId,Before,Error) &&
        UOGCharacterGameplayDefinition::ResolveInstalledBaseStats(Review.IdentityId,Review.ToVersionId,After,Error))
    {
        AddMessage(Content,TEXT("BASE ATTRIBUTES"),20,FormSheetGold);
        AddMessage(Content,TEXT("Before equipment, development and combat effects."),16,FormSheetQuiet);
        const auto Line=[&](const TCHAR* Title,const FOGLargeNumber& A,const FOGLargeNumber& B)
        {
            AddMessage(Content,FString(Title)+TEXT("   ")+FOGUiNumberFormatter::Format(A,true,false)+TEXT("  →  ")+
                FOGUiNumberFormatter::Format(B,true,false),18);
        };
        Line(TEXT("Max HP"),Before.MaxHp,After.MaxHp);
        Line(TEXT("Attack"),Before.Attack,After.Attack);
        Line(TEXT("Defense"),Before.Defense,After.Defense);
        AddMessage(Content,FString::Printf(TEXT("Speed   %d  →  %d"),Before.Speed,After.Speed),18);
    }
    else AddMessage(Content,TEXT("The base attributes could not be compared."),17,FormSheetQuiet);
    AddMessage(Content,TEXT("Other form changes depend on the paths this Manifestation has acquired."),17,FormSheetQuiet);
    AddAction(Content,TEXT("CHANGE TO  ·  ")+ReviewedVersionName,VersionConfirmation);
    return true;
}

bool UOGGate12NativeRulerWidget::HandleVersionAction(const FString& Action)
{
    using namespace OGVersionSheet;
    if (!Action.StartsWith(TEXT("version/")))
    {
        // Any other action leaves this exact change-of-form review.
        if (PendingVersion.IsValid() || !DisplayedVersions.IsEmpty() || !VersionFeedback.IsEmpty())
            ResetVersionChoices();
        return false;
    }
    if (bChangingVersion || bVersionRefreshPending) return true;
    LastUiError.Reset();
    VersionFeedback.Reset();
    auto* Game=GetGameInstance();
    auto* Core=Game?Game->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
    auto* Session=Game?Game->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
    const auto* Library=UOGDefinitionLibrary::Get();
    const auto* Identity=Session && Session->IsBoundToStoredRuler() &&
        Session->CurrentDestination==EOGRulerPrimaryDestination::Characters && CharacterSection==4 &&
        !bInventoryOpen && !bTurnFormationOpen?Session->OwnedRoster.FindByPredicate([&](const auto& Row)
        { return Row.IdentityId==OpenIdentityStableId; }):nullptr;
    if (Action==TEXT("version/cancel"))
    {
        PendingVersion.Reset();
        VersionConfirmation.Reset();
    }
    else if (!Core || !Core->IsCoreReady() || !Identity || !Library || VersionLibraryRevision!=Library->GetRevision())
    {
        ResetVersionChoices();
        VersionFeedback=TEXT("This review is no longer current. Open the form again.");
    }
    else if (PendingVersion.IsValid())
    {
        const auto Reviewed=MoveTemp(PendingVersion);
        const FString Exact=MoveTemp(VersionConfirmation);
        PendingVersion.Reset();
        VersionConfirmation.Reset();
        if (Exact.IsEmpty() || !Exact.Equals(Action,ESearchCase::CaseSensitive) ||
            !MatchesSubject(*Reviewed,*Session,*Identity,ViewedManifestation(*Identity)))
            VersionFeedback=TEXT("Your selection changed. Review the current form again.");
        else
        {
            TGuardValue<bool> InFlight(bChangingVersion,true);
            bool bPending=false;
            FString Error;
            // Presentation may be delayed after commit. Never turn that
            // state, or an unsuccessful readback, into a second mutation.
            if (!FOGCharacterVersionPresentation::Execute(*Core,*Reviewed,bPending,Error))
                VersionFeedback=TEXT("This change could not be made. Check the current form and equipment, then review it again.");
            else
            {
                VersionPage=0;
                ReleasePreviewStage();
                const bool bRead=Session->RefreshCanonicalProjections(Error) && Session->BoundRulerId==Reviewed->Owner;
                const auto* Fresh=bRead?Session->OwnedRoster.FindByPredicate([&](const auto& Row)
                    { return Row.IdentityId==Reviewed->IdentityId; }):nullptr;
                bVersionRefreshPending=!Fresh || !Fresh->Manifestations.ContainsByPredicate([&](const auto& Copy)
                    { return Copy.ManifestationId==Reviewed->Manifestation && Copy.ActiveVersionId==Reviewed->ToVersionId; });
                VersionFeedback=bPending?TEXT("Form saved. Reopen the World to refresh the character's appearance."):
                    TEXT("Form changed for this Manifestation.");
            }
        }
    }
    else if (Action==TEXT("version/next") && VersionPage<VersionLastPage) ++VersionPage;
    else if (Action==TEXT("version/previous") && VersionPage>0) --VersionPage;
    else if (const auto* Choice=DisplayedVersions.Find(Action);
        Choice && Choice->IsValid() && MatchesSubject(**Choice,*Session,*Identity,ViewedManifestation(*Identity)))
    {
        PendingVersion=*Choice;
        ReviewedVersionName=DisplayedVersionNames.FindRef(Action);
        VersionConfirmation=TEXT("version/confirm/")+FGuid::NewGuid().ToString(EGuidFormats::Digits);
    }
    else VersionFeedback=TEXT("That form is no longer available for this Manifestation.");
    BuildCurrentPage();
    return true;
}
