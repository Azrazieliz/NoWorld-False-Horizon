#pragma once
#include "CoreMinimal.h"
#include "Characters/OGCharacterDefinitions.h"
#include "Content/OGDefinitionLibrary.h"
#include "OGCharacterSourceDefinition.generated.h"

/** Published immutable Identity source. Manifestations never own a second copy
 * of this definition; their rarity, level and history remain in the World Store. */
UCLASS(BlueprintType)
class OFFLINEGAME_API UOGCharacterIdentityAsset : public UOGReusableDefinition
{
    GENERATED_BODY()
public:
    UOGCharacterIdentityAsset();
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGCharacterIdentityDefinition Identity;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString OriginalSourceReference;
    virtual bool ValidateDefinition_Implementation(FString& Error) const override;
};

/** Published Version source. Independently installed versions point to the
 * exact Identity; optional playable/presentation contracts are typed references. */
UCLASS(BlueprintType)
class OFFLINEGAME_API UOGCharacterVersionAsset : public UOGReusableDefinition
{
    GENERATED_BODY()
public:
    UOGCharacterVersionAsset();
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGCharacterVersionDefinition Version;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString OriginalSourceReference;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGDefinitionReference GameplayKit;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGDefinitionReference Appearance;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGDefinitionReference VisualCatalog;
    virtual bool ValidateDefinition_Implementation(FString& Error) const override;
    virtual void CollectRequiredDefinitions(TArray<FOGDefinitionReference>& Out) const override;
    virtual bool ValidateResolvedReferences(const FOGDefinitionResolver& Resolve,FString& Error) const override;
};
