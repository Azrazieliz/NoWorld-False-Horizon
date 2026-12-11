#pragma once

#include "Content/OGDefinitionLibrary.h"
#include "OGEquipmentDevelopmentDefinition.generated.h"

UENUM(BlueprintType)
enum class EOGEquipmentDevelopmentKind : uint8 { Evolution, Absorption, Fusion, Imprinting, Awakening, Recognition };

UENUM(BlueprintType)
enum class EOGEquipmentDevelopmentWitness : uint8 { Item, Performer, Wearer, Owner };

/** A constituent is an exact row of the executing recipe, with its already
 * authored retention, transfer or consumption. Merely naming it never consumes it. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGEquipmentDevelopmentInput
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 RecipeInputIndex=INDEX_NONE;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName RelationKind;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bRequireEntireInstance=true;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString RequirementsJson;
};

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGEquipmentImprintRequirement
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId SkillId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName LearnedState;
};

/** S.3-S.6 / AX.11: a sourced item/forge/ability mechanic, never a universal
 * feed-items rule. The existing object action settles every physical input. */
UCLASS(BlueprintType)
class OFFLINEGAME_API UOGEquipmentDevelopmentDefinition : public UOGReusableDefinition
{
    GENERATED_BODY()
public:
    UOGEquipmentDevelopmentDefinition() { System=SystemId(); }
    static FName SystemId() { return TEXT("equipment_evolution"); }
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString OriginalSourceReference;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId ObjectId;
    /** Empty preserves the current model. An explicit different installed
     * model transforms this same ItemId; it never creates or resets an item. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId ResultObjectId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) EOGEquipmentDevelopmentKind Kind=EOGEquipmentDevelopmentKind::Evolution;
    /** Empty means no prior earned stage. An initial object JSON cannot assert one. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId RequiredStageId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId ResultStageId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString RequirementsJson;
    /** Optional actual initiating event; its selected participant must be attested. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FName> AcceptedSourceEventTypes;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) EOGEquipmentDevelopmentWitness SourceWitness=EOGEquipmentDevelopmentWitness::Item;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGEquipmentDevelopmentInput> Constituents;
    /** Actual learned techniques of the person performing this operation. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGEquipmentImprintRequirement> RequiredSkills;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 MinimumAffinity=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId RequiredAffinityMilestoneId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) EOGEquipmentDevelopmentWitness AffinityWith=EOGEquipmentDevelopmentWitness::Performer;
    /** Only explicit removals suppress an earlier earned behavior. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGDefinitionReference> AddBehaviors;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGContentId> RemoveBehaviors;
    /** Authored recognition preserves this individual object's physical identity. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FText BestowedName;
    FOGContentId ResultModel() const { return ResultObjectId.IsEmpty()?ObjectId:ResultObjectId; }
    virtual bool ValidateDefinition_Implementation(FString& Error) const override;
    virtual void CollectRequiredDefinitions(TArray<FOGDefinitionReference>& Out) const override;
    virtual bool ValidateResolvedReferences(const FOGDefinitionResolver& Resolve,FString& Error) const override;
};
