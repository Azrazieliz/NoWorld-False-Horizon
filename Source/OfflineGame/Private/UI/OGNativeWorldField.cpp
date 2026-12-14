#include "UI/OGNativeWorldField.h"
#include "World/OGStartingRegionPresentation.h"
#include "Combat/OGDiagnosticCombatComponent.h"
#include "Engine/Canvas.h"
#include "Engine/GameInstance.h"
#include "GameFramework/PlayerController.h"
#include "Narrative/OGNarrativeSessionSubsystem.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "Runtime/OGGate12RulerSessionSubsystem.h"
#include "UI/OGGate12NativeRulerWidget.h"
#include "UI/OGMobileSettingsOverlay.h"

FOGNativeWorldField::FOGNativeWorldField(const UOGMobileSettingsOverlay* Overlay,float ClipX,float ClipY)
{
    const FVector2D View(FMath::Max(1.f,ClipX),FMath::Max(1.f,ClipY));
    FVector2D Low,High;
    bMeasured=Overlay && Overlay->ReadSafeCanvas(View,Low,High);
    if (!bMeasured)
    {
        // First frame / orientation change. The fallback is deliberately inset,
        // never guessed from a particular Android notch or navigation mode.
        Low=View*FVector2D(.055,.058);
        High=View-Low;
    }
    SafeLow=Low/View; SafeHigh=High/View;
    Unit=static_cast<float>(FMath::Min(High.X-Low.X,High.Y-Low.Y))/560.f;
    Left=static_cast<float>(Low.X)+10.f*Unit;
    Top=static_cast<float>(Low.Y)+9.f*Unit;
    Right=static_cast<float>(High.X)-10.f*Unit;
    Bottom=static_cast<float>(High.Y)-11.f*Unit;
    Width=Right-Left; Height=Bottom-Top;
    MenuWidth=81.f*Unit; MenuHeight=52.f*Unit; MenuGap=6.f*Unit;
    MenuLeft=Right-2.f*MenuWidth-MenuGap;
    MapSize=110.f*Unit;
    PartyWidth=142.f*Unit;
    PartyHeight=54.f*Unit;
}

FOGNativeWorldActions::FOGNativeWorldActions(const FOGNativeWorldField& Field,
    const AOGWorldPrototypeCharacter& Character)
{
    bLeft=Character.GetLeftHandedControls();
    bFirst=Character.HasSkillSlotForHud(0);
    bSecond=Character.HasSkillSlotForHud(1);
    bUltimate=Character.HasUltimateForHud();
    Rows=(bFirst || bSecond || bUltimate)?3:2;
    const float U=Field.Unit, Gap=Field.MenuGap;
    const float Reach=Field.Width*.49f;
    // Keep an empty lane for context + transient feedback even when neither
    // is visible. Entering a contact must not move Sprint under a held thumb.
    const float Clearance=(bLeft?241.f:180.f)*U;
    const float Available=Field.Height-Clearance-Field.MenuHeight-2.f*Gap-30.f*U;
    const float Limit=FMath::Min((Reach-2.f*Gap)/3.f,
        (FMath::Min(Available,Field.Height*.46f)-(Rows-1)*Gap)/Rows);
    ButtonSize=FMath::Clamp(66.f*U*Character.GetTouchControlScale(),49.f*U,Limit);
    Pitch=ButtonSize+Gap;
    const float W=3.f*Pitch-Gap,H=Rows*Pitch-Gap;
    const float InsetX=FMath::Clamp(10.f*U+Field.Width*Character.GetActionClusterHorizontalOffset(),
        0.f,FMath::Max(0.f,Reach-W));
    const float InsetY=FMath::Clamp(17.f*U+Field.Height*Character.GetActionClusterVerticalOffset(),
        0.f,FMath::Max(0.f,Available-H));
    Edge=bLeft?Field.Left+InsetX:Field.Right-InsetX;
    Bottom=Field.Bottom-InsetY;
    PromptW=FMath::Min(Reach,346.f*U);
    const float PromptInset=FMath::Min(InsetX,Reach-PromptW);
    PromptX=bLeft?Field.Left+PromptInset:Field.Right-PromptInset-PromptW;
    PromptY=Bottom-H-Gap-Field.MenuHeight;
}

FVector2D FOGNativeWorldActions::Center(int32 Column,int32 Row) const
{
    return {Edge+(bLeft?1.f:-1.f)*(ButtonSize*.5f+Column*Pitch),
        Bottom-ButtonSize*.5f-FMath::Min(Row,Rows-1)*Pitch};
}

namespace
{
bool CanBrowseField(AOGWorldPrototypeCharacter& Character)
{
    if (Character.HasNativeOwnedLuminousEncounter()) return false;
    const auto* GI=Character.GetGameInstance();
    const auto* Core=GI?GI->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
    if (!Core || !Core->IsCoreReady() || Core->IsNativeTurnInspectionPaused()) return false;
    const auto* Diagnostic=Character.FindComponentByClass<UOGDiagnosticCombatComponent>();
    return !Diagnostic || !Diagnostic->IsInTurn();
}
}

void AOGWorldPresentationHud::DrawFieldMenu(AOGWorldPrototypeCharacter& Character,
    const FOGNativeWorldField& Field,FLinearColor Surface,FLinearColor Ink,FLinearColor Subtle)
{
    const bool bPaused=Character.IsFoundationPauseMenuOpen();
    const bool bCanBrowse=CanBrowseField(Character) && !bTerminalTransitionBusy &&
        !bDiagnosticMenuOpen && !bInteractionMenuOpen && !HasPlayerHistory();
    PresentedFieldPawn=&Character;
    bPresentedFromPause=bPaused;
    const float U=Field.Unit;
    if (!bPaused)
    {
        // Keep the playfield clear. Journal, profile, privacy and system controls
        // live inside Pause; there is never a tracked-objective banner in World.
        DrawGameButton(TEXT("Ruler"),TEXT("OG.Field.Ruler"),Field.MenuLeft,Field.Top,
            Field.MenuWidth,Field.MenuHeight,false,bCanBrowse,100);
        DrawGameButton(TEXT("Pause"),TEXT("OG.Pause.Toggle"),Field.Right-Field.MenuWidth,
            Field.Top,Field.MenuWidth,Field.MenuHeight,false,true,100);
        return;
    }

    auto* GI=GetGameInstance();
    const auto* Session=GI?GI->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
    const auto* Narrative=GI?GI->GetSubsystem<UOGNarrativeSessionSubsystem>():nullptr;
    if (bCanBrowse && bGate12NativeRulerUMGEnabled && Narrative && !Narrative->HasOpenSubject() &&
        Session && Session->IsBoundToStoredRuler()) PresentedJournalOwner=Session->BoundRulerId;

    DrawRect(FLinearColor(.004f,.003f,.009f,.69f),0,0,Canvas->ClipX,Canvas->ClipY);
    const bool bWide=Field.IsWide();
    const float W=FMath::Min(Field.Width,(bWide?530.f:404.f)*U);
    const float Pad=18.f*U,Gap=9.f*U,RowH=58.f*U;
    const int32 Rows=bWide?3:5;
    const float H=Pad*2.f+74.f*U+Rows*RowH+(Rows-1)*Gap;
    const float X=Field.Left+(Field.Width-W)*.5f,Y=Field.Top+(Field.Height-H)*.5f;
    Surface.A=FMath::Max(Surface.A,.965f);
    DrawGamePanel(Surface,X,Y,W,H);
    DrawGameText(TEXT("Paused"),X+Pad,Y+Pad,30.f*U,Ink,W-2.f*Pad);
    const FString Description=!FieldMenuNotice.IsEmpty()?FieldMenuNotice:
        !bCanBrowse?TEXT("Finish the current encounter to browse."):
        !PresentedJournalOwner.IsValid()?TEXT("The journal needs an active Ruler."):
        TEXT("Resume to return to the World.");
    DrawGameText(Description,X+Pad,Y+Pad+36.f*U,17.f*U,Subtle,W-2.f*Pad);
    const float Start=Y+Pad+74.f*U;
    const float Full=W-Pad*2.f;
    DrawGameButton(TEXT("Resume"),TEXT("OG.Pause.Resume"),X+Pad,Start,Full,RowH,true,true,115);
    auto Choice=[&](int32 Index,const FString& Name,FName Action,bool bAvailable)
    {
        const float Cw=bWide?(Full-Gap)*.5f:Full;
        const float Cx=X+Pad+(bWide?Index%2:0)*(Cw+Gap);
        const float Cy=Start+(1+(bWide?Index/2:Index))*(RowH+Gap);
        DrawGameButton(Name,Action,Cx,Cy,Cw,RowH,false,bAvailable,115);
    };
    Choice(0,TEXT("Quest journal"),TEXT("OG.Pause.Journal"),PresentedJournalOwner.IsValid());
    Choice(1,TEXT("Ruler"),TEXT("OG.Pause.Ruler"),bCanBrowse);
    Choice(2,TEXT("Settings"),TEXT("OG.Pause.Settings"),true);
    Choice(3,Character.GetSfwPresentation()?TEXT("Privacy: on"):TEXT("Privacy: off"),TEXT("OG.Settings.SFW"),true);
}

void AOGWorldPresentationHud::OpenFieldMenuDestination(AOGWorldPrototypeCharacter& Character,
    bool bJournal,bool bFromPause)
{
    if (FoundationSurface!=TEXT("world") || PresentedFieldPawn.Get()!=&Character ||
        !PlayerOwner || PlayerOwner->GetPawn()!=&Character || bFromPause!=bPresentedFromPause ||
        Character.IsFoundationPauseMenuOpen()!=bFromPause || Character.IsFoundationSettingsOpen() ||
        bDiagnosticMenuOpen || bInteractionMenuOpen || bTerminalTransitionBusy || HasPlayerHistory() ||
        !CanBrowseField(Character) || (!bFromPause && !Character.IsFoundationWorldInputAllowed())) return;
    PresentedFieldPawn.Reset();
    FieldMenuNotice.Reset();
    auto* GI=GetGameInstance();
    auto* Session=GI?GI->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
    auto* Narrative=GI?GI->GetSubsystem<UOGNarrativeSessionSubsystem>():nullptr;
    FString Error;
    const auto Owner=PresentedJournalOwner;
    const auto Previous=Session?Session->CurrentDestination:EOGRulerPrimaryDestination::Home;
    auto SameSession=[&]()
    {
        return bFromPause && Owner.IsValid() && IsValid(Session) && Session->IsBoundToStoredRuler() &&
            Owner==Session->BoundRulerId && IsValid(Narrative) && !Narrative->HasOpenSubject();
    };
    auto Restore=[&]()
    {
        if (bJournal && IsValid(Session) && Session->BoundRulerId==Owner && Session->CurrentDestination!=Previous)
        { FString Ignore; Session->Navigate(Previous,Ignore); }
        if (FoundationSurface==TEXT("ruler")) SetFoundationSurface(TEXT("world"));
        if (FoundationSurface==TEXT("world") && IsValid(&Character) && PlayerOwner &&
            PlayerOwner->GetPawn()==&Character)
        {
            Character.SetFoundationPauseMenuOpen(true);
            FieldMenuNotice=bJournal?TEXT("Journal unavailable. Try again."):TEXT("Ruler unavailable. Try again.");
        }
    };
    // This is the ordinary Records destination and its existing journal. No second
    // quest query, private data projection, tracking command or new presentation mode.
    if (bJournal && (!SameSession() || !Session->Navigate(EOGRulerPrimaryDestination::Records,Error) ||
        !SameSession() || Session->CurrentDestination!=EOGRulerPrimaryDestination::Records))
    { Restore(); return; }
    if (!IsValid(&Character) || !PlayerOwner || PlayerOwner->GetPawn()!=&Character ||
        FoundationSurface!=TEXT("world") || !CanBrowseField(Character))
    {
        if (bJournal && IsValid(Session) && Session->BoundRulerId==Owner &&
            Session->CurrentDestination==EOGRulerPrimaryDestination::Records)
        { FString Ignore; Session->Navigate(Previous,Ignore); }
        return;
    }
    if (bFromPause) Character.SetFoundationPauseMenuOpen(false);
    if (Character.IsFoundationPauseMenuOpen()) { Restore(); return; }
    if (!bJournal && (!bGate12NativeRulerUMGEnabled || !Session || !Session->IsBoundToStoredRuler()))
    {
        // Preserve the existing first Ruler creation / restoration route.
        SetFoundationSurface(TEXT("ruler"));
        return;
    }
    if (!ShowNativeRulerSurface(Error)) { Restore(); return; }
    if (bJournal)
    {
        if (!SameSession() || Session->CurrentDestination!=EOGRulerPrimaryDestination::Records ||
            !IsValid(Gate12NativeRulerWidget) || !Gate12NativeRulerWidget->IsInViewport() ||
            Gate12NativeRulerWidget->HasAcquisitionOverlay()) { Restore(); return; }
        Gate12NativeRulerWidget->InvokeAction(TEXT("narrative/list"));
    }
}
