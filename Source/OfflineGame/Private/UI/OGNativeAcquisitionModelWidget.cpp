#include "UI/OGNativeAcquisitionModelWidget.h"

#include "Blueprint/WidgetLayoutLibrary.h"
#include "Blueprint/WidgetTree.h"
#include "Components/Button.h"
#include "Components/Overlay.h"
#include "Components/SizeBox.h"
#include "Components/TextBlock.h"
#include "Components/VerticalBox.h"
#include "Components/VerticalBoxSlot.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "Gacha/OGAcquisitionRequest.h"
#include "InputCoreTypes.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Misc/CoreDelegates.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "Runtime/OGGate12RulerSessionSubsystem.h"
#include "Runtime/OGPlayerProfileSettings.h"
#include "UI/OGGate12CharacterPreviewStage.h"
#include "UI/OGGate12CharacterVisualCatalog.h"
#include "UI/OGNativeCharacterInspectionWidget.h"
#include "UI/OGNativeUiStyle.h"

void FOGAcquisitionCameraGroup::Release(TSharedPtr<FOGAcquisitionCameraGroup>& Group)
{
    const auto Page=MoveTemp(Group);
    if (Page) { Page->bRetired=true; Page->CloseActive(); }
}

bool FOGAcquisitionCameraGroup::CloseActive()
{
    auto* Previous=Active.Get();
    Active.Reset();
    if (!Previous) return false;
    Previous->CloseModel();
    return true;
}

void UOGNativeAcquisitionModelWidget::Offer(UWidgetTree& Tree,UVerticalBox& Parent,UOGGameCoreSubsystem* Core,
    FOGEntityId Ruler,FOGGachaPullResult Result,TSharedPtr<FOGAcquisitionCameraGroup>& Cameras)
{
    // Rows may be historical, archived or have advanced into another form.
    // Omit the control in those cases; do not change the recorded result.
    auto* Store=IsValid(Core) && Core->IsCoreReady()?Core->GetWorldStore():nullptr;
    FOGCanonicalReadStamp Read;
    FOGCharacterManifestationRecord Copy; bool Found=false; FString Error;
    if (!Store || Store->IsWriteTransactionActive() || !Store->TryGetCanonicalReadStamp(Read) ||
        !Ruler.IsValid() || Result.UpdatedState.RulerId!=Ruler || !Result.ManifestationId.IsValid() ||
        !Store->TryReadCharacterManifestation(Result.ManifestationId,Found,Copy,Error) || !Found ||
        Copy.OwningRulerId!=Ruler || Copy.ManifestationId!=Result.ManifestationId || !Copy.IsLiveLifecycle() ||
        Copy.IdentityId!=Result.IdentityId || Copy.ActiveVersionId!=Result.VersionId || !Copy.OriginPullEventId.IsValid()) return;
    if (!Cameras) Cameras=MakeShared<FOGAcquisitionCameraGroup>();
    const auto Page=Cameras;
    auto* Host=Core->GetOptionalPackageHost();
    const auto* Catalog=UOGGate12CharacterVisualCatalog::GetRuntimeCatalog(Host);
    if (Page->bRetired || !IsValid(Core) || Core->GetOptionalPackageHost()!=Host) return;
    const auto* Entry=Catalog?Catalog->FindExact(Result.IdentityId,Result.VersionId,Host):nullptr;
    if (!Entry || Entry->GenuineCharacterPreviewClass.IsNull()) return;
    const auto PreviewClass=Entry->GenuineCharacterPreviewClass;
    FOGCanonicalReadStamp After;
    if (Page->bRetired || !IsValid(Core) || Core->GetWorldStore()!=Store || !Store->TryGetCanonicalReadStamp(After) || After!=Read ||
        !IsValid(&Tree) || !IsValid(&Parent)) return;
    auto* Widget=Tree.ConstructWidget<UOGNativeAcquisitionModelWidget>();
    if (!Widget || Page->bRetired) return;
    Widget->OwnerId=Ruler;
    Widget->Origin=Copy.OriginPullEventId;
    Widget->Draw=MoveTemp(Result);
    Widget->Source=PreviewClass;
    Widget->BoundCore=Core;
    Widget->Database=Store;
    Widget->Epoch=Read.DatabaseEpoch;
    Widget->Group=Page;
    Parent.AddChildToVerticalBox(Widget)->SetPadding(FMargin(0,6));
}

void UOGNativeAcquisitionModelWidget::NativeOnInitialized()
{
    Super::NativeOnInitialized();
    auto* Rows=WidgetTree->ConstructWidget<UVerticalBox>();
    WidgetTree->RootWidget=Rows;
    Toggle=WidgetTree->ConstructWidget<UButton>();
    FOGNativeUiStyle::SkinButton(*Toggle);
    Toggle->OnClicked.AddDynamic(this,&ThisClass::ToggleModel);
    Caption=WidgetTree->ConstructWidget<UTextBlock>();
    FOGNativeUiStyle::StyleText(*Caption,EOGNativeTextRole::Body,true);
    Caption->SetJustification(ETextJustify::Center);
    Caption->SetAutoWrapText(true);
    Toggle->AddChild(Caption);
    auto* Size=WidgetTree->ConstructWidget<USizeBox>();
    Size->SetMinDesiredHeight(52.f);
    Size->AddChild(FOGNativeUiStyle::Surface(*WidgetTree,Toggle,EOGNativeSurface::Action));
    Rows->AddChildToVerticalBox(Size);
    Note=WidgetTree->ConstructWidget<UTextBlock>();
    FOGNativeUiStyle::StyleText(*Note,EOGNativeTextRole::Caption);
    Note->SetAutoWrapText(true);
    Rows->AddChildToVerticalBox(Note)->SetPadding(FMargin(6,4));
    Frame=WidgetTree->ConstructWidget<USizeBox>();
    Rows->AddChildToVerticalBox(Frame);
    CloseModel();
}

bool UOGNativeAcquisitionModelWidget::ResolveCurrent(
    const TSharedPtr<FOGAcquisitionCameraGroup>& Page,bool bVerifyReceipt) const
{
    if (!Page || Page->bRetired || Page!=Group.Pin() || Page->Active.Get()!=this || !GetParent() ||
        !BoundCore.IsValid() || !BoundCore->IsCoreReady() || !Database || BoundCore->GetWorldStore()!=Database) return false;
    auto* GI=GetGameInstance();
    const auto* Session=GI?GI->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
    FOGCanonicalReadStamp Read;
    if (!Session || !Session->IsBoundToStoredRuler() || Session->BoundRulerId!=OwnerId ||
        Session->CurrentDestination!=EOGRulerPrimaryDestination::Gacha ||
        BoundCore.Get()!=GI->GetSubsystem<UOGGameCoreSubsystem>() ||
        !Database->TryGetCanonicalReadStamp(Read) || Read.DatabaseEpoch!=Epoch) return false;
    if (!bVerifyReceipt) return true;
    FOGCharacterManifestationRecord Copy;
    FString Error;
    const int64 Tick=BoundCore->GetCanonicalWorldTick();
    auto* Store=BoundCore->GetWorldStore();
    FOGCanonicalReadStamp After;
    return Store && FOGAcquisitionRequest::ReadCurrentResultCopy(*Store,OwnerId,Draw,Tick,Copy,Error) &&
        Copy.OriginPullEventId==Origin && BoundCore.IsValid() && BoundCore->GetWorldStore()==Store &&
        BoundCore->GetCanonicalWorldTick()==Tick && Store->TryGetCanonicalReadStamp(After) && After==Read &&
        !Page->bRetired && Page->Active.Get()==this;
}

void UOGNativeAcquisitionModelWidget::ToggleModel()
{
    if (bOpening || !Frame || !Toggle || !GetWorld()) return;
    const auto Page=Group.Pin();
    if (!Page || Page->bRetired) return;
    if (Page->Active.Get()==this) { Page->CloseActive(); return; }
    TGuardValue<bool> Guard(bOpening,true);
    Page->CloseActive();
    if (Page->bRetired || !GetParent() || Page->Active.IsValid()) return;
    Page->Active=this;
    if (!ResolveCurrent(Page,true)) { Unavailable(); return; }

    FOGPlayerProfileSettings Profile; FString Error;
    if (!FOGPlayerProfileSettingsService::Load(FOGPlayerProfileSettingsService::DefaultProfilePath(),Profile,Error))
        Profile.bSfwPresentation=true;
    FOGCharacterVisualPin Pin{OwnerId,OwnerId,Draw.ManifestationId,Draw.IdentityId,Draw.VersionId,
        TEXT("Acquisition"),true,Profile.bSfwPresentation};
    Pin.OriginPull=Origin;
    if (!Pin.Check(BoundCore.Get()) || !ResolveCurrent(Page,false)) { Unavailable(); return; }
    FActorSpawnParameters Spawn;
    Spawn.SpawnCollisionHandlingOverride=ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
    auto* Camera=GetWorld()->SpawnActor<AOGGate12CharacterPreviewStage>(
        AOGGate12CharacterPreviewStage::StaticClass(),FVector(0,0,-200000),FRotator::ZeroRotator,Spawn);
    Stage=Camera;
    if (!IsValid(Camera) || !ResolveCurrent(Page,false) || !Camera->InitializeApprovedPreview(Source,Pin) ||
        !IsValid(Camera) || Stage.Get()!=Camera || !ResolveCurrent(Page,true)) { Unavailable(); return; }
    auto* Cutout=Camera->CreatePreviewCutout(this);
    if (!IsValid(Cutout) || Stage.Get()!=Camera || !ResolveCurrent(Page,true)) { Unavailable(); return; }

    Inspection=WidgetTree->ConstructWidget<UOGNativeCharacterInspectionWidget>();
    if (!Inspection || Stage.Get()!=Camera || !ResolveCurrent(Page,false)) { Unavailable(); return; }
    FSlateBrush Brush;
    Brush.SetResourceObject(Cutout);
    Brush.ImageSize=FVector2D(512,768);
    Inspection->BindPreview(Camera,Brush);
    Frame->AddChild(Inspection);
    const double Height=UWidgetLayoutLibrary::GetViewportSize(this).Y /
        FMath::Max(0.01f,UWidgetLayoutLibrary::GetViewportScale(this));
    Frame->SetHeightOverride(static_cast<float>(FMath::Clamp(Height*.54,260.,720.)));
    Frame->SetVisibility(ESlateVisibility::SelfHitTestInvisible);
    Caption->SetText(NSLOCTEXT("NoWorld","CloseAcquisitionModel","CLOSE MODEL"));
    Note->SetText(NSLOCTEXT("NoWorld","AcquisitionModelView","Current appearance of this copy. Drag to turn, pinch to zoom."));
    Note->SetVisibility(ESlateVisibility::HitTestInvisible);
    BackgroundHandle=FCoreDelegates::ApplicationWillEnterBackgroundDelegate.AddUObject(this,&ThisClass::OnBackground);
}

void UOGNativeAcquisitionModelWidget::CloseModel()
{
    FCoreDelegates::ApplicationWillEnterBackgroundDelegate.Remove(BackgroundHandle);
    BackgroundHandle.Reset();
    if (const auto Page=Group.Pin(); Page && Page->Active.Get()==this) Page->Active.Reset();
    if (Inspection) Inspection->BindPreview(nullptr,FSlateBrush());
    if (Frame) { Frame->ClearChildren(); Frame->SetVisibility(ESlateVisibility::Collapsed); }
    Inspection=nullptr;
    if (Caption) Caption->SetText(NSLOCTEXT("NoWorld","ShowAcquisitionModel","VIEW CURRENT MODEL"));
    if (Note) Note->SetVisibility(ESlateVisibility::Collapsed);
    auto* Camera=Stage.Get();
    Stage.Reset();
    if (Camera) { Camera->ReleasePreview(); if (IsValid(Camera)) Camera->Destroy(); }
}

void UOGNativeAcquisitionModelWidget::Unavailable()
{
    CloseModel();
    if (!Note || !GetParent()) return;
    Note->SetText(NSLOCTEXT("NoWorld","UnavailableAcquisitionModel","This model is unavailable in the recorded form. Your saved draw is unchanged."));
    Note->SetVisibility(ESlateVisibility::HitTestInvisible);
}

void UOGNativeAcquisitionModelWidget::NativeTick(const FGeometry& Geometry,float Delta)
{
    Super::NativeTick(Geometry,Delta);
    if (!Inspection || bOpening) return;
    if (!ResolveCurrent(Group.Pin(),false)) CloseModel();
    else if (!Stage.IsValid() || !Stage->GetLiveRenderTarget()) Unavailable();
}

FReply UOGNativeAcquisitionModelWidget::NativeOnKeyDown(const FGeometry& Geometry,const FKeyEvent& Event)
{
    if (Inspection && (Event.GetKey()==EKeys::Android_Back || Event.GetKey()==EKeys::Escape ||
        Event.GetKey()==EKeys::Gamepad_FaceButton_Right))
    {
        if (!Event.IsRepeat()) { CloseModel(); if (Toggle) Toggle->SetKeyboardFocus(); }
        return FReply::Handled();
    }
    return Super::NativeOnKeyDown(Geometry,Event);
}

void UOGNativeAcquisitionModelWidget::OnBackground() { CloseModel(); }

void UOGNativeAcquisitionModelWidget::NativeDestruct()
{
    CloseModel();
    Super::NativeDestruct();
}
