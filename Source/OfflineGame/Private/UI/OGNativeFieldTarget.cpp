#include "World/OGStartingRegionPresentation.h"
#include "Engine/Canvas.h"
#include "GameFramework/PlayerController.h"
#include "UI/OGNativeBattleWidget.h"
#include "UI/OGNativeTargetPanel.h"
#include "UI/OGNativeTargetObservation.h"
#include "UI/OGNativeWorldField.h"
#include "World/OGWorldModeInterfaces.h"

bool AOGWorldPresentationHud::HasTargetInspection() const
{
    return IsValid(TargetInspection) && TargetInspection->IsInViewport() && TargetInspection->IsVisible();
}

bool AOGWorldPresentationHud::ShowTargetInspection(AOGWorldPrototypeCharacter& Character,
    const FOGEntityId& BattleId,const FOGEntityId& SubjectId,int32 EffectIndex)
{
    if (!PlayerOwner || !PlayerOwner->IsLocalController() || PlayerOwner->GetPawn()!=&Character ||
        !PlayerOwner->GetLocalPlayer() || FoundationSurface!=TEXT("world") || TargetInspection ||
        !SubjectId.IsValid() || Character.IsFoundationSettingsOpen() || Character.IsFoundationPauseMenuOpen() ||
        bDiagnosticMenuOpen || bInteractionMenuOpen || bTerminalTransitionBusy || HasPlayerHistory() ||
        BattleId.IsValid()!=Character.HasNativeOwnedLuminousEncounter() ||
        (BattleId.IsValid() && EffectIndex!=INDEX_NONE)) return false;
    auto* Panel=CreateWidget<UOGNativeTargetPanel>(PlayerOwner,UOGNativeTargetPanel::StaticClass());
    if (!Panel) return false;
    TargetInspection=Panel;
    Panel->AddToViewport(215);
    if (!HasTargetInspection() || !Panel->Open(Character,BattleId,SubjectId,EffectIndex))
    { DismissTargetInspection(Panel,false); return false; }
    bTargetMouseBefore=PlayerOwner->bShowMouseCursor;
    bTargetOwnsInput=true;
    PressedWorldControls.Reset();
    Character.RefreshFoundationInputState();
    if (NativeBattleWidget && NativeBattleWidget->IsInViewport())
        NativeBattleWidget->SetVisibility(ESlateVisibility::Collapsed);
    SynchronizeUrgentReportOverlay(false);
    FInputModeGameAndUI Mode;
    Mode.SetWidgetToFocus(Panel->TakeWidget()).SetHideCursorDuringCapture(false);
    PlayerOwner->SetInputMode(Mode);
    PlayerOwner->bShowMouseCursor=true;
    Panel->SetUserFocus(PlayerOwner);
    return true;
}

bool AOGWorldPresentationHud::SynchronizeTargetInspection(AOGWorldPrototypeCharacter* Character)
{
    if (!TargetInspection) return false;
    if (HasTargetInspection() && FoundationSurface==TEXT("world") && IsValid(Character) &&
        !Character->IsFoundationSettingsOpen() && !Character->IsFoundationPauseMenuOpen() &&
        !bDiagnosticMenuOpen && !bInteractionMenuOpen && !bTerminalTransitionBusy && !HasPlayerHistory() &&
        TargetInspection->Synchronize(*Character))
    {
        SynchronizeMobileSettingsOverlay(Character,false);
        SynchronizeUrgentReportOverlay(false);
        return true;
    }
    DismissTargetInspection();
    return false;
}

void AOGWorldPresentationHud::DismissTargetInspection(UOGNativeTargetPanel* Expected,bool bRestoreFocus)
{
    if (!TargetInspection || (Expected && Expected!=TargetInspection.Get())) return;
    auto* Old=TargetInspection.Get();
    TargetInspection=nullptr;
    if (IsValid(Old)) Old->RemoveFromParent();
    if (!bTargetOwnsInput) return;
    bTargetOwnsInput=false;
    if (!PlayerOwner) return;
    PlayerOwner->bShowMouseCursor=bTargetMouseBefore;
    if (!bRestoreFocus || FoundationSurface!=TEXT("world") || bInteractionMenuOpen || HasPlayerHistory()) return;
    auto* Character=Cast<AOGWorldPrototypeCharacter>(PlayerOwner->GetPawn());
    if (!Character) return;
    Character->RefreshFoundationInputState();
    if (Character->IsFoundationSettingsOpen() || Character->IsFoundationPauseMenuOpen()) return;
    if (Character->HasNativeOwnedLuminousEncounter() && NativeBattleWidget &&
        NativeBattleWidget->IsInViewport() && NativeBattleWidget->IsForCharacter(Character))
    {
        NativeBattleWidget->RefreshBattle();
        if (NativeBattleWidget->IsVisible())
        {
            FInputModeGameAndUI Mode;
            Mode.SetWidgetToFocus(NativeBattleWidget->TakeWidget()).SetHideCursorDuringCapture(false);
            PlayerOwner->SetInputMode(Mode);
            NativeBattleWidget->SetUserFocus(PlayerOwner);
            return;
        }
    }
    PlayerOwner->SetInputMode(FInputModeGameOnly());
}

void AOGWorldPresentationHud::DrawFieldTarget(AOGWorldPrototypeCharacter& Character,
    const FOGNativeWorldField& Field,FLinearColor Surface,FLinearColor Ink,FLinearColor Subtle)
{
    auto* Locked=Character.GetHardLockedTarget();
    if (!IsValid(Locked) || Locked->IsHidden() || !PlayerOwner || Locked->GetWorld()!=GetWorld())
    { SecondaryPageActor.Reset(); SecondaryPageSubject={}; SecondaryPage=0; return; }
    const float U=Field.Unit;
    const FVector Point=Locked->GetClass()->ImplementsInterface(UOGWorldTargetable::StaticClass())
        ?IOGWorldTargetable::Execute_GetTargetPoint(Locked,&Character):Locked->GetActorLocation();
    if (!IsValid(Locked) || Locked!=Character.GetHardLockedTarget() || Locked->IsHidden()) return;
    FVector2D At;
    if (!Point.ContainsNaN() && PlayerOwner->ProjectWorldLocationToScreen(Point,At,true) &&
        !At.ContainsNaN() && At.X>Field.Left && At.X<Field.Right && At.Y>Field.Top && At.Y<Field.Bottom)
    {
        const float Size=12.f*U,Stroke=FMath::Max(1.f,U*1.25f);
        for (const int32 Sign:{-1,1})
        {
            DrawLine(At.X+Size*.42f*Sign,At.Y,At.X+Size*Sign,At.Y,Ink,Stroke);
            DrawLine(At.X,At.Y+Size*.42f*Sign,At.X,At.Y+Size*Sign,Ink,Stroke);
        }
    }
    PresentedTargetActor=Locked;
    PresentedTargetRevision=Character.TargetObservationRevisionForHud();
    const auto& Principal=Character.GetTargetHudProjectionForHud();
    const auto* View=Character.ObservedTargetForHud({},Principal.TargetEntityId);
    if (View!=&Principal) View=nullptr;
    if (View) PresentedTargetEntity=View->TargetEntityId;
    if (SecondaryPageActor.Get()!=Locked || SecondaryPageSubject!=PresentedTargetEntity)
    { SecondaryPageActor=Locked; SecondaryPageSubject=PresentedTargetEntity; SecondaryPage=0; }
    const float Gap=Field.MenuGap;
    const float L=Field.Left+Field.MapSize+Gap;
    const float R=Field.Right-FMath::Max(2.f*Field.MenuWidth+Gap,Field.PartyWidth+Field.PartyHeight+Gap)-Gap;
    const float W=FMath::Min(348.f*U,R-L),H=Field.MenuHeight;
    const float X=FMath::Clamp(Field.Left+(Field.Width-W)*.5f,L,R-W),Y=Field.Top;
    const float Aim=65.f*U,TitleW=W-Aim-Gap;
    const FLinearColor Gold(.80f,.67f,.42f,1.f);
    Surface.A=FMath::Max(.87f,Surface.A);
    DrawGamePanel(Surface,X,Y,TitleW,H);
    if (View)
    {
        DrawGameText(TEXT("Target · HP ")+FOGUiNumberFormatter::CombatHpText(View->HpDisplay),
            X+7.f*U,Y+5.f*U,17.f*U,Ink,TitleW-14.f*U);
        const int32 Count=View->StatusEffects.Num();
        DrawGameText(Count?FString::Printf(TEXT("Inspect · %d effects"),Count):TEXT("Inspect"),
            X+7.f*U,Y+27.f*U,14.f*U,Gold,TitleW-14.f*U);
        AddFoundationHitBox({X,Y},{TitleW,H},TEXT("OG.Observe.Main"),true,111);
    }
    else DrawGameText(TEXT("Target locked"),X+7.f*U,Y+16.f*U,17.f*U,Ink,TitleW-14.f*U);
    DrawGameButton(Character.IsManualAimEnabled()?TEXT("Aiming"):TEXT("Aim"),TEXT("OG.World.Aim"),
        X+TitleW+Gap,Y,Aim,H,Character.IsManualAimEnabled(),true,108);

    // Keep at most a compact row in play. The title opens every observed
    // effect in pages, including those outside the visible chip row.
    const int32 Capacity=FMath::Max(1,FMath::FloorToInt((W+Gap)/(96.f*U)));
    float RowY=Y+H+Gap;
    if (View && !View->StatusEffects.IsEmpty())
    {
        const int32 Show=FMath::Min(Capacity,View->StatusEffects.Num());
        const float Cell=FMath::Min(120.f*U,(W-(Show-1)*Gap)/Show);
        for (int32 I=0;I<Show;++I)
        {
            const auto& Effect=View->StatusEffects[I];
            const FString Duration=FOGNativeTargetObservation::Timing(Effect);
            if (Duration.IsEmpty()) continue;
            const float Pos=X+I*(Cell+Gap);
            DrawGamePanel(Surface,Pos,RowY,Cell,H);
            DrawGameIcon(TEXT("effect"),Pos+4.f*U,RowY+15.f*U,19.f*U,Gold);
            DrawGameText(Duration,Pos+26.f*U,RowY+17.f*U,15.f*U,Ink,Cell-31.f*U);
            if (!Effect.bTapForDetails) continue;
            const int32 Slot=PresentedStatusIndices.Add(I);
            AddFoundationHitBox({Pos,RowY},{Cell,H},
                FName(*FString::Printf(TEXT("OG.Observe.Effect.%d"),Slot)),true,112);
        }
        RowY+=H+Gap;
    }

    const auto* Additional=Character.ObservedSecondariesForHud({});
    if (!Additional || Additional->IsEmpty()) { SecondaryPage=0; return; }
    const int32 Slots=FMath::Max(1,Capacity-(Additional->Num()>Capacity?1:0));
    SecondaryPageCount=FMath::DivideAndRoundUp(Additional->Num(),Slots);
    SecondaryPage=FMath::Clamp(SecondaryPage,0,SecondaryPageCount-1);
    const int32 Offset=SecondaryPage*Slots;
    const int32 Cells=FMath::Min(Slots,Additional->Num()-Offset);
    const float Width=(W-(SecondaryPageCount>1?60.f*U+Gap:0)-(Cells-1)*Gap)/Cells;
    for (int32 I=0;I<Cells;++I)
    {
        const auto& Other=(*Additional)[Offset+I];
        if (!Other.TargetEntityId.IsValid() || Other.TargetEntityId==PresentedTargetEntity ||
            Character.ObservedTargetForHud({},Other.TargetEntityId)!=&Other) continue;
        const float Pos=X+I*(Width+Gap);
        DrawGamePanel(Surface,Pos,RowY,Width,H);
        DrawGameText(FString::Printf(TEXT("Target %d"),Offset+I+2),
            Pos+6.f*U,RowY+6.f*U,14.f*U,Subtle,Width-12.f*U);
        DrawGameText(TEXT("HP ")+FOGUiNumberFormatter::CombatHpText(Other.HpDisplay),
            Pos+6.f*U,RowY+25.f*U,16.f*U,Ink,Width-12.f*U);
        const int32 Slot=PresentedSecondaryTargets.Add(Other.TargetEntityId);
        AddFoundationHitBox({Pos,RowY},{Width,H},
            FName(*FString::Printf(TEXT("OG.Observe.Other.%d"),Slot)),true,111);
    }
    if (SecondaryPageCount>1)
        DrawGameButton(SecondaryPage+1<SecondaryPageCount?TEXT("Next"):TEXT("First"),
            TEXT("OG.Observe.More"),X+W-60.f*U,RowY,60.f*U,H,false,true,111);
}

void AOGWorldPresentationHud::InspectFieldTarget(AOGWorldPrototypeCharacter& Character,FName Action)
{
    if (PresentedFieldPawn.Get()!=&Character || !PresentedTargetActor.IsValid() ||
        PresentedTargetActor.Get()!=Character.GetHardLockedTarget() ||
        PresentedTargetRevision!=Character.TargetObservationRevisionForHud() ||
        !Character.IsFoundationWorldInputAllowed()) return;
    if (Action==TEXT("OG.Observe.More"))
    {
        SecondaryPage=(SecondaryPage+1)%FMath::Max(1,SecondaryPageCount);
        return;
    }
    const FString Name=Action.ToString();
    const FString EffectPrefix(TEXT("OG.Observe.Effect.")),OtherPrefix(TEXT("OG.Observe.Other."));
    int32 Index=INDEX_NONE,Shown=INDEX_NONE;
    FOGEntityId Subject=PresentedTargetEntity;
    if (Name.StartsWith(EffectPrefix))
    {
        if (!LexTryParseString(Index,*Name.Mid(EffectPrefix.Len())) || !PresentedStatusIndices.IsValidIndex(Index)) return;
        Shown=PresentedStatusIndices[Index];
    }
    else if (Name.StartsWith(OtherPrefix))
    {
        if (!LexTryParseString(Index,*Name.Mid(OtherPrefix.Len())) || !PresentedSecondaryTargets.IsValidIndex(Index)) return;
        Subject=PresentedSecondaryTargets[Index];
    }
    else if (Action!=TEXT("OG.Observe.Main")) return;
    if (Subject.IsValid()) ShowTargetInspection(Character,{},Subject,Shown);
}
