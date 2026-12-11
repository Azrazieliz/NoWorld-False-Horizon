#pragma once
#include "CoreMinimal.h"
#include "Content/OGDefinitionLibrary.h"
#include "Combat/OGCombatTypes.h"
#include "Effects/OGTriggerDefinition.h"
#include "OGNativeCombatPassive.generated.h"

struct FOGNativeAbilityDefinition;
using FOGNativePassiveAbilityResolver=TFunction<const FOGNativeAbilityDefinition*(const FOGContentId&)>;

UENUM(BlueprintType)
enum class EOGNativeReactionTarget : uint8
{ Owner, EventSource, EventTarget, FirstEnemy, LowestHealthEnemy, LowestHealthAlly, RedirectRecipient, FieldOwner, FieldParticipant, FieldAnchor };
UENUM(BlueprintType)
enum class EOGNativeReactionUnavailable : uint8 { Unspecified, Skip, RejectRootAction };

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGNativePassiveTrigger
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGTriggerDefinition Trigger;
    /** Exact subset of this trigger's actions resolved by a native mechanism,
     * not by a generic ability asset. Requires an exact Identity/Version scope. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGContentId> SpecializedActionIds;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) EOGNativeReactionTarget Target=EOGNativeReactionTarget::Owner;
    /** Source-authored finite activation limit for one root action and all its reactions. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MaximumActivationsPerRoot=0;
    /** Zero leaves only the root bound. Positive values persist across other actors' actions. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MaximumActivationsPerOwnerAction=0;
    /** Approved native default: passive follow-ups cannot recursively create more passive procs. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bAllowReactionOrigin=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 Priority=1;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bAllowReserveSource=false;
    /** A leadership reaction is admitted only for the team's chosen Turn Leader. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bRequiresTeamLeader = false;
    /** AllAllies leadership reactions include reserves unless their exact rule opts out. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bLeaderIncludesReserves = true;
    /** Explicit behavior for missing live targets, insufficient resources or a cooling-down reaction. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) EOGNativeReactionUnavailable Unavailable=EOGNativeReactionUnavailable::Unspecified;
};
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGNativePassiveSpecification
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId PassiveSkillId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId IdentityId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId VersionId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString OriginalSourceReference;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGNativePassiveTrigger> Triggers;
    bool Validate(FString& Error) const;
    bool MatchesSource(const FOGCombatUnitState& Unit) const;
    void CollectRequiredDefinitions(TArray<FOGDefinitionReference>& Out) const;
    /** Derived, receipt-backed actions use the same reference and trigger
     * evidence checks as installed passive assets. */
    bool ValidateResolvedReferences(const FOGDefinitionResolver& Resolve,FString& Error,
        const FOGNativePassiveAbilityResolver& ResolveAbility={}) const;
};
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGNativePassiveBinding
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGEntityId OwnerUnitId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGNativePassiveSpecification Specification;
};
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGNativeReactionRecord
{
    GENERATED_BODY()
    UPROPERTY(BlueprintReadOnly) int64 QueueSequence=-1;
    UPROPERTY(BlueprintReadOnly) int64 SourceSequence=-1;
    UPROPERTY(BlueprintReadOnly) FOGContentId PassiveSkillId;
    UPROPERTY(BlueprintReadOnly) FOGContentId TriggerId;
    UPROPERTY(BlueprintReadOnly) FName EventType;
    UPROPERTY(BlueprintReadOnly) FOGEntityId EventSourceUnitId;
    UPROPERTY(BlueprintReadOnly) FOGEntityId EventTargetUnitId;
    UPROPERTY(BlueprintReadOnly) FOGContentId EventSkillId;
    UPROPERTY(BlueprintReadOnly) FOGResolvedCombatAction Action;
    UPROPERTY(BlueprintReadOnly) bool bExecuted=false;
    UPROPERTY(BlueprintReadOnly) FString Outcome;
};
UCLASS(BlueprintType)
class OFFLINEGAME_API UOGNativeCombatPassive : public UOGReusableDefinition
{
    GENERATED_BODY()
public:
    UOGNativeCombatPassive();
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGNativePassiveSpecification Specification;
    virtual bool ValidateDefinition_Implementation(FString& Error) const override;
    virtual void CollectRequiredDefinitions(TArray<FOGDefinitionReference>& Out) const override;
    virtual bool ValidateResolvedReferences(const FOGDefinitionResolver& Resolve,FString& Error) const override;
};
namespace OGNativePassivePredicates
{
    OFFLINEGAME_API bool IsSupported(FName Predicate);
}
