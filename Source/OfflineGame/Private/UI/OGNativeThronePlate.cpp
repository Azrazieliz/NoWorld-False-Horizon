#include "UI/OGNativePresentationBackdrop.h"

#include "Async/Async.h"
#include "Engine/Texture2D.h"
#include "HAL/FileManager.h"
#include "IImageWrapper.h"
#include "IImageWrapperModule.h"
#include "Misc/Paths.h"
#include "Modules/ModuleManager.h"
#include "Rendering/DrawElements.h"
#include "Serialization/Archive.h"
#include "Widgets/SWidget.h"

namespace OGThronePlate
{
    // Dimensions of the application-owned illustration, not limits on installed scenes.
    constexpr int32 Width = 1024;
    constexpr int32 Height = 1536;
    constexpr int64 PixelBytes = int64(Width) * Height * 4;

    // Only the fixed, application-owned plate may cross title/lobby lifetimes.
    // Game-thread reads and writes; weak so neither surface pins an abandoned texture.
    static TWeakObjectPtr<UTexture2D> ResidentPlate;

    bool Read(const FString& Path, IImageWrapper& Decoder, TArray64<uint8>& Pixels)
    {
        TUniquePtr<FArchive> Stream(IFileManager::Get().CreateFileReader(*Path));
        if (!Stream) return false;
        const int64 Count = Stream->TotalSize();
        if (Count < 33 || Count > PixelBytes + 65536) return false;
        TArray64<uint8> Encoded;
        Encoded.SetNumUninitialized(Count);
        Stream->Serialize(Encoded.GetData(), Count);
        if (Stream->IsError() || !Stream->Close()) return false;
        return Decoder.SetCompressed(Encoded.GetData(), Count) &&
            Decoder.GetWidth() == Width && Decoder.GetHeight() == Height &&
            Decoder.GetRaw(ERGBFormat::BGRA, 8, Pixels) && Pixels.Num() == PixelBytes;
    }
}

void UOGNativePresentationBackdrop::ReleaseTitlePlate()
{
    ++TitlePlateGeneration;
    TitlePlate = nullptr;
    PlateReveal = 0.f;
    bPlateRequested = false;
}

void UOGNativePresentationBackdrop::PrepareTitlePlate()
{
    bPlateRequested = true;
    const uint64 Generation = ++TitlePlateGeneration;
    if (auto* Resident = OGThronePlate::ResidentPlate.Get())
    {
        TitlePlate = Resident;
        PlateReveal = bReducedMotion ? 1.f : 0.f;
        if (auto Cached = GetCachedWidget()) Cached->Invalidate(EInvalidateWidgetReason::Paint);
        return;
    }
    auto* Codec = FModuleManager::LoadModulePtr<IImageWrapperModule>(TEXT("ImageWrapper"));
    if (!Codec) return;
    auto Decoder = Codec->CreateImageWrapper(EImageFormat::PNG);
    if (!Decoder) return;

    // Fixed UFS source only. No user paths, World reads, UObject work on the worker
    // or dependencies between the illustration, Content library and Continue.
    const FString Path = FPaths::ProjectContentDir() / TEXT("Slate/NoWorld/ThronePortrait.png");
    const TWeakObjectPtr<UOGNativePresentationBackdrop> Weak(this);
    Async(EAsyncExecution::ThreadPool, [Weak, Generation, Path, Decoder = MoveTemp(Decoder)]()
    {
        TArray64<uint8> Pixels;
        if (!OGThronePlate::Read(Path, *Decoder, Pixels))
        {
            UE_LOG(LogTemp, Warning, TEXT("Bundled NoWorld illustration unavailable; retaining neutral backdrop."));
            return;
        }
        AsyncTask(ENamedThreads::GameThread, [Weak, Generation, Pixels = MoveTemp(Pixels)]()
        {
            auto* Self = Weak.Get();
            if (!Self || Self->TitlePlateGeneration != Generation || !Self->MayUseBundledPlate()) return;
            if (!Self->MayPresent())
            {
                Self->bPlateRequested = false;
                return;
            }
            auto* Texture = OGThronePlate::ResidentPlate.Get();
            if (!Texture)
            {
                Texture = UTexture2D::CreateTransient(OGThronePlate::Width, OGThronePlate::Height,
                    PF_B8G8R8A8, NAME_None, TConstArrayView64<uint8>(Pixels.GetData(), Pixels.Num()));
                if (!Texture) return;
                Texture->SRGB = true;
                Texture->NeverStream = true;
                Texture->Filter = TF_Bilinear;
                Texture->AddressX = TA_Clamp;
                Texture->AddressY = TA_Clamp;
                Texture->UpdateResource();
                OGThronePlate::ResidentPlate = Texture;
            }
            Self->TitlePlate = Texture;
            Self->PlateReveal = Self->bReducedMotion ? 1.f : 0.f;
            if (auto Cached = Self->GetCachedWidget()) Cached->Invalidate(EInvalidateWidgetReason::Paint);
        });
    });
}

int32 UOGNativePresentationBackdrop::PaintTitlePlate(const FGeometry& Geometry,
    FSlateWindowElementList& Elements, int32 Layer, float Opacity) const
{
    const FVector2f Size(Geometry.GetLocalSize());
    if (!TitlePlate || Size.X < 1.f || Size.Y < 1.f) return Layer;
    const bool bLobby = Purpose == TEXT("lobby");
    const bool bWide = Size.X >= Size.Y;
    const float Visibility = Opacity * (bReducedMotion ? 1.f : FMath::SmoothStep(0.f, 1.f, PlateReveal));
    if (Visibility <= 0.f) return Layer;
    // Keep the archivolt clear above the live wordmark. In landscape it belongs
    // to the left-hand title rather than being stretched under the controls.
    const float Width = Size.X * (bWide ? .62f : 1.f);
    const float Cover = Width / Size.Y * OGThronePlate::Height / OGThronePlate::Width;
    const float Travel = bReducedMotion ? 0.f : FMath::Sin(Phase);
    const float Pull = bReducedMotion ? 1.f : .982f + .008f * FMath::Cos(Phase);
    const FVector2f Span(FMath::Min(Cover, 1.f) * Pull, FMath::Min(1.f / Cover, 1.f) * Pull);
    const float Left = FMath::Clamp(.517f - (bWide ? .44f : .50f) * Span.X + .004f * Travel, 0.f, 1.f - Span.X);
    const float Top = FMath::Clamp(.236f - .242f * Span.Y + .004f * Travel, 0.f, 1.f - Span.Y);
    const FVector2f Origin(Left, Top);
    FSlateBrush Brush;
    Brush.DrawAs = ESlateBrushDrawType::Image;
    Brush.SetResourceObject(TitlePlate.Get());
    Brush.SetUVRegion(FBox2f(Origin, Origin + Span));
    const auto Panel = Geometry.ToPaintGeometry(FVector2f(Width, Size.Y), FSlateLayoutTransform());
    // A quieter reflected light behind the inspected character, never a second portrait.
    const FLinearColor Tint = bLobby ? FLinearColor(.36f,.39f,.44f,Visibility) : FLinearColor(1,1,1,Visibility);
    FSlateDrawElement::MakeBox(Elements, Layer, Panel, &Brush, ESlateDrawEffect::None, Tint);

    const FLinearColor Ink(.004f,.006f,.012f,Visibility);
    const FLinearColor Clear(.004f,.006f,.012f,0.f);
    if (bWide)
    {
        TArray<FSlateGradientStop> East;
        East.Emplace(FVector2D(Width * .62f,0), Clear);
        East.Emplace(FVector2D(Width * .99f,0), Ink);
        FSlateDrawElement::MakeGradient(Elements, Layer + 1, Panel, East, Orient_Horizontal);
    }
    TArray<FSlateGradientStop> Veil;
    Veil.Emplace(FVector2D(0,0), FLinearColor(.009f,.011f,.018f,.28f * Visibility));
    Veil.Emplace(FVector2D(0,Size.Y * .22f), Clear);
    Veil.Emplace(FVector2D(0,Size.Y * (bWide ? .55f : .41f)), FLinearColor(.006f,.008f,.016f,.61f * Visibility));
    Veil.Emplace(FVector2D(0,Size.Y), FLinearColor(.004f,.006f,.012f,.89f * Visibility));
    FSlateDrawElement::MakeGradient(Elements, Layer + 2, Geometry.ToPaintGeometry(), Veil, Orient_Vertical);

    // Airborne dust catches the same warm light as the stone. Two depth bands,
    // a seamless phase wrap, and no movement or flashing under Reduced Motion.
    if (!bReducedMotion && !bLobby)
    {
        for (int32 Index = 0; Index < 16; ++Index)
        {
            const float Seed = Index * 2.399963f;
            const float Depth = Index % 2 ? .66f : 1.f;
            const float Sweep = Phase * (Index % 2 ? 1.f : 2.f) + Seed;
            const float T = FMath::Frac(Sweep / (2.f * PI));
            const float X = Width * (.06f + (bWide ? .68f : .88f) * FMath::Frac(Index * .618034f)
                + .026f * FMath::Sin(Sweep) * Depth);
            const float Y = Size.Y * (.71f - T * .66f);
            const float Alpha = Visibility * Depth * .56f * FMath::Square(FMath::Sin(PI * T));
            const TArray<FVector2D> Glint{ FVector2D(X,Y), FVector2D(X + 1.2f * Depth,Y - 2.6f * Depth) };
            FSlateDrawElement::MakeLines(Elements, Layer + 3, Geometry.ToPaintGeometry(), Glint,
                ESlateDrawEffect::None, FLinearColor(.96f,.71f,.38f,Alpha), true, Depth * 1.3f);
        }
    }
    return Layer + 3;
}
