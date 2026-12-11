#pragma once

#include "Progression/OGCharacterAdvancementService.h"
#include "Progression/OGSkillSynthesisDefinition.h"
#include "Combat/OGNativeCombatPassive.h"

struct OFFLINEGAME_API FOGSynthesizedSkillProjection
{
    FOGNativeAbilityDefinition Ability;
    FOGNativePassiveSpecification Passive;
    /** Exact reaction definitions reconstructed from the invention's earned
     * inputs. They are executors of this passive, not extra selected commands. */
    TArray<FOGNativeAbilityDefinition> ReactionAbilities;
    bool bHasWorldAbility=false;
    FOGWorldAbilitySpecification WorldAbility;
    TArray<FOGDefinitionReference> Sources,Resources;
    FOGDefinitionReference Grammar;
    FOGEntityId ReceiptId;
    FName Role;
    FText DisplayName,Description;
    FOGContentId ReplacesSkillId;
    bool bSelected=false;
    bool bOwnerSelectable=false;
    bool IsPassive() const { return Role==TEXT("passive"); }
    const FOGContentId& GetSkillId() const { return IsPassive()?Passive.PassiveSkillId:Ability.SkillId; }
    const FOGNativeAbilityDefinition* FindAbility(const FOGContentId& Skill) const
    {
        if (!IsPassive() && Ability.SkillId==Skill) return &Ability;
        return ReactionAbilities.FindByPredicate([&](const auto& Value){return Value.SkillId==Skill;});
    }
};

/** The compiler materializes only the installed grammar's typed native
 * primitives. Canonical skills/receipts own the result; no mutable global
 * asset registration or independent ability persistence is introduced. */
class OFFLINEGAME_API FOGCharacterSkillSynthesisService
{
public:
    static bool IsSynthesisRecord(const FOGEntitySkillRecord& Skill);
    static bool ReadLearned(IOGWorldStore& Store,const FOGEntityId& Subject,const FOGContentId& SkillId,
        int64 Tick,FOGOptionalPackageHost* Host,FOGSynthesizedSkillProjection& Out,FString& Error);
    static bool ReadRecord(IOGWorldStore& Store,const FOGEntitySkillRecord& Skill,int64 Tick,
        FOGOptionalPackageHost* Host,FOGSynthesizedSkillProjection& Out,FString& Error);
    /** Reconstructs immutable earned mechanics. Current/historical selection is
     * established separately by ReadRecord using its saved selection receipt. */
    static bool ReadRetained(IOGWorldStore& Store,const FOGEntityId& Subject,const FOGContentId& SkillId,
        const FOGEntityId& ReceiptId,int64 Tick,FOGOptionalPackageHost* Host,
        FOGSynthesizedSkillProjection& Out,FString& Error);
private:
    friend class FOGCharacterAdvancementService;
    static bool Qualify(IOGWorldStore& Store,FOGOptionalPackageHost* Host,const FOGCharacterAdvancementRequest& Request,
        const FOGCharacterAdvancementOperation& Operation,int64 Tick,bool& Qualified,
        TSharedPtr<FJsonObject>& Evidence,FString& Reason,FString& Error);
    static bool Apply(IOGWorldStore& Store,FOGOptionalPackageHost* Host,const FOGCharacterAdvancementRequest& Request,
        const FOGCharacterAdvancementOperation& Operation,const FOGEntityId& Qualification,const FOGEntityId& ReceiptId,
        int64 Tick,FOGContentId& OutSkillId,TSharedPtr<FJsonObject>& OutProof,FString& Error);
};
