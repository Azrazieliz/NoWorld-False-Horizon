#include "UI/OGGate12NativeRulerWidget.h"
#include "../Progression/OGDirectedAdvancement.h"
#include "../Combat/OGCombatPersonalExperience.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "Runtime/OGGate12RulerSessionSubsystem.h"
#include "Runtime/OGWorldStrategicRuntime.h"
#include "Blueprint/WidgetTree.h"
#include "Components/VerticalBox.h"
#include "Components/WrapBox.h"
#include "Engine/GameInstance.h"

struct FOGDirectedDevelopmentSheet
{
    enum class EPage : uint8 { Paths,Sources,History,Choices,Inputs,Confirm };
    EPage Page=EPage::Paths;
    FOGEntityId Owner,Subject;
    FOGContentId Identity;
    const IOGWorldStore* SessionStore=nullptr;
    int64 LibraryRevision=-1;
    TArray<FOGDirectedOffer> Paths;
    int32 Path=INDEX_NONE,Role=INDEX_NONE;
    int32 PathOffset=0,TypeOffset=0,RoleOffset=0,InputOffset=0;
    FName Type;
    FOGWorldEventCursor Before,Next;
    TArray<FOGWorldEventCursor> Back;
    TArray<FOGDirectedExperience> History;
    FOGDirectedReview Draft;
    /** Buttons have meaning only on the page that displayed them. No action
     * carries raw evidence, price, request identity or a pending output. */
    TMap<FString,FString> Displayed;

    bool Bound(const UOGGameCoreSubsystem* Core,const UOGGate12RulerSessionSubsystem& Session) const
    {
        auto* Library=UOGDefinitionLibrary::Get();
        return Core && Core->IsCoreReady() && Core->GetWorldStore()==SessionStore &&
            Session.IsBoundToStoredRuler() && Owner==Session.BoundRulerId && Subject==Session.SelectedManifestationId &&
            Identity==Session.SelectedIdentityId && Library && Library->GetRevision()==LibraryRevision;
    }

    void Dismiss()
    {
        switch (Page)
        {
            case EPage::Confirm: case EPage::Inputs: Page=EPage::Choices; break;
            case EPage::Choices: Draft={}; Page=EPage::History; break;
            case EPage::History:
                History.Reset(); Back.Reset(); Before={}; Next={}; Type=NAME_None;
                Page=Paths.IsValidIndex(Path) && Paths[Path].SourceTypes.Num()>1?EPage::Sources:EPage::Paths;
                break;
            case EPage::Sources: Page=EPage::Paths; break;
            default: break;
        }
    }
};

namespace OGExperienceSheet
{
using EPage=FOGDirectedDevelopmentSheet::EPage;
using EStatus=FOGDirectedReview::EStatus;
using EKind=FOGDirectedRole::EKind;
constexpr int32 RowsPerPage=6;
const FLinearColor Gold(.82f,.70f,.49f,1.f);
const FLinearColor Quiet(.70f,.72f,.77f,1.f);
const FLinearColor Warning(.96f,.67f,.51f,1.f);
const FLinearColor Good(.62f,.82f,.66f,1.f);

FString Quantity(int64 Value)
{ return FText::AsNumber(Value).ToString(); }

FString Label(FName Kind,const FOGContentId& Id)
{
    const FString Text=UOGNativeUiContentDefinition::LabelOr(Kind,Id,FText::GetEmpty()).ToString().TrimStartAndEnd();
    return Text==Id.ToString()?FString():Text;
}

FString SourceName(FName Kind)
{
    if (Kind==FOGCombatPersonalExperience::EventType()) return TEXT("Personal combat");
    auto Name=Label(TEXT("event"),FOGContentId(Kind.ToString()));
    return Name.IsEmpty()?TEXT("Chronicle"):Name;
}

FString Description(const FOGDirectedExperience& Source)
{
    FString Text=SourceName(Source.Type)+TEXT("  ·  World tick ")+Quantity(Source.WorldTick);
    if (Source.bPersonalCombat)
    {
        const auto Value=[](const FOGLargeNumber& V){return FOGUiNumberFormatter::Format(V,true,false);};
        Text+=TEXT("\nDirect ")+Value(Source.Direct)+TEXT("  ·  Ongoing ")+Value(Source.Periodic)+
            TEXT("  ·  Healing ")+Value(Source.Healing);
    }
    return Text;
}

FString Percent(int32 Bps)
{
    return FString::Printf(TEXT("%d.%02d%%"),Bps/100,Bps%100);
}

FString Candidate(const FOGDirectedRole& Role,int32 Index,bool& Named)
{
    Named=false;
    if (!Role.Candidates.IsValidIndex(Index)) return TEXT("Choice changed");
    const auto& Row=Role.Candidates[Index];
    FString Name=Label(Role.Kind==EKind::Constituent?FName(TEXT("factor")):FName(TEXT("ability")),Row.Id);
    if (Name.IsEmpty() && Role.Kind!=EKind::Constituent)
        Name=Label(TEXT("skill"),Row.Id);
    if (Name.IsEmpty() && Role.Kind!=EKind::Constituent)
        Name=Label(TEXT("passive"),Row.Id);
    Named=!Name.IsEmpty();
    if (!Named) Name=Role.Kind==EKind::Constituent?TEXT("Unnamed Factor"):TEXT("Unnamed technique");
    if (Role.Kind==EKind::Constituent)
        Name+=TEXT("  ·  Earned at ")+Quantity(Row.Acquired)+TEXT("\nPurity ")+Percent(Row.Purity)+
            TEXT("  ·  Maturity ")+Percent(Row.Maturity)+TEXT("  ·  Complete ")+Percent(Row.Completeness);
    return Name;
}

FString RoleTitle(const FOGDirectedRole& Role,int32 Index)
{
    const TCHAR* Type=Role.Kind==EKind::Constituent?TEXT("Factor"):
        Role.Kind==EKind::Learned?TEXT("Learned technique"):TEXT("Source element");
    FString Name=Label(TEXT("advancement_input"),FOGContentId(Role.Slot.ToString()));
    if (Name.IsEmpty()) Name=FString(Type)+TEXT(" ")+Quantity(Index+1);
    return Name;
}

FString Reason(EStatus Status)
{
    switch (Status)
    {
        case EStatus::Inputs: return TEXT("Choose the required inputs. Missing techniques or constituents must be earned first.");
        case EStatus::AlreadyApplied: return TEXT("This development is already recorded. No resources will be spent again.");
        case EStatus::Requirements: return TEXT("This experience or current state does not yet meet the requirements. Try another record or selection.");
        case EStatus::Cost: return TEXT("Not enough resources for this change.");
        case EStatus::Encounter: return TEXT("Complete the current encounter before making this change.");
        case EStatus::Ready: return TEXT("Requirements met. Review this choice before applying it.");
        default: return {};
    }
}

bool ParseRow(const FString& Action,const TCHAR* Prefix,int32& Index)
{
    if (!Action.StartsWith(Prefix)) return false;
    const auto Number=Action.Mid(FCString::Strlen(Prefix));
    return LexTryParseString(Index,*Number) && Index>=0 && LexToString(Index)==Number;
}
}

FString UOGGate12NativeRulerWidget::DirectedDevelopmentPageKey() const
{
    if (!DirectedDevelopment) return {};
    const auto& S=*DirectedDevelopment;
    return TEXT("/earned/")+LexToString(static_cast<int32>(S.Page))+TEXT("/")+LexToString(S.Path)+TEXT("/")+
        S.Type.ToString()+TEXT("/")+S.Before.EventId.ToString()+TEXT("/")+LexToString(S.Role)+TEXT("/")+
        LexToString(S.PathOffset)+TEXT("/")+LexToString(S.TypeOffset)+TEXT("/")+LexToString(S.RoleOffset)+
        TEXT("/")+LexToString(S.InputOffset);
}

void UOGGate12NativeRulerWidget::InterruptDirectedDevelopment()
{
    if (!DirectedDevelopment || bDevelopmentCommandInFlight) return;
    DirectedDevelopment.Reset();
    DevelopmentFeedback=TEXT("Experience review closed while the game was away. Nothing was submitted.");
    bDevelopmentFeedbackError=false;
}

bool UOGGate12NativeRulerWidget::BuildDirectedDevelopment(UVerticalBox* Parent,const UOGGate12RulerSessionSubsystem& Session)
{
    using namespace OGExperienceSheet;
    auto* GI=GetGameInstance(); auto* Core=GI?GI->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
    auto* Store=Core?Core->GetWorldStore():nullptr;
    if (!Parent || !Store || !Store->IsOpen() || CharacterSection!=3 ||
        DevelopmentContextIdentityId!=Session.SelectedIdentityId || DevelopmentContextManifestationId!=Session.SelectedManifestationId)
    { DirectedDevelopment.Reset(); return false; }

    if (!DirectedDevelopment)
    {
        if (PendingDevelopmentRequestId.IsValid()) return false;
        TArray<FOGDirectedOffer> Offers; FString Error;
        if (!FOGDirectedAdvancement::ListOffers(*Store,Session.BoundRulerId,Session.SelectedManifestationId,
            Core->GetCanonicalWorldTick(),Offers,Error))
            AddMessage(Parent,TEXT("Personal experience is unavailable. Refresh the selected character."),16,Warning);
        else if (!Offers.IsEmpty())
            AddAction(Parent,TEXT("LEARN FROM EXPERIENCE"),TEXT("development/earned/open"));
        return false;
    }
    const auto Held=DirectedDevelopment;
    auto& S=*Held;
    if (!S.Bound(Core,Session))
    {
        DirectedDevelopment.Reset();
        AddMessage(Parent,TEXT("This selection or its installed source changed. Open experience again."),16,Warning);
        return false;
    }
    S.Displayed.Reset();
    const auto Bind=[&](const FString& Operation)
    {
        const FString Key=TEXT("development/earned/")+FGuid::NewGuid().ToString(EGuidFormats::Digits);
        S.Displayed.Add(Key,Operation); return Key;
    };
    const auto Action=[&](const FString& Text,const FString& Op,bool Enabled=true)
    { AddAction(Parent,Text,Enabled?Bind(Op):FString(),Enabled); };
    const auto Paging=[&](int32 Offset,int32 Count)
    {
        if (Count<=RowsPerPage) return;
        auto* Bar=WidgetTree->ConstructWidget<UWrapBox>(); Parent->AddChildToVerticalBox(Bar);
        if (Offset>0) AddCompactAction(Bar,TEXT("Previous"),Bind(TEXT("previous")));
        if (Count-Offset>RowsPerPage) AddCompactAction(Bar,TEXT("Next"),Bind(TEXT("next")));
        AddMessage(Parent,FString::Printf(TEXT("%d of %d"),Offset/RowsPerPage+1,(Count-1)/RowsPerPage+1),15,Quiet);
    };
    Action(S.Page==EPage::Paths?TEXT("BACK TO DEVELOPMENT"):TEXT("BACK"),TEXT("back"));
    if (S.Page==EPage::Paths)
    {
        AddMessage(Parent,TEXT("LEARN FROM EXPERIENCE"),21,Gold);
        AddMessage(Parent,TEXT("Choose a direction, then the lived experience it should draw on. Nothing is spent until you confirm."),16,Quiet);
        for (int32 I=S.PathOffset;I<S.Paths.Num() && I-S.PathOffset<RowsPerPage;++I)
        {
            Action(S.Paths[I].Title,TEXT("path/")+LexToString(I));
            AddMessage(Parent,S.Paths[I].Outcome,16,Quiet);
        }
        Paging(S.PathOffset,S.Paths.Num());
        return true;
    }
    if (!S.Paths.IsValidIndex(S.Path)) return true;
    const auto& Offer=S.Paths[S.Path];
    AddMessage(Parent,Offer.Title,21,Gold);
    AddMessage(Parent,Offer.Outcome,17);
    AddMessage(Parent,Offer.bOncePerCause?TEXT("Once per distinct cause, even when several records describe it."):
        TEXT("Once for this Manifestation."),15,Quiet);
    if (S.Page==EPage::Sources)
    {
        AddMessage(Parent,TEXT("Which kind of experience?"),17,Gold);
        for (int32 I=S.TypeOffset;I<Offer.SourceTypes.Num() && I-S.TypeOffset<RowsPerPage;++I)
            Action(SourceName(Offer.SourceTypes[I])+TEXT("  ·  ")+Quantity(I+1),TEXT("type/")+LexToString(I));
        Paging(S.TypeOffset,Offer.SourceTypes.Num()); return true;
    }
    if (S.Page==EPage::History)
    {
        AddMessage(Parent,TEXT("CHOOSE AN EXPERIENCE"),18,Gold);
        if (S.History.IsEmpty()) AddMessage(Parent,TEXT("No visible record of this kind on this page."),16,Quiet);
        for (int32 I=0;I<S.History.Num();++I)
        {
            AddMessage(Parent,Description(S.History[I]),16);
            Action(TEXT("Use record ")+Quantity(I+1),TEXT("experience/")+LexToString(I));
        }
        auto* Bar=WidgetTree->ConstructWidget<UWrapBox>(); Parent->AddChildToVerticalBox(Bar);
        if (!S.Back.IsEmpty()) AddCompactAction(Bar,TEXT("Newer"),Bind(TEXT("newer")));
        if (S.Next.EventId.IsValid()) AddCompactAction(Bar,TEXT("Older"),Bind(TEXT("older")));
        AddCompactAction(Bar,TEXT("Latest"),Bind(TEXT("latest")));
        return true;
    }
    const auto& D=S.Draft;
    AddMessage(Parent,Description(D.Experience),16,Quiet);
    if (S.Page==EPage::Inputs && D.Roles.IsValidIndex(S.Role))
    {
        const auto& Role=D.Roles[S.Role];
        AddMessage(Parent,RoleTitle(Role,S.Role),19,Gold);
        const auto Range=Role.Minimum==Role.Maximum?Quantity(Role.Maximum):Quantity(Role.Minimum)+TEXT(" to ")+Quantity(Role.Maximum);
        AddMessage(Parent,TEXT("Choose ")+Range+TEXT("  ·  Selected ")+Quantity(Role.Selected.Num()),16,Quiet);
        if (Role.Maximum>1) AddMessage(Parent,Role.bAllowRepeat?
            TEXT("Order matters. A choice may be used more than once."):TEXT("Order matters. Each choice may be used only once."),16,Quiet);
        if (!Role.Selected.IsEmpty())
        {
            bool Named=false;
            AddMessage(Parent,TEXT("Last choice: ")+Candidate(Role,Role.Selected.Last(),Named),16,Good);
            Action(TEXT("REMOVE LAST"),TEXT("remove"));
        }
        if (Role.Candidates.IsEmpty()) AddMessage(Parent,TEXT("No compatible inputs have been earned."),16,Warning);
        for (int32 I=S.InputOffset;I<Role.Candidates.Num() && I-S.InputOffset<RowsPerPage;++I)
        {
            bool Named=false; const auto Name=Candidate(Role,I,Named);
            const bool CanAdd=Role.Selected.Num()<Role.Maximum && (Role.bAllowRepeat || !Role.Selected.Contains(I));
            AddMessage(Parent,Name,16,Named?Quiet:Warning);
            Action(TEXT("Choose ")+Quantity(I+1),TEXT("choose/")+LexToString(I),CanAdd && Named);
        }
        Paging(S.InputOffset,Role.Candidates.Num());
        Action(TEXT("RETURN TO CHOICES"),TEXT("back")); return true;
    }
    const bool Confirm=S.Page==EPage::Confirm;
    if (Confirm) AddMessage(Parent,TEXT("CONFIRM PERMANENT DEVELOPMENT"),19,Gold);
    bool Clear=true;
    if (D.Status!=EStatus::AlreadyApplied)
    {
        if (D.Costs.IsEmpty()) AddMessage(Parent,TEXT("No resource debit."),16,Quiet);
        for (const auto& Cost:D.Costs)
        {
            auto Name=Label(TEXT("resource"),Cost.ResourceId);
            if (Name.IsEmpty()) { Name=TEXT("Resource name unavailable"); Clear=false; }
            AddMessage(Parent,Name+TEXT("  ·  Spend ")+Quantity(Cost.Required)+TEXT(" of ")+Quantity(Cost.Available)+
                (Cost.Required<=Cost.Available?TEXT("  ·  Remaining ")+Quantity(Cost.Available-Cost.Required):
                    TEXT("  ·  Missing ")+Quantity(Cost.Required-Cost.Available)),17,
                Cost.Available>=Cost.Required?Quiet:Warning);
        }
        for (int32 Bps:D.DonorLossBps) AddMessage(Parent,TEXT("Donor completeness will decrease by ")+Percent(Bps)+TEXT("."),17,Warning);
        if (D.RequestedLossBps>0) AddMessage(Parent,TEXT("Irreversible loss requested: ")+Percent(D.RequestedLossBps),17,Warning);
        if (!D.Offer.Warning.IsEmpty()) AddMessage(Parent,D.Offer.Warning,17,Warning);
        if (D.bInBattle) AddMessage(Parent,TEXT("The battle must still be settled and the current body compatible at confirmation."),16,Quiet);
    }
    for (int32 I=Confirm?0:S.RoleOffset;I<D.Roles.Num() && (Confirm || I-S.RoleOffset<RowsPerPage);++I)
    {
        const auto& Role=D.Roles[I];
        AddMessage(Parent,RoleTitle(Role,I)+TEXT("  ·  ")+Quantity(Role.Selected.Num())+TEXT(" selected"),17,Gold);
        for (int32 J=0;J<Role.Selected.Num();++J)
        {
            bool Named=false; const auto Name=Candidate(Role,Role.Selected[J],Named);
            AddMessage(Parent,Quantity(J+1)+TEXT(". ")+Name,16,Named?Quiet:Warning);
            Clear&=Named;
        }
        if (!Confirm) Action(TEXT("CHOOSE INPUTS"),TEXT("role/")+LexToString(I));
    }
    if (!Confirm) Paging(S.RoleOffset,D.Roles.Num());
    if (!Clear) AddMessage(Parent,TEXT("A required name is missing. Restore the matching content before confirming."),16,Warning);
    if (!Confirm)
    {
        AddMessage(Parent,Reason(D.Status),17,D.Status==EStatus::Ready?Good:Warning);
        if (D.Status==EStatus::Ready && Clear) Action(TEXT("REVIEW THIS CHANGE"),TEXT("review"));
        if (D.Status!=EStatus::AlreadyApplied) Action(TEXT("RECHECK"),TEXT("refresh"));
    }
    else if (Clear && D.Status==EStatus::Ready)
    {
        Action(TEXT("APPLY TO THIS MANIFESTATION"),TEXT("apply"));
        Action(TEXT("CANCEL"),TEXT("back"));
    }
    return true;
}

void UOGGate12NativeRulerWidget::HandleDirectedDevelopment(const FString& Action,UOGGate12RulerSessionSubsystem& Session)
{
    using namespace OGExperienceSheet;
    auto* GI=GetGameInstance(); auto* Core=GI?GI->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
    auto* Store=Core?Core->GetWorldStore():nullptr;
    auto* Library=UOGDefinitionLibrary::Get();
    const auto Owner=DevelopmentContextRulerId; const auto Subject=DevelopmentContextManifestationId;
    const auto Identity=DevelopmentContextIdentityId;
    const auto Fail=[&](const FString& Reason)
    {
        DirectedDevelopment.Reset(); DevelopmentFeedback=Reason; bDevelopmentFeedbackError=true;
    };
    if (CharacterSection!=3 || !Core || !Core->IsCoreReady() || !Store || !Store->IsOpen() || !Library ||
        !Session.IsBoundToStoredRuler() || Session.CurrentDestination!=EOGRulerPrimaryDestination::Characters ||
        Session.BoundRulerId!=Owner || Session.SelectedManifestationId!=Subject || Session.SelectedIdentityId!=Identity)
    { Fail(TEXT("Select the original Manifestation again before directing its development.")); return; }
    auto Held=DirectedDevelopment;
    if (!Held && Action!=TEXT("development/earned/open")) return;
    const int64 Tick=Core->GetCanonicalWorldTick();
    const bool Opening=Action==TEXT("development/earned/open");
    FString Error;
    if (Opening)
    {
        if (Held || PendingDevelopmentRequestId.IsValid()) return;
        Held=MakeShared<FOGDirectedDevelopmentSheet>();
        Held->Owner=Owner; Held->Subject=Subject; Held->Identity=Identity;
        Held->SessionStore=Store; Held->LibraryRevision=Library->GetRevision();
        ExpandedDevelopmentOption={}; DevelopmentSearchEditor=nullptr;
        DirectedDevelopment=Held;
    }
    auto& S=*Held;
    const FString Op=Action==TEXT("development/earned/back")?FString(TEXT("back")):S.Displayed.FindRef(Action);
    if (Op==TEXT("back"))
    {
        if (S.Page==EPage::Paths) DirectedDevelopment.Reset();
        else S.Dismiss();
        return;
    }
    if (!Opening && Op.IsEmpty()) return;
    const auto Invalid=[&]()
    { Fail(TEXT("The character, chosen inputs or experience changed. Reopen the choice to review it again.")); };
    if (!S.Bound(Core,Session)) { Invalid(); return; }
    S.Displayed.Reset();
    if (S.Page==EPage::Confirm && Op==TEXT("apply") &&
        !S.Draft.Witness.IsEmpty() && S.Draft.Status==EStatus::Ready)
    {
        // Retire this control before the clock pump can synchronously redraw
        // the roster. The only writer is the canonical strategic command.
        FOGWorldStrategicCommand Command;
        Command.Action=EOGWorldStrategicAction::CharacterAdvancement;
        Command.Operation=TEXT("reviewed_advancement"); Command.RequestId=S.Draft.Request.RequestId;
        Command.SubjectId=Subject; Command.DefinitionId=S.Draft.Request.DefinitionId;
        Command.PayloadJson=FOGDirectedAdvancement::CommandPayload(S.Draft);
        DirectedDevelopment.Reset();
        FOGWorldStrategicCommandResult Result;
        if (!Command.PayloadJson.IsEmpty() && Core->ExecuteWorldStrategicCommand(Command,Result,Error))
        {
            if (!IsValid(Core) || !IsValid(&Session) || Core->GetWorldStore()!=Store ||
                !Session.IsBoundToStoredRuler() || Session.BoundRulerId!=Owner) return;
            const bool Proven=Result.EntityId==Subject &&
                FOGDirectedAdvancement::ReadOutcome(*Store,S.Draft,Result.ReceiptId,Core->GetCanonicalWorldTick(),Error);
            FString Refresh;
            if (!Session.RefreshCanonicalProjections(Refresh))
                DevelopmentRefreshWarning=TEXT("Refresh the character to see the latest saved changes.");
            if (Proven)
            {
                DevelopmentFeedback=S.Draft.Offer.Title+TEXT(" saved. ")+S.Draft.Offer.Outcome;
                for (const auto& Cost:S.Draft.Costs)
                    DevelopmentFeedback+=TEXT(" Spent ")+Quantity(Cost.Required)+TEXT(" ")+Label(TEXT("resource"),Cost.ResourceId)+TEXT(".");
            }
            else
                Fail(TEXT("The command was accepted, but its outcome could not be verified. Check this character's record before doing anything else."));
        }
        else if (IsValid(Core) && Core->GetWorldStore()==Store)
            Fail(TEXT("Development could not be applied. Check the current form, resources and any active encounter before reviewing again."));
        return;
    }
    FOGCanonicalReadStamp Before,After;
    if (!Store->TryGetCanonicalReadStamp(Before)) { Invalid(); return; }
    const auto Same=[&]()
    {
        return DirectedDevelopment==Held && IsValid(&Session) && IsValid(Core) && S.Bound(Core,Session) &&
            Core->GetCanonicalWorldTick()==Tick && Store->TryGetCanonicalReadStamp(After) && Before==After;
    };
    if (Opening)
    {
        if (!FOGDirectedAdvancement::ListOffers(*Store,Owner,Subject,Tick,S.Paths,Error) || !Same() || S.Paths.IsEmpty()) Invalid();
        return;
    }
    if (Op==TEXT("next") || Op==TEXT("previous"))
    {
        const auto Move=[&](int32& Offset,int32 Count)
        {
            if (Op==TEXT("next") && Count-Offset>RowsPerPage) Offset+=RowsPerPage;
            else if (Op==TEXT("previous")) Offset=FMath::Max(0,Offset-RowsPerPage);
        };
        if (S.Page==EPage::Paths) Move(S.PathOffset,S.Paths.Num());
        else if (S.Page==EPage::Sources && S.Paths.IsValidIndex(S.Path)) Move(S.TypeOffset,S.Paths[S.Path].SourceTypes.Num());
        else if (S.Page==EPage::Choices) Move(S.RoleOffset,S.Draft.Roles.Num());
        else if (S.Page==EPage::Inputs && S.Draft.Roles.IsValidIndex(S.Role))
            Move(S.InputOffset,S.Draft.Roles[S.Role].Candidates.Num());
        return;
    }
    int32 Index=INDEX_NONE;
    const auto ReadPage=[&]()
    {
        if (!S.Paths.IsValidIndex(S.Path) || !FOGDirectedAdvancement::ReadExperiencePage(*Store,Owner,Subject,
            S.Paths[S.Path].Id,S.Type,Tick,S.Before,RowsPerPage,S.History,S.Next,Error) || !Same()) { Invalid(); return; }
        S.Page=EPage::History;
    };
    if (S.Page==EPage::Paths && ParseRow(Op,TEXT("path/"),Index) && S.Paths.IsValidIndex(Index))
    {
        S.Path=Index; S.TypeOffset=0; S.Before={}; S.Next={}; S.Back.Reset();
        if (S.Paths[Index].SourceTypes.Num()==1) { S.Type=S.Paths[Index].SourceTypes[0]; ReadPage(); }
        else S.Page=EPage::Sources;
        return;
    }
    if (!S.Paths.IsValidIndex(S.Path)) { Invalid(); return; }
    if (S.Page==EPage::Sources && ParseRow(Op,TEXT("type/"),Index) && S.Paths[S.Path].SourceTypes.IsValidIndex(Index))
    {
        S.Type=S.Paths[S.Path].SourceTypes[Index]; S.Before={}; S.Next={}; S.Back.Reset(); ReadPage(); return;
    }
    if (S.Page==EPage::History)
    {
        if (Op==TEXT("older") && S.Next.EventId.IsValid()) { S.Back.Add(S.Before); S.Before=S.Next; ReadPage(); return; }
        if (Op==TEXT("newer") && !S.Back.IsEmpty()) { S.Before=S.Back.Pop(); ReadPage(); return; }
        if (Op==TEXT("latest")) { S.Back.Reset(); S.Before={}; ReadPage(); return; }
        if (!ParseRow(Op,TEXT("experience/"),Index) || !S.History.IsValidIndex(Index)) { Invalid(); return; }
        S.RoleOffset=0; S.Role=INDEX_NONE; S.InputOffset=0; S.Draft={};
        auto& Request=S.Draft.Request;
        Request.ActorId=Owner; Request.SubjectId=Subject; Request.SourceEventId=S.History[Index].Event;
        Request.RequestId=FOGEntityId::NewId(); Request.DefinitionId=S.Paths[S.Path].Id;
        S.Page=EPage::Choices;
    }
    else if (S.Page==EPage::Choices && ParseRow(Op,TEXT("role/"),Index) && S.Draft.Roles.IsValidIndex(Index))
    { S.Role=Index; S.InputOffset=0; S.Page=EPage::Inputs; return; }
    else if (S.Page==EPage::Inputs && S.Draft.Roles.IsValidIndex(S.Role))
    {
        auto& Request=S.Draft.Request;
        const auto& Role=S.Draft.Roles[S.Role];
        if (Op==TEXT("remove") && !Role.Selected.IsEmpty())
        {
            if (Role.Kind==EKind::Constituent) Request.Selections.Remove(Role.Slot);
            else if (auto* Group=Request.SkillInputSequences.Find(Role.Slot); Group && !Group->IsEmpty()) Group->Pop();
            else { Invalid(); return; }
        }
        else if (ParseRow(Op,TEXT("choose/"),Index) && Role.Candidates.IsValidIndex(Index))
        {
            const auto& Chosen=Role.Candidates[Index];
            if (Role.Kind==EKind::Constituent) Request.Selections.Add(Role.Slot,Chosen.Constituent);
            else Request.SkillInputSequences.FindOrAdd(Role.Slot).Add(Chosen.Id);
        }
        else { Invalid(); return; }
    }
    else if (S.Page!=EPage::Choices || (Op!=TEXT("refresh") && Op!=TEXT("review")))
    { Invalid(); return; }

    FOGDirectedReview Current;
    if (!FOGDirectedAdvancement::Review(*Store,Core->GetOptionalPackageHost(),S.Draft.Request,Tick,Current,Error) ||
        !Same() || Current.Offer.Id!=S.Paths[S.Path].Id || Current.Experience.Type!=S.Type)
    { Invalid(); return; }
    if (Current.Status==EStatus::AlreadyApplied || !Current.Roles.IsValidIndex(S.Role)) S.Page=EPage::Choices;
    if (Op==TEXT("review"))
    {
        if (Current.Status==EStatus::Ready && !Current.Witness.IsEmpty() && Current.Witness==S.Draft.Witness)
            S.Page=EPage::Confirm;
        else
        {
            DevelopmentFeedback=TEXT("The review changed. Check the latest requirements and costs.");
            bDevelopmentFeedbackError=true;
        }
    }
    S.Draft=MoveTemp(Current);
}
