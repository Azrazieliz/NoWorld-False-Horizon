#pragma once

#include "Content/OGDefinitionLibrary.h"
#include "Combat/OGWorldAbilityDefinition.h"
#include "OGSkillSynthesisDefinition.generated.h"

UENUM(BlueprintType)
enum class EOGSkillSynthesisInput : uint8 { LearnedTechnique, InstalledPrimitive };

UENUM(BlueprintType)
enum class EOGSkillSynthesisNativeKind : uint8 { Ability, Passive };

/** One source-constrained input group. The request names an ordered selection of
 * earned techniques or admitted primitives, never executable data. Existing
 * single-input definitions retain the exact one-input default. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGSkillSynthesisSlot
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName SlotId;
    /** Source-owned compatibility limits, not a global learned-skill or power
     * cap. A variable group requires an explicit ordered request selection. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MinimumInputs=1;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MaximumInputs=1;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bAllowRepeatedInputs=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) EOGSkillSynthesisInput Source=EOGSkillSynthesisInput::LearnedTechnique;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) EOGSkillSynthesisNativeKind NativeKind=EOGSkillSynthesisNativeKind::Ability;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGContentId> AllowedLearnedSkills;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName RequiredLearnedState;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGDefinitionReference> PrimitiveChoices;
    /** Real individual/source observations, plus synthesis_input facts assembled
     * from the resolved technique. This is not a predicate over request JSON. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString QualificationJson;
    /** Copy these exact native packets, in this authored order. Their source
     * coefficients, conditions, damage types and Authority remain intact. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<int32> PacketIndices;
    /** Copy the complete effect programs, retaining all original branching and
     * operation ownership. The compiler rebases their typed local indices. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bIncludeEffects=false;
    /** Passive composition retains each selected trigger's complete conditions,
     * action order, targeting, phase eligibility and activation limits. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<int32> TriggerIndices;
};

/** Replace one exact action position in the composed passive with an actual
 * ability input. No request supplies a trigger, predicate, cost or coefficient. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGSkillSynthesisReactionBinding
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 TriggerIndex=INDEX_NONE;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 ActionIndex=INDEX_NONE;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName AbilityInputSlot;
    /** Zero-based occurrence in an explicitly ordered variable input group. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 AbilityInputOccurrence=0;
};

/** The envelope explicitly supplies the new action's costs, targeting, readiness,
 * motion and timing. Slots graft approved native mechanical payloads into it.
 * No globally predefined output skill or generated script is required. */
UCLASS(BlueprintType)
class OFFLINEGAME_API UOGSkillSynthesisDefinition : public UOGReusableDefinition
{
    GENERATED_BODY()
public:
    UOGSkillSynthesisDefinition() { System=SystemId(); }
    static FName SystemId() { return TEXT("skill_synthesis"); }
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString OriginalSourceReference;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FText DisplayName;
    UPROPERTY(EditAnywhere,BlueprintReadOnly,meta=(MultiLine=true)) FText Description;
    /** Exactly one installed envelope or actual resolved input slot is used. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGDefinitionReference EnvelopeAbility;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGDefinitionReference EnvelopePassive;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName EnvelopeInputSlot;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGSkillSynthesisSlot> Slots;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGSkillSynthesisReactionBinding> ReactionBindings;
    /** Optional actual whole-construction qualification. Its facts include
     * source_outcome and synthesis (ordered resolved input groups and native
     * structure). The request cannot manufacture these facts or coefficients. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString CompositionQualificationJson;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName NativeRole=FName(TEXT("active"));
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId ReplacesSkillId;
    /** Scope is explicitly authored for the derived ability. Empty permits a
     * continuing individual to retain the technique through Version evolution;
     * the generated SkillId and canonical learning proof still bind ownership. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId OutputIdentityId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId OutputVersionId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGDefinitionReference> Resources;
    /** Optional exact physical timing/delivery plan for the composed packet
     * order. No World timing is inferred from Turn action timing. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bHasWorldAbility=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGWorldAbilitySpecification WorldAbility;
    virtual bool ValidateDefinition_Implementation(FString& Error) const override;
    virtual void CollectRequiredDefinitions(TArray<FOGDefinitionReference>& Out) const override;
};
