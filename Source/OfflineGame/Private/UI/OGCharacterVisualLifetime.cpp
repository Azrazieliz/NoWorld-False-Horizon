#include "UI/OGGate12NativeRulerWidget.h"

#include "Characters/OGCharacterAppearanceComponent.h"
#include "Content/OGDefinitionLibrary.h"
#include "Engine/GameInstance.h"
#include "Persistence/OGWorldStore.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "Runtime/OGGate12RulerSessionSubsystem.h"

struct UOGGate12NativeRulerWidget::FVisualStamp
{
    const IOGWorldStore* Store=nullptr;
    FOGCanonicalReadStamp Read;
    int64 Tick=-1;
};

bool UOGGate12NativeRulerWidget::FPresentedCharacter::Check(UOGGameCoreSubsystem* Core)
{
    auto* Store=IsValid(Core) && Core->IsCoreReady()?Core->GetWorldStore():nullptr;
    if (!Store || !Store->IsOpen() || Store->IsWriteTransactionActive()) return false;
    const auto Tick=Core->GetCanonicalWorldTick();
    FOGCanonicalReadStamp Read;
    const bool bStamped=Store->TryGetCanonicalReadStamp(Read);
    if (bStamped && LastCheck && LastCheck->Store==Store && LastCheck->Tick==Tick && LastCheck->Read==Read)
        return true;
    LastCheck.Reset();
    if (!UOGCharacterAppearanceComponent::IsCurrentVisualCopy(Core,Ruler,Identity,Version,Copy,&ContractOwner) ||
        !IsValid(Core) || Core->GetWorldStore()!=Store || Tick!=Core->GetCanonicalWorldTick()) return false;
    if (bStamped)
    {
        FOGCanonicalReadStamp After;
        if (!Store->TryGetCanonicalReadStamp(After) || After!=Read) return false;
        LastCheck=MakeShared<FVisualStamp>();
        LastCheck->Store=Store; LastCheck->Tick=Tick; LastCheck->Read=Read;
    }
    return true;
}

void UOGGate12NativeRulerWidget::CheckCharacterVisuals(const UOGGate12RulerSessionSubsystem* Session)
{
    if (bRefreshCharacterPrivacy)
    {
        bRefreshCharacterPrivacy=false;
        if (Session && Session->IsBoundToStoredRuler()) BuildCurrentPage();
        return;
    }
    if (!MainVisual.Copy.IsValid() && !FrozenVisual.Copy.IsValid() && RosterVisuals.IsEmpty()) return;
    // Ruler/copy switches invalidate immediately. Never do a full roster or
    // canonical scan on every Slate frame. The stage separately fences each
    // live capture against its body generation and privacy state.
    const bool bBound=Session && Session->IsBoundToStoredRuler();
    const auto Selected=[&](const FPresentedCharacter& Visual)
    {
        if (!Visual.Copy.IsValid()) return true;
        if (!bBound || Session->BoundRulerId!=Visual.Ruler) return false;
        if (Visual.Surface==TEXT("Lobby"))
            return Session->CurrentDestination==EOGRulerPrimaryDestination::Home && Session->SelectedManifestationId==Visual.Copy;
        if (Visual.Surface==TEXT("Inspection") || Visual.Surface==TEXT("Roster"))
            return Session->CurrentDestination==EOGRulerPrimaryDestination::Characters;
        return Visual.Surface==TEXT("Acquisition") && Session->CurrentDestination==EOGRulerPrimaryDestination::Gacha;
    };
    if (!Selected(FrozenVisual)) ReleaseFrozenSceneArtwork();
    if (!Selected(MainVisual) || (!RosterVisuals.IsEmpty() && !Selected(RosterVisuals[0]))) ReleasePreviewStage();
    if (!bBound) return;
    const double Now=FPlatformTime::Seconds();
    if (Now<RecheckCharacterVisualsAt) return;
    RecheckCharacterVisualsAt=Now+0.25;
    auto* Core=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
    FString Error;
    if ((FrozenVisual.Copy.IsValid() && !FrozenVisual.Check(Core)) ||
        (FrozenSceneArtworkLease && !FrozenSceneArtworkLease->ValidateResidency(Error))) ReleaseFrozenSceneArtwork();
    if ((MainVisual.Copy.IsValid() && !MainVisual.Check(Core)) ||
        (DetailArtworkLease && !DetailArtworkLease->ValidateResidency(Error)))
    { ReleasePreviewStage(); return; }
    for (auto& Card:RosterVisuals) if (!Card.Check(Core))
    { ReleaseRosterPreviewStages(); return; }
    for (const auto& Lease:RosterArtworkLeases) if (!Lease || !Lease->ValidateResidency(Error))
    { ReleaseRosterPreviewStages(); return; }
}
