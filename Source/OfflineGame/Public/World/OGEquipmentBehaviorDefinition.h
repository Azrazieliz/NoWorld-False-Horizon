#pragma once

#include "CoreMinimal.h"
#include "Content/OGDefinitionLibrary.h"
#include "Objects/OGObjectActionDefinition.h"
#include "OGEquipmentBehaviorDefinition.generated.h"

UENUM(BlueprintType)
enum class EOGEquipmentSkillRole : uint8 { Active, Passive, Ultimate };

/** A function is enabled by this actual item/owner relationship. It is not a
 * second item instance, an equipment slot, or a permanent learned technique. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGEquipmentFunction
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName FunctionId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) EOGEquipmentSkillRole Role=EOGEquipmentSkillRole::Active;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGDefinitionReference Skill;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId ReplacesSkillId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId RequiredRankId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId RequiredQualityId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId RequiredAffinityMilestoneId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 MinimumAffinity=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId ProficiencyId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId RequiredProficiencyGradeId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 MinimumProficiency=0;
    /** Authored physical prerequisites are evaluated through the existing constitution. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString RequirementsJson=TEXT("{\"constant\":true}");
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGDefinitionReference> Resources;
};

/** Only an actual completed source action or explicitly selected accepted
 * independent-projectile contact earns this progression. Amounts and
 * milestones are authored per item/method; no universal wear or affinity curve. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGEquipmentPracticeRule
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName RuleId;
    /** Delayed contact uses combat.world_projectile_contact explicitly; it is
     * never an alias for the original action, launch or ordinary World impact. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FName> SourceEventTypes;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGContentId> SourceSkillIds;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bAnyCompletedSkill=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 AffinityGain=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGObjectPracticeGrade> AffinityMilestones;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId ProficiencyId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 ProficiencyGain=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGObjectPracticeGrade> ProficiencyGrades;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString RequirementsJson=TEXT("{\"constant\":true}");
};

UCLASS(BlueprintType)
class OFFLINEGAME_API UOGEquipmentBehaviorDefinition : public UOGReusableDefinition
{
    GENERATED_BODY()
public:
    UOGEquipmentBehaviorDefinition() { System=TEXT("equipment_behavior"); }
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId ObjectId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString OriginalSourceReference;
    /** Present only on the individual item whose immutable development receipt
     * earned this profile; installation alone never grants it to every model. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bRequiresDevelopmentGrant=false;
    /** Optional body/role/environment compatibility beyond the exact installed
     * slot rule. Empty adds no requirement; anatomy is never inferred by name. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString AttachmentRequirementsJson;
    /** A physically retained item can temporarily lose its actual functions
     * without being deleted, transferred or silently repaired. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString ContinuingUseRequirementsJson;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGEquipmentFunction> Functions;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGEquipmentPracticeRule> PracticeRules;
    virtual bool ValidateDefinition_Implementation(FString& Error) const override;
    virtual void CollectRequiredDefinitions(TArray<FOGDefinitionReference>& Out) const override;
    virtual bool ValidateResolvedReferences(const FOGDefinitionResolver& Resolve,FString& Error) const override;
};
