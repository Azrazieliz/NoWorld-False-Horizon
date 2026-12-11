#pragma once
#include "CoreMinimal.h"
#include "Content/OGContentId.h"
#include "Math/OGLargeNumber.h"
#include "OGNativeMechanicalCondition.generated.h"

UENUM(BlueprintType)
enum class EOGNativeConditionKind : uint8
{
    All, Any, Not, Alive, Active, SameUnit, SameTeam, NominalHp, NominalHpRatio,
    Resource, ExactEffectStacks, Capability, CompletedSkill, TurnMode, WorldMode, CanonicalRequirement
};
UENUM(BlueprintType)
enum class EOGNativeConditionSubject : uint8 { Source, Target };
UENUM(BlueprintType)
enum class EOGNativeConditionComparison : uint8 { Equal, NotEqual, Less, AtMost, Greater, AtLeast };

/** Typed, data-only expression. Children precede their parent; the final node
 * is the root. This permits nested conditions without recursive save objects,
 * scripts, guessed facts or a second mechanical authority. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGNativeConditionNode
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) EOGNativeConditionKind Kind=EOGNativeConditionKind::Alive;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) EOGNativeConditionSubject Subject=EOGNativeConditionSubject::Target;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<int32> Children;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) EOGNativeConditionComparison Comparison=EOGNativeConditionComparison::AtLeast;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGLargeNumber Amount;
    /** NominalHpRatio uses exact basis points; Resource/EffectStacks use exact integers. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 IntegerAmount=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId ContentId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName Capability;
    /** The shared typed strategic predicate grammar, evaluated read-only by the
     * owning World. Actor=source, target=recipient, subject=this node's holder. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString CanonicalPredicateJson;
    bool operator==(const FOGNativeConditionNode& Other) const;
};

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGNativeMechanicalCondition
{
    GENERATED_BODY()
    /** Empty is unconditional and preserves existing definitions. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGNativeConditionNode> Nodes;
    bool Validate(FString& Error) const;
    bool RequiresCapabilities() const;
    void CollectEffectReferences(TArray<FOGContentId>& Out) const;
    bool operator==(const FOGNativeMechanicalCondition& Other) const { return Nodes==Other.Nodes; }
};

UENUM(BlueprintType)
enum class EOGNativeCompositionKind : uint8 { Operation, Sequence, FirstEligible, Concurrent };

/** Composes existing effect operations. A concurrent block fixes its child
 * eligibility from one entry state, then settles writes in authored order in
 * the same atomic action. It never schedules unsafe parallel state writes. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGNativeCompositionNode
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) EOGNativeCompositionKind Kind=EOGNativeCompositionKind::Operation;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGNativeMechanicalCondition Condition;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<int32> Children;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 OperationIndex=INDEX_NONE;
    bool operator==(const FOGNativeCompositionNode& Other) const
    { return Kind==Other.Kind && Condition==Other.Condition && Children==Other.Children && OperationIndex==Other.OperationIndex; }
};
