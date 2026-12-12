#pragma once

#include "CoreMinimal.h"

class FJsonObject;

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

/** Shared saved-receipt wording for the personal memory view and Chronicle.
 * It reads only the known receipt; it never consults future story branches. */
bool DescribeMemoryReceipt(const TSharedPtr<FJsonObject>& Receipt,FString& Out);
}
