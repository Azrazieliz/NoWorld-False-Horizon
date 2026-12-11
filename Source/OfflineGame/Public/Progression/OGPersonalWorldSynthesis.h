#pragma once

#include "Progression/OGCharacterAdvancementService.h"
#include "Rules/OGRulePriority.h"
#include "OGPersonalWorldSynthesis.generated.h"

/** A reusable low-level law/technique, selected from the actual individual.
 * It is not a named inner-world template or a newly invented character kit. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGPersonalWorldContribution
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId ContributionId;
    /** Facts are canonical self/history/previous-world observations assembled by
     * the resolver. Other sources use the shared real-state predicate evaluator. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString QualificationJson;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGDefinitionReference NativeDefinition;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName NativeRole;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGDefinitionReference> Resources;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FName> Capabilities;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName ConflictGroup;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bAdditive=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bRetainOnceIntegrated=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGRulePriority Priority;
};

/** Installed synthesis grammar over personal existence and history. Every
 * actual expression resolves independently, without a thematic template ID. */
UCLASS(BlueprintType)
class OFFLINEGAME_API UOGPersonalWorldSynthesisDefinition : public UOGReusableDefinition
{
    GENERATED_BODY()
public:
    UOGPersonalWorldSynthesisDefinition() { System=SystemId(); }
    static FName SystemId() { return TEXT("personal_world_synthesis"); }
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString OriginalSourceReference;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FName> RelevantHistoricalEventTypes;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGPersonalWorldContribution> Contributions;
    virtual bool ValidateDefinition_Implementation(FString& Error) const override;
    virtual void CollectRequiredDefinitions(TArray<FOGDefinitionReference>& Out) const override;
};

class OFFLINEGAME_API FOGPersonalWorldSynthesisService
{
public:
    /** Both the intrinsic World and an evolved collectible Fantasm expose only
     * their actually committed native sources and exact capability claims. */
    static bool ReadIntegrations(const IOGWorldStore& Store,const FOGEntityId& Subject,int64 Tick,
        TArray<FOGNativeLearnedSkillIntegration>& Out,TArray<FName>& Capabilities,FString& Error);
    static bool ReadReceiptIntegrations(const IOGWorldStore& Store,const FOGEntityId& Subject,
        const FOGEntityId& ReceiptId,int64 Tick,TArray<FOGNativeLearnedSkillIntegration>& Out,
        TArray<FName>& Capabilities,FString& Error);
    /** Exact installed source of each currently earned capability. Explicit
     * constitution claims may subsequently restrict its current expression. */
    static bool ReadCapabilitySources(const IOGWorldStore& Store,const FOGEntityId& Subject,int64 Tick,
        TMap<FName,FOGDefinitionReference>& Out,FString& Error);
private:
    friend class FOGCharacterAdvancementService;
    static bool Apply(IOGWorldStore& Store,FOGOptionalPackageHost* Host,
        const FOGCharacterAdvancementRequest& Request,const FOGContentId& Profile,
        const FOGEntityId& Qualification,const FOGEntityId& Receipt,int64 Tick,
        TSharedPtr<FJsonObject>& OutComposition,FString& Error);
    static bool ApplyFantasm(IOGWorldStore& Store,FOGOptionalPackageHost* Host,
        const FOGCharacterAdvancementRequest& Request,const FOGContentId& Grade,
        const FOGContentId& Profile,const FString& StatePatch,
        const FOGEntityId& Qualification,const FOGEntityId& Receipt,int64 Tick,
        TSharedPtr<FJsonObject>& OutComposition,FString& Error);
};
