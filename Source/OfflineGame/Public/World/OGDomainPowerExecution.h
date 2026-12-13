#pragma once

#include "CoreMinimal.h"
#include "Content/OGDefinitionLibrary.h"
#include "Effects/OGNativeEffectTypes.h"
#include "Rules/OGRulePriority.h"
#include "OGDomainPowerExecution.generated.h"

class IOGWorldStore;
class FOGTurnBattle;
class UOGRulerTurnCommand;
struct FOGCombatUnitState;
struct FOGWorldEvent;
struct FOGDomainConstructedPower;

/** An explicit executable adapter for a Core/Concept power, independent of character kits. */
UCLASS(BlueprintType)
class OFFLINEGAME_API UOGDomainCombatPowerDefinition : public UOGReusableDefinition
{
    GENERATED_BODY()
public:
    UOGDomainCombatPowerDefinition() { System=SystemId(); }
    static FName SystemId() { return TEXT("world.domain_combat_power"); }
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString RecipientRequirementsJson;
    /** Authored interaction with actual personal World state; no interaction is manufactured for a present World. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString PersonalWorldInteractionJson;
    /** Existing shared effects supply the stat grammar and exact arithmetic. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGDefinitionReference> StatEffects;
    /** Ambient Authority clauses use the shared typed rule executor. Their
     * lifetime is the actual available Domain power and recipient relation. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGDefinitionReference> RuleEffects;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FName> GrantedCapabilities;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGDefinitionReference> RulerCommands;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName ConflictGroup;
    /** exclusive uses higher-order priority; additive requires every overlapping source to authorize it. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName OverlapPolicy=FName(TEXT("exclusive"));
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGRulePriority Priority;
    virtual bool ValidateDefinition_Implementation(FString& Error) const override;
    virtual void CollectRequiredDefinitions(TArray<FOGDefinitionReference>& Out) const override;
    virtual bool ValidateResolvedReferences(const FOGDefinitionResolver& Resolve,FString& Error) const override;
};

struct OFFLINEGAME_API FOGDomainCombatProjection
{
    TArray<FOGNativeEffectModifier> Modifiers;
    TArray<FOGNativeContextualRule> Rules;
    TArray<FOGContentId> ConditionEffectIds;
    TArray<FName> Capabilities;
    TArray<FOGContentId> RulerCommandIds;
    TMap<FOGContentId,FOGEntityId> CommandCoreIds;
    TArray<FOGEntityId> SourceCoreIds;
    TArray<FOGContentId> SourcePowerIds;
    TArray<TSharedPtr<FOGDomainConstructedPower>> ConstructedPowerConsumers;
    FString EvidenceJson;
};

/** Canonical contextual projection. It owns neither personal abilities nor another combat engine. */
class OFFLINEGAME_API FOGDomainPowerExecution
{
public:
    static bool IsResolvingProjection(const IOGWorldStore& Store);
    static bool ReadForEntity(IOGWorldStore& Store,const FOGEntityId& Entity,int64 WorldTick,
        FOGDomainCombatProjection& Out,FString& Error,FOGOptionalPackageHost* Host=nullptr);
    static bool ApplyCombatProjection(IOGWorldStore& Store,FOGTurnBattle& Battle,int64 WorldTick,
        FOGOptionalPackageHost* Host,FString& Error,const FOGEntityId& AdditionalSource=FOGEntityId());
    static bool ProjectExternalCombatSource(IOGWorldStore& Store,const FOGTurnBattle& Battle,
        FOGCombatUnitState& Source,int64 WorldTick,FOGOptionalPackageHost* Host,FString& Error);
    static bool AttachCombatEvidence(const FOGTurnBattle& Battle,FOGWorldEvent& Event,FString& Error);
    static bool ReadCommandAuthority(IOGWorldStore& Store,const FOGEntityId& Ruler,
        const UOGRulerTurnCommand& Command,int64 WorldTick,bool& Allowed,FOGEntityId& OutCore,
        FString& Error,FOGOptionalPackageHost* Host=nullptr);
    static bool ConsumeCommandAuthority(IOGWorldStore& Store,const FOGEntityId& Ruler,
        const UOGRulerTurnCommand& Command,const FOGEntityId& Target,const FOGEntityId& ActionId,
        int64 WorldTick,FString& Error,FOGOptionalPackageHost* Host=nullptr);
};
