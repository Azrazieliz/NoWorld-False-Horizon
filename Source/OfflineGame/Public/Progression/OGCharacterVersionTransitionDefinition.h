#pragma once
#include "Content/OGDefinitionLibrary.h"
#include "Combat/OGWorldAbilityDefinition.h"
#include "OGCharacterVersionTransitionDefinition.generated.h"

/** An acquired form can also change at a settled encounter boundary only
 * when this exact mode is authored. No implied price, action, refill or
 * cost waiver is inferred for an unlisted mode. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGVersionEncounterTerms
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) EOGCombatExecutionMode Mode=EOGCombatExecutionMode::Turn;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGNativeAbilityResourceAmount> Costs;
};

/** An explicit same-body custody move. No implicit owner, item substitution,
 * inventory transfer or auto-discard if the destination cannot be used. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGVersionEquipmentRelocation
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId FromSlot;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId ToSlot;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId ItemDefinition;
    /** A nonempty binding state is not portable just because the item fits. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bCarryBindingState=false;
};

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
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGVersionEncounterTerms> SettledEncounterTerms;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGVersionEquipmentRelocation> EquipmentRelocations;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString OriginalSourceReference;
    virtual bool ValidateDefinition_Implementation(FString& Error) const override;
    virtual void CollectRequiredDefinitions(TArray<FOGDefinitionReference>& Out) const override;
    virtual bool ValidateResolvedReferences(const FOGDefinitionResolver& Resolve,FString& Error) const override;
};
