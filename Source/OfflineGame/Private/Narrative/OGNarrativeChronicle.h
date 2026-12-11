#pragma once

#include "CoreMinimal.h"

namespace OGNarrative
{
inline const FName NarrativeReceiptType(TEXT("noworld.narrative.command_applied"));
inline constexpr TCHAR NarrativeReceiptSchema[] = TEXT("noworld.narrative_receipt.v1");
inline constexpr TCHAR NarrativeWitnessReceiptSchema[] = TEXT("noworld.narrative_receipt.v2");
inline constexpr TCHAR NarrativeCommandReceiptSchema[] = TEXT("noworld.narrative_receipt.v3");

inline bool IsNarrativeReceiptSchema(const FString& Schema)
{
    return Schema == NarrativeReceiptSchema || Schema == NarrativeWitnessReceiptSchema ||
        Schema == NarrativeCommandReceiptSchema;
}
}
