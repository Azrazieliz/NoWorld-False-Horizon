#pragma once

#include "CoreMinimal.h"
#include "Combat/OGCombatResourceDefinition.h"
#include "Combat/OGNativeCombatAbility.h"
#include "Combat/OGNativeCombatPassive.h"
#include "Combat/OGNativeCombatField.h"
#include "Combat/OGWorldAbilityDefinition.h"
#include "Skills/OGResolvedSkillSet.h"

/** Detached preparation from actual canonical learning/equipment receipts and
 * exact leased definitions. This is native transaction input, never a client
 * grant or a serialized executable instruction. The expected kit/proof is the
 * exact source state against which preparation was made. */
struct OFFLINEGAME_API FOGNativeEarnedKitAdmission
{
    FOGEntityId OwnerUnitId;
    FOGResolvedSkillSet ExpectedSkills;
    FString ExpectedAuthorityJson;
    FOGResolvedSkillSet Skills;
    FString AuthorityJson;
    TArray<FOGCombatResourceSpecification> Resources;
    TArray<FOGNativePassiveBinding> Passives;
    TArray<FOGNativeAbilityDefinition> Abilities;
    TMap<FOGContentId,FOGWorldAbilitySpecification> WorldAbilities;
    TArray<FOGNativeEffectDefinition> Effects;
    TArray<FOGNativeCombatFieldSpecification> Fields;
    /** Optional direct installed-asset witnesses, keyed by the native
     * Identity|Version|Skill storage key. Synthesized definitions have none. */
    TMap<FString,FString> AbilityAssetPaths;
};
