#pragma once
#include "CoreMinimal.h"
#include "Combat/OGCombatLog.h"
#include "Effects/OGTriggerDefinition.h"

/** Values from one retained field lifecycle event. An ended field does not
 * need to be recreated or remain active to identify its actual participants. */
struct OFFLINEGAME_API FOGNativeFieldEventEvidence
{
    FName EventType;
    FOGContentId FieldId;
    FOGEntityId InstanceId,SourceActionId,OwnerUnitId,AnchorUnitId,ParticipantId;
    /** Present only for a physically authenticated projectile interception;
     * ParticipantId is that projectile's original canonical source. */
    FOGEntityId ProjectileId,ProjectileActionId;
};

namespace OGNativeFieldEventEvidence
{
    OFFLINEGAME_API bool IsEvent(FName EventType);
    OFFLINEGAME_API bool IsPredicate(FName Predicate);
    OFFLINEGAME_API bool ValidateCondition(const FOGConditionDefinition& Condition,FName EventType,FString& Error);
    OFFLINEGAME_API bool Read(const FOGCombatLogEvent& Event,FName EventType,FOGNativeFieldEventEvidence& Out,FString& Error);
    OFFLINEGAME_API bool Evaluate(const FOGConditionDefinition& Condition,const FOGNativeFieldEventEvidence& Event,
        const FOGEntityId& PassiveOwner,bool& Matched,FString& Error);
}
