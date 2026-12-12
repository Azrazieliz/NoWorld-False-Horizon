#pragma once

#include "Content/OGDefinitionLibrary.h"
#include "OGIntelligenceContentDefinition.generated.h"

/** Semantic knowledge about an actual independently installed gameplay definition.
 * These are descriptions and conditions, never evidence that an instance already
 * exists, was acquired, was discovered or participated in the World's history. */
UCLASS(BlueprintType)
class OFFLINEGAME_API UOGIntelligenceContentDefinition : public UOGReusableDefinition
{
    GENERATED_BODY()
public:
    UOGIntelligenceContentDefinition() { System=DefinitionSystem(); }
    static FName DefinitionSystem() { return TEXT("game.intelligence_content"); }
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGDefinitionReference Subject;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FName> SemanticTags;
    /** Open semantic structure: identity, nature, mechanics, environment,
     * relationships and relevance. It may describe any existing content system. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly,meta=(MultiLine=true)) FString WorldMeaningJson=TEXT("{}");
    /** Knowledge disclosed to an individual only after their actual discovery
     * fact identifies this definition; hidden World meaning is never copied. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly,meta=(MultiLine=true)) FString DiscoveredMeaningJson=TEXT("{}");
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FName> DiscoveryFactKeys;
    /** Installed restrictions for prospective introduction. Evaluated again
     * by operators and actual services; this is never an acquisition grant. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly,meta=(MultiLine=true)) FString ProspectiveRequirementsJson=TEXT("{\"constant\":false}");
    virtual bool ValidateDefinition_Implementation(FString& Error) const override;
    virtual void CollectRequiredDefinitions(TArray<FOGDefinitionReference>& Out) const override;
    virtual bool ValidateResolvedReferences(const FOGDefinitionResolver& Resolve,FString& Error) const override;
};

