#pragma once

#include "CoreMinimal.h"
#include "Content/OGDefinitionLibrary.h"
#include "OGNativeUiContent.generated.h"

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGNativeUiLabel
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FName Kind;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FOGContentId ContentId;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FText Label;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FText Description;
    /** Authored display ordering only. Never interpreted as mechanical power. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly) int32 DisplayOrder = 0;
};

/** Localized labels travel with independent content. Internal IDs are never fallback labels. */
UCLASS(BlueprintType)
class OFFLINEGAME_API UOGNativeUiContentDefinition : public UOGReusableDefinition
{
    GENERATED_BODY()
public:
    UOGNativeUiContentDefinition();
    UPROPERTY(EditAnywhere, BlueprintReadOnly) TArray<FOGNativeUiLabel> Labels;
    virtual bool ValidateDefinition_Implementation(FString& Error) const override;
    static bool FindLabel(FName Kind, const FOGContentId& Id, FOGNativeUiLabel& Out);
    /** One pass over published labels for a caller-supplied set of visible
     * entries. Never enumerate undiscovered entries into a player view. */
    static void FindVisibleLabels(FName Kind, const TSet<FOGContentId>& Visible,
        TMap<FOGContentId, FOGNativeUiLabel>& Out);
    static FText LabelOr(FName Kind, const FOGContentId& Id, const FText& Fallback);
};
