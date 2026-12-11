#pragma once
#include "CoreMinimal.h"
#include "Content/OGContentId.h"
#include "OGInteractionExecutionRequirements.generated.h"

/** Actual equipped item, matched against canonical physical custody/binding. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGInteractionEquipmentRequirement
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId ItemDefinitionId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId SlotId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bAllowBroken=false;
};

/** Optional source-specific physical constraints. Empty requirements do not
 * invent anatomy, an injury threshold, relationship gates or a universal policy. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGInteractionRoleRequirement
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName Role;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId BodyPlanId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGContentId> RequiredParts;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FName> RequiredCapabilities;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGInteractionEquipmentRequirement> Equipment;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName MovementContext;
    /** Existing canonical predicate grammar; source roles are exact entity bindings.
     * subject is this role, actor is the Ruler. Physical state is re-read at completion. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly,meta=(MultiLine=true)) FString ConditionJson=TEXT("{\"constant\":true}");
    bool Validate(FString& Error) const;
};
