#pragma once
#include "CoreMinimal.h"
#include "Combat/OGCombatMath.h"
#include "Effects/OGNativeEffectTypes.h"
#include "Combat/OGNativeMechanicalCondition.h"
#include "Combat/OGNativeReactionEvidence.h"
#include "Engine/DataAsset.h"
#include "OGNativeCombatAbility.generated.h"

UENUM(BlueprintType)
enum class EOGNativeAbilityTargets : uint8 { SingleEnemy, SingleAlly, Self, AllEnemies, AllAllies };
UENUM(BlueprintType)
enum class EOGNativeAbilityEffect : uint8 { Damage, Healing };
UENUM(BlueprintType)
enum class EOGNativeScaleStat : uint8 { Attack, MaxHp, Defense, TargetMissingNominalHp, TargetCurrentNominalHp, TargetAttack, TargetDefense, SourceExactEffectStacks, TargetExactEffectStacks, TriggerReceiptMagnitude };
UENUM(BlueprintType)
enum class EOGNativeDefenseReference : uint8 { Unspecified, Attack, MaxHp, Defense, Fixed };

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGNativeAbilityScale
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) EOGNativeScaleStat Stat=EOGNativeScaleStat::Attack;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MultiplierBps=0;
    /** Exact effect identity for Source/TargetExactEffectStacks; never inferred from a family. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId EffectStackTypeId;
    /** Requires the exact native reaction proof; ordinary commands cannot supply an event or override its value. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) EOGNativeReactionMagnitude ReactionMagnitude=EOGNativeReactionMagnitude::Unspecified;
    bool IsEffectStackScale() const
    { return Stat==EOGNativeScaleStat::SourceExactEffectStacks || Stat==EOGNativeScaleStat::TargetExactEffectStacks; }
    bool IsReactionScale() const { return Stat==EOGNativeScaleStat::TriggerReceiptMagnitude; }
    bool operator==(const FOGNativeAbilityScale& V) const
    { return Stat==V.Stat && MultiplierBps==V.MultiplierBps && EffectStackTypeId==V.EffectStackTypeId && ReactionMagnitude==V.ReactionMagnitude; }
};
/** An authored ordinary packet; no guessed scale/reference, status or resurrection. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGNativeAbilityPacket
{
    GENERATED_BODY()
    /** Re-evaluated at each real repeat/contact after preceding consequences. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGNativeMechanicalCondition Condition;
    /** Explicit ordinary/specialized packet Authority; an empty ID uses the owning skill's identity at ordinary priority. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGRulePriority RulePriority;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) EOGNativeAbilityEffect Effect=EOGNativeAbilityEffect::Damage;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGNativeAbilityScale> Scaling;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGLargeNumber FlatAmount;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) EOGNativeDefenseReference DefenseReference=EOGNativeDefenseReference::Unspecified;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGLargeNumber FixedDefenseReference;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGLargeNumber NegativeDefenseBase=FOGLargeNumber::FromInt64(2);
    UPROPERTY(EditAnywhere,BlueprintReadOnly) EOGBaseDamageType DamageType=EOGBaseDamageType::Physical;
    /** Optional exact admitted source effect that selects this packet's other authored damage type. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId DamageConversionSourceEffectId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) EOGBaseDamageType ConvertedDamageType=EOGBaseDamageType::Physical;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 Repeats=1;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bCanCrit=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bCanBeBlocked=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bAllowHitOverflow=false;
    /** Original authority for ignoring only this packet's damage Rank channel. Empty uses ordinary suppression. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString RankDamageBypassSourceReference;
    FOGLargeNumber ResolveDefenseReference(const FOGCombatStats& SourceStats) const;
    bool operator==(const FOGNativeAbilityPacket& V) const;
};
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGNativeAbilityResourceAmount
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId ResourceId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 Amount=0;
    bool operator==(const FOGNativeAbilityResourceAmount& V) const { return ResourceId==V.ResourceId && Amount==V.Amount; }
};
/** Exact repeat interval from one shared packet; staging never copies or rescales skill numbers. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGNativeAbilityPacketSlice
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 PacketIndex=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 FirstRepeat=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 RepeatCount=1;
};
/** Shared skill mechanics. Empty scope accepts any real kit owning this skill ID.
 * Special mechanics retain their own native executors, including every Luminous form. */
UENUM(BlueprintType)
enum class EOGNativeHpReadiness : uint8 { None, Below, AtMost, Above, AtLeast };

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGNativeEffectReadiness
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId EffectId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bRequirePresent=true;
    bool operator==(const FOGNativeEffectReadiness& Other) const
    { return EffectId==Other.EffectId && bRequirePresent==Other.bRequirePresent; }
};

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGNativeAbilityDefinition
{
    GENERATED_BODY()
    /** Optional source restrictions; a shared skill need not be duplicated per character. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId IdentityId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId VersionId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId SkillId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString OriginalSourceReference;
    /** Existing global semantic motion key; independent of actor/wardrobe clip assets. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName MotionSemantic;
    /** Optional exact capabilities from the source's committed constitution; no body template is inferred. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FName> RequiredSourceCapabilities;
    /** Optional exact installed statuses that must be present/absent on the source at acceptance. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGNativeEffectReadiness> SourceEffectReadiness;
    /** Optional exact skill this Unit must have successfully completed earlier in this encounter. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId RequiredEarlierResolvedOwnSkill;
    /** Optional source-defined acceptance gates over the real current source
     * and intended recipients. Source gate evaluates self; recipient gate
     * evaluates each actually authorized target, not a future contact. Neither
     * gate replaces the separately authored packet/contact conditions. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGNativeMechanicalCondition SourceAcceptanceCondition;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGNativeMechanicalCondition RecipientAcceptanceCondition;
    /** Explicit no-cost contract, or exact authored costs paid by this source unit. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bNoResourceCost=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGNativeAbilityResourceAmount> ResourceCosts;
    /** Optional exact nominal HP sacrifice. Positive payment must leave the source alive; it is not incoming damage. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGLargeNumber SourceNonlethalHpCost;
    /** Optional exact source nominal-HP condition for accepting the action. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) EOGNativeHpReadiness SourceHpReadiness=EOGNativeHpReadiness::None;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 SourceHpThresholdBps=0;
    /** Applied once after successful resolution, clamped to the source's admitted resource capacity. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGNativeAbilityResourceAmount> ResourceChanges;
    /** Number of intervening own actions; no arbitrary timer or global team cooldown. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 CooldownOwnerActions=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) EOGNativeAbilityTargets Targets=EOGNativeAbilityTargets::SingleEnemy;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bIncludeSelf=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGNativeAbilityPacket> Packets;
    /** Ordered effects share the global library; no per-character effect assets. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGNativeAbilityEffectOperation> Effects;
    /** Optional topological operation trees; empty keeps the existing ordered effect list. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGNativeCompositionNode> BeforeEffectProgram;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGNativeCompositionNode> AfterEffectProgram;
    /** World only. On the first eligible paid return to each recipient,
     * the current controller resolves both phases of the recipient's
     * status program at contact. Costs and all source operations stay
     * with the original caster. An ordinary first contact keeps its
     * existing deferred after phase, never both. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bAllowReturnedRecipientEffects=false;
    bool AllowsReturnedContact() const;
    /** Signed action-value change to each eligible resolved Turn recipient. Zero leaves timing untouched. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 TurnActionValueDelta = 0;
    bool MatchesSource(const FOGContentId& Identity,const FOGContentId& Version) const;
    bool Validate(FString& Error) const;
    void CollectMechanicalEffectReferences(TArray<FOGContentId>& Out) const;
    void CollectFieldReferences(TArray<FOGContentId>& Out) const;
    bool RequiresMechanicalCapabilities() const;
    bool RequiresSpatialWitnesses() const;
    bool operator==(const FOGNativeAbilityDefinition& V) const;
};

UCLASS(BlueprintType)
class OFFLINEGAME_API UOGNativeCombatAbility : public UDataAsset
{
    GENERATED_BODY()
public:
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGNativeAbilityDefinition Definition;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FText DisplayName;
    UPROPERTY(EditAnywhere,BlueprintReadOnly,meta=(MultiLine=true)) FText Description;
    bool ValidateInstalled(FString& Error) const;
};
