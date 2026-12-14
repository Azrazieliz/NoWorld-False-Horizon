#include "Camera/OGNativeCameraDirector.h"

#include "Camera/PlayerCameraManager.h"
#include "Characters/OGCharacterAppearanceComponent.h"
#include "Animation/OGSharedMotionControllerComponent.h"
#include "Combat/OGTurnContactActionComponent.h"
#include "Combat/OGCanonicalCombatActorBindingComponent.h"
#include "Components/MeshComponent.h"
#include "Content/OGDefinitionLibrary.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "Misc/CoreDelegates.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "Runtime/OGPresentationModeSubsystem.h"

namespace
{
bool FiniteNonnegative(float Value) { return FMath::IsFinite(Value)&&Value>=0.f; }
bool IsWorldPresentation(UWorld* World)
{
    const auto* GI=World?World->GetGameInstance():nullptr;
    const auto* Mode=GI?GI->GetSubsystem<UOGPresentationModeSubsystem>():nullptr;
    return !Mode || Mode->GetMode()==EOGPresentationMode::World;
}
bool ChangedLook(const APlayerController& Controller,const FRotator& Original)
{
    const FRotator Delta=(Controller.GetControlRotation()-Original).GetNormalized();
    return Delta.ContainsNaN() || FMath::Abs(Delta.Yaw)>.5f || FMath::Abs(Delta.Pitch)>.5f;
}
bool ClearCameraPath(UWorld& World,const FVector& A,const FVector& B,float Radius,
    const TArray<TWeakObjectPtr<AActor>>& Subjects)
{
    if (!A.IsFinite() || !B.IsFinite()) return false;
    if (Radius<=0 || A.Equals(B,.01)) return true;
    FCollisionQueryParams Query(SCENE_QUERY_STAT(NoWorldCameraBlend),false);
    for (const auto& Weak:Subjects)
    {
        auto* Subject=Weak.Get();
        if (!Subject || Subject->GetWorld()!=&World || Subject->IsHidden()) return false;
        Query.AddIgnoredActor(Subject);
    }
    return !World.SweepTestByChannel(A,B,FQuat::Identity,ECC_Camera,FCollisionShape::MakeSphere(Radius),Query);
}

bool ReadFramingBody(AActor& Subject,FBox& Body)
{
    Body=FBox(ForceInit);
    if (Subject.IsHidden()) return false;
    if (const auto* Appearance=Subject.FindComponentByClass<UOGCharacterAppearanceComponent>();
        Appearance && (Appearance->IsOwnedManifestationBound() || Appearance->GetActiveDefinition()))
    {
        // A reconstitution can have old, pending and current parts on one actor.
        // Never substitute a hidden staging mesh, capsule or unrelated attachment.
        return Appearance->ReadPublishedCameraBounds(Body) && Body.IsValid &&
            Body.Min.IsFinite() && Body.Max.IsFinite() && !Body.GetExtent().IsNearlyZero();
    }
    TInlineComponentArray<UMeshComponent*> Parts; Subject.GetComponents(Parts);
    for (const auto* Part:Parts)
        if (IsValid(Part) && Part->IsRegistered() && Part->IsVisible() && !Part->bHiddenInGame &&
            Part->Bounds.Origin.IsFinite() && Part->Bounds.BoxExtent.IsFinite() && !Part->Bounds.BoxExtent.IsNearlyZero())
            Body+=Part->Bounds.GetBox();
    if (!Body.IsValid && Parts.IsEmpty())
    {
        FVector Origin,Extent;
        Subject.GetActorBounds(true,Origin,Extent,false);
        if (Origin.IsFinite() && Extent.IsFinite() && !Extent.IsNearlyZero()) Body=FBox(Origin-Extent,Origin+Extent);
    }
    return Body.IsValid && Body.Min.IsFinite() && Body.Max.IsFinite();
}

FMinimalViewInfo BlendView(const FMinimalViewInfo& From,const FMinimalViewInfo& To,float Alpha)
{
    FMinimalViewInfo Result=To;
    const float Weight=FMath::SmoothStep(0.f,1.f,FMath::Clamp(Alpha,0.f,1.f));
    Result.Location=FMath::Lerp(From.Location,To.Location,Weight);
    Result.Rotation=FQuat::Slerp(From.Rotation.Quaternion(),To.Rotation.Quaternion(),Weight).Rotator();
    Result.FOV=FMath::Lerp(From.FOV,To.FOV,Weight);
    Result.OrthoWidth=FMath::Lerp(From.OrthoWidth,To.OrthoWidth,Weight);
    return Result;
}
}

bool FOGNativeCameraProfile::Validate(FString& Error) const
{
    Error.Reset();
    if (Keys.IsEmpty() || !FiniteNonnegative(BlendInSeconds) || !FiniteNonnegative(BlendOutSeconds) ||
        !FiniteNonnegative(CollisionProbeRadius) || !FiniteNonnegative(HorizontalInset) || HorizontalInset>=.5f ||
        !FiniteNonnegative(VerticalInset) || VerticalInset>=.5f)
    { Error=TEXT("Camera framing requires source keys, finite blending and collision settings, and a nonempty safe gate."); return false; }
    float Previous=-1.f;
    for (const auto& Key:Keys)
    {
        if (!FiniteNonnegative(Key.SourceSeconds) || Key.SourceSeconds<=Previous || Key.Orbit.ContainsNaN() ||
            Key.TargetOffset.ContainsNaN() || !FMath::IsFinite(Key.DistanceScale) || Key.DistanceScale<=0.f ||
            !FMath::IsFinite(Key.HorizontalFieldOfView) || Key.HorizontalFieldOfView<0.f || Key.HorizontalFieldOfView>=179.f)
        { Error=TEXT("Camera source keys must be ordered, finite and opt into a positive framing distance."); return false; }
        Previous=Key.SourceSeconds;
    }
    return true;
}
FOGNativeCameraKey FOGNativeCameraProfile::Sample(double Time) const
{
    if (Keys.IsEmpty()) return FOGNativeCameraKey();
    if (!FMath::IsFinite(Time) || Time<=Keys[0].SourceSeconds) return Keys[0];
    for (int32 I=1;I<Keys.Num();++I)
        if (Time<=Keys[I].SourceSeconds)
        {
            const auto& A=Keys[I-1]; const auto& B=Keys[I];
            const float Alpha=static_cast<float>(FMath::Clamp((Time-A.SourceSeconds)/(B.SourceSeconds-A.SourceSeconds),0.0,1.0));
            FOGNativeCameraKey Out;
            Out.SourceSeconds=Time;
            Out.Orbit=FQuat::Slerp(A.Orbit.Quaternion(),B.Orbit.Quaternion(),Alpha).Rotator();
            Out.DistanceScale=FMath::Lerp(A.DistanceScale,B.DistanceScale,Alpha);
            Out.TargetOffset=FMath::Lerp(A.TargetOffset,B.TargetOffset,Alpha);
            // Zero explicitly preserves the native lens; do not interpolate a
            // bogus near-zero lens through a preserve/authored boundary.
            Out.HorizontalFieldOfView=A.HorizontalFieldOfView<=0 || B.HorizontalFieldOfView<=0?
                (Alpha<1.f?A.HorizontalFieldOfView:B.HorizontalFieldOfView):
                FMath::Lerp(A.HorizontalFieldOfView,B.HorizontalFieldOfView,Alpha);
            return Out;
        }
    return Keys.Last();
}

bool FOGNativeCameraFraming::FitBounds(const FBox& Bounds,const FVector& Focus,const FRotator& Rotation,
    double HorizontalFov,double Aspect,double& Distance,double& OrthoWidth)
{
    Distance=OrthoWidth=0.0;
    if (!Bounds.IsValid||Focus.ContainsNaN()||Rotation.ContainsNaN()||Bounds.Min.ContainsNaN()||Bounds.Max.ContainsNaN()||
        !FMath::IsFinite(HorizontalFov)||HorizontalFov<=0.0||HorizontalFov>=179.0||
        !FMath::IsFinite(Aspect)||Aspect<=UE_SMALL_NUMBER) return false;
    const double TanH=FMath::Tan(FMath::DegreesToRadians(HorizontalFov*.5));
    const double TanV=TanH/Aspect;
    if (!FMath::IsFinite(TanH)||!FMath::IsFinite(TanV)||TanH<=UE_SMALL_NUMBER||TanV<=UE_SMALL_NUMBER) return false;
    const FRotationMatrix Axes(Rotation);
    const FVector Forward=Axes.GetUnitAxis(EAxis::X),Right=Axes.GetUnitAxis(EAxis::Y),Up=Axes.GetUnitAxis(EAxis::Z);
    for (int32 I=0;I<8;++I)
    {
        const FVector Relative=FVector(I&1?Bounds.Max.X:Bounds.Min.X,I&2?Bounds.Max.Y:Bounds.Min.Y,
            I&4?Bounds.Max.Z:Bounds.Min.Z)-Focus;
        const double Depth=FVector::DotProduct(Relative,Forward);
        const double X=FMath::Abs(FVector::DotProduct(Relative,Right)),Y=FMath::Abs(FVector::DotProduct(Relative,Up));
        Distance=FMath::Max(Distance,FMath::Max(1.0,FMath::Max(X/TanH,Y/TanV))-Depth);
        OrthoWidth=FMath::Max(OrthoWidth,2.0*FMath::Max(X,Y*Aspect));
    }
    return FMath::IsFinite(Distance)&&Distance>UE_SMALL_NUMBER&&FMath::IsFinite(OrthoWidth)&&OrthoWidth>UE_SMALL_NUMBER;
}

bool FOGNativeCameraFraming::Frame(UWorld& World,const TArray<AActor*>& Subjects,const FMinimalViewInfo& Base,
    const FOGNativeCameraProfile& Profile,double SourceSeconds,FMinimalViewInfo& Out,FString& Error,
    int32* RetainedPlacement)
{
    Out=Base; Error.Reset();
    if (Subjects.IsEmpty() || Profile.Keys.IsEmpty() || !FMath::IsFinite(SourceSeconds) || SourceSeconds<0 ||
        !Base.Location.IsFinite() || Base.Rotation.ContainsNaN() || !FiniteNonnegative(Profile.CollisionProbeRadius)) return false;
    FBox Bounds(ForceInit);
    TArray<FVector,TInlineAllocator<8>> Centers;
    FCollisionQueryParams Query(SCENE_QUERY_STAT(NoWorldCameraFrame),false);
    for (AActor* Subject:Subjects)
    {
        FBox Body(ForceInit);
        if (!IsValid(Subject) || Subject->GetWorld()!=&World || !ReadFramingBody(*Subject,Body))
        { Error=TEXT("A required participant has no currently published visible body."); return false; }
        Bounds+=Body; Centers.Add(Body.GetCenter());
        Query.AddIgnoredActor(Subject);
    }
    const auto Key=Profile.Sample(SourceSeconds);
    const double Radius=Bounds.GetExtent().Size();
    const FVector Focus=Bounds.GetCenter()+Bounds.GetExtent()*Key.TargetOffset;
    const FRotator Basis=Profile.bRelativeToFirstSubject?Subjects[0]->GetActorRotation():Base.Rotation;
    const double Aspect=FMath::IsFinite(Base.AspectRatio)&&Base.AspectRatio>UE_SMALL_NUMBER?Base.AspectRatio:1.f;
    const double Fov=Key.HorizontalFieldOfView>0.f?Key.HorizontalFieldOfView:Base.FOV;
    const double Horizontal=1.0-2.0*Profile.HorizontalInset,Vertical=1.0-2.0*Profile.VerticalInset;
    if (!FMath::IsFinite(Fov) || Fov<=0 || Fov>=179 || !Focus.IsFinite() || !FMath::IsFinite(Radius) ||
        Radius<=UE_SMALL_NUMBER || !FMath::IsFinite(Key.DistanceScale) || Key.DistanceScale<=0 ||
        !FMath::IsFinite(Horizontal) || !FMath::IsFinite(Vertical) ||
        Horizontal<=0 || Horizontal>1 || Vertical<=0 || Vertical>1) return false;
    const double SafeFov=2.0*FMath::RadiansToDegrees(FMath::Atan(FMath::Tan(FMath::DegreesToRadians(Fov*.5))*Horizontal));
    const double SafeAspect=Aspect*Horizontal/Vertical;
    const FQuat Orientation=Basis.Quaternion()*Key.Orbit.Quaternion();
    const FRotator Original=Orientation.Rotator();
    if (Original.ContainsNaN()) return false;

    // Prefer the last unobstructed side of this same shot. A wall grazing the
    // opening orbit must not make a moving group flicker left/right each frame.
    static constexpr double Offsets[][2]={{0,0},{-10,0},{-5,22},{-5,-22},{-14,43},{-14,-43},{-22,0}};
    const int32 Count=Profile.bAllowObstructionReframe?UE_ARRAY_COUNT(Offsets):1;
    const int32 Previous=RetainedPlacement && *RetainedPlacement>=0 && *RetainedPlacement<Count?*RetainedPlacement:0;
    const bool bOrtho=Base.ProjectionMode==ECameraProjectionMode::Orthographic;
    for (int32 Attempt=0;Attempt<Count;++Attempt)
    {
        const int32 Choice=Attempt==0?Previous:(Attempt<=Previous?Attempt-1:Attempt);
        FRotator Angle=Original;
        if (Choice)
        {
            Angle.Pitch=FMath::Clamp(Angle.Pitch+Offsets[Choice][0],-89.0,89.0);
            Angle.Yaw+=Offsets[Choice][1];
        }
        double FitDistance=0,FitWidth=0;
        if (!FitBounds(Bounds,Focus,Angle,SafeFov,SafeAspect,FitDistance,FitWidth)) continue;
        const double Width=FitWidth*Key.DistanceScale/Horizontal;
        if (bOrtho && (!FMath::IsFinite(Width) || Width>MAX_flt || Width<=0)) continue;
        const FVector Direction=Angle.Vector();
        double Distance=bOrtho?FMath::Max(Radius*2.0,FitDistance):FitDistance*Key.DistanceScale;
        FVector Desired=Focus-Direction*Distance;
        if (!Desired.IsFinite() || Direction.IsNearlyZero()) continue;
        if (Profile.CollisionProbeRadius>0.f)
        {
            FHitResult Hit;
            if (World.SweepSingleByChannel(Hit,Focus,Desired,FQuat::Identity,ECC_Camera,
                FCollisionShape::MakeSphere(Profile.CollisionProbeRadius),Query))
            {
                if (Hit.bStartPenetrating) break;
                // Give up overscan, not a participant. A shorter lens distance
                // than the fitted gate must find another side or yield the shot.
                const double Available=Hit.Distance-FMath::Max(1.f,Profile.CollisionProbeRadius*.1f);
                const double Required=bOrtho?Radius:FMath::Min(Distance,FitDistance);
                if (!FMath::IsFinite(Available) || Available<Required) continue;
                Desired=Focus-Direction*Available;
            }
            bool bBlocked=false;
            for (const FVector& Center:Centers)
                if (World.LineTraceTestByChannel(Desired,Center,ECC_Camera,Query))
                { bBlocked=true; break; }
            if (bBlocked) continue;
        }
        if (!Desired.IsFinite() || Desired.Equals(Focus,.01)) continue;
        Out.Location=Desired; Out.Rotation=Angle; Out.FOV=static_cast<float>(Fov);
        if (bOrtho) Out.OrthoWidth=static_cast<float>(Width);
        if (RetainedPlacement) *RetainedPlacement=Choice;
        return true;
    }
    Error=TEXT("No unobstructed camera gate contains the requested participants.");
    return false;
}

UOGNativeCameraModifier::UOGNativeCameraModifier(const FObjectInitializer& Initializer):Super(Initializer)
{ Priority=80; bExclusive=false; }
bool UOGNativeCameraModifier::ModifyCamera(float DeltaTime,FMinimalViewInfo& POV)
{
    if (Director.IsValid() && CameraOwner)
        if (auto* Player=CameraOwner->GetOwningPlayerController(); Player && Player->PlayerCameraManager==CameraOwner)
            Director->Apply(Player,DeltaTime,POV);
    return false;
}
bool UOGNativeCameraDirector::ShouldCreateSubsystem(UObject* Outer) const
{
    const auto* World=Cast<UWorld>(Outer);
    return World && World->IsGameWorld() && World->GetNetMode()!=NM_DedicatedServer && Super::ShouldCreateSubsystem(Outer);
}
void UOGNativeCameraDirector::Initialize(FSubsystemCollectionBase& Collection)
{
    Super::Initialize(Collection);
    BackgroundHandle=FCoreDelegates::ApplicationWillEnterBackgroundDelegate.AddUObject(this,&ThisClass::EnterBackground);
    ForegroundHandle=FCoreDelegates::ApplicationHasEnteredForegroundDelegate.AddUObject(this,&ThisClass::EnterForeground);
    DeactivateHandle=FCoreDelegates::ApplicationWillDeactivateDelegate.AddUObject(this,&ThisClass::LoseFocus);
    ReactivateHandle=FCoreDelegates::ApplicationHasReactivatedDelegate.AddUObject(this,&ThisClass::RegainFocus);
    FOGPlayerProfileSettings Profile; FString Error;
    if (FOGPlayerProfileSettingsService::Load(FOGPlayerProfileSettingsService::DefaultProfilePath(),Profile,Error)) ApplyProfile(Profile);
    ProfileHandle=FOGPlayerProfileSettingsService::OnSettingsChanged().AddUObject(this,&ThisClass::ApplyProfile);
    if (auto* GI=GetWorld()?GetWorld()->GetGameInstance():nullptr)
    {
        Core=GI->GetSubsystem<UOGGameCoreSubsystem>();
        if (Core.IsValid()) CoreReleaseHandle=Core->OnCanonicalRuntimeReleasing.AddUObject(this,&ThisClass::ReleaseCanonicalPresentation);
    }
}
void UOGNativeCameraDirector::ApplyProfile(const FOGPlayerProfileSettings& Profile)
{
    if (bReducedMotion!=Profile.bReducedMotion) ++CameraEpoch;
    bReducedMotion=Profile.bReducedMotion;
}
// Keep retained actors tied to the same live source generation, but never
// blend from a pre-suspend image or award a first viewing behind another app.
void UOGNativeCameraDirector::EnterBackground() { bBackground=true; ++CameraEpoch; Views.Reset(); }
void UOGNativeCameraDirector::EnterForeground() { bBackground=false; ++CameraEpoch; Views.Reset(); }
void UOGNativeCameraDirector::LoseFocus() { bDeactivated=true; ++CameraEpoch; Views.Reset(); }
void UOGNativeCameraDirector::RegainFocus() { bDeactivated=false; ++CameraEpoch; Views.Reset(); }
void UOGNativeCameraDirector::ReleaseCanonicalPresentation()
{
    ++CameraEpoch; Requests.Reset(); Views.Reset(); // Removing our transform reveals the fresh native view.
}
void UOGNativeCameraDirector::Deinitialize()
{
    FCoreDelegates::ApplicationWillEnterBackgroundDelegate.Remove(BackgroundHandle);
    FCoreDelegates::ApplicationHasEnteredForegroundDelegate.Remove(ForegroundHandle);
    FCoreDelegates::ApplicationWillDeactivateDelegate.Remove(DeactivateHandle);
    FCoreDelegates::ApplicationHasReactivatedDelegate.Remove(ReactivateHandle);
    ReleaseCanonicalPresentation();
    for (const auto& Pair:Modifiers)
        if (auto* Controller=Pair.Key.Get();Controller && Controller->PlayerCameraManager)
            if (auto* Modifier=Pair.Value.Get();Modifier && Modifier->IsBoundTo(this))
            { Modifier->BindDirector(nullptr); Controller->PlayerCameraManager->RemoveCameraModifier(Modifier); }
    Modifiers.Reset();
    FOGPlayerProfileSettingsService::OnSettingsChanged().Remove(ProfileHandle);
    if (Core.IsValid()) Core->OnCanonicalRuntimeReleasing.Remove(CoreReleaseHandle);
    Core.Reset(); CoreReleaseHandle.Reset(); ProfileHandle.Reset();
    Super::Deinitialize();
}
bool UOGNativeCameraDirector::EnsureModifier(APlayerController& Controller)
{
    if (!Controller.PlayerCameraManager) return false;
    auto* Modifier=Cast<UOGNativeCameraModifier>(Controller.PlayerCameraManager->FindCameraModifierByClass(UOGNativeCameraModifier::StaticClass()));
    if (!Modifier) Modifier=Cast<UOGNativeCameraModifier>(Controller.PlayerCameraManager->AddNewCameraModifier(UOGNativeCameraModifier::StaticClass()));
    if (!Modifier) return false;
    Modifier->BindDirector(this); Modifier->EnableModifier(); Modifiers.Add(&Controller,Modifier);
    return true;
}
bool UOGNativeCameraDirector::Request(UObject* Owner,APlayerController* Controller,const TArray<AActor*>& Subjects,
    const FOGNativeCameraProfile& Profile,const TSharedPtr<FOGDefinitionConsumerLease>& Source,FGuid& OutHandle,FString& Error)
{
    OutHandle.Invalidate(); Error.Reset();
    if (!IsInGameThread() || !IsValid(Owner) || !IsValid(Controller) || Controller->GetWorld()!=GetWorld() ||
        !Controller->IsLocalController() || !IsValid(Controller->GetViewTarget()) || Subjects.IsEmpty() ||
        !IsWorldPresentation(GetWorld()) || !Profile.Validate(Error)) return false;
    if (bBackground || bDeactivated || (bReducedMotion && Profile.bRespectReducedMotion))
    { Error=TEXT("Camera motion is unavailable under the current viewing preferences."); return false; }
    const auto Candidate=MakeShared<FRequest>();
    Candidate->Handle=FGuid::NewGuid(); Candidate->Owner=Owner; Candidate->Controller=Controller;
    Candidate->Pawn=Controller->GetPawn(); Candidate->ViewTarget=Controller->GetViewTarget(); Candidate->Manager=Controller->PlayerCameraManager;
    Candidate->Profile=Profile; Candidate->Source=Source;
    Candidate->ControlRotation=Controller->GetControlRotation();
    for (auto* Subject:Subjects)
    {
        if (!IsValid(Subject) || Subject->GetWorld()!=GetWorld() || Subject->IsHidden())
        { Error=TEXT("Camera participants must be visible actors in the local World."); return false; }
        Candidate->Subjects.AddUnique(Subject);
    }
    const uint64 Before=CameraEpoch;
    if ((Candidate->Source && !Candidate->Source->ValidateResidency(Error)) || Before!=CameraEpoch ||
        !HasViewOwnership(*Candidate)) return false;
    if (!EnsureModifier(*Controller) || Before!=CameraEpoch || !HasViewOwnership(*Candidate))
    { Error=TEXT("The local native camera manager is unavailable."); return false; }
    Candidate->Sequence=NextSequence++;
    OutHandle=Candidate->Handle; Requests.Add(Candidate); ++CameraEpoch;
    return true;
}
bool UOGNativeCameraDirector::RequestTurn(UObject* Owner,APlayerController* Controller,
    UOGTurnContactActionComponent* Contact,UOGSharedMotionControllerComponent* Motion,const FOGNativeCameraProfile& Profile,
    const TSharedPtr<FOGDefinitionConsumerLease>& Source,FGuid& OutHandle,FString& Error)
{
    OutHandle.Invalidate(); Error.Reset();
    if (!IsInGameThread() || !IsValid(Owner) || !IsValid(Controller) || !IsValid(Contact) || !IsValid(Motion) ||
        !IsValid(Contact->GetOwner()) || Contact->GetOwner()!=Motion->GetOwner() || Contact->GetWorld()!=GetWorld() ||
        !Contact->IsAwaitingAuthoredContact() || !Motion->IsPlayingAction() || Controller->GetWorld()!=GetWorld() ||
        !Controller->IsLocalController() || !Controller->GetPawn() || !IsWorldPresentation(GetWorld())) return false;
    auto* Actor=Contact->GetOwner();
    const auto* Binding=Actor->FindComponentByClass<UOGCanonicalCombatActorBindingComponent>();
    const auto Battle=Contact->GetPendingBattleId();
    const auto Receipt=Contact->GetPendingActionReceipt();
    const uint64 Generation=Motion->GetPlaybackGeneration();
    if (!Binding || !Battle.IsValid() || !Receipt.IsValid() || Contact->IsRulerCommandStagedFor(Battle) ||
        Motion->GetActiveCombatReceipt()!=Receipt || Actor->IsHidden()) return false;
    const auto Acting=Binding->GetBoundUnitId();
    const auto* Staged=Contact->ReadStagedAction(Battle,Acting);
    if (!Staged || Staged->ActionId!=Receipt) return false;
    // Canonical binding checks may publish a changed body. Copy the staged
    // target order and profile before any such callback and verify again after.
    const auto Targets=Staged->TargetUnitIds;
    const auto Retained=Source;
    const auto Cut=Profile;
    const uint64 Before=CameraEpoch;
    const TWeakObjectPtr<APawn> Observer=Controller->GetPawn();
    if (!Binding->IsCurrentPhysicalBodyFor(Battle,Acting)) return false;
    TArray<AActor*> Participants{Actor};
    TArray<FOGEntityId> SubjectUnits{Acting};
    TSet<FOGEntityId> Bound; Bound.Add(Acting);
    for (const auto& Unit:Targets)
    {
        if (!Unit.IsValid()) return false;
        if (Bound.Contains(Unit)) continue;
        auto* Target=UOGCanonicalCombatActorBindingComponent::FindActualWorldActor(GetWorld(),Battle,Unit);
        if (!IsValid(Target) || Target->IsHidden() || Target==Actor) return false;
        Participants.Add(Target); SubjectUnits.Add(Unit); Bound.Add(Unit);
    }
    if (Before!=CameraEpoch || !IsValid(Owner) || !IsValid(Controller) || !Observer.IsValid() ||
        Observer.Get()!=Controller->GetPawn() || !IsValid(Contact) || !IsValid(Motion) ||
        Contact->GetPendingActionReceipt()!=Receipt || Generation!=Motion->GetPlaybackGeneration() ||
        !Request(Owner,Controller,Participants,Cut,Retained,OutHandle,Error)) return false;
    const auto Shot=FindRequest(OutHandle,Owner);
    if (!Shot) { OutHandle.Invalidate(); return false; }
    Shot->Contact=Contact; Shot->Motion=Motion; Shot->MotionGeneration=Generation;
    Shot->Battle=Battle; Shot->Receipt=Receipt; Shot->Acting=Acting; Shot->Targets=Targets;
    Shot->SubjectUnits=MoveTemp(SubjectUnits);
    if (!HasViewOwnership(*Shot) || !HasTurnWitness(*Shot,true))
    {
        Release(OutHandle,Owner,true); OutHandle.Invalidate(); return false;
    }
    return true;
}

bool UOGNativeCameraDirector::HasTurnWitness(const FRequest& Shot,bool bCheckVisibility) const
{
    const auto* Contact=Shot.Contact.Get();
    const auto* Motion=Shot.Motion.Get();
    const auto* Viewer=Shot.Controller.Get();
    const auto* Observer=Shot.Pawn.Get();
    if (!Contact || !Motion || !Observer || !Viewer || Shot.Subjects.IsEmpty() ||
        Contact->GetOwner()!=Shot.Subjects[0].Get() || Motion->GetOwner()!=Contact->GetOwner() ||
        Motion->GetPlaybackGeneration()!=Shot.MotionGeneration || Motion->GetActiveCombatReceipt()!=Shot.Receipt ||
        !Motion->IsPlayingAction() || Contact->GetPendingActionReceipt()!=Shot.Receipt ||
        Contact->GetPendingBattleId()!=Shot.Battle || Contact->IsRulerCommandStagedFor(Shot.Battle)) return false;
    const auto* Action=Contact->ReadStagedAction(Shot.Battle,Shot.Acting);
    if (!Action || Action->ActionId!=Shot.Receipt || Action->TargetUnitIds!=Shot.Targets) return false;
    if (Shot.SubjectUnits.Num()!=Shot.Subjects.Num()) return false;
    FVector Eye=FVector::ZeroVector; FRotator Rotation;
    if (bCheckVisibility)
    {
        Observer->GetActorEyesViewPoint(Eye,Rotation);
        if (!Eye.IsFinite()) return false;
    }
    // Permission comes from the actual observer, never the cinematic lens.
    for (int32 Index=0;Index<Shot.Subjects.Num();++Index)
    {
        const auto* Subject=Shot.Subjects[Index].Get();
        if (!Subject || Subject->IsHidden() || Subject->IsActorBeingDestroyed()) return false;
        const auto* Binding=Subject->FindComponentByClass<UOGCanonicalCombatActorBindingComponent>();
        if (!Binding || !Binding->IsBoundTo(Shot.Battle,Shot.SubjectUnits[Index]) ||
            (bCheckVisibility && Subject!=Observer && !Viewer->LineOfSightTo(Subject,Eye))) return false;
    }
    return true;
}

TSharedPtr<UOGNativeCameraDirector::FRequest> UOGNativeCameraDirector::FindRequest(const FGuid& Handle,const UObject* Owner) const
{
    if (!Handle.IsValid() || !Owner) return {};
    for (const auto& Shot:Requests)
        if (Shot->Handle==Handle && Shot->Owner.Get()==Owner) return Shot;
    return {};
}
bool UOGNativeCameraDirector::HasViewOwnership(const FRequest& Request) const
{
    if (!IsWorldPresentation(GetWorld())) return false;
    const auto* Controller=Request.Controller.Get();
    if (!Request.Owner.IsValid() || !Controller || !Controller->IsLocalController() || Controller->GetWorld()!=GetWorld() ||
        Controller->GetPawn()!=Request.Pawn.Get() || Controller->GetViewTarget()!=Request.ViewTarget.Get() ||
        !Request.Manager.IsValid() || Controller->PlayerCameraManager!=Request.Manager.Get() ||
        !Request.ViewTarget.IsValid() || (bReducedMotion && Request.Profile.bRespectReducedMotion)) return false;
    if (Request.Profile.bYieldToManualLook && ChangedLook(*Controller,Request.ControlRotation)) return false;
    for (const auto& Subject:Request.Subjects)
        if (!Subject.IsValid() || Subject->GetWorld()!=GetWorld() || Subject->IsHidden()) return false;
    return !Request.Receipt.IsValid() || HasTurnWitness(Request);
}

bool UOGNativeCameraDirector::IsResident(const FRequest& Shot) const
{
    if (!HasViewOwnership(Shot)) return false;
    if (!Shot.Source) return true;
    FString Error;
    return Shot.Source->ValidateResidency(Error) && HasViewOwnership(Shot);
}

bool UOGNativeCameraDirector::HasFinalSample(const FRequest& Shot) const
{
    if (bBackground || bDeactivated || !HasViewOwnership(Shot)) return false;
    const auto* View=Views.Find(Shot.Controller);
    if (!View || !View->bAwaitingCameraSample || View->bReturning || View->Request!=Shot.Handle ||
        GFrameCounter<=View->ProposedFrame || !View->bHasOutput) return false;
    // The modifier only proposes a transform. Another modifier, camera cut
    // or view target may have won. Only the settled local camera is evidence.
    int32 Width=0,Height=0;
    Shot.Controller->GetViewportSize(Width,Height);
    if (Width<=0 || Height<=0) return false;
    const auto& Actual=Shot.Manager->GetCameraCachePOV();
    const auto& Expected=View->LastOutput;
    return Actual.ProjectionMode==Expected.ProjectionMode && Actual.Location.Equals(Expected.Location,.25) &&
        Actual.Rotation.Equals(Expected.Rotation,.05) &&
        (Actual.ProjectionMode==ECameraProjectionMode::Orthographic?
            FMath::IsNearlyEqual(Actual.OrthoWidth,Expected.OrthoWidth,.25f):
            FMath::IsNearlyEqual(Actual.FOV,Expected.FOV,.05f));
}
void UOGNativeCameraDirector::RemoveExpiredRequests()
{
    if (bPruning || Requests.IsEmpty()) return;
    TGuardValue<bool> Guard(bPruning,true);
    const auto Snapshot=Requests;
    for (const auto& Shot:Snapshot)
    {
        if (!Requests.Contains(Shot)) continue;
        if (!IsResident(*Shot))
        {
            if (auto* View=Views.Find(Shot->Controller); View && View->Request==Shot->Handle) *View=FView();
            if (Requests.RemoveSingle(Shot)) ++CameraEpoch;
        }
        else if (!Shot->bPresented && Requests.Contains(Shot)) Shot->bPresented=HasFinalSample(*Shot);
    }
}
void UOGNativeCameraDirector::Tick(float)
{
    RemoveExpiredRequests();
    for (auto It=Views.CreateIterator();It;++It) if (!It.Key().IsValid()) It.RemoveCurrent();
    for (auto It=Modifiers.CreateIterator();It;++It) if (!It.Key().IsValid() || !It.Value().IsValid()) It.RemoveCurrent();
}
bool UOGNativeCameraDirector::UpdateSourceTime(const FGuid& Handle,const UObject* Owner,double SourceSeconds)
{
    if (!FMath::IsFinite(SourceSeconds) || SourceSeconds<0.f) return false;
    const auto Shot=FindRequest(Handle,Owner);
    if (!Shot || !IsResident(*Shot) || !Requests.Contains(Shot)) return false;
    if (Shot->SourceSeconds!=SourceSeconds) { Shot->SourceSeconds=SourceSeconds; ++CameraEpoch; }
    return true;
}
bool UOGNativeCameraDirector::IsRequestRetained(const FGuid& Handle,const UObject* Owner) const
{
    const auto Shot=FindRequest(Handle,Owner);
    return Shot && IsResident(*Shot) && Requests.Contains(Shot);
}
bool UOGNativeCameraDirector::WasPresented(const FGuid& Handle,const UObject* Owner) const
{
    const auto Shot=FindRequest(Handle,Owner);
    return Shot && (Shot->bPresented || HasFinalSample(*Shot));
}
void UOGNativeCameraDirector::Release(const FGuid& Handle,const UObject* Owner,bool Immediately)
{
    const auto Shot=FindRequest(Handle,Owner);
    if (!Shot || !Requests.RemoveSingle(Shot)) return;
    ++CameraEpoch;
    if (auto* View=Views.Find(Shot->Controller); View && View->Request==Handle)
    {
        if (Immediately || bBackground || bDeactivated || !HasViewOwnership(*Shot)) *View=FView();
        else
        {
            View->BlendFrom=View->LastOutput; View->BlendElapsed=0;
            View->BlendOutSeconds=Shot->Profile.BlendOutSeconds; View->bReturning=true;
            View->bAwaitingCameraSample=false;
        }
    }
}
void UOGNativeCameraDirector::ReleaseAll(const UObject* Owner,bool Immediately)
{
    const auto Snapshot=Requests;
    for (const auto& Shot:Snapshot) if (Shot->Owner.Get()==Owner) Release(Shot->Handle,Owner,Immediately);
}
void UOGNativeCameraDirector::Apply(APlayerController* Controller,float DeltaSeconds,FMinimalViewInfo& POV)
{
    if (bApplying || bPruning || bBackground || bDeactivated || !IsValid(Controller) ||
        !FMath::IsFinite(DeltaSeconds) || DeltaSeconds<0.f) return;
    TGuardValue<bool> Guard(bApplying,true);
    RemoveExpiredRequests();
    if (!IsValid(Controller) || bBackground || bDeactivated || !GetWorld()) return;
    TSharedPtr<FRequest> Best;
    for (const auto& Shot:Requests)
        if (Shot->Controller.Get()==Controller && (!Best || Shot->Profile.Priority>Best->Profile.Priority ||
            (Shot->Profile.Priority==Best->Profile.Priority && Shot->Sequence>Best->Sequence))) Best=Shot;
    FView PreviousView;
    if (auto* Existing=Views.Find(Controller))
    {
        PreviousView=MoveTemp(*Existing);
        Views.Remove(Controller);
    }
    auto& View=PreviousView;
    if (View.bHasOutput && (View.Pawn.Get()!=Controller->GetPawn() || View.ViewTarget.Get()!=Controller->GetViewTarget() ||
        View.Manager.Get()!=Controller->PlayerCameraManager || !IsWorldPresentation(GetWorld()) ||
        (View.bRespectReducedMotion && bReducedMotion) ||
        (View.bYieldToManualLook && ChangedLook(*Controller,View.ControlRotation)))) View=FView();
    if (!Best)
    {
        if (!View.bReturning || !View.bHasOutput) return;
        View.BlendElapsed+=DeltaSeconds;
        const float Alpha=View.BlendOutSeconds>0?View.BlendElapsed/View.BlendOutSeconds:1.f;
        if (Alpha>=1.f) return;
        const FMinimalViewInfo Returning=BlendView(View.BlendFrom,POV,Alpha);
        if (!GetWorld() || View.LastOutput.ProjectionMode!=POV.ProjectionMode ||
            !ClearCameraPath(*GetWorld(),View.LastOutput.Location,Returning.Location,View.ProbeRadius,View.Subjects) ||
            !ClearCameraPath(*GetWorld(),POV.Location,Returning.Location,View.ProbeRadius,View.Subjects))
            return;
        POV=Returning; View.LastOutput=POV;
        Views.Add(Controller,MoveTemp(PreviousView));
        return;
    }
    if (Best->Receipt.IsValid() && !HasTurnWitness(*Best,true)) return;
    TArray<AActor*> Subjects;
    for (const auto& Subject:Best->Subjects) Subjects.Add(Subject.Get());
    FMinimalViewInfo Target; FString Error;
    FMinimalViewInfo FramingBase=POV;
    if (!FramingBase.bConstrainAspectRatio)
    {
        int32 Width=0,Height=0; Controller->GetViewportSize(Width,Height);
        if (Width>0&&Height>0) FramingBase.AspectRatio=static_cast<float>(Width)/static_cast<float>(Height);
    }
    const bool bSameShot=View.bHasOutput && !View.bReturning && View.Request==Best->Handle &&
        View.LastOutput.ProjectionMode==FramingBase.ProjectionMode;
    int32 Placement=bSameShot?View.Placement:0;
    const uint64 Before=CameraEpoch;
    const bool bFramed=FOGNativeCameraFraming::Frame(*GetWorld(),Subjects,FramingBase,Best->Profile,Best->SourceSeconds,Target,Error,&Placement);
    if (CameraEpoch!=Before || !HasViewOwnership(*Best) || !Requests.Contains(Best)) return;
    if (!bFramed) return;
    if (!bSameShot || Placement!=View.Placement)
    {
        View.BlendFrom=View.bHasOutput && View.LastOutput.ProjectionMode==POV.ProjectionMode?View.LastOutput:POV;
        View.Subjects=Best->Subjects; View.ProbeRadius=Best->Profile.CollisionProbeRadius; View.Placement=Placement;
        View.Request=Best->Handle; View.BlendElapsed=0; View.bReturning=false;
        View.Pawn=Controller->GetPawn(); View.ViewTarget=Controller->GetViewTarget();
        View.Manager=Best->Manager; View.ControlRotation=Best->ControlRotation;
        View.bYieldToManualLook=Best->Profile.bYieldToManualLook; View.bRespectReducedMotion=Best->Profile.bRespectReducedMotion;
    }
    View.BlendElapsed+=DeltaSeconds;
    const float Alpha=Best->Profile.BlendInSeconds>0?View.BlendElapsed/Best->Profile.BlendInSeconds:1.f;
    const auto Blended=BlendView(View.BlendFrom,Target,Alpha);
    const FVector Start=View.bHasOutput?View.LastOutput.Location:POV.Location;
    if (Alpha<1.f && (!ClearCameraPath(*GetWorld(),Start,Blended.Location,View.ProbeRadius,View.Subjects) ||
        !ClearCameraPath(*GetWorld(),Target.Location,Blended.Location,View.ProbeRadius,View.Subjects)))
    {
        // Never interpolate through a blocker: cut directly to the already
        // admitted shot, with no persistent displacement of the native camera.
        View.BlendElapsed=Best->Profile.BlendInSeconds;
        POV=Target;
    }
    else POV=Blended;
    View.bAwaitingCameraSample=View.BlendElapsed>=Best->Profile.BlendInSeconds;
    View.ProposedFrame=GFrameCounter;
    View.LastOutput=POV; View.bHasOutput=true;
    Views.Add(Controller,MoveTemp(PreviousView));
}
