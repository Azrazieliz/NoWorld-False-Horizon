#pragma once

#include "Content/OGDefinitionLibrary.h"
#include "OGHeroicPatternDefinition.generated.h"

/** A sourced acquisition pattern records a World life without replacing that
 * individual. Its later Manifestations use the ordinary acquisition engine. */
UCLASS(BlueprintType)
class OFFLINEGAME_API UOGHeroicPatternDefinition : public UOGReusableDefinition
{
    GENERATED_BODY()
public:
    UOGHeroicPatternDefinition() { System=SystemId(); }
    static FName SystemId() { return TEXT("heroic_pattern"); }
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString OriginalSourceReference;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId IdentityId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGContentId> PublishedVersionIds;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FName> AllowedAccessStates;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString AcquisitionEligibilityJson;
    virtual bool ValidateDefinition_Implementation(FString& Error) const override;
    virtual void CollectRequiredDefinitions(TArray<FOGDefinitionReference>& Out) const override;
    virtual bool ValidateResolvedReferences(const FOGDefinitionResolver& Resolve,FString& Error) const override;
};
