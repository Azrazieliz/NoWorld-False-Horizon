#pragma once

#include "CoreMinimal.h"
#include "Content/OGContentId.h"
#include "Core/OGEntityId.h"
#include "Math/OGLargeNumber.h"
#include "Combat/OGNativeMechanicalCondition.h"
#include "OGCombatLog.generated.h"

UENUM(BlueprintType)
enum class EOGCombatLogEventType : uint8
{
    BattleStarted,
    ActionDeclared,
    ActionResolved,
    TriggeredActionQueued,
    DamageApplied,
    HealingApplied,
    UnitDefeated,
    PresenceChanged,
    BattleEnded,
    EffectApplied,
    EffectRemoved,
    EffectTicked,
    EffectResisted,
    CanonicalOperationApplied,
    ResourceChanged,
    RuleResolved,
    FieldStarted,
    FieldEntered,
    FieldExited,
    FieldEnded,
    FieldPulsed,
    ProjectileLaunched,
    ProjectileContact,
    ProjectileRetired,
    FieldProjectileIntercepted,
    CooldownClockArmed,
    CooldownClockConverted,
    EffectClockConverted
};

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGCombatTimelineChange
{
    GENERATED_BODY()

    UPROPERTY(BlueprintReadOnly) FOGEntityId ActorId;
    UPROPERTY(BlueprintReadOnly) int64 Before = 0;
    UPROPERTY(BlueprintReadOnly) int64 After = 0;
};

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGCombatLogEvent
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    int64 Sequence = 0;

    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    EOGCombatLogEventType Type = EOGCombatLogEventType::ActionResolved;

    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    FOGEntityId SourceUnitId;

    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    FOGEntityId TargetUnitId;

    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    FOGContentId SkillId;

    UPROPERTY(EditAnywhere, BlueprintReadOnly)
    FString PayloadJson = TEXT("{}");

    UPROPERTY(BlueprintReadOnly) TArray<FOGCombatTimelineChange> TimelineChanges;
    UPROPERTY(BlueprintReadOnly) bool bInterrupt = false;
    /** Actual committed WorldStore event, not an inferred effect or UI receipt. */
    UPROPERTY(BlueprintReadOnly) FOGEntityId CanonicalReceiptId;
    UPROPERTY(BlueprintReadOnly) FOGContentId AcceptedSkillVersionId;
};

USTRUCT()
struct OFFLINEGAME_API FOGCombatContributionTotals
{
    GENERATED_BODY()

    UPROPERTY() FOGLargeNumber DirectDamage;
    UPROPERTY() FOGLargeNumber PeriodicDamage;
    UPROPERTY() FOGLargeNumber Healing;
};

/** Compact, non-executable evidence from the settled prefix of this log.
 * Rows never overlap the retained raw tail. An interval is split at every
 * current ordinary actor completion, so scopes rooted there stay exact. */
struct OFFLINEGAME_API FOGCombatOutcomeInterval
{
    FOGEntityId Source,Target;
    FOGContentId Skill;
    EOGNativeConsequenceKind Kind{};
    int64 First=-1,Last=-1,Count=0;
    FOGLargeNumber PeakHpLoss;
    FOGEntityId FirstOperationReceipt,LastOperationReceipt;
};

class OFFLINEGAME_API FOGCombatLog
{
public:
    void Append(FOGCombatLogEvent Event);
    bool HasSequenceFailure() const { return bSequenceFailure; }
    bool CanAppend() const { return !bSequenceFailure && NextSequence>=0 && NextSequence<MAX_int64; }
    bool RecordDamage(const FOGEntityId& Source, const FOGLargeNumber& Actual, bool bPeriodic);
    bool RecordHealing(const FOGEntityId& Source, const FOGLargeNumber& Actual);

    FOGCombatContributionTotals GetContribution(const FOGEntityId& Source) const
    {
        return Contributions.FindRef(Source);
    }
    bool IsRecapPartial() const { return bRecapPartial; }

    const TArray<FOGCombatLogEvent>& GetEvents() const { return Events; }
    const TArray<FOGCombatOutcomeInterval>& GetEarlierOutcomes() const { return EarlierOutcomes; }
    int64 GetMaximumRetainedEvidenceUnits() const;
    // Archive witnesses are read-only. They never perform an operation or
    // confer replay authority. Validate both sequence and occurrence number.
    bool VisitEarlierOperationReceipts(TFunctionRef<bool(const FOGCombatLogEvent&)> Verify,FString& Error) const;
    static FString OperationEvidence(int64 Ordinal);

    int64 GetNextSequence() const { return NextSequence; }

    void Reset()
    {
        Events.Reset();
        EarlierOutcomes.Reset();
        OutcomeCoverageStart=ExactOutcomeCoverageStart=OperationCoverageStart=0;
        Contributions.Reset();
        bRecapPartial = false;
        NextSequence = 0;
        bSequenceFailure = false;
    }

private:
    friend class FOGNativeCombatCheckpointCodec;
    friend class FOGTurnBattle;
#if WITH_DEV_AUTOMATION_TESTS
    friend struct FOGCombatSequenceBoundaryFixture;
#endif
    TArray<FOGCombatLogEvent> Events;
    TArray<FOGCombatOutcomeInterval> EarlierOutcomes;
    // Older checkpoints may already lack a prefix, or exact magnitudes.
    // Never treat that missing evidence as proof of absence.
    int64 OutcomeCoverageStart=0,ExactOutcomeCoverageStart=0,OperationCoverageStart=0;
    int64 NextOperationOrdinal(const FOGEntityId& Source,const FOGEntityId& Target,const FOGContentId& Skill) const;
    void CompactSettledPrefix(const TMap<FOGEntityId,TMap<FOGContentId,int64>>& Completed,
        const TSet<FOGEntityId>& Participants,const TMap<FOGContentId,TMap<EOGNativeConsequenceKind,int64>>& Windows);
    bool ValidateOutcomePrefix(FString& Error) const;
    TMap<FOGEntityId, FOGCombatContributionTotals> Contributions;
    bool bRecapPartial = false;
    void RecoverLegacyContributions();
    int64 NextSequence = 0;
    bool bSequenceFailure = false;
};
