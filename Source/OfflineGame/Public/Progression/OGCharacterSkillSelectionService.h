#pragma once

#include "Progression/OGCharacterAdvancementService.h"
#include "Progression/OGCharacterSkillSynthesisService.h"

struct OFFLINEGAME_API FOGCharacterSkillSelectionRequest
{
    FOGEntityId ActorId,SubjectId,RequestId;
    /** Only these learned integrations change; the installed Version remains
     * the authority for its own core kit and individual composition rules. */
    TMap<FOGContentId,bool> Selections;
};

struct OFFLINEGAME_API FOGCharacterSkillSelectionChoice
{
    FOGContentId SkillId;
    FName LearnedState;
    FOGNativeLearnedSkillIntegration Integration;
    bool bSynthesized=false;
    FOGSynthesizedSkillProjection Synthesized;
};

/** Owner-directed selection is distinct from learning and mastery. It retains
 * the original earned native grant and records its own canonical command. */
class OFFLINEGAME_API FOGCharacterSkillSelectionService
{
public:
    explicit FOGCharacterSkillSelectionService(IOGWorldStore& InStore,FOGOptionalPackageHost* InHost=nullptr,
        FOGCharacterKitMutationBoundary InKitBoundary={})
        :Store(InStore),Host(InHost),KitBoundary(MoveTemp(InKitBoundary)) {}
    bool ListChoices(const FOGEntityId& Actor,const FOGEntityId& Subject,int64 Tick,
        TArray<FOGCharacterSkillSelectionChoice>& Out,FString& Error) const;
    bool Execute(const FOGCharacterSkillSelectionRequest&,int64 Tick,bool& bApplied,FString& Error);
private:
    IOGWorldStore& Store;
    FOGOptionalPackageHost* Host=nullptr;
    FOGCharacterKitMutationBoundary KitBoundary;
};
