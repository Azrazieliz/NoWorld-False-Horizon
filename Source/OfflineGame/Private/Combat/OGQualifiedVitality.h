#pragma once

#include "Combat/OGCombatVitalityService.h"

class UOGCharacterAdvancementDefinition;
struct FOGCharacterAdvancementRequest;
class FJsonObject;

namespace OGQualifiedVitality
{
    /** Lock only the actual health operations granted by this advancement.
     * Injury-only operations make no HP claim. */
    bool Capture(IOGWorldStore& Store,const UOGCharacterAdvancementDefinition& Rule,
        const FOGCharacterAdvancementRequest& Request,FJsonObject& Qualification,FString& Error);

    bool Resolve(FOGStoredCombatVitality Saved,const FOGLargeNumber& Amount,int32 MaximumHealthBps,
        FOGLargeNumber& After,FString& Error);

    /** Exact historical predecessor, never a command to restore again. */
    bool Previous(const IOGWorldStore& Store,const FOGStoredCombatVitality& Saved,const FOGWorldEvent& Event,
        const TSharedPtr<FJsonObject>& Payload,const FOGWorldEvent& Qualification,
        TOptional<FOGStoredCombatVitality>& Out,FString& Error);

    bool Review(const IOGWorldStore& Store,const FOGWorldEvent& Event,
        const TSharedPtr<FJsonObject>& Payload,FString& Error);

    inline constexpr const TCHAR* Schema=TEXT("noworld.qualified_vitality.v1");
    inline constexpr const TCHAR* ShareSchema=TEXT("noworld.retained_health_share.v1");

    /** A paid inventory action that used exact accumulated (not formula)
     * maximum HP. This is a predecessor reader, never a second grant. */
    bool PreviousConsumable(const IOGWorldStore& Store,const FOGStoredCombatVitality& Saved,
        const FOGWorldEvent& Event,const TSharedPtr<FJsonObject>& Payload,
        const TSharedPtr<FJsonObject>& Delta,TOptional<FOGStoredCombatVitality>& Out,FString& Error);
}
