#pragma once
#include "CoreMinimal.h"
#include "Kismet/BlueprintFunctionLibrary.h"
#include "OGNativeDefinitionCompiler.generated.h"

/** Explicit editor production. Compiles existing native definition classes;
 * it never generates executable code, mounts packages or modifies a save. */
UCLASS()
class OFFLINEGAME_API UOGNativeDefinitionCompiler : public UBlueprintFunctionLibrary
{
    GENERATED_BODY()
public:
    UFUNCTION(BlueprintCallable,Category="NoWorld|ContentProduction")
    static bool CompileCollection(const FString& PlanPath,const FString& ReceiptPath,FString& Error);
};
