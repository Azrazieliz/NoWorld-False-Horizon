#include "UI/OGGate12CharacterPreviewStage.h"
#include "UI/OGGate12CharacterPreviewConfiguration.h"
#include "Characters/OGCharacterAppearanceComponent.h"
#include "Materials/MaterialInstanceDynamic.h"

#include "Components/SceneComponent.h"
#include "Components/SceneCaptureComponent2D.h"
#include "Components/StaticMeshComponent.h"
#include "Runtime/OGPlayerProfileSettings.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Engine/World.h"
#include "Engine/GameInstance.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "UI/OGGate12CharacterVisualCatalog.h"
#include "GameFramework/Pawn.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/PointLightComponent.h"
#include "Engine/SkeletalMesh.h"
#include "Kismet/KismetRenderingLibrary.h"
#include "World/OGStartingRegionPresentation.h"

AOGGate12CharacterPreviewStage::AOGGate12CharacterPreviewStage()
{
    PrimaryActorTick.bCanEverTick = true;
    PrimaryActorTick.bStartWithTickEnabled = false;
    PrimaryActorTick.TickInterval = 1.f/30.f;
    StageRoot = CreateDefaultSubobject<USceneComponent>(TEXT("PresentationRoot"));
    RootComponent = StageRoot;
    ModelTurntable = CreateDefaultSubobject<USceneComponent>(TEXT("RealModelTurntable"));
    ModelTurntable->SetupAttachment(StageRoot);
    Capture = CreateDefaultSubobject<USceneCaptureComponent2D>(TEXT("LiveCharacterCapture"));
    Capture->SetupAttachment(StageRoot);
    Capture->SetRelativeLocation(FVector(-360.f, 0.f, 145.f));
    Capture->SetRelativeRotation(FRotator(-5.f, 0.f, 0.f));
    Capture->FOVAngle = 31.f;
    Capture->PrimitiveRenderMode = ESceneCapturePrimitiveRenderMode::PRM_UseShowOnlyList;
    Capture->bCaptureEveryFrame = true;
    Capture->bCaptureOnMovement = false;
    // SceneColorHDR stores INVERSE opacity in alpha. A native UI material
    // converts it to ordinary premultiplied opacity, removing the black
    // rectangular scene-capture surface without removing any real geometry.
    Capture->CaptureSource = ESceneCaptureSource::SCS_SceneColorHDR;
    // The game's World exposure does not control this isolated Ruler
    // stage; correct dark QA/owned captures at the camera, not by
    // replacing user-authored textures, material slots, or world lighting.
    Capture->PostProcessBlendWeight = 1.f;
    Capture->PostProcessSettings.bOverride_AutoExposureBias = true;
    Capture->PostProcessSettings.AutoExposureBias = 1.15f;
    SetActorEnableCollision(false);
}

bool AOGGate12CharacterPreviewStage::InitializeApprovedPreview(
    const TSoftClassPtr<AActor>& PreviewSource,
    const FOGEntityId& RulerId,
    const FOGContentId& IdentityId,
    const FOGContentId& VersionId,
    const FOGEntityId& ManifestationId,
    bool bSfwPresentation)
{
    ReleasePreview();
    UWorld* World = GetWorld();
    if (!World || PreviewSource.IsNull() || !RulerId.IsValid() || !IdentityId.IsValid() ||
        !VersionId.IsValid() || !ManifestationId.IsValid()) return false;
    const FSoftObjectPath ClassPath=PreviewSource.ToSoftObjectPath();
    auto* GI=World->GetGameInstance();
    auto* Core=GI?GI->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
    FOGEntityId ContractOwner;
    if (!UOGCharacterAppearanceComponent::IsCurrentVisualCopy(Core,RulerId,IdentityId,VersionId,ManifestationId,&ContractOwner))
        return false;
    TUniquePtr<FOGDefinitionConsumerLease> Lease;
    if (auto* Library=UOGDefinitionLibrary::Get())
        if (auto* Published=Cast<UOGGate12CharacterVisualCatalog>(Library->Resolve(TEXT("character_visual"),VersionId)))
        {
            if (!Core || Published->Entries.Num()!=1 || Published->Entries[0].IdentityId!=IdentityId ||
                Published->Entries[0].VersionId!=VersionId ||
                Published->Entries[0].GenuineCharacterPreviewClass.ToSoftObjectPath()!=ClassPath)
                return false;
            FString Error;
            Lease=Library->AcquireConsumer(TEXT("character_visual"),VersionId,Published,
                Core->GetOptionalPackageHost(),Error);
            if (!Lease || !Lease->ValidateAsset(ClassPath,Error)) return false;
        }

    FString BaseError;
    if (!Lease) Lease=FOGDefinitionConsumerLease::ForBase(Core->GetOptionalPackageHost(),ClassPath,BaseError);
    if (!Lease) return false;

    // Never load a package class without exact residency proof or spawn a
    // second gameplay Pawn in a presentation-only preview.
    const auto PinnedClass=PreviewSource;
    UClass* PreviewClass=PinnedClass.LoadSynchronous();
    if (!PreviewClass || FSoftObjectPath(PreviewClass)!=ClassPath ||
        PreviewClass->IsChildOf(APawn::StaticClass()) ||
        !PreviewClass->ImplementsInterface(UOGGate12CharacterPreviewConfiguration::StaticClass()))
        return false;
    if (!UOGCharacterAppearanceComponent::IsCurrentVisualCopy(Core,RulerId,IdentityId,VersionId,ManifestationId,&ContractOwner) ||
        !Lease->ValidateResidency(BaseError) || !Lease->ValidateAsset(ClassPath,BaseError)) return false;
    PreviewClassPath=ClassPath;
    PreviewDefinitionLease=MoveTemp(Lease);
    PreviewCore=Core;
    Core->OnCanonicalRuntimeReleasing.RemoveAll(this);
    Core->OnCanonicalRuntimeReleasing.AddUObject(this,&ThisClass::ReleasePreview);

    RenderTarget = NewObject<UTextureRenderTarget2D>(this, NAME_None, RF_Transient);
    if (!RenderTarget) { ReleasePreview(); return false; }
    RenderTarget->ClearColor = FLinearColor(0.f, 0.f, 0.f, 1.f);
    RenderTarget->InitAutoFormat(512, 768);
    RenderTarget->UpdateResourceImmediate(true);
    Capture->TextureTarget = RenderTarget;

    FActorSpawnParameters Params;
    Params.SpawnCollisionHandlingOverride =
        ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
    Params.Owner = this;
    PreviewActor = World->SpawnActor<AActor>(
        PreviewClass, GetActorLocation(), FRotator(0.f, 180.f, 0.f), Params);
    if (!IsValid(PreviewActor) || !PreviewDefinitionLease || PreviewCore.Get()!=Core)
    {
        ReleasePreview();
        return false;
    }
    PreviewActor->SetActorEnableCollision(false);
    // A blueprint must bind actual owned appearance and Privacy before
    // anything is captured, or we refuse to render an incorrect outfit.
    if (!IOGGate12CharacterPreviewConfiguration::Execute_ConfigureOwnedPreview(
            PreviewActor, RulerId, IdentityId, VersionId, ManifestationId,
            bSfwPresentation) || !IsValid(PreviewActor) || PreviewActor->GetActorEnableCollision() ||
        !UOGCharacterAppearanceComponent::IsCurrentVisualCopy(Core,RulerId,IdentityId,VersionId,ManifestationId,&ContractOwner))
    {
        ReleasePreview();
        return false;
    }
    PreviewActor->AttachToComponent(ModelTurntable,
        FAttachmentTransformRules::KeepWorldTransform);
    if (!ValidatePreviewSource()) return false;
    Capture->ShowOnlyActorComponents(PreviewActor, true);
    FitActualGeometry();
    FOGPlayerProfileSettings InspectionProfile; FString InspectionError;
    if (FOGPlayerProfileSettingsService::Load(FOGPlayerProfileSettingsService::DefaultProfilePath(),InspectionProfile,InspectionError))
        ApplyInspectionProfile(InspectionProfile);
    FOGPlayerProfileSettingsService::OnSettingsChanged().Remove(InspectionProfileHandle);
    InspectionProfileHandle=FOGPlayerProfileSettingsService::OnSettingsChanged().AddUObject(this,&ThisClass::ApplyInspectionProfile);
    Capture->bCaptureEveryFrame=true;
    SetActorTickInterval(1.f/30.f);
    SetActorTickEnabled(PreviewDefinitionLease.IsValid());
    Capture->CaptureScene();
    return true;
}

bool AOGGate12CharacterPreviewStage::IsDevelopmentQaClassAllowed(
    const UClass* SourceQaClass)
{
#if UE_BUILD_SHIPPING
    return false;
#else
    // Explicit fixture allowlist: no arbitrary Pawn, no fake canonical IDs,
    // and no unaccepted Alter identity/appearance substitution.
    return SourceQaClass &&
        SourceQaClass->IsChildOf(AOGWorldPrototypeCharacter::StaticClass()) &&
        SourceQaClass->GetPathName() ==
        TEXT("/Game/Experimental/LuminousValentineV3/RuntimeQA_20261011/"
             "BP_LuminousValentineV3_CLOTHED_RuntimeQA."
             "BP_LuminousValentineV3_CLOTHED_RuntimeQA_C");
#endif
}

bool AOGGate12CharacterPreviewStage::InitializeDevelopmentQaPreview(
    UClass* SourceQaClass)
{
#if UE_BUILD_SHIPPING
    return false;
#else
    ReleasePreview();
    UWorld* World = GetWorld();
    if (!World || !World->IsGameWorld() ||
        !IsDevelopmentQaClassAllowed(SourceQaClass) ||
        !Capture)
        return false;

    RenderTarget = NewObject<UTextureRenderTarget2D>(this, NAME_None, RF_Transient);
    if (!RenderTarget) return false;
    RenderTarget->ClearColor = FLinearColor(0.f, 0.f, 0.f, 1.f);
    RenderTarget->InitAutoFormat(512, 768);
    RenderTarget->UpdateResourceImmediate(true);
    Capture->TextureTarget = RenderTarget;

    // Assemble only the exact 45 authentic source skeletal mesh components
    // used by the verified experimental QA Blueprint. DO NOT spawn that Pawn:
    // its BeginPlay would register World runtime, create input and touch UI.
    struct FSourcePart { int32 Mesh; int32 Primitive; };
    static constexpr FSourcePart SourceParts[] =
    {
        {0,0},{0,1},{0,2},{1,0},{2,0},
        {3,0},{3,1},{3,2},{3,3},{3,4},{3,5},
        {3,6},{3,7},{3,8},{3,9},{3,10},{3,11},
        {4,0},{4,1},{4,2},{4,3},{4,4},{4,5},
        {4,6},{4,7},{4,8},{4,9},{4,10},{4,11},
        {5,0},{5,1},{5,2},{5,3},{5,4},{5,5},
        {5,6},{5,7},{5,8},{5,9},{5,10},{5,11},
        {5,12},{5,13},{5,14},{5,15}
    };

    TArray<USkeletalMesh*> SourceMeshes;
    SourceMeshes.Reserve(UE_ARRAY_COUNT(SourceParts));
    for (const FSourcePart& Part : SourceParts)
    {
        const FString MeshName = FString::Printf(
            TEXT("Mesh_%02d_Prim_%02d"), Part.Mesh, Part.Primitive);
        const FString Package = FString::Printf(
            TEXT("/Game/Experimental/LuminousValentineV3/CLOTHED/Parts/"
                 "Mesh%03dPrim%03d/%s/SkeletalMeshes/%s"),
            Part.Mesh, Part.Primitive, *MeshName, *MeshName);
        USkeletalMesh* Skeletal = LoadObject<USkeletalMesh>(nullptr, *Package);
        if (!Skeletal || !Skeletal->GetSkeleton() ||
            Skeletal->GetRefSkeleton().GetNum() != 975)
        {
            ReleasePreview();
            return false;
        }
        SourceMeshes.Add(Skeletal);
    }
    if (SourceMeshes.Num() != 45)
    {
        ReleasePreview();
        return false;
    }

    for (USkeletalMesh* Mesh : SourceMeshes)
    {
        USkeletalMeshComponent* Part = NewObject<USkeletalMeshComponent>(
            this, NAME_None, RF_Transient);
        if (!Part)
        {
            ReleasePreview();
            return false;
        }
        DevelopmentQaMeshParts.Add(Part);
        Part->SetupAttachment(ModelTurntable);
        Part->SetSkeletalMeshAsset(Mesh);
        // Exact original 45 QA Blueprint part placement, not an inferred resize.
        Part->SetRelativeLocation(FVector(0.f, 0.f, -96.f));
        Part->SetCollisionEnabled(ECollisionEnabled::NoCollision);
        Part->RegisterComponent();
        Part->SetComponentTickEnabled(false);
    }

    // Low-intensity test lighting previously measured in GPU studio sweep.
    // QA-only stage lights never edit the actual kingdom's map lighting.
    for (const TPair<FVector, float>& LightSpec :
         { TPair<FVector, float>(FVector(-185.f,-110.f,150.f),1600.f),
           TPair<FVector, float>(FVector(-170.f,200.f,120.f),780.f) })
    {
        UPointLightComponent* Light = NewObject<UPointLightComponent>(
            this, NAME_None, RF_Transient);
        if (!Light)
        {
            ReleasePreview();
            return false;
        }
        DevelopmentQaLights.Add(Light);
        Light->SetupAttachment(StageRoot);
        Light->SetRelativeLocation(LightSpec.Key);
        Light->SetIntensity(LightSpec.Value);
        Light->SetAttenuationRadius(900.f);
        Light->RegisterComponent();
    }

    // Only the diagnostic camera moves closer. Production capture defaults,
    // the character mesh, original materials and World camera remain frozen.
    Capture->SetRelativeLocation(FVector(-232.f, 0.f, -18.f));
    Capture->SetRelativeRotation(FRotator::ZeroRotator);
    Capture->ShowOnlyActorComponents(this, true);
    Capture->bCaptureEveryFrame=true;
    Capture->CaptureScene();
    return true;
#endif
}

UMaterialInstanceDynamic* AOGGate12CharacterPreviewStage::CreatePreviewCutout(UObject* Outer)
{
    if (!IsValid(Outer) || !IsValid(RenderTarget) || !ValidatePreviewSource()) return nullptr;
    static const FSoftObjectPath Path(TEXT("/Game/UI/Gate10/Materials/M_Gate10_CharacterCaptureAlphaUI.M_Gate10_CharacterCaptureAlphaUI"));
    FString Error;
    auto* Core=PreviewCore.Get();
    auto Source=FOGDefinitionConsumerLease::ForBase(Core?Core->GetOptionalPackageHost():nullptr,Path,Error);
    if (!Source) return nullptr;
    auto* Texture=RenderTarget.Get();
    auto* Parent=LoadObject<UMaterialInterface>(nullptr,*Path.ToString());
    if (!IsValid(Parent) || FSoftObjectPath(Parent)!=Path || !Parent->IsUIMaterial() ||
        !IsValid(Outer) || Texture!=RenderTarget.Get() || !IsValid(Texture) || !ValidatePreviewSource() ||
        !Source->ValidateAsset(Path,Error)) return nullptr;
    auto* Material=UMaterialInstanceDynamic::Create(Parent,Outer);
    if (!IsValid(Material)) return nullptr;
    Material->SetTextureParameterValue(TEXT("LiveScene"),Texture);
    if (Material->K2_GetTextureParameterValue(TEXT("LiveScene"))!=Texture || Texture!=RenderTarget.Get() ||
        !ValidatePreviewSource()) return nullptr;
    CutoutLease=MoveTemp(Source);
    return Material;
}

bool AOGGate12CharacterPreviewStage::ValidatePreviewSource()
{
    FString Error;
    if (CutoutLease && !CutoutLease->ValidateResidency(Error)) { ReleasePreview(); return false; }
    if (!PreviewDefinitionLease) return !PreviewActor;
    if (PreviewCore.IsValid() && PreviewCore->IsCoreReady() && IsValid(PreviewActor) &&
        !PreviewActor->GetActorEnableCollision() && FSoftObjectPath(PreviewActor->GetClass())==PreviewClassPath &&
        PreviewDefinitionLease->ValidateResidency(Error) &&
        PreviewDefinitionLease->ValidateAsset(PreviewClassPath,Error)) return true;
    ReleasePreview();
    return false;
}

void AOGGate12CharacterPreviewStage::SetLiveCapture(bool bLive)
{
    if (!Capture || !RenderTarget || !ValidatePreviewSource()) return;
    Capture->bCaptureEveryFrame = bLive;
    SetActorTickInterval(bLive?1.f/30.f:0.25f);
    // A frozen Slate brush still holds our texture. Keep only a lightweight
    // ownership witness ticking; do not capture or rotate frozen geometry.
    SetActorTickEnabled(bLive || PreviewDefinitionLease.IsValid());
    if (!bLive) Capture->CaptureScene();
}

void AOGGate12CharacterPreviewStage::Tick(float DeltaSeconds)
{
    Super::Tick(DeltaSeconds);
    if (!ValidatePreviewSource()) return;
    if (Capture && Capture->bCaptureEveryFrame && ModelTurntable && RenderTarget &&
        (IsValid(PreviewActor) || !DevelopmentQaMeshParts.IsEmpty()))
    {
        if (PreviewActor && !bManualInspection && !bInspectionReducedMotion)
        {
            InspectionYaw=FMath::UnwindDegrees(InspectionYaw+9.f*DeltaSeconds);
            UpdateInspectionCamera();
        }
    }
}

void AOGGate12CharacterPreviewStage::ReleasePreview()
{
    if (auto* Core=PreviewCore.Get()) Core->OnCanonicalRuntimeReleasing.RemoveAll(this);
    PreviewCore.Reset();
    FOGPlayerProfileSettingsService::OnSettingsChanged().Remove(InspectionProfileHandle);
    InspectionProfileHandle.Reset();
    InspectionRadius=0.; bManualInspection=false; InspectionZoom=1.f; InspectionYaw=180.f; InspectionPitch=0.f;
    if (Capture)
    {
        Capture->bCaptureEveryFrame=false;
        Capture->ShowOnlyActors.Empty();
        Capture->ShowOnlyComponents.Empty();
        Capture->TextureTarget = nullptr;
    }
    // A frozen brush may still own the transient texture. Return it to its
    // same empty inverse-alpha state instead of leaving revoked content.
    if (RenderTarget && GetWorld())
        UKismetRenderingLibrary::ClearRenderTarget2D(this,RenderTarget,RenderTarget->ClearColor);
    for (USkeletalMeshComponent* Part : DevelopmentQaMeshParts)
        if (IsValid(Part)) Part->DestroyComponent();
    DevelopmentQaMeshParts.Reset();
    SetActorTickEnabled(false);
    if (ModelTurntable) ModelTurntable->SetRelativeRotation(FRotator::ZeroRotator);
    for (UPointLightComponent* Light : DevelopmentQaLights)
        if (IsValid(Light)) Light->DestroyComponent();
    DevelopmentQaLights.Reset();

    // Restore the accepted preview defaults for any later approved presentation.
    if (Capture)
    {
        Capture->SetRelativeLocation(FVector(-360.f, 0.f, 145.f));
        Capture->SetRelativeRotation(FRotator(-5.f, 0.f, 0.f));
    }
    if (IsValid(PreviewActor)) PreviewActor->Destroy();
    PreviewActor = nullptr;
    RenderTarget = nullptr;
    PreviewDefinitionLease.Reset();
    CutoutLease.Reset();
    PreviewClassPath.Reset();
}

void AOGGate12CharacterPreviewStage::FitActualGeometry()
{
    if (!PreviewActor) return;
    FBox Bounds(ForceInit);
    TInlineComponentArray<UPrimitiveComponent*> Parts;
    PreviewActor->GetComponents(Parts);
    for (auto* Part:Parts)
        if (Part && Part->IsVisible() && (Cast<USkinnedMeshComponent>(Part)||Cast<UStaticMeshComponent>(Part)))
        { Part->UpdateBounds(); Bounds+=Part->Bounds.GetBox(); }
    if (!Bounds.IsValid || Bounds.GetCenter().ContainsNaN()) return;
    InspectionCenter=GetActorTransform().InverseTransformPosition(Bounds.GetCenter());
    InspectionRadius=Bounds.GetExtent().Size();
    UpdateInspectionCamera();
}

void AOGGate12CharacterPreviewStage::UpdateInspectionCamera()
{
    if (!Capture||InspectionRadius<=UE_SMALL_NUMBER) return;
    const double HalfHorizontal=FMath::DegreesToRadians(Capture->FOVAngle*.5);
    const double HalfVertical=FMath::Atan(FMath::Tan(HalfHorizontal)/FMath::Max(.01f,InspectionAspect));
    const double Distance=FMath::Max(InspectionRadius*1.03,
        InspectionRadius/FMath::Sin(FMath::Min(HalfHorizontal,HalfVertical))*InspectionZoom);
    const FVector Offset=FRotator(InspectionPitch,InspectionYaw,0.f).Vector()*Distance;
    Capture->SetRelativeLocation(InspectionCenter+Offset);
    Capture->SetRelativeRotation((-Offset).Rotation());
    if (!Capture->bCaptureEveryFrame && RenderTarget) Capture->CaptureScene();
}

void AOGGate12CharacterPreviewStage::OrbitInspection(const FVector2D& Delta)
{
    if (Delta.ContainsNaN()||!ValidatePreviewSource()||!PreviewActor) return;
    bManualInspection=true;
    InspectionYaw=FMath::UnwindDegrees(InspectionYaw-Delta.X*180.f);
    InspectionPitch=FMath::Clamp(InspectionPitch+Delta.Y*120.f,-85.f,85.f);
    UpdateInspectionCamera();
}

void AOGGate12CharacterPreviewStage::ZoomInspection(float Stops)
{
    if (!FMath::IsFinite(Stops)||!ValidatePreviewSource()||!PreviewActor) return;
    bManualInspection=true;
    InspectionZoom=FMath::Clamp(InspectionZoom*FMath::Pow(2.f,-Stops),.1f,20.f);
    UpdateInspectionCamera();
}

void AOGGate12CharacterPreviewStage::ResetInspection()
{
    bManualInspection=false; InspectionZoom=1.f; InspectionYaw=180.f; InspectionPitch=0.f;
    FitActualGeometry();
}

void AOGGate12CharacterPreviewStage::SetInspectionAspect(float Aspect)
{
    if (!FMath::IsFinite(Aspect)||Aspect<=0.f||FMath::IsNearlyEqual(Aspect,InspectionAspect,.01f)||!RenderTarget) return;
    InspectionAspect=Aspect;
    const int32 Width=Aspect>=1.f?1024:FMath::Max(1,FMath::RoundToInt(1024.f*Aspect));
    const int32 Height=Aspect>=1.f?FMath::Max(1,FMath::RoundToInt(1024.f/Aspect)):1024;
    RenderTarget->ResizeTarget(Width,Height);
    UpdateInspectionCamera();
}

void AOGGate12CharacterPreviewStage::ApplyInspectionProfile(const FOGPlayerProfileSettings& Profile)
{
    bInspectionReducedMotion=Profile.bReducedMotion;
}

void AOGGate12CharacterPreviewStage::EndPlay(
    const EEndPlayReason::Type EndPlayReason)
{
    if (auto* GI=GetWorld()?GetWorld()->GetGameInstance():nullptr)
        if (auto* Core=GI->GetSubsystem<UOGGameCoreSubsystem>())
            Core->OnCanonicalRuntimeReleasing.RemoveAll(this);
    ReleasePreview();
    Super::EndPlay(EndPlayReason);
}
