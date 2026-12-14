#pragma once
#include "CoreMinimal.h"
#include "Content/OGContentId.h"
#include "Math/OGLargeNumber.h"
#include "Engine/EngineTypes.h"
#include "OGNativeMechanicalCondition.generated.h"

UENUM(BlueprintType)
enum class EOGNativeConditionKind : uint8
{
    All, Any, Not, Alive, Active, SameUnit, SameTeam, NominalHp, NominalHpRatio,
    Resource, ExactEffectStacks, Capability, CompletedSkill, TurnMode, WorldMode, CanonicalRequirement,
    SpatialDistance, SpatialLineOfSight, FieldMembership, PriorCombatConsequence
};
/** Consequences are actual executor journal entries, not intent declarations.
 * In an isolated candidate inquiry they remain conditional branch evidence. */
UENUM(BlueprintType)
enum class EOGNativeConsequenceKind : uint8
{
    Unspecified, Damage, Healing, Defeat, EffectApplication, CanonicalOperation,
    // Keep historical Damage/Healing as event counts. These additional
    // predicates require a positive exact settled consequence, not a packet.
    HpLost, HpRestored, BarrierAbsorbed, BarrierGranted
};
UENUM(BlueprintType)
enum class EOGNativeConsequenceSource : uint8
{ Self, OtherAlly, Opponent, AnyParticipant };

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGNativeConsequenceCondition
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) EOGNativeConsequenceKind Kind=EOGNativeConsequenceKind::Unspecified;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) EOGNativeConsequenceSource Source=EOGNativeConsequenceSource::Self;
    /** Zero considers the entire battle. Positive values are exact journal sequence windows. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 LookbackEvents=0;
    /** Count only outcomes after the deciding source's last ordinary completed action. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bAfterSourceLastResolution=false;
    /** For an authored operation that requires an actual external WorldStore receipt. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bRequireCanonicalReceipt=false;
    bool IsEmpty() const
    { return Kind==EOGNativeConsequenceKind::Unspecified && Source==EOGNativeConsequenceSource::Self &&
        LookbackEvents==0 && !bAfterSourceLastResolution && !bRequireCanonicalReceipt; }
    bool Validate(FString& Error) const;
    bool operator==(const FOGNativeConsequenceCondition& Other) const
    { return Kind==Other.Kind && Source==Other.Source && LookbackEvents==Other.LookbackEvents &&
        bAfterSourceLastResolution==Other.bAfterSourceLastResolution && bRequireCanonicalReceipt==Other.bRequireCanonicalReceipt; }
};

UENUM(BlueprintType)
enum class EOGNativeConditionSubject : uint8 { Source, Target };
UENUM(BlueprintType)
enum class EOGNativeConditionComparison : uint8 { Equal, NotEqual, Less, AtMost, Greater, AtLeast };
UENUM(BlueprintType)
enum class EOGNativeSpatialPoint : uint8 { Unspecified, ActorOrigin, ComponentOrigin, Socket };
UENUM(BlueprintType)
enum class EOGNativeFieldMembership : uint8 { Unspecified, RawGeometry, EffectiveRecipients };
UENUM(BlueprintType)
enum class EOGNativeFieldOwnerScope : uint8 { Any, Source, Target };

/** Every point is explicitly authored against an actual bound native body.
 * No eye height, attachment, offset or absent component is inferred. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGNativeSpatialEndpoint
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) EOGNativeSpatialPoint Point=EOGNativeSpatialPoint::Unspecified;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName ComponentName;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName SocketName;
    bool Validate(FString& Error) const;
    bool IsEmpty() const { return Point==EOGNativeSpatialPoint::Unspecified && ComponentName.IsNone() && SocketName.IsNone(); }
    bool operator==(const FOGNativeSpatialEndpoint& Other) const
    { return Point==Other.Point && ComponentName==Other.ComponentName && SocketName==Other.SocketName; }
};

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGNativeSpatialCondition
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGNativeSpatialEndpoint Source;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGNativeSpatialEndpoint Target;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) double DistanceCentimeters=0;
    /** ECC_MAX means unauthored; a line-of-sight clause must choose a real channel. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TEnumAsByte<ECollisionChannel> VisibilityChannel=ECC_MAX;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bTraceComplex=false;
    bool Validate(bool LineOfSight,FString& Error) const;
    bool IsEmpty() const
    { return Source.IsEmpty() && Target.IsEmpty() && DistanceCentimeters==0 && VisibilityChannel==ECC_MAX && !bTraceComplex; }
    bool operator==(const FOGNativeSpatialCondition& Other) const
    { return Source==Other.Source && Target==Other.Target && DistanceCentimeters==Other.DistanceCentimeters &&
        VisibilityChannel==Other.VisibilityChannel && bTraceComplex==Other.bTraceComplex; }
};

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
    /** Source and Target endpoints always refer to the actual condition pair. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGNativeSpatialCondition Spatial;
    /** FieldMembership selects this exact ContentId on this node's Subject.
     * RawGeometry samples the real volume; EffectiveRecipients reads the
     * current canonical recipient/overlap result without recomputing it. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) EOGNativeFieldMembership FieldMembership=EOGNativeFieldMembership::Unspecified;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) EOGNativeFieldOwnerScope FieldOwner=EOGNativeFieldOwnerScope::Any;
    /** PriorCombatConsequence: ContentId is the exact skill, Subject is the recipient,
     * IntegerAmount and Comparison operate on the count of actual outcome events. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGNativeConsequenceCondition Consequence;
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
    bool RequiresSpatialWitnesses() const;
    bool ContainsEffectiveFieldMembership() const;
    void CollectEffectReferences(TArray<FOGContentId>& Out) const;
    void CollectFieldReferences(TArray<FOGContentId>& Out) const;
    bool operator==(const FOGNativeMechanicalCondition& Other) const { return Nodes==Other.Nodes; }
};

UENUM(BlueprintType)
enum class EOGNativeCompositionKind : uint8 { Operation, Sequence, FirstEligible, Concurrent, ConcurrentRecipients };

/** Composes existing effect operations. A concurrent block fixes its child
 * eligibility from one entry state, then settles writes in authored order in
 * the same atomic action. ConcurrentRecipients is a phase root: it fixes
 * eligibility for every recipient in the current physical execution scope
 * before any recipient writes. It never schedules unsafe parallel state writes. */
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
