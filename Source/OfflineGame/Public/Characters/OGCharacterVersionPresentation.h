#pragma once

#include "CoreMinimal.h"
#include "Content/OGContentId.h"
#include "Core/OGEntityId.h"
#include "Progression/OGCharacterVersionMechanics.h"

class UOGCharacterAppearanceComponent;
class UOGCharacterAppearanceDefinition;
class UOGGameCoreSubsystem;
class UOGSystemBindingComponent;

/** Transient review only. Never persist as authority, copy, entitlement or receipt. */
struct OFFLINEGAME_API FOGCharacterVersionReview
{
    FOGEntityId Owner,Manifestation;
    FOGContentId IdentityId,FromVersionId,ToVersionId,RuleId,RequiredFormId;
    FOGVersionMechanicsReview Mechanics;
    FName TargetWardrobe=NAME_None;
    bool bChangesWardrobe=false;
    bool bHasLiveBody=false;
    bool bAvailable=false;
    FName ReasonKey=NAME_None;
    FString Reason;
private:
    friend class FOGCharacterVersionPresentation;
    TWeakObjectPtr<UOGGameCoreSubsystem> Issuer;
    TWeakObjectPtr<UOGCharacterAppearanceComponent> Body;
    TWeakObjectPtr<UOGCharacterAppearanceDefinition> Target;
    TWeakObjectPtr<UOGSystemBindingComponent> Systems;
    uint64 SystemSerial=0;
    FOGContentId TargetProfile;
    uint64 DatabaseEpoch=0,BodySerial=0;
    int64 DefinitionRevision=-1,FormAcquiredTick=-1,AcquiredTick=-1,OutfitTick=-1,EntityRevision=-1;
    FName WardrobeField=NAME_None;
    bool bSafe=true;
    FString OutfitBefore,FormState,TargetPath,PlayableClassPath,EntityState;
    FOGEntityId RecentChange;
    TArray<FString> SlotSources;
};

/** Normal player entry. Review is read-only. Execute rechecks every selector
 * and delegates the sole mutation and receipt to character progression. */
class OFFLINEGAME_API FOGCharacterVersionPresentation
{
public:
    /** A legitimate unavailability returns true, bAvailable=false and a
     * localizable ReasonKey. Error is diagnostic only and never player copy. */
    static bool Review(UOGGameCoreSubsystem& Core,const FOGEntityId& Owner,
        const FOGEntityId& Manifestation,const FOGContentId& RuleId,
        FOGCharacterVersionReview& Out,FString& Error);
    /** True means a durable change: never resubmit just because physical
     * reconstitution was interrupted after commit. Refresh the owned roster. */
    static bool Execute(UOGGameCoreSubsystem& Core,const FOGCharacterVersionReview& Reviewed,
        bool& bPresentationPending,FString& Error);
};
