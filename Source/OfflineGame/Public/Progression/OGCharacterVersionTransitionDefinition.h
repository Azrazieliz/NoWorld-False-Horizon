#pragma once
#include "Content/OGDefinitionLibrary.h"
#include "OGCharacterVersionTransitionDefinition.generated.h"

/** A continuing Manifestation may express another authored Version only after
 * obtaining its own required form. This never changes another copy or creates
 * a new collectible copy. Separate acquisition remains the gacha authority. */
UCLASS(BlueprintType)
class OFFLINEGAME_API UOGCharacterVersionTransitionDefinition : public UOGReusableDefinition
{
    GENERATED_BODY()
public:
    UOGCharacterVersionTransitionDefinition();
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId IdentityId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId FromVersionId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId ToVersionId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId RequiredFormId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString OriginalSourceReference;
    virtual bool ValidateDefinition_Implementation(FString& Error) const override;
    virtual void CollectRequiredDefinitions(TArray<FOGDefinitionReference>& Out) const override;
    virtual bool ValidateResolvedReferences(const FOGDefinitionResolver& Resolve,FString& Error) const override;
};
