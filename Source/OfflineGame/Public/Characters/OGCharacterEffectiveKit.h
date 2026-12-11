#pragma once

#include "CoreMinimal.h"
#include "Content/OGDefinitionLibrary.h"
#include "Skills/OGResolvedSkillSet.h"
#include "Core/OGEntityId.h"
#include "Progression/OGCharacterSkillSynthesisService.h"

class IOGWorldStore;
class FOGOptionalPackageHost;
struct FOGCombatUnitState;

struct OFFLINEGAME_API FOGCharacterEffectiveKitProjection
{
    FOGResolvedSkillSet Skills;
    TArray<FOGDefinitionReference> Sources;
    TArray<FOGDefinitionReference> Resources;
    /** Extra commands retain the item that actually grants them, if any. */
    TMap<FOGContentId,TArray<FOGEntityId>> EquipmentSources;
    /** Materialized solely from canonical invention receipts and exact authored
     * grammar/input sources. These are never installed as global library assets. */
    TArray<FOGSynthesizedSkillProjection> Synthesized;
    FString AuthorityJson;
    const FOGNativeAbilityDefinition* FindSynthesizedAbility(const FOGContentId& Skill) const
    {
        for (const auto& Derived:Synthesized)
        {
            if (Derived.IsPassive()?!Skills.PassiveSkills.Contains(Derived.GetSkillId()):
                (!Skills.ActiveSkills.Contains(Derived.GetSkillId()) && !Skills.IsUltimate(Derived.GetSkillId()))) continue;
            if (const auto* Ability=Derived.FindAbility(Skill)) return Ability;
        }
        return nullptr;
    }
    const FOGNativePassiveSpecification* FindSynthesizedPassive(const FOGContentId& Skill) const
    {
        for (const auto& Derived:Synthesized)
            if (Derived.IsPassive() && Derived.GetSkillId()==Skill) return &Derived.Passive;
        return nullptr;
    }
};

/** One effective kit, derived from the exact installed Version, selected earned
 * integrations and actually worn equipment. Does not mutate Version definitions. */
class OFFLINEGAME_API FOGCharacterEffectiveKit
{
public:
    static bool Resolve(IOGWorldStore& Store,const FOGEntityId& Entity,const FOGContentId& Identity,
        const FOGContentId& Version,int64 Tick,FOGOptionalPackageHost* Host,
        FOGCharacterEffectiveKitProjection& Out,FString& Error);
    static bool Matches(IOGWorldStore& Store,const FOGCombatUnitState& Unit,int64 Tick,
        FOGOptionalPackageHost* Host,FString& Error);
    /** Rebuild only the grants admitted into this checkpoint, verifying their
     * exact definition and retained learning receipts. Current availability is
     * separately enforced for every command and actual World contact. */
    static bool ReadRetained(IOGWorldStore& Store,const FOGCombatUnitState& Unit,int64 Tick,
        FOGOptionalPackageHost* Host,FOGCharacterEffectiveKitProjection& Out,FString& Error);
    /** Current source loss seals a previously admitted equipment/learned command
     * without mutating unrelated encounter state or granting new actions. */
    static bool CanExecute(IOGWorldStore& Store,const FOGCombatUnitState& Unit,const FOGContentId& Skill,
        int64 Tick,FOGOptionalPackageHost* Host,bool& Allowed,FString& Error);
};
