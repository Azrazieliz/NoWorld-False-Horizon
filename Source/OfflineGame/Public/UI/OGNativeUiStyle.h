#pragma once
#include "CoreMinimal.h"
#include "Fonts/SlateFontInfo.h"
#include "UI/OGGate12GothicChromeWidget.h"
#include "Runtime/OGPlayerActivityStatus.h"
class UWidgetTree; class UWidget; class UOverlay; class UButton; class UTextBlock; class UEditableTextBox;
enum class EOGNativeTextRole : uint8 { Display, Title, Heading, Body, Caption, Number };
struct OFFLINEGAME_API FOGNativeLayoutMetrics
{
    bool bWide = false;
    float Gutter = 16.f;
    float ContentWidth = 0.f;
    float NavigationHeight = 84.f;
    float ActionHeight = 52.f;
    float SectionGap = 20.f;
};
/** Shared native surface construction. No database, input dispatch or art substitution. */
struct OFFLINEGAME_API FOGNativeUiStyle
{
    static UOverlay* Surface(UWidgetTree& Tree,UWidget* Content,EOGNativeSurface Kind=EOGNativeSurface::Panel,
        bool Selected=false,int32 Sigil=INDEX_NONE);
    static void SkinButton(UButton& Button);
    static FSlateFontInfo Typography(EOGNativeTextRole Role, bool bEmphasis=false);
    static FOGNativeLayoutMetrics Layout(const FVector2D& SafeSize);
    static void StyleText(UTextBlock& Text, EOGNativeTextRole Role, bool bEmphasis=false);
    static void StyleSearch(UEditableTextBox& Search);
    /** The technical detail is retained in diagnostics; player messages are explicit action guidance. */
    static FText ActionFailure(FName Context, const FString& Diagnostic);
    static FText ActivityStatus(const FOGPlayerActivityStatus& Status);
};
