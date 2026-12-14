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

/** Presentation-sized projection of an existing integration. Keep the
 * learned identity distinct from the ability/passive it contributes. */
struct OFFLINEGAME_API FOGPlayerTechniqueChoice
{
    FOGContentId SkillId,NativeId,Replaces;
    FName LearnedState,Role;
    FText InventedName,InventedDescription;
    bool bSelected=false,bSelectable=false,bInvented=false;
};

struct OFFLINEGAME_API FOGPlayerTechniqueReview
{
    FOGEntityId Actor,Subject;
    FOGContentId Identity,Version;
    TArray<FOGPlayerTechniqueChoice> Choices;
    TArray<FOGContentId> Active,Passive,Ultimates;
    int64 LibraryRevision=-1;
    FString Witness;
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
    /** Only for the current directly owned, selected player copy. Re-read
     * from the command after clock advancement, before applying the intent. */
    bool ReadPlayerReview(const FOGEntityId& Actor,const FOGEntityId& Subject,int64 Tick,
        FOGPlayerTechniqueReview& Out,FString& Error) const;
    bool Execute(const FOGCharacterSkillSelectionRequest&,int64 Tick,bool& bApplied,FString& Error);
private:
    IOGWorldStore& Store;
    FOGOptionalPackageHost* Host=nullptr;
    FOGCharacterKitMutationBoundary KitBoundary;
};
