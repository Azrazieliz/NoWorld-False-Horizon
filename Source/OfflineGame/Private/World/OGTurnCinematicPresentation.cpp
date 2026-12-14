#include "World/OGStartingRegionPresentation.h"

#include "Combat/OGTurnContactActionComponent.h"
#include "Animation/OGSharedMotionControllerComponent.h"
#include "Camera/OGNativeCameraDirector.h"
#include "Runtime/OGNativePresentationSequence.h"
#include "GameFramework/PlayerController.h"
#include "Dom/JsonObject.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "Runtime/OGPlayerProfileSettings.h"
#include "Runtime/OGPresentationModeSubsystem.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

namespace
{
TSharedRef<FJsonObject> ReadPreferences(const FString& Json)
{
    TSharedPtr<FJsonObject> Parsed;
    if (FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json), Parsed) && Parsed)
        return Parsed.ToSharedRef();
    return MakeShared<FJsonObject>();
}

void ReadViewed(const FJsonObject& Root, TSet<FString>& Viewed)
{
    Viewed.Reset();
    const TArray<TSharedPtr<FJsonValue>>* Rows = nullptr;
    if (!Root.TryGetArrayField(TEXT("viewed_ultimate_cinematics"), Rows)) return;
    for (const auto& Row : *Rows)
    {
        FString Key;
        if (Row && Row->TryGetString(Key) && !Key.IsEmpty()) Viewed.Add(MoveTemp(Key));
    }
}
}

void AOGWorldPrototypeCharacter::ApplyCinematicPreferences(const FString& Json)
{
    const auto Root = ReadPreferences(Json);
    FString Policy;
    Root->TryGetStringField(TEXT("ultimate_cinematics"), Policy);
    if (Policy == TEXT("always") || Policy == TEXT("shortened") ||
        Policy == TEXT("skip_auto") || Policy == TEXT("never"))
        CinematicRepeatPolicy = FName(*Policy);
    else
        CinematicRepeatPolicy = TEXT("first_time");
    ReadViewed(*Root, ViewedUltimateCinematics);
}

FString AOGWorldPrototypeCharacter::GetCinematicPolicyLabel() const
{
    if (CinematicRepeatPolicy == TEXT("always")) return TEXT("Full");
    if (CinematicRepeatPolicy == TEXT("shortened")) return TEXT("Shortened");
    if (CinematicRepeatPolicy == TEXT("skip_auto")) return TEXT("Skip during Auto");
    if (CinematicRepeatPolicy == TEXT("never")) return TEXT("Off");
    return TEXT("First time");
}

void AOGWorldPrototypeCharacter::BeginTurnUltimateCinematic(UOGTurnContactActionComponent& Contact,
    FString Key, bool bAuto)
{
    RetireTurnContactCamera(true);
    TurnCameraContact.Reset(); TurnCameraReceipt={};
    UltimateCameraContact = &Contact;
    UltimateCameraReceipt = Contact.GetPendingActionReceipt();
    UltimateCameraKey = MoveTemp(Key);
    bUltimateCameraInAuto = bAuto;
    bUltimateCameraShown = false;
}

bool AOGWorldPrototypeCharacter::WantsUltimateCamera(double SourceSeconds) const
{
    if (UltimateCameraKey.IsEmpty() || CinematicRepeatPolicy==TEXT("never") ||
        (CinematicRepeatPolicy==TEXT("skip_auto") && bUltimateCameraInAuto) ||
        (CinematicRepeatPolicy==TEXT("first_time") && ViewedUltimateCinematics.Contains(UltimateCameraKey))) return false;
    // The short presentation preference ends only this camera, never playback.
    return CinematicRepeatPolicy!=TEXT("shortened") || SourceSeconds<.36;
}

void AOGWorldPrototypeCharacter::RetireTurnContactCamera(bool bImmediately)
{
    bTurnCameraRetired=true;
    const auto Handle=TurnCameraHandle;
    TurnCameraHandle.Invalidate();
    if (!Handle.IsValid() || !GetWorld()) return;
    if (auto* Director=GetWorld()->GetSubsystem<UOGNativeCameraDirector>())
    {
        if (UltimateCameraReceipt.IsValid() && TurnCameraReceipt==UltimateCameraReceipt &&
            TurnCameraContact==UltimateCameraContact)
            bUltimateCameraShown|=Director->WasPresented(Handle,this);
        Director->Release(Handle,this,bImmediately);
    }
}

void AOGWorldPrototypeCharacter::RefreshTurnContactCamera()
{
    auto* World=GetWorld();
    auto* Player=Cast<APlayerController>(GetController());
    if (!World || !World->IsGameWorld() || !IsLocallyControlled() || !Player || Player->GetPawn()!=this ||
        Player->GetViewTarget()!=this || bReducedMotion || bFoundationPauseMenuOpen || bFoundationSettingsOpen)
    { RetireTurnContactCamera(true); return; }
    auto* Contact=UltimateCameraContact.Get();
    const bool bUltimate=Contact && UltimateCameraReceipt.IsValid() && Contact->GetPendingActionReceipt()==UltimateCameraReceipt;
    if (!bUltimate) Contact=FindComponentByClass<UOGTurnContactActionComponent>();
    const FOGEntityId Receipt=Contact?Contact->GetPendingActionReceipt():FOGEntityId();
    if (!Receipt.IsValid() || !Contact->IsAwaitingAuthoredContact() || Contact->IsRulerCommandStagedFor(Contact->GetPendingBattleId()))
    { RetireTurnContactCamera(false); return; }
    if (TurnCameraReceipt!=Receipt || TurnCameraContact.Get()!=Contact)
    {
        RetireTurnContactCamera(true);
        TurnCameraReceipt=Receipt; TurnCameraContact=Contact;
        TurnCameraGeneration=0; bTurnCameraRetired=false;
    }
    // A yielded shot must not be reacquired as long as this same action lives.
    if (bTurnCameraRetired) return;
    auto* Director=World->GetSubsystem<UOGNativeCameraDirector>();
    auto* Motion=Contact->BoundMotion.Get();
    auto* Actor=Contact->GetOwner();
    if (!Director || !IsValid(Actor) || !Motion || !Motion->IsPlayingAction() || Motion->GetOwner()!=Actor ||
        Motion->GetActiveCombatReceipt()!=Receipt || Motion->CurrentMotionId!=Contact->StagedMotionId ||
        Motion->CurrentAction!=Contact->SourceSemantic)
    { RetireTurnContactCamera(true); return; }

    const double Seconds=Motion->GetSourcePlaybackSeconds();
    const double Duration=Motion->GetSourceDurationSeconds();
    if (!FMath::IsFinite(Seconds) || Seconds<0 || !FMath::IsFinite(Duration) || Duration<=0)
    { RetireTurnContactCamera(true); return; }
    if (bUltimate && !WantsUltimateCamera(Seconds))
    { RetireTurnContactCamera(CinematicRepeatPolicy!=TEXT("shortened")); return; }
    TInlineComponentArray<UOGNativePresentationSequenceReceiver*> Receivers;
    Actor->GetComponents(Receivers);
    for (const auto* Receiver:Receivers)
        if (IsValid(Receiver) && Receiver->ClaimsFraming(*Motion))
        { RetireTurnContactCamera(true); return; }
    if (TurnCameraHandle.IsValid())
    {
        if (bUltimate) bUltimateCameraShown|=Director->WasPresented(TurnCameraHandle,this);
        if (TurnCameraGeneration!=Motion->GetPlaybackGeneration() || !Director->UpdateSourceTime(TurnCameraHandle,this,Seconds))
            RetireTurnContactCamera(true);
        return;
    }
    if (!bUltimate && !Contact->StagedAction.TargetUnitIds.ContainsByPredicate([&](const FOGEntityId& Id)
        { return Id.IsValid() && Id!=Contact->StagedAction.SourceUnitId; }))
    { RetireTurnContactCamera(true); return; }

    // Only the presentation cadence is generated here. The focus group, shot
    // timing and end all come from the physical action that is already playing.
    FOGNativeCameraProfile Profile;
    Profile.Priority=MIN_int32; // Never replace an authored or interaction shot.
    Profile.BlendInSeconds=FMath::Min(bUltimate?.12f:.18f,static_cast<float>(Duration*.25));
    Profile.BlendOutSeconds=bUltimate?.16f:.12f;
    Profile.HorizontalInset=.05f; Profile.VerticalInset=.085f;
    FOGNativeCameraKey Opening;
    Opening.DistanceScale=bUltimate?1.18f:1.10f;
    if (bUltimate)
    {
        // Approach from the viewer's side of the actor without crossing the axis.
        const double Side=FVector::DotProduct(Player->GetControlRotation().Vector(),Actor->GetActorRightVector());
        Opening.Orbit=FRotator(-5.,Side<0?-12.:12.,0.);
    }
    Profile.Keys.Add(Opening);
    if (bUltimate)
    {
        auto Finishing=Opening;
        Finishing.SourceSeconds=static_cast<float>(Duration);
        Finishing.Orbit.Yaw*=.58;
        Finishing.DistanceScale=1.07f;
        Profile.Keys.Add(Finishing);
    }
    TurnCameraGeneration=Motion->GetPlaybackGeneration();
    const auto ContactPin=TurnCameraContact;
    const auto Generation=TurnCameraGeneration;
    FGuid Handle; FString Error;
    const bool bRequested=Director->RequestTurn(this,Player,Contact,Motion,Profile,{},Handle,Error);
    if (!IsValid(this) || TurnCameraReceipt!=Receipt || TurnCameraContact!=ContactPin || Generation!=TurnCameraGeneration ||
        bTurnCameraRetired || !ContactPin.IsValid() || ContactPin->GetPendingActionReceipt()!=Receipt)
    {
        if (IsValid(Director) && Handle.IsValid()) Director->Release(Handle,this,true);
        return;
    }
    if (!bRequested) { bTurnCameraRetired=true; return; }
    TurnCameraHandle=Handle;
    if (!Director->UpdateSourceTime(Handle,this,Seconds)) RetireTurnContactCamera(true);
}

void AOGWorldPrototypeCharacter::FinishTurnUltimateCinematic(const FOGEntityId& Receipt)
{
    // Called only by the owning contact after the actual combat transaction.
    if (!Receipt.IsValid() || Receipt!=UltimateCameraReceipt) return;
    if (TurnCameraReceipt==Receipt) RetireTurnContactCamera(false);
    const FString ViewedKey=MoveTemp(UltimateCameraKey);
    UltimateCameraReceipt={}; UltimateCameraContact.Reset();
    if (!bUltimateCameraShown || ViewedKey.IsEmpty() || ViewedUltimateCinematics.Contains(ViewedKey)) return;
    bUltimateCameraShown=false;
    FOGPlayerProfileSettings Profile;
    if (!LoadMutablePlayerProfile(Profile)) return;
    const auto Root = ReadPreferences(Profile.CinematicPreferencesJson);
    TSet<FString> Viewed;
    ReadViewed(*Root, Viewed);
    Viewed.Add(ViewedKey);
    TArray<FString> Keys = Viewed.Array();
    Keys.Sort();
    TArray<TSharedPtr<FJsonValue>> Rows;
    for (const FString& Key : Keys) Rows.Add(MakeShared<FJsonValueString>(Key));
    Root->SetArrayField(TEXT("viewed_ultimate_cinematics"), MoveTemp(Rows));
    if (!FJsonSerializer::Serialize(Root, TJsonWriterFactory<>::Create(&Profile.CinematicPreferencesJson))) return;
    FString Error;
    if (FOGPlayerProfileSettingsService::Save(FOGPlayerProfileSettingsService::DefaultProfilePath(), Profile, Error))
        ViewedUltimateCinematics = MoveTemp(Viewed);
}
