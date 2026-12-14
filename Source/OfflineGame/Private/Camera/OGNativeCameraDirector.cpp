#include "Camera/OGNativeCameraDirector.h"

#include "Camera/PlayerCameraManager.h"
#include "Characters/OGCharacterAppearanceComponent.h"
#include "Components/MeshComponent.h"
#include "Content/OGDefinitionLibrary.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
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
{ bReducedMotion=Profile.bReducedMotion; }
void UOGNativeCameraDirector::ReleaseCanonicalPresentation()
{
    Requests.Reset(); Views.Reset(); // Removing our transform reveals the fresh native view.
}
void UOGNativeCameraDirector::Deinitialize()
{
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
    if (Source && !Source->ValidateResidency(Error)) return false;
    if (bReducedMotion && Profile.bRespectReducedMotion)
    { Error=TEXT("Camera motion is disabled by the player's reduced-motion preference."); return false; }
    for (auto* Subject:Subjects)
        if (!IsValid(Subject) || Subject->GetWorld()!=GetWorld())
        { Error=TEXT("Camera participants must be actual actors in the local World."); return false; }
    if (!EnsureModifier(*Controller))
    { Error=TEXT("The local native camera manager is unavailable."); return false; }
    FRequest Request;
    Request.Handle=FGuid::NewGuid(); Request.Owner=Owner; Request.Controller=Controller;
    Request.Pawn=Controller->GetPawn(); Request.ViewTarget=Controller->GetViewTarget(); Request.Manager=Controller->PlayerCameraManager;
    Request.Profile=Profile; Request.Source=Source; Request.Sequence=NextSequence++;
    Request.ControlRotation=Controller->GetControlRotation();
    for (auto* Subject:Subjects) Request.Subjects.Add(Subject);
    OutHandle=Request.Handle; Requests.Add(MoveTemp(Request));
    return true;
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
    FString Error;
    return !Request.Source || Request.Source->ValidateResidency(Error);
}
void UOGNativeCameraDirector::RemoveExpiredRequests()
{
    for (int32 I=Requests.Num()-1;I>=0;--I)
        if (!HasViewOwnership(Requests[I]))
        {
            // A replacement camera/body/input owns the next frame; never blend
            // an obsolete shot over that new owner during teardown.
            if (auto* View=Views.Find(Requests[I].Controller);View && View->Request==Requests[I].Handle) *View=FView();
            Requests.RemoveAt(I);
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
    for (auto& Request:Requests) if (Request.Handle==Handle && Request.Owner.Get()==Owner)
    { Request.SourceSeconds=SourceSeconds; return HasViewOwnership(Request); }
    return false;
}
bool UOGNativeCameraDirector::IsRequestRetained(const FGuid& Handle,const UObject* Owner) const
{
    return Requests.ContainsByPredicate([&](const auto& R){return R.Handle==Handle && R.Owner.Get()==Owner && HasViewOwnership(R);});
}
bool UOGNativeCameraDirector::WasPresented(const FGuid& Handle,const UObject* Owner) const
{
    const auto* Request=Requests.FindByPredicate([&](const auto& R){return R.Handle==Handle && R.Owner.Get()==Owner;});
    return Request && Request->bPresented;
}
void UOGNativeCameraDirector::Release(const FGuid& Handle,const UObject* Owner,bool Immediately)
{
    const int32 At=Requests.IndexOfByPredicate([&](const auto& R){return R.Handle==Handle && R.Owner.Get()==Owner;});
    if (At==INDEX_NONE) return;
    if (auto* View=Views.Find(Requests[At].Controller);View && View->Request==Handle)
    {
        if (Immediately || !HasViewOwnership(Requests[At])) *View=FView();
        else
        {
            View->BlendFrom=View->LastOutput; View->BlendElapsed=0;
            View->BlendOutSeconds=Requests[At].Profile.BlendOutSeconds; View->bReturning=true;
        }
    }
    Requests.RemoveAt(At);
}
void UOGNativeCameraDirector::ReleaseAll(const UObject* Owner,bool Immediately)
{
    TArray<FGuid> Handles;
    for (const auto& Request:Requests) if (Request.Owner.Get()==Owner) Handles.Add(Request.Handle);
    for (const auto& Handle:Handles) Release(Handle,Owner,Immediately);
}
void UOGNativeCameraDirector::Apply(APlayerController* Controller,float DeltaSeconds,FMinimalViewInfo& POV)
{
    if (!Controller || !FMath::IsFinite(DeltaSeconds) || DeltaSeconds<0.f) return;
    RemoveExpiredRequests();
    FRequest* Best=nullptr;
    for (auto& Request:Requests)
        if (Request.Controller.Get()==Controller && (!Best || Request.Profile.Priority>Best->Profile.Priority ||
            (Request.Profile.Priority==Best->Profile.Priority && Request.Sequence>Best->Sequence))) Best=&Request;
    auto& View=Views.FindOrAdd(Controller);
    if (View.bHasOutput && (View.Pawn.Get()!=Controller->GetPawn() || View.ViewTarget.Get()!=Controller->GetViewTarget() ||
        View.Manager.Get()!=Controller->PlayerCameraManager || !IsWorldPresentation(GetWorld()) ||
        (View.bRespectReducedMotion && bReducedMotion) ||
        (View.bYieldToManualLook && ChangedLook(*Controller,View.ControlRotation)))) View=FView();
    if (!Best)
    {
        if (!View.bReturning || !View.bHasOutput) return;
        View.BlendElapsed+=DeltaSeconds;
        const float Alpha=View.BlendOutSeconds>0?View.BlendElapsed/View.BlendOutSeconds:1.f;
        if (Alpha>=1.f) { View=FView(); return; }
        const FMinimalViewInfo Returning=BlendView(View.BlendFrom,POV,Alpha);
        if (!GetWorld() || View.LastOutput.ProjectionMode!=POV.ProjectionMode ||
            !ClearCameraPath(*GetWorld(),View.LastOutput.Location,Returning.Location,View.ProbeRadius,View.Subjects) ||
            !ClearCameraPath(*GetWorld(),POV.Location,Returning.Location,View.ProbeRadius,View.Subjects))
        { View=FView(); return; }
        POV=Returning; View.LastOutput=POV;
        return;
    }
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
    if (!GetWorld() || !FOGNativeCameraFraming::Frame(*GetWorld(),Subjects,FramingBase,Best->Profile,Best->SourceSeconds,Target,Error,&Placement))
    { View=FView(); return; }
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
    Best->bPresented|=View.BlendElapsed>=Best->Profile.BlendInSeconds;
    View.LastOutput=POV; View.bHasOutput=true;
}
