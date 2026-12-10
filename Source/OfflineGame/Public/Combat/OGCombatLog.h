#pragma once

#include "CoreMinimal.h"
#include "Content/OGContentId.h"
#include "Core/OGEntityId.h"
#include "Math/OGLargeNumber.h"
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
    CanonicalOperationApplied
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
};

USTRUCT()
struct OFFLINEGAME_API FOGCombatContributionTotals
{
    GENERATED_BODY()

    UPROPERTY() FOGLargeNumber DirectDamage;
    UPROPERTY() FOGLargeNumber PeriodicDamage;
    UPROPERTY() FOGLargeNumber Healing;
};

class OFFLINEGAME_API FOGCombatLog
{
public:
    void Append(FOGCombatLogEvent Event);
    void RecordDamage(const FOGEntityId& Source, const FOGLargeNumber& Actual, bool bPeriodic);
    void RecordHealing(const FOGEntityId& Source, const FOGLargeNumber& Actual);

    FOGCombatContributionTotals GetContribution(const FOGEntityId& Source) const
    {
        return Contributions.FindRef(Source);
    }
    bool IsRecapPartial() const { return bRecapPartial; }

    const TArray<FOGCombatLogEvent>& GetEvents() const { return Events; }

    int64 GetNextSequence() const { return NextSequence; }

    void Reset()
    {
        Events.Reset();
        Contributions.Reset();
        bRecapPartial = false;
        NextSequence = 0;
    }

private:
    friend class FOGNativeCombatCheckpointCodec;
    TArray<FOGCombatLogEvent> Events;
    TMap<FOGEntityId, FOGCombatContributionTotals> Contributions;
    bool bRecapPartial = false;
    void RecoverLegacyContributions();
    int64 NextSequence = 0;
};
