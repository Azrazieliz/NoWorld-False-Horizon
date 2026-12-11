#pragma once

#include "Content/OGDefinitionLibrary.h"
#include "OGWorldFantasmExpressionDefinition.generated.h"

/** An actual expression of a collectible's already acquired World Fantasm.
 * Native action timing, costs and laws remain in their normal executable assets. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGWorldFantasmNativeExpression
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId ExpressionId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGDefinitionReference NativeDefinition;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName NativeRole;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGDefinitionReference> Resources;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FName> Capabilities;
};

/** A published expression profile, independently evolved by actual qualification.
 * It neither chooses a grade nor supplies a shortcut to MR acquisition. */
UCLASS(BlueprintType)
class OFFLINEGAME_API UOGWorldFantasmExpressionDefinition : public UOGReusableDefinition
{
    GENERATED_BODY()
public:
    UOGWorldFantasmExpressionDefinition() { System=SystemId(); }
    static FName SystemId() { return TEXT("world_fantasm_expression"); }
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString OriginalSourceReference;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGWorldFantasmNativeExpression> Expressions;
    virtual bool ValidateDefinition_Implementation(FString& Error) const override;
    virtual void CollectRequiredDefinitions(TArray<FOGDefinitionReference>& Out) const override;
};
