#pragma once

#include "Content/OGDefinitionLibrary.h"
#include "World/OGSovereigntyDefinitions.h"
#include "World/OGStrategicRuleExecution.h"
#include "World/OGDomainPowerExecution.h"
#include "Rules/OGRulePriority.h"
#include "OGDomainConceptSynthesis.generated.h"

class UOGDomainCombatPowerDefinition;

/** A source-owned variable group of actual Concepts of the selected Core. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGDomainConceptSynthesisGroup
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName Name;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MinimumInputs=1;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MaximumInputs=1;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGContentId> AllowedConcepts;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString QualificationJson;
    /** These source-authorized native families are copied exactly. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bIncludeStatEffects=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bIncludeRuleEffects=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bIncludeCapabilities=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bIncludeRulerCommands=false;
};

/** A construction law, not a table of named Concept combinations. The exact
 * envelope supplies overlap/Authority semantics; admitted input powers retain
 * their own executable source values and recipient/personal-World restrictions. */
UCLASS(BlueprintType)
class OFFLINEGAME_API UOGDomainConceptSynthesisDefinition : public UOGReusableDefinition
{
    GENERATED_BODY()
public:
    UOGDomainConceptSynthesisDefinition() { System=SystemId(); }
    static FName SystemId() { return TEXT("domain_concept_synthesis"); }
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString OriginalSourceReference;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGDefinitionReference EnvelopePower;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGDomainConceptSynthesisGroup> Groups;
    /** The result inherits this actual Concept's grade and semantic properties;
     * there is no invented arithmetic over grades or generic power score. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName GradeSourceGroup;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 GradeSourceOccurrence=0;
    /** Explicit fate of contributing Concepts: active / suppressed / lost. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName InputResultState;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString QualificationJson;
    /** Engineering work/evidence grants for one source construction, not a
     * ceiling on a Domain's power or number of historical Concepts. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MaximumSourcePowers=128;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MaximumConceptInputs=128;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MaximumProofBytes=4194304;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MaximumLineageDepth=64;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MaximumLineageEdges=1024;
    virtual bool ValidateDefinition_Implementation(FString& Error) const override;
    virtual void CollectRequiredDefinitions(TArray<FOGDefinitionReference>& Out) const override;
    virtual bool ValidateResolvedReferences(const FOGDefinitionResolver& Resolve,FString& Error) const override;
};

/** Exact typed native construction. All values originate in installed powers;
 * only supported composition of those values is performed by the compiler. */
USTRUCT()
struct OFFLINEGAME_API FOGConstructedDomainPowerSpecification
{
    GENERATED_BODY()
    UPROPERTY() FOGContentId PowerId;
    UPROPERTY() FString RecipientRequirementsJson;
    UPROPERTY() FString PersonalWorldInteractionJson;
    UPROPERTY() TArray<FOGDefinitionReference> StatEffects;
    UPROPERTY() TArray<FOGDefinitionReference> RuleEffects;
    UPROPERTY() TArray<FName> GrantedCapabilities;
    UPROPERTY() TArray<FOGDefinitionReference> RulerCommands;
    UPROPERTY() FName ConflictGroup;
    UPROPERTY() FName OverlapPolicy;
    UPROPERTY() FOGRulePriority Priority;
};

struct OFFLINEGAME_API FOGDomainConceptConstructionRequest
{
    FOGEntityId ActorId,CoreId,TargetId,RequestId;
    FOGContentId OperationId;
    TMap<FName,TArray<FOGContentId>> ConceptInputs;
    bool ReadInputs(const TSharedPtr<FJsonObject>& Payload,FString& Error);
};

/** Owns the transient adapter and actual source consumers together. A live
 * native projection retains this object; it never installs a global asset. */
struct OFFLINEGAME_API FOGDomainConstructedPower
{
    ~FOGDomainConstructedPower() { Definition.Reset(); }
    TStrongObjectPtr<UOGDomainCombatPowerDefinition> Definition;
    TArray<TUniquePtr<FOGDefinitionConsumerLease>> Consumers;
    TArray<TSharedPtr<FOGDomainConstructedPower>> ConstituentConsumers;
    TSharedPtr<FJsonObject> Provenance;
};

struct OFFLINEGAME_API FOGDomainConceptConstruction
{
    bool bQualified=false;
    FString Reason;
    FOGDomainConceptChange ResultConcept;
    TArray<FOGDomainConceptChange> InputChanges;
    TSharedPtr<FJsonObject> Proof;
    TSharedPtr<FOGDomainConstructedPower> Power;
};

/** Actual owned Concept/native-power construction. Source qualification and
 * inspection are separate from the existing paid Domain operation transaction. */
class OFFLINEGAME_API FOGDomainConceptSynthesisService
{
public:
    static bool Review(IOGWorldStore& Store,FOGOptionalPackageHost* Host,
        const FOGDomainConceptConstructionRequest& Request,int64 Tick,FOGDomainConceptConstruction& Out,FString& Error);
    static bool Execute(IOGWorldStore& Store,FOGOptionalPackageHost* Host,
        const FOGDomainConceptConstructionRequest& Request,int64 Tick,FOGContentId& OutConcept,FString& Error);
    /** Current active-concept projection. Historical constituents are recovered
     * internally from their original immutable receipt instead of current state. */
    static bool ReadPower(IOGWorldStore& Store,FOGOptionalPackageHost* Host,const FOGEntityId& Core,
        const FOGContentId& Concept,int64 Tick,TSharedPtr<FOGDomainConstructedPower>& Out,FString& Error);
    static TSharedPtr<FJsonObject> SerializeRequest(const FOGDomainConceptConstructionRequest& Request);
private:
    friend class FOGDomainCoreService;
    static bool Compile(IOGWorldStore& Store,FOGOptionalPackageHost* Host,const FOGDomainConceptConstructionRequest& Request,
        const UOGDomainProfileDefinition& Profile,const FOGDomainOperationRule& Operation,const FOGStrategicRuleContext& Context,
        const TSharedPtr<FJsonObject>& Retained,FOGDomainConceptConstruction& Out,FString& Error);
};
