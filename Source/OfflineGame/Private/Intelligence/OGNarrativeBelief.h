#pragma once

#include "CoreMinimal.h"
#include "Dom/JsonObject.h"

// A character may know what was said. They do not thereby learn whether
// that statement was part of the author's foundations, a later composition,
// or a deliberately unresolved question. Historical bytes remain immutable.
namespace OGNarrativeBelief
{
inline bool Presented(FName Key)
{ return Key==TEXT("narrative.assertion") || Key==TEXT("narrative.testimony"); }

inline bool Statement(FName Key)
{ return Presented(Key) || Key==TEXT("narrative.report"); }

inline void HideEditorialStatus(FName Key,const TSharedPtr<FJsonObject>& Value)
{
    if (!Value || !Statement(Key)) return;
    FString Schema;
    if (Value->TryGetStringField(TEXT("schema"),Schema) && Schema==TEXT("noworld.disclosed-narrative-claim.v1"))
        Value->SetStringField(TEXT("schema"),TEXT("noworld.disclosed-narrative-claim.v2"));
    Value->RemoveField(TEXT("epistemic_status"));
}
}
