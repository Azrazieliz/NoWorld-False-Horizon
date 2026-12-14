#pragma once

#include "CoreMinimal.h"
#include "UI/OGUiViewModels.h"

/** Presentation-only values. No fallback from an unknown observation to combat maths. */
struct FOGNativeTargetObservation
{
    static FString Known(const FOGKnowledgeFactViewModel& Fact);
    static FString Timing(const FOGHudStatusEffectViewModel& Effect);
    static FString Status(const FOGHudStatusEffectViewModel& Effect,FString& Detail);
    static bool SameView(const FOGWorldTargetViewModel& A,const FOGWorldTargetViewModel& B);
    static bool SameStatus(const FOGHudStatusEffectViewModel& A,const FOGHudStatusEffectViewModel& B);
};
