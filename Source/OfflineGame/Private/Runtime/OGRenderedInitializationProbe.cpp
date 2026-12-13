#include "Runtime/OGRenderedInitializationProbe.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "UI/OGGate12NativeOpeningWidget.h"
#include "World/OGStartingRegionPresentation.h"
#include "Engine/GameInstance.h"
#include "Engine/GameViewportClient.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformMisc.h"
#include "HAL/PlatformTime.h"
#include "Misc/App.h"
#include "Misc/CommandLine.h"
#include "Misc/FileHelper.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "UObject/UObjectIterator.h"
#include "UnrealClient.h"

namespace
{
bool ReadRenderedInitializationRequest(FString& Token, FString& Directory)
{
    if (!FParse::Value(FCommandLine::Get(), TEXT("NoWorldRenderedInitialization="), Token))
        return false;
    FGuid Guid;
    if (!FGuid::ParseExact(Token, EGuidFormats::Digits, Guid) || !Guid.IsValid())
        return false;
    Directory = FPaths::ConvertRelativePathToFull(FPaths::Combine(
        FPaths::ProjectSavedDir(), TEXT("Automation/RenderedInitialization"), Token));
    FString Request;
    return FFileHelper::LoadFileToString(Request, *FPaths::Combine(Directory, TEXT("request.txt"))) &&
        Request.TrimStartAndEnd() == Token &&
        !IFileManager::Get().FileExists(*FPaths::Combine(Directory, TEXT("observation.json"))) &&
        !IFileManager::Get().FileExists(*FPaths::Combine(Directory, TEXT("opening.png")));
}
}

bool UOGRenderedInitializationProbe::ShouldCreateSubsystem(UObject* Outer) const
{
#if UE_BUILD_SHIPPING
    return false;
#else
    const UWorld* World = Cast<UWorld>(Outer);
    FString Token, Directory;
    return Super::ShouldCreateSubsystem(Outer) && World && World->WorldType == EWorldType::Game &&
        FApp::CanEverRender() && !FParse::Param(FCommandLine::Get(), TEXT("NullRHI")) &&
        ReadRenderedInitializationRequest(Token, Directory);
#endif
}

void UOGRenderedInitializationProbe::OnWorldBeginPlay(UWorld& InWorld)
{
    Super::OnWorldBeginPlay(InWorld);
    if (!ReadRenderedInitializationRequest(RunToken, RunDirectory)) return;
    ScreenshotPath = FPaths::Combine(RunDirectory, TEXT("opening.png"));
    DeadlineSeconds = FPlatformTime::Seconds() + 120.0;
    InWorld.GetTimerManager().SetTimer(ObservationTimer, this,
        &UOGRenderedInitializationProbe::Observe, 0.5f, true);
}

void UOGRenderedInitializationProbe::Deinitialize()
{
    if (UWorld* World = GetWorld())
        World->GetTimerManager().ClearTimer(ObservationTimer);
    Super::Deinitialize();
}

void UOGRenderedInitializationProbe::Observe()
{
    if (bFinished) return;
    if (FPlatformTime::Seconds() >= DeadlineSeconds)
    {
        Finish(false, bScreenshotRequested ? TEXT("Composed viewport screenshot did not arrive") :
            TEXT("Authoritative core, native local HUD and visible opening did not become ready"));
        return;
    }
    UWorld* World = GetWorld();
    UGameInstance* GI = World ? World->GetGameInstance() : nullptr;
    APlayerController* PC = World ? World->GetFirstPlayerController() : nullptr;
    UOGGameCoreSubsystem* Core = GI ? GI->GetSubsystem<UOGGameCoreSubsystem>() : nullptr;
    UGameViewportClient* Viewport = GI ? GI->GetGameViewportClient() : nullptr;
    bool bOpeningVisible = false;
    if (PC)
    {
        for (TObjectIterator<UOGGate12NativeOpeningWidget> It; It; ++It)
        {
            if (It->GetWorld() == World && It->GetOwningPlayer() == PC &&
                It->IsInViewport() && It->IsVisible())
            {
                const auto Size = It->GetCachedGeometry().GetLocalSize();
                if (Size.X > 0 && Size.Y > 0) { bOpeningVisible = true; break; }
            }
        }
    }
    const FIntPoint Size = Viewport && Viewport->Viewport ?
        Viewport->Viewport->GetSizeXY() : FIntPoint::ZeroValue;
    const bool bReady = World && PC && PC->IsLocalController() && PC->GetLocalPlayer() &&
        Cast<AOGWorldPresentationHud>(PC->GetHUD()) && Core && Core->IsCoreReady() &&
        bOpeningVisible && Size.X > 0 && Size.Y > 0 && FApp::CanEverRender();
    if (!bReady)
    {
        ReadyObservations = 0;
        if (bScreenshotRequested) Finish(false, TEXT("Native opening readiness was lost during capture"));
        return;
    }

    // Let several actual composed game frames complete before requesting the
    // Slate-inclusive screenshot. Do not select or synthesize an opening choice.
    if (!bScreenshotRequested && ++ReadyObservations >= 4)
    {
        ObservedMap = World->GetMapName();
        CapturedViewportSize = Size;
        bScreenshotRequested = true;
        FScreenshotRequest::RequestScreenshot(ScreenshotPath, true, false,
            false, FIntRect(), true);
        return;
    }
    if (bScreenshotRequested &&
        IFileManager::Get().FileSize(*ScreenshotPath) > 0)
    {
        if (Size != CapturedViewportSize || World->GetMapName() != ObservedMap)
        {
            Finish(false, TEXT("Viewport or world changed during capture"));
            return;
        }
        Finish(true, TEXT("Native opening observed and composed viewport screenshot written"));
    }
}

void UOGRenderedInitializationProbe::Finish(bool bSuccess, const FString& Reason)
{
    if (bFinished) return;
    bFinished = true;
    if (UWorld* World = GetWorld())
        World->GetTimerManager().ClearTimer(ObservationTimer);
    TSharedRef<FJsonObject> Record = MakeShared<FJsonObject>();
    Record->SetStringField(TEXT("schema"), TEXT("noworld.rendered_initialization.observation.v1"));
    Record->SetStringField(TEXT("run"), RunToken);
    Record->SetStringField(TEXT("status"), bSuccess ? TEXT("OPENING_OBSERVED") : TEXT("FAILED"));
    Record->SetStringField(TEXT("reason"), Reason);
    Record->SetStringField(TEXT("map"), ObservedMap);
    Record->SetNumberField(TEXT("viewport_width"), CapturedViewportSize.X);
    Record->SetNumberField(TEXT("viewport_height"), CapturedViewportSize.Y);
    Record->SetBoolField(TEXT("gameplay_accepted"), false);
    Record->SetBoolField(TEXT("android_verified"), false);
    FString Payload;
    TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&Payload);
    if (FJsonSerializer::Serialize(Record, Writer))
    {
        const FString Final = FPaths::Combine(RunDirectory, TEXT("observation.json"));
        const FString Pending = Final + TEXT(".pending");
        if (FFileHelper::SaveStringToFile(Payload, *Pending,
                FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM))
            IFileManager::Get().Move(*Final, *Pending, false, false);
    }
    FPlatformMisc::RequestExit(false);
}
