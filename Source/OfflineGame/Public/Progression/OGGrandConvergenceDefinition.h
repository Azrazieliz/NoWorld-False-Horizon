#pragma once
#include "Content/OGDefinitionLibrary.h"
#include "OGGrandConvergenceDefinition.generated.h"

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGConvergenceRouteNode
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId RouteId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId NodeId;
};

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGConvergenceLineageRequirement
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId LineageId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGConvergenceRouteNode> CompletedNodes;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId RequiredVersionId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName RequiredReinforcementState;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGContentId> RequiredSkills;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGContentId> RequiredForms;
};

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGConvergenceSkillSynthesis
{
    GENERATED_BODY()
    /** Exact learned inputs, not merely skill IDs supplied by the caller. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGContentId> Inputs;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId Output;
};

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGConvergenceFormSynthesis
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGContentId> Inputs;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId Output;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId VersionId;
};

/** Per-Identity authored set and actual result expression. Initial fusion
 * and later extensions have distinct stable rule IDs. */
UCLASS(BlueprintType)
class OFFLINEGAME_API UOGGrandConvergenceDefinition : public UOGReusableDefinition
{
    GENERATED_BODY()
public:
    UOGGrandConvergenceDefinition();
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId IdentityId;
    /** Empty for initial fusion; otherwise exact prerequisite Grand Version. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId RequiredGrandVersionId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId ResultVersionId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 ResultLevel=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName ResultRarity;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGConvergenceLineageRequirement> Lineages;
    /** Only explicit compatible nodes express completed state; other route
     * histories remain available through the retained source records. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGConvergenceRouteNode> ExpressedNodes;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGConvergenceSkillSynthesis> SkillSynthesis;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGConvergenceFormSynthesis> FormSynthesis;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString OriginalSourceReference;
    virtual bool ValidateDefinition_Implementation(FString& Error) const override;
    virtual void CollectRequiredDefinitions(TArray<FOGDefinitionReference>& Out) const override;
    virtual bool ValidateResolvedReferences(const FOGDefinitionResolver& Resolve,FString& Error) const override;
};
