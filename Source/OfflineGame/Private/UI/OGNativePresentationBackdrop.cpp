#include "UI/OGNativePresentationBackdrop.h"

#include "Animation/AnimSequence.h"
#include "Blueprint/WidgetTree.h"
#include "Components/Image.h"
#include "Components/PointLightComponent.h"
#include "Components/SceneCaptureComponent2D.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/AssetManager.h"
#include "Engine/GameInstance.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/StaticMesh.h"
#include "Engine/StreamableManager.h"
#include "Engine/Texture2D.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Engine/World.h"
#include "GameFramework/ForceFeedbackEffect.h"
#include "Materials/MaterialInterface.h"
#include "Misc/CoreDelegates.h"
#include "Rendering/DrawElements.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "Runtime/OGPhoneWorkPressure.h"
#include "Sound/SoundAttenuation.h"
#include "Sound/SoundBase.h"
#include "Widgets/SWidget.h"

namespace OGInstalledPresentation
{
bool HasAudio(const FOGSemanticAudioEventDefinition& Event)
{
    return Event.Sound || !Event.SoftSound.IsNull() || !Event.Captions.IsEmpty();
}
}

namespace
{
bool FiniteTransform(const FTransform& Transform)
{
    return !Transform.ContainsNaN() && Transform.GetRotation().IsNormalized() &&
        Transform.GetScale3D().GetAbsMin() > UE_SMALL_NUMBER;
}
void AddPath(TArray<FSoftObjectPath>& Paths, const FSoftObjectPath& Path)
{
    if (Path.IsValid()) Paths.AddUnique(Path);
}
bool FiniteColor(const FLinearColor& Color)
{
    return FMath::IsFinite(Color.R) && FMath::IsFinite(Color.G) &&
        FMath::IsFinite(Color.B) && FMath::IsFinite(Color.A);
}
}

UOGNativePresentationDefinition::UOGNativePresentationDefinition()
{
    System = TEXT("native_presentation");
    Audio.Category = EOGSemanticAudioCategory::Music;
    Audio.bWorldOnly = false;
    Audio.bUiEvent = true;
}

const FOGDefinitionReference* UOGNativePresentationDefinition::GetPinnedEditionBase(FName& Variant) const
{
    Variant=TEXT("ultra");
    return StandardEdition.Id.IsValid()?&StandardEdition:nullptr;
}

bool UOGNativePresentationDefinition::ValidateResolvedReferences(const FOGDefinitionResolver& Resolve,FString& Error) const
{
    if (!StandardEdition.Id.IsValid()) return true;
    const auto* Base=Cast<UOGNativePresentationDefinition>(Resolve(System,StandardEdition.Id));
    if (!Base || Base==this || !Base->StandardEdition.Id.IsEmpty() ||
        Base->Purpose!=Purpose || Base->Priority!=Priority || Base->Background.IsNull() ||
        Base->bSafeForPrivacyPresentation!=bSafeForPrivacyPresentation ||
        !Base->Geometry.IsEmpty() || !Base->AnimatedGeometry.IsEmpty() ||
        !Base->BackgroundMasterSha256.Equals(BackgroundMasterSha256,ESearchCase::CaseSensitive) ||
        Base->BackgroundMaxEdge<=0 || Base->BackgroundMaxEdge>=BackgroundMaxEdge ||
        Base->Background.ToSoftObjectPath()==Background.ToSoftObjectPath())
    { Error=TEXT("The larger background must be another export of the same installed standard artwork."); return false; }
    return true;
}

bool UOGNativePresentationDefinition::ValidateDefinition_Implementation(FString& Error) const
{
    if (!Super::ValidateDefinition_Implementation(Error)) return false;
    const bool bSupplement=StandardEdition.Id.IsValid();
    if (bSupplement ? (StandardEdition.System!=System || StandardEdition.Id==DefinitionId || StandardEdition.MinimumVersion<1 ||
            !Geometry.IsEmpty() || !AnimatedGeometry.IsEmpty() || !Lights.IsEmpty() ||
            !PrivacyBackground.IsNull() || OGInstalledPresentation::HasAudio(Audio)) :
        (!StandardEdition.System.IsNone() || !StandardEdition.Id.IsEmpty() || StandardEdition.MinimumVersion!=1))
    { Error=TEXT("A larger presentation texture cannot replace a scene or change its privacy alternatives."); return false; }
    if (bSupplement || !BackgroundMasterSha256.IsEmpty() || BackgroundMaxEdge!=0)
    {
        bool bValid=BackgroundMasterSha256.Len()==64 &&
            BackgroundMasterSha256.Equals(BackgroundMasterSha256.ToLower(),ESearchCase::CaseSensitive);
        for (TCHAR C:BackgroundMasterSha256) if (!FChar::IsHexDigit(C)) { bValid=false; break; }
        if (!bValid || Background.IsNull() || BackgroundMaxEdge<=0 || !FMath::IsPowerOfTwo(BackgroundMaxEdge))
        { Error=TEXT("Presentation editions require an exact texture master and Android export size."); return false; }
    }
    if (System != TEXT("native_presentation") || Purpose.IsNone() ||
        !FiniteTransform(Camera) || !FiniteColor(AtmosphericColor) ||
        !FMath::IsFinite(HorizontalFieldOfView) || HorizontalFieldOfView <= 0.f || HorizontalFieldOfView >= 179.f ||
        !FMath::IsFinite(ExposureCompensation) || !FMath::IsFinite(CameraOrbitDegrees) ||
        !FMath::IsFinite(CameraOrbitPeriod) || CameraOrbitPeriod <= 0.f || CameraOrbitOrigin.ContainsNaN())
    {
        Error = TEXT("Presentation requires a purpose and finite authored camera, atmosphere, and motion parameters.");
        return false;
    }
    for (const auto& Layer : Geometry)
        if (Layer.Mesh.IsNull() || !FiniteTransform(Layer.Transform))
        { Error = TEXT("A presentation geometry layer requires a real native mesh and valid transform."); return false; }
    for (const auto& Layer : AnimatedGeometry)
        if (Layer.Mesh.IsNull() || !FiniteTransform(Layer.Transform) || !FMath::IsFinite(Layer.PlaybackRate) || Layer.PlaybackRate <= 0.f)
        { Error = TEXT("A presentation animated layer requires a real mesh and a positive finite playback rate."); return false; }
    for (const auto& Light : Lights)
        if (Light.Position.ContainsNaN() || !FiniteColor(Light.Color) ||
            !FMath::IsFinite(Light.Intensity) || Light.Intensity < 0.f || !FMath::IsFinite(Light.Radius) || Light.Radius <= 0.f)
        { Error = TEXT("Presentation light parameters must be finite and physically representable."); return false; }
    if (Background.IsNull() && Geometry.IsEmpty() && AnimatedGeometry.IsEmpty())
    { Error = TEXT("A native presentation definition must contain actual image or geometry content."); return false; }
    return true;
}

void UOGNativePresentationDefinition::GatherNativeAssets(bool bPrivacy, TArray<FSoftObjectPath>& Out) const
{
    Out.Reset();
    if (bPrivacy && !bSafeForPrivacyPresentation)
    {
        AddPath(Out, PrivacyBackground.ToSoftObjectPath());
        return;
    }
    AddPath(Out, Background.ToSoftObjectPath());
    for (const auto& Layer : Geometry)
    {
        AddPath(Out, Layer.Mesh.ToSoftObjectPath());
        for (const auto& Material : Layer.Materials) AddPath(Out, Material.ToSoftObjectPath());
    }
    for (const auto& Layer : AnimatedGeometry)
    {
        AddPath(Out, Layer.Mesh.ToSoftObjectPath());
        AddPath(Out, Layer.Animation.ToSoftObjectPath());
        for (const auto& Material : Layer.Materials) AddPath(Out, Material.ToSoftObjectPath());
    }
    AddPath(Out, Audio.SoftSound.ToSoftObjectPath());
    AddPath(Out, Audio.SoftAttenuation.ToSoftObjectPath());
    AddPath(Out, Audio.SoftHaptic.ToSoftObjectPath());
    if (Audio.Sound) AddPath(Out, FSoftObjectPath(Audio.Sound.Get()));
    if (Audio.Attenuation) AddPath(Out, FSoftObjectPath(Audio.Attenuation.Get()));
    if (Audio.Haptic) AddPath(Out, FSoftObjectPath(Audio.Haptic.Get()));
}

AOGNativePresentationStage::AOGNativePresentationStage()
{
    PrimaryActorTick.bCanEverTick = true;
    StageRoot = CreateDefaultSubobject<USceneComponent>(TEXT("PresentationRoot"));
    SetRootComponent(StageRoot);
    Capture = CreateDefaultSubobject<USceneCaptureComponent2D>(TEXT("PresentationCapture"));
    Capture->SetupAttachment(StageRoot);
    Capture->PrimitiveRenderMode = ESceneCapturePrimitiveRenderMode::PRM_UseShowOnlyList;
    Capture->CaptureSource = ESceneCaptureSource::SCS_FinalColorLDR;
    Capture->bCaptureEveryFrame = false;
    Capture->bCaptureOnMovement = false;
    Capture->ShowFlags.SetAtmosphere(false);
    Capture->ShowFlags.SetFog(false);
    Audio = CreateDefaultSubobject<UOGSemanticAudioRuntime>(TEXT("PresentationAudio"));
    SetActorEnableCollision(false);
}

bool AOGNativePresentationStage::InitializeScene(const UOGNativePresentationDefinition& InDefinition,
    const TSharedPtr<FOGDefinitionConsumerLease>& InSource, bool bInReducedMotion, FString& Error)
{
    if (Definition || !InSource || !InSource->ValidateResidency(Error) ||
        !InDefinition.ValidateDefinition(Error)) return false;
    TArray<FSoftObjectPath> Paths;
    InDefinition.GatherNativeAssets(false, Paths);
    for (const auto& Path : Paths)
        if (!InSource->ValidateAsset(Path, Error) || !Path.ResolveObject())
        { if (Error.IsEmpty()) Error = TEXT("A required native presentation asset was not loaded."); return false; }

    // Validate every layer before allocating components: partial scenes never publish as Ready.
    for (const auto& Layer : InDefinition.AnimatedGeometry)
        if (Layer.Animation.IsValid() && (!Layer.Mesh.IsValid() ||
            Layer.Mesh.Get()->GetSkeleton() != Layer.Animation.Get()->GetSkeleton()))
        { Error = TEXT("Presentation animation requires an exact compatible native skeleton."); return false; }
    Source = InSource;
    Definition = const_cast<UOGNativePresentationDefinition*>(&InDefinition);
    bReduced = bInReducedMotion;
    Audio->ConfigureRoutes(nullptr, nullptr, nullptr, nullptr, false, false);
    SetActorTickEnabled(false);
    if (OGInstalledPresentation::HasAudio(InDefinition.Audio))
    {
        auto Event=InDefinition.Audio;
        // An isolated title/lobby capture has no position in the player's
        // physical World. Never project a World source from the hidden stage.
        if (Event.bSpatial)
        { Error=TEXT("A presentation soundtrack needs a non-spatial source."); return false; }
        Event.bWorldOnly=false;
        Event.bUiEvent=true;
        if (!Audio->RegisterVerifiedEventDefinition(TEXT("presentation.scene"),Event,Source,Error)) return false;
        bSceneAudio=true;
    }
    // A painting can own real music and authored cues without paying for
    // a render target, extra camera pass, or a simulated World.
    if (InDefinition.Geometry.IsEmpty() && InDefinition.AnimatedGeometry.IsEmpty()) return true;
    Target = NewObject<UTextureRenderTarget2D>(this);
    Target->ClearColor = InDefinition.AtmosphericColor;
    Target->InitAutoFormat(1024, 1024);
    Capture->TextureTarget = Target;
    Capture->FOVAngle = InDefinition.HorizontalFieldOfView;
    Capture->SetRelativeTransform(InDefinition.Camera);
    Capture->PostProcessSettings.bOverride_AutoExposureBias = true;
    Capture->PostProcessSettings.AutoExposureBias = InDefinition.ExposureCompensation;

    auto PrepareGeometry = [this](UPrimitiveComponent* Part, const FTransform& Transform)
    {
        AddInstanceComponent(Part);
        Part->SetupAttachment(StageRoot);
        Part->SetRelativeTransform(Transform);
        Part->SetCollisionEnabled(ECollisionEnabled::NoCollision);
        Part->SetGenerateOverlapEvents(false);
        Part->SetCanEverAffectNavigation(false);
        Part->SetLightingChannels(false, false, true);
        Part->RegisterComponent();
        Capture->ShowOnlyComponent(Part);
    };
    for (const auto& Layer : InDefinition.Geometry)
    {
        auto* Part = NewObject<UStaticMeshComponent>(this);
        Part->SetStaticMesh(Layer.Mesh.Get());
        for (int32 I=0; I<Layer.Materials.Num(); ++I)
            if (Layer.Materials[I].IsValid()) Part->SetMaterial(I, Layer.Materials[I].Get());
        PrepareGeometry(Part, Layer.Transform);
    }
    for (const auto& Layer : InDefinition.AnimatedGeometry)
    {
        auto* Part = NewObject<USkeletalMeshComponent>(this);
        Part->SetSkeletalMesh(Layer.Mesh.Get());
        for (int32 I=0; I<Layer.Materials.Num(); ++I)
            if (Layer.Materials[I].IsValid()) Part->SetMaterial(I, Layer.Materials[I].Get());
        PrepareGeometry(Part, Layer.Transform);
        if (Layer.Animation.IsValid())
        {
            Part->PlayAnimation(Layer.Animation.Get(), true);
            Part->SetPlayRate(Layer.PlaybackRate);
            Part->bPauseAnims = bReduced;
        }
        AnimatedParts.Add(Part);
    }
    for (const auto& Light : InDefinition.Lights)
    {
        auto* Part = NewObject<UPointLightComponent>(this);
        AddInstanceComponent(Part);
        Part->SetupAttachment(StageRoot);
        Part->SetRelativeLocation(Light.Position);
        Part->SetLightColor(Light.Color);
        Part->SetIntensity(Light.Intensity);
        Part->SetAttenuationRadius(Light.Radius);
        Part->LightingChannels.bChannel0 = false;
        Part->LightingChannels.bChannel2 = true;
        Part->RegisterComponent();
    }
    return true;
}

void AOGNativePresentationStage::ApplyProfile(const FOGPlayerProfileSettings& Profile)
{
    if (Audio) Audio->ApplyProfile(Profile);
}

FOGSemanticCaptionProjection AOGNativePresentationStage::ReadCaption() const
{
    return bActive && bSceneAudio && Audio ? Audio->GetCurrentCaption() : FOGSemanticCaptionProjection();
}

void AOGNativePresentationStage::SetPresentationActive(bool bInActive, bool bInReduced)
{
    const bool bChanged=bActive!=bInActive;
    bActive=bInActive;
    bReduced=bInReduced;
    const bool bMoveCamera=bActive && !bReduced && Target && Definition &&
        !FMath::IsNearlyZero(Definition->CameraOrbitDegrees);
    SetActorTickEnabled(bMoveCamera);
    for (auto* Part : AnimatedParts) if (Part) Part->bPauseAnims = !bActive || bReduced;
    Capture->bCaptureEveryFrame = bMoveCamera || (Target && bActive && !bReduced && !AnimatedParts.IsEmpty());
    if (Target && bActive && !Capture->bCaptureEveryFrame) Capture->CaptureScene();
    if (!bChanged || !bSceneAudio || !Audio) return;
    if (bActive && !bAudioAttempted)
    {
        // Mark before dispatch: callbacks can change the scene synchronously.
        bAudioAttempted=true;
        Audio->PlaySemanticEvent(TEXT("presentation.scene"));
    }
    else if (bAudioAttempted)
    {
        // Preserve the actual instance and caption clock, including pending
        // sources. A finished one-shot never restarts after a settings edit.
        Audio->PauseSemanticEvent(TEXT("presentation.scene"),!bActive);
    }
}

void AOGNativePresentationStage::SetViewportAspect(float Aspect)
{
    if (!Target || !FMath::IsFinite(Aspect) || Aspect <= 0.f || FMath::IsNearlyEqual(Aspect, ViewportAspect, .01f)) return;
    ViewportAspect = Aspect;
    // A native render-resolution choice, not a content/body/World-scale restriction.
    const int32 Width = Aspect >= 1.f ? 1024 : FMath::Max(1, FMath::RoundToInt(1024.f * Aspect));
    const int32 Height = Aspect >= 1.f ? FMath::Max(1, FMath::RoundToInt(1024.f / Aspect)) : 1024;
    Target->ResizeTarget(Width, Height);
    if (bActive && !Capture->bCaptureEveryFrame) Capture->CaptureScene();
}

void AOGNativePresentationStage::Tick(float DeltaSeconds)
{
    Super::Tick(DeltaSeconds);
    if (!Definition || !bActive || bReduced || !FMath::IsFinite(DeltaSeconds) || DeltaSeconds < 0.f) return;
    PresentationSeconds += DeltaSeconds;
    if (!FMath::IsNearlyZero(Definition->CameraOrbitDegrees))
    {
        const double Angle = FMath::Sin(PresentationSeconds * 2. * PI / Definition->CameraOrbitPeriod) * Definition->CameraOrbitDegrees;
        const FQuat Rotation(FVector::UpVector, FMath::DegreesToRadians(Angle));
        FTransform Camera = Definition->Camera;
        Camera.SetLocation(Definition->CameraOrbitOrigin + Rotation.RotateVector(Camera.GetLocation() - Definition->CameraOrbitOrigin));
        Camera.SetRotation(Rotation * Camera.GetRotation());
        Capture->SetRelativeTransform(Camera);
    }
}

void AOGNativePresentationStage::EndPlay(const EEndPlayReason::Type Reason)
{
    Audio->CancelOwnedPresentation();
    Audio->UnregisterEventDefinition(TEXT("presentation.scene"));
    Capture->TextureTarget = nullptr;
    Capture->bCaptureEveryFrame = false;
    for (auto* Part : AnimatedParts) if (Part) Part->Stop();
    AnimatedParts.Reset();
    TInlineComponentArray<UPrimitiveComponent*> Parts;
    GetComponents(Parts);
    for (auto* Part : Parts)
    {
        for (int32 I=0; I<Part->GetNumMaterials(); ++I) Part->SetMaterial(I, nullptr);
        if (auto* Mesh = Cast<UStaticMeshComponent>(Part)) Mesh->SetStaticMesh(nullptr);
        if (auto* Mesh = Cast<USkeletalMeshComponent>(Part))
        { Mesh->SetAnimation(nullptr); Mesh->SetSkeletalMesh(nullptr); }
        Part->DestroyComponent();
    }
    Definition = nullptr;
    Target = nullptr;
    Source.Reset();
    Super::EndPlay(Reason);
}

void UOGNativePresentationBackdrop::Configure(FName InPurpose)
{
    if (Purpose != InPurpose)
    {
        ReleaseTitlePlate();
        ReleaseScene();
        Purpose = InPurpose;
        bRefreshPending = true;
    }
}

void UOGNativePresentationBackdrop::NativeOnInitialized()
{
    Super::NativeOnInitialized();
    SetVisibility(ESlateVisibility::HitTestInvisible);
    if (WidgetTree && !WidgetTree->RootWidget)
    {
        SceneImage = WidgetTree->ConstructWidget<UImage>();
        SceneImage->SetVisibility(ESlateVisibility::HitTestInvisible);
        SceneImage->SetOpacity(0.f);
        WidgetTree->RootWidget = SceneImage;
    }
}

void UOGNativePresentationBackdrop::NativeConstruct()
{
    Super::NativeConstruct();
    bAppInactive=bBackground=false;
    BackgroundHandle=FCoreDelegates::ApplicationWillEnterBackgroundDelegate.AddWeakLambda(this,
        [this](){ bBackground=true; RefreshStagePlayback(); });
    ForegroundHandle=FCoreDelegates::ApplicationHasEnteredForegroundDelegate.AddWeakLambda(this,
        [this](){ bBackground=false; RefreshStagePlayback(); });
    DeactivateHandle=FCoreDelegates::ApplicationWillDeactivateDelegate.AddWeakLambda(this,
        [this](){ bAppInactive=true; RefreshStagePlayback(); });
    ReactivateHandle=FCoreDelegates::ApplicationHasReactivatedDelegate.AddWeakLambda(this,
        [this](){ bAppInactive=false; RefreshStagePlayback(); });
    FOGPlayerProfileSettings Profile;
    FString Error;
    if (!FOGPlayerProfileSettingsService::Load(FOGPlayerProfileSettingsService::DefaultProfilePath(), Profile, Error))
        Profile.bSfwPresentation = true;
    ApplyProfile(Profile);
    ProfileHandle = FOGPlayerProfileSettingsService::OnSettingsChanged().AddUObject(this, &ThisClass::ApplyProfile);
    if (auto* Library = UOGDefinitionLibrary::Get())
        DefinitionsHandle = Library->OnDefinitionsChanged.AddUObject(this, &ThisClass::HandleDefinitionsChanged);
    Core = GetGameInstance() ? GetGameInstance()->GetSubsystem<UOGGameCoreSubsystem>() : nullptr;
    if (Core.IsValid()) RuntimeReleaseHandle = Core->OnCanonicalRuntimeReleasing.AddUObject(this, &ThisClass::HandleRuntimeRelease);
    bRefreshPending = true;
}

void UOGNativePresentationBackdrop::NativeDestruct()
{
    FCoreDelegates::ApplicationWillEnterBackgroundDelegate.Remove(BackgroundHandle);
    FCoreDelegates::ApplicationHasEnteredForegroundDelegate.Remove(ForegroundHandle);
    FCoreDelegates::ApplicationWillDeactivateDelegate.Remove(DeactivateHandle);
    FCoreDelegates::ApplicationHasReactivatedDelegate.Remove(ReactivateHandle);
    if (auto* Library = UOGDefinitionLibrary::Get()) Library->OnDefinitionsChanged.Remove(DefinitionsHandle);
    FOGPlayerProfileSettingsService::OnSettingsChanged().Remove(ProfileHandle);
    if (Core.IsValid()) Core->OnCanonicalRuntimeReleasing.Remove(RuntimeReleaseHandle);
    DefinitionsHandle.Reset(); ProfileHandle.Reset(); RuntimeReleaseHandle.Reset();
    ReleaseTitlePlate();
    ReleaseScene(); Core.Reset();
    Super::NativeDestruct();
}

void UOGNativePresentationBackdrop::ReleaseScene()
{
    ReleaseHigherBackground();
    HigherCandidate.Reset();
    bHigherFailed=false;
    ++LoadGeneration;
    if (PendingLoad) { PendingLoad->CancelHandle(); PendingLoad.Reset(); }
    if (SceneImage) { SceneImage->SetBrush(FSlateBrush()); SceneImage->SetOpacity(0.f); }
    if (Stage) { Stage->SetPresentationActive(false, true); Stage->Destroy(); Stage = nullptr; }
    SelectedDefinition = nullptr;
    Source.Reset();
    LoadState = EOGNativePresentationLoadState::Neutral;
}

void UOGNativePresentationBackdrop::HandleRuntimeRelease() { ReleaseScene(); bRefreshPending = true; }
void UOGNativePresentationBackdrop::HandleDefinitionsChanged(int64) { bRefreshPending = true; }

void UOGNativePresentationBackdrop::ApplyProfile(const FOGPlayerProfileSettings& Profile)
{
    if (bPrivacy != Profile.bSfwPresentation)
    {
        // Privacy changes remove the old image immediately, before any asynchronous replacement.
        ReleaseScene(); bRefreshPending = true;
    }
    PresentationProfile=Profile;
    bPrivacy = Profile.bSfwPresentation;
    bReducedMotion = Profile.bReducedMotion;
    if (bReducedMotion) { Phase = 0.f; if (TitlePlate) PlateReveal = 1.f; }
    if (auto Cached = GetCachedWidget()) Cached->Invalidate(EInvalidateWidgetReason::Paint);
    if (Stage) Stage->ApplyProfile(PresentationProfile);
    RefreshStagePlayback();
}

void UOGNativePresentationBackdrop::RecordFailure(const FString& Detail)
{
    UE_LOG(LogTemp, Warning, TEXT("Native presentation [%s]: %s"), *Purpose.ToString(), *Detail);
    ReleaseScene();
    LoadState = EOGNativePresentationLoadState::Unavailable;
}

void UOGNativePresentationBackdrop::RefreshDefinition()
{
    bRefreshPending = false;
    auto* Library = UOGDefinitionLibrary::Get();
    if (!Library) return;
    TArray<UDataAsset*> Definitions;
    Library->List(TEXT("native_presentation"), UOGNativePresentationDefinition::StaticClass(), Definitions);
    UOGNativePresentationDefinition* Best = nullptr;
    bool bAmbiguous = false;
    for (auto* Asset : Definitions)
        if (auto* Candidate = Cast<UOGNativePresentationDefinition>(Asset);
            Candidate && Candidate->Purpose == Purpose && !Candidate->StandardEdition.Id.IsValid())
        {
            if (!Best || Candidate->Priority > Best->Priority) { Best = Candidate; bAmbiguous = false; }
            else if (Candidate->Priority == Best->Priority) bAmbiguous = true;
        }
    if (bAmbiguous) { RecordFailure(TEXT("Installed presentations have ambiguous selection priority.")); return; }
    UOGNativePresentationDefinition* Higher=nullptr;
    if (Best && Best->BackgroundMaxEdge>0)
        for (auto* Asset:Definitions)
            if (auto* Extra=Cast<UOGNativePresentationDefinition>(Asset);
                Extra && Extra->StandardEdition.Id==Best->DefinitionId && Extra->Purpose==Purpose)
            {
                if (Higher) { Higher=nullptr; break; } // never arbitrate conflicting replacements
                Higher=Extra;
            }
    if (Best == SelectedDefinition && Source)
    {
        if (HigherCandidate.Get()!=Higher) ReleaseHigherBackground();
        HigherCandidate=Higher;
        bHigherFailed=false;
        return;
    }
    ReleaseScene();
    HigherCandidate=Higher;
    if (!Best) return; // A useful neutral application never requires optional individual content.
    FString Error;
    if (!Best->ValidateDefinition(Error)) { RecordFailure(Error); return; }
    auto Lease = Library->AcquireConsumer(TEXT("native_presentation"), Best->DefinitionId, Best,
        Core.IsValid() ? Core->GetOptionalPackageHost() : nullptr, Error);
    if (!Lease) { RecordFailure(Error); return; }
    TArray<FSoftObjectPath> Paths;
    Best->GatherNativeAssets(bPrivacy, Paths);
    if (Paths.IsEmpty()) return; // No privacy replacement is authored; keep the neutral layer.
    for (const auto& Path : Paths) if (!Lease->ValidateAsset(Path, Error)) { RecordFailure(Error); return; }
    Source = TSharedPtr<FOGDefinitionConsumerLease>(Lease.Release());
    SelectedDefinition = Best;
    LoadState = EOGNativePresentationLoadState::Loading;
    const uint64 Expected = LoadGeneration;
    PendingLoad = UAssetManager::GetStreamableManager().RequestAsyncLoad(Paths,
        FStreamableDelegate::CreateWeakLambda(this, [this, Expected]() { CompleteLoad(Expected); }));
    if (!PendingLoad) RecordFailure(TEXT("Native asset request could not be created."));
}

void UOGNativePresentationBackdrop::CompleteLoad(uint64 Expected)
{
    if (Expected != LoadGeneration || !SelectedDefinition || !Source || !SceneImage) return;
    FString Error;
    if (!Source->ValidateResidency(Error)) { RecordFailure(Error); return; }
    TArray<FSoftObjectPath> Paths;
    SelectedDefinition->GatherNativeAssets(bPrivacy, Paths);
    for (const auto& Path : Paths)
        if (!Source->ValidateAsset(Path, Error) || !Path.ResolveObject())
        { RecordFailure(Error.IsEmpty() ? TEXT("An authored presentation asset is unavailable.") : Error); return; }
    const bool bPrivateImage=bPrivacy && !SelectedDefinition->bSafeForPrivacyPresentation;
    const bool bGeometry=!bPrivateImage &&
        (!SelectedDefinition->Geometry.IsEmpty() || !SelectedDefinition->AnimatedGeometry.IsEmpty());
    if (!bGeometry)
    {
        UTexture2D* Image=bPrivateImage?SelectedDefinition->PrivacyBackground.Get():SelectedDefinition->Background.Get();
        if (!Image) { RecordFailure(TEXT("Authored presentation image did not resolve.")); return; }
        SceneImage->SetBrushFromTexture(Image, true);
    }
    if (bGeometry || (!bPrivateImage && OGInstalledPresentation::HasAudio(SelectedDefinition->Audio)))
    {
        auto* World=GetWorld();
        if (!World) { RecordFailure(TEXT("The presentation World was released.")); return; }
        FActorSpawnParameters Spawn;
        Spawn.ObjectFlags |= RF_Transient;
        Spawn.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
        Stage = World->SpawnActor<AOGNativePresentationStage>(AOGNativePresentationStage::StaticClass(),
            FVector(0.,0.,-220000.), FRotator::ZeroRotator, Spawn);
        if (!Stage || !Stage->InitializeScene(*SelectedDefinition, Source, bReducedMotion, Error))
        { RecordFailure(Error.IsEmpty() ? TEXT("Native presentation stage allocation failed.") : Error); return; }
        Stage->ApplyProfile(PresentationProfile);
        if (bGeometry)
        {
            FSlateBrush Brush;
            Brush.SetResourceObject(Stage->GetTexture());
            Brush.ImageSize = FVector2D(1024.f,1024.f);
            SceneImage->SetBrush(Brush);
        }
    }
    SceneImage->SetOpacity(1.f);
    LoadState = EOGNativePresentationLoadState::Ready;
    ReleaseTitlePlate();
    RefreshStagePlayback();
    // Keep the handle as a residency reference until components and brushes are released.
}

void UOGNativePresentationBackdrop::ReleaseHigherBackground()
{
    if (!HigherLoad && !HigherSource && !bHigherShown) return;
    ++HigherGeneration;
    if (bHigherShown && SceneImage)
    {
        // The ordinary scene stays leased, including its audio and timing.
        // Never replace a privacy image with the unredacted standard.
        UTexture2D* Image=SelectedDefinition && (!bPrivacy || SelectedDefinition->bSafeForPrivacyPresentation)
            ? SelectedDefinition->Background.Get():nullptr;
        if (Image) SceneImage->SetBrushFromTexture(Image,true);
        else SceneImage->SetBrush(FSlateBrush());
    }
    bHigherShown=false;
    if (HigherLoad) { HigherLoad->CancelHandle(); HigherLoad.Reset(); }
    HigherSource.Reset();
}

void UOGNativePresentationBackdrop::RefreshHigherBackground()
{
    auto* Extra=HigherCandidate.Get();
    if (!MayPresent() || bHigherFailed || !Extra || !SelectedDefinition || !Source || !SceneImage ||
        LoadState!=EOGNativePresentationLoadState::Ready || !Core.IsValid() ||
        (bPrivacy && !SelectedDefinition->bSafeForPrivacyPresentation) ||
        !SelectedDefinition->Geometry.IsEmpty() || !SelectedDefinition->AnimatedGeometry.IsEmpty() ||
        !SelectedDefinition->Background.Get())
    { ReleaseHigherBackground(); return; }
    const auto Pressure=FOGPhoneWorkPressure::Current();
    if (Pressure.bHold || Pressure.bConserve)
    { ReleaseHigherBackground(); return; }
    FString Error;
    if (HigherSource)
    {
        if (!HigherSource->ValidateResidency(Error))
        { ReleaseHigherBackground(); bHigherFailed=true; }
        return;
    }

    // Reserve headroom in the decision for an uncompressed full texture,
    // its mip chain, upload and transient decode. The measured export edge
    // bounds this optional image only; it is not a fixed texture-size cap.
    if (Extra->BackgroundMaxEdge<=0) return;
    const uint64 Edge=static_cast<uint64>(Extra->BackgroundMaxEdge);
    if (Edge>Pressure.WorkBytes/(16*Edge)) return;
    auto* Library=UOGDefinitionLibrary::Get();
    const FSoftObjectPath Path=Extra->Background.ToSoftObjectPath();
    if (!Library || Path.IsNull() || !Extra->ValidateDefinition(Error) ||
        Library->Resolve(Extra->System,Extra->DefinitionId)!=Extra ||
        Library->Resolve(Extra->System,Extra->StandardEdition.Id)!=SelectedDefinition)
    { bHigherFailed=true; return; }
    auto Lease=Library->AcquireConsumer(Extra->System,Extra->DefinitionId,Extra,Core->GetOptionalPackageHost(),Error);
    if (!Lease || !Lease->ValidateAsset(Path,Error)) { bHigherFailed=true; return; }
    HigherSource=MakeShareable(Lease.Release());
    const uint64 Expected=++HigherGeneration;
    TArray<FSoftObjectPath> Request;
    Request.Add(Path);
    auto Handle=UAssetManager::GetStreamableManager().RequestAsyncLoad(Request,
        FStreamableDelegate::CreateWeakLambda(this,[this,Expected]() { CompleteHigherBackground(Expected); }));
    if (Expected!=HigherGeneration) { if (Handle) Handle->CancelHandle(); return; }
    HigherLoad=MoveTemp(Handle);
    if (!HigherLoad) { ReleaseHigherBackground(); bHigherFailed=true; }
}

void UOGNativePresentationBackdrop::CompleteHigherBackground(uint64 Expected)
{
    if (Expected!=HigherGeneration || !HigherSource) return;
    const auto Pressure=FOGPhoneWorkPressure::Current();
    if (!MayPresent() || Pressure.bHold || Pressure.bConserve)
    { ReleaseHigherBackground(); return; }
    const auto* Extra=HigherCandidate.Get();
    auto* Standard=SelectedDefinition.Get();
    auto* Original=Standard?Standard->Background.Get():nullptr;
    auto* Replacement=Extra?Extra->Background.Get():nullptr;
    auto* Library=UOGDefinitionLibrary::Get();
    FString Error;
    if (!Original || !Replacement || !Library || !SceneImage || !Source ||
        LoadState!=EOGNativePresentationLoadState::Ready ||
        (bPrivacy && !Standard->bSafeForPrivacyPresentation) ||
        Library->Resolve(Extra->System,Extra->DefinitionId)!=Extra ||
        Library->Resolve(Extra->System,Extra->StandardEdition.Id)!=Standard ||
        !Source->ValidateResidency(Error) || !HigherSource->ValidateResidency(Error) ||
        !HigherSource->ValidateAsset(Extra->Background.ToSoftObjectPath(),Error) ||
        Replacement->GetPathName()!=Extra->Background.ToSoftObjectPath().ToString() ||
        Original->GetSizeX()<1 || Original->GetSizeY()<1 ||
        Replacement->GetSizeX()<=Original->GetSizeX() || Replacement->GetSizeY()<=Original->GetSizeY() ||
        FMath::Max(Replacement->GetSizeX(),Replacement->GetSizeY())>Extra->BackgroundMaxEdge ||
        int64(Original->GetSizeX())*Replacement->GetSizeY()!=int64(Original->GetSizeY())*Replacement->GetSizeX() ||
        Original->SRGB!=Replacement->SRGB)
    { ReleaseHigherBackground(); bHigherFailed=true; return; }
    // Only swap the resource. Preserve the standard authored brush metrics.
    SceneImage->SetBrushFromTexture(Replacement,false);
    bHigherShown=true;
}

void UOGNativePresentationBackdrop::SetPresentationActive(bool bInActive)
{
    if (bActive == bInActive) return;
    bActive = bInActive;
    RefreshStagePlayback();
}

void UOGNativePresentationBackdrop::RefreshStagePlayback()
{
    if (!MayPresent()) ReleaseHigherBackground();
    if (!Stage) return;
    const bool bPlay=MayPresent() && LoadState==EOGNativePresentationLoadState::Ready;
    FString Error;
    if (bPlay && (!Source || !Source->ValidateResidency(Error))) { RecordFailure(Error); return; }
    Stage->SetPresentationActive(bPlay,bReducedMotion);
}

FOGSemanticCaptionProjection UOGNativePresentationBackdrop::ReadCaption() const
{
    if (MayPresent() && Stage && LoadState==EOGNativePresentationLoadState::Ready && IsVisible())
        return Stage->ReadCaption();
    return {};
}

TOptional<float> UOGNativePresentationBackdrop::GetAssetLoadProgress() const
{
    if (LoadState == EOGNativePresentationLoadState::Loading && PendingLoad)
        return FMath::Clamp(PendingLoad->GetProgress(), 0.f, 1.f);
    if (LoadState == EOGNativePresentationLoadState::Ready) return 1.f;
    return {};
}

void UOGNativePresentationBackdrop::NativeTick(const FGeometry& Geometry, float Delta)
{
    Super::NativeTick(Geometry, Delta);
    if (bRefreshPending && MayPresent()) RefreshDefinition();
    FString Error;
    if (Source && !Source->ValidateResidency(Error)) { RecordFailure(Error); return; }
    if (HigherSource || HigherCandidate.IsValid()) RefreshHigherBackground();
    if (Stage && Geometry.GetLocalSize().Y > UE_SMALL_NUMBER)
        Stage->SetViewportAspect(Geometry.GetLocalSize().X / Geometry.GetLocalSize().Y);
    if (MayPresent() && MayUseBundledPlate() && !bPlateRequested)
        PrepareTitlePlate();
    if (MayPresent() && TitlePlate && !bReducedMotion && FMath::IsFinite(Delta) && Delta > 0.f)
    {
        Phase = FMath::Fmod(Phase + Delta * .10f, 2.f * PI);
        PlateReveal = FMath::Min(1.f, PlateReveal + Delta * 2.7f);
        if (auto Cached = GetCachedWidget()) Cached->Invalidate(EInvalidateWidgetReason::Paint);
    }
}

int32 UOGNativePresentationBackdrop::NativePaint(const FPaintArgs& Args, const FGeometry& Geometry,
    const FSlateRect& Clip, FSlateWindowElementList& Elements, int32 Layer, const FWidgetStyle& Style, bool Enabled) const
{
    const FVector2D Size = Geometry.GetLocalSize();
    // Slate has already drawn the UImage child for installed presentations. Never
    // cover the active scene with the opaque neutral underlay or a second image.
    if (LoadState == EOGNativePresentationLoadState::Ready)
        return Super::NativePaint(Args, Geometry, Clip, Elements, Layer, Style, Enabled);
    TArray<FSlateGradientStop> Stops;
    Stops.Emplace(FVector2D(0,0), FLinearColor(.025f,.03f,.045f,1));
    Stops.Emplace(FVector2D(0,Size.Y), FLinearColor(.004f,.006f,.012f,1));
    FSlateDrawElement::MakeGradient(Elements, Layer, Geometry.ToPaintGeometry(), Stops, Orient_Vertical);
    const int32 ChildLayer = Super::NativePaint(Args, Geometry, Clip, Elements, Layer+1, Style, Enabled);
    if (TitlePlate && MayUseBundledPlate())
        return PaintTitlePlate(Geometry, Elements, ChildLayer + 1, Style.GetColorAndOpacityTint().A);
    // No procedural stand-in for missing artwork or for a non-Home destination.
    return ChildLayer;
}
