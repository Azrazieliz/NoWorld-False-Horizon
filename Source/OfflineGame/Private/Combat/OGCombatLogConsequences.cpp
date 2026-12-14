#include "Combat/OGCombatLog.h"

#include "Combat/OGNativeMechanicalCondition.h"
#include "Combat/OGNativeReactionEvidence.h"
#include "Combat/OGTurnBattle.h"

namespace
{
// Existing raw diagnostic allowance. Never interpret this as the number of
// moves or the length of tactical memory a team can have.
constexpr int32 DiagnosticEventTail=2048;
using EPrefixOutcome=EOGNativeConsequenceKind;

struct FOutcomeFoldKey
{
    FOGEntityId Source,Target;
    FOGContentId Skill;
    EPrefixOutcome Kind;
    int64 Boundary;

    bool operator==(const FOutcomeFoldKey& Other) const
    {
        return Source==Other.Source && Target==Other.Target && Skill==Other.Skill &&
            Kind==Other.Kind && Boundary==Other.Boundary;
    }
    friend uint32 GetTypeHash(const FOutcomeFoldKey& Key)
    {
        return HashCombine(HashCombine(::GetTypeHash(Key.Source),::GetTypeHash(Key.Target)),
            HashCombine(::GetTypeHash(Key.Skill),HashCombine(::GetTypeHash(static_cast<uint8>(Key.Kind)),::GetTypeHash(Key.Boundary))));
    }
};
}

int64 FOGCombatLog::GetMaximumRetainedEvidenceUnits() const
{
    const int64 NewPrefix=FMath::Max(0,Events.Num()-DiagnosticEventTail);
    return static_cast<int64>(EarlierOutcomes.Num())+Events.Num()+2*NewPrefix;
}

FString FOGCombatLog::OperationEvidence(int64 Ordinal)
{
    return FString(TEXT("{\"operation_ordinal_exact\":\""))+LexToString(Ordinal)+TEXT("\"}");
}

int64 FOGCombatLog::NextOperationOrdinal(const FOGEntityId& Source,const FOGEntityId& Target,const FOGContentId& Skill) const
{
    int64 Count=0;
    for (const auto& Row:EarlierOutcomes)
        if (Row.Kind==EPrefixOutcome::CanonicalOperation && Row.Source==Source && Row.Target==Target && Row.Skill==Skill)
        {
            if (Row.Count<=0 || Row.Count>NextSequence-Count) return 0;
            Count+=Row.Count;
        }
    for (const auto& Entry:Events)
        if (Entry.Type==EOGCombatLogEventType::CanonicalOperationApplied && Entry.SourceUnitId==Source &&
            Entry.TargetUnitId==Target && Entry.SkillId==Skill && Entry.PayloadJson!=TEXT("{}"))
        {
            if (Count>=NextSequence) return 0;
            ++Count;
        }
    return Count<MAX_int64?Count+1:0;
}

bool FOGCombatLog::VisitEarlierOperationReceipts(TFunctionRef<bool(const FOGCombatLogEvent&)> Verify,FString& Error) const
{
    // At most two immutable endpoints for each interval. Their successive
    // per-lineage ordinals bind the exact count between the two without a
    // second in-memory journal. Legacy raw operations were not numbered.
    TMap<FOutcomeFoldKey,int64> Counts;
    TSet<FOGEntityId> Seen;
    const auto Fail=[&](){Error=TEXT("The retained operation lineage is incomplete or repeated."); return false;};
    for (const auto& Row:EarlierOutcomes)
    {
        if (Row.Kind!=EPrefixOutcome::CanonicalOperation)
        {
            if (Row.FirstOperationReceipt.IsValid() || Row.LastOperationReceipt.IsValid()) return Fail();
            continue;
        }
        auto& Count=Counts.FindOrAdd(FOutcomeFoldKey{Row.Source,Row.Target,Row.Skill,Row.Kind,0});
        if (Row.Count<=0 || Row.Count>NextSequence-Count ||
            (Row.Count==1)!=(Row.FirstOperationReceipt==Row.LastOperationReceipt)) return Fail();
        const auto VerifyEndpoint=[&](FOGEntityId Receipt,int64 Sequence,int64 Ordinal)
        {
            if (!Receipt.IsValid() || Seen.Contains(Receipt) || Sequence<0 || Sequence>=NextSequence ||
                Ordinal-1>Sequence) return Fail();
            Seen.Add(Receipt);
            FOGCombatLogEvent Anchor;
            Anchor.Type=EOGCombatLogEventType::CanonicalOperationApplied;
            Anchor.SourceUnitId=Row.Source; Anchor.TargetUnitId=Row.Target; Anchor.SkillId=Row.Skill;
            Anchor.Sequence=Sequence; Anchor.CanonicalReceiptId=Receipt;
            Anchor.PayloadJson=OperationEvidence(Ordinal);
            return Verify(Anchor);
        };
        if (!VerifyEndpoint(Row.FirstOperationReceipt,Row.First,Count+1)) return false;
        Count+=Row.Count;
        if (Row.Count>1 && !VerifyEndpoint(Row.LastOperationReceipt,Row.Last,Count)) return false;
    }
    for (const auto& Entry:Events)
    {
        if (Entry.Type!=EOGCombatLogEventType::CanonicalOperationApplied) continue;
        if (!Entry.CanonicalReceiptId.IsValid() || Seen.Contains(Entry.CanonicalReceiptId)) return Fail();
        Seen.Add(Entry.CanonicalReceiptId);
        if (Entry.PayloadJson==TEXT("{}")) continue;
        auto& Count=Counts.FindOrAdd(FOutcomeFoldKey{Entry.SourceUnitId,Entry.TargetUnitId,Entry.SkillId,EPrefixOutcome::CanonicalOperation,0});
        if (Count>=NextSequence || Count>Entry.Sequence || Entry.PayloadJson!=OperationEvidence(Count+1)) return Fail();
        ++Count;
    }
    return true;
}

void FOGTurnBattle::CompactSettledHistory(bool bCheckpoint)
{
    if (Log.GetEvents().Num()<=DiagnosticEventTail) return;
    if (!bCheckpoint)
    {
        // Only release the live tail after publication. Unsettled callbacks,
        // World observation ordering and independent deliveries still read
        // their exact raw evidence. Their existing handoff owns that lifetime.
        if (bCombatMutationCandidate || bExternalCombatStateBorrowed ||
            State.ExecutionMode!=EOGCombatExecutionMode::Turn || NativeReactionProof.IsSet() ||
            WorldExecutionProof.IsSet() || NativeProjectileProof.IsSet() || bSettlingIndependentDelivery ||
            NativeDamageRuleContext.IsSet() || !NativeDamageRecipientPath.IsEmpty() || bAuthorizedRevivalHealInProgress ||
            bRefreshingNativeFields || NativeRootActivationBudget ||
            !PendingTriggeredActions.IsEmpty() || !OutstandingTriggeredActionSequences.IsEmpty() ||
            !PendingDefeatedUnitIds.IsEmpty() || TriggerRuntime.HasQueuedActions() ||
            !WorldCasts.IsEmpty() || !WorldDeliveryRoots.IsEmpty() || !WorldProjectiles.IsEmpty() ||
            Log.Events.ContainsByPredicate([](const auto& Entry)
            {
                return Entry.Type==EOGCombatLogEventType::ProjectileContact ||
                    Entry.Type==EOGCombatLogEventType::ProjectileRetired ||
                    Entry.Type==EOGCombatLogEventType::FieldProjectileIntercepted;
            })) return;
    }
    TSet<FOGEntityId> Participants;
    for (const auto& Unit:State.Units) Participants.Add(Unit.UnitEntityId);
    // A sliding sequence cut cannot be inferred from a cumulative count.
    // Keep individual typed occurrences only for the precise skill and
    // quantity an admitted mechanical condition can still query.
    TMap<FOGContentId,TMap<EPrefixOutcome,int64>> Windows;
    const auto Include=[&](const FOGNativeMechanicalCondition& Condition)
    {
        for (const auto& Node:Condition.Nodes)
            if (Node.Kind==EOGNativeConditionKind::PriorCombatConsequence && Node.Consequence.LookbackEvents>0)
            {
                auto& Length=Windows.FindOrAdd(Node.ContentId).FindOrAdd(Node.Consequence.Kind);
                Length=FMath::Max(Length,Node.Consequence.LookbackEvents);
            }
    };
    for (const auto& Pair:NativeAbilities)
    {
        const auto& Ability=Pair.Value;
        Include(Ability.SourceAcceptanceCondition); Include(Ability.RecipientAcceptanceCondition);
        for (const auto& Packet:Ability.Packets) Include(Packet.Condition);
        for (const auto& Operation:Ability.Effects) Include(Operation.Condition);
        for (const auto* Program:{&Ability.BeforeEffectProgram,&Ability.AfterEffectProgram})
            for (const auto& Branch:*Program) Include(Branch.Condition);
    }
    const auto IncludeRules=[&](const FOGNativeEffectDefinition& Definition)
    {
        for (const auto& Rule:Definition.Rules)
        { Include(Rule.Condition); Include(Rule.RedirectRecipientCondition); }
    };
    for (const auto& Pair:NativeEffectDefinitions) IncludeRules(Pair.Value);
    for (const auto* Projection:{&FieldRuleProjections,&DomainRuleProjections})
        for (const auto& Pair:*Projection)
            for (const auto& Rule:Pair.Value) IncludeRules(Rule.Definition);
    for (const auto& Pair:NativeFieldDefinitions)
    { Include(Pair.Value.RecipientCondition); Include(Pair.Value.ProjectileCondition); }
    Log.CompactSettledPrefix(NativeCompletedSkills,Participants,Windows);
}

void FOGCombatLog::CompactSettledPrefix(const TMap<FOGEntityId,TMap<FOGContentId,int64>>& Completed,
    const TSet<FOGEntityId>& Participants,const TMap<FOGContentId,TMap<EPrefixOutcome,int64>>& Windows)
{
    const int32 Drop=Events.Num()-DiagnosticEventTail;
    if (Drop<=0) return;
    const int64 End=Events[Drop].Sequence;
    TArray<int64> Boundaries;
    for (const auto& Owner:Completed)
    {
        int64 Last=-1;
        for (const auto& Skill:Owner.Value) Last=FMath::Max(Last,Skill.Value);
        if (Last>=0 && Last<End-1) Boundaries.AddUnique(Last+1);
    }
    Boundaries.Sort();

    // A previous cut can disappear as a participant takes its next turn.
    // Coalesce those intervals; new completion cuts can only be in the
    // currently represented tail. Never grow a row per lifetime action.
    TArray<FOGCombatOutcomeInterval> Folded;
    Folded.Reserve(EarlierOutcomes.Num());
    TMap<FOutcomeFoldKey,int32> Slots;
    const auto Fold=[&](const FOGCombatOutcomeInterval& Item)
    {
        int64 Cut=0;
        for (int64 Boundary:Boundaries)
        {
            if (Boundary>Item.First) break;
            Cut=Boundary;
        }
        if (const auto* ForSkill=Windows.Find(Item.Skill))
            if (const int64 Length=ForSkill->FindRef(Item.Kind); Length>0 && NextSequence-Item.Last<=Length)
                Cut=Item.First;
        const FOutcomeFoldKey Key{Item.Source,Item.Target,Item.Skill,Item.Kind,Cut};
        if (const auto* Index=Slots.Find(Key))
        {
            auto& Row=Folded[*Index];
            // Inputs are distinct, chronological and within [0, NextSequence).
            // Preserve a lower bound if malformed legacy evidence disagrees.
            if (Item.First<=Row.Last || Item.Count>MAX_int64-Row.Count)
            { OutcomeCoverageStart=FMath::Max(OutcomeCoverageStart,Item.Last+1); return; }
            Row.Last=Item.Last; Row.Count+=Item.Count;
            Row.LastOperationReceipt=Item.LastOperationReceipt;
            if (FOGLargeNumber::Compare(Item.PeakHpLoss,Row.PeakHpLoss)>0) Row.PeakHpLoss=Item.PeakHpLoss;
        }
        else Slots.Add(Key,Folded.Add(Item));
    };
    for (const auto& Old:EarlierOutcomes) Fold(Old);
    for (int32 I=0;I<Drop;++I)
    {
        const auto& Event=Events[I];
        if (I>0 && Event.Sequence!=Events[I-1].Sequence+1)
            OutcomeCoverageStart=FMath::Max(OutcomeCoverageStart,Event.Sequence);
        // PriorCombatConsequence always names an exact skill. A non-skill
        // transition can never match, just as in the unfurled event scan.
        if (!Event.SkillId.IsValid()) continue;
        const auto Record=[&](EPrefixOutcome Kind,const FOGLargeNumber& Peak=FOGLargeNumber())
        {
            if (!Participants.Contains(Event.SourceUnitId) || !Participants.Contains(Event.TargetUnitId))
            {
                OutcomeCoverageStart=FMath::Max(OutcomeCoverageStart,Event.Sequence+1);
                return;
            }
            Fold({Event.SourceUnitId,Event.TargetUnitId,Event.SkillId,Kind,Event.Sequence,Event.Sequence,1,Peak,
                Event.CanonicalReceiptId,Event.CanonicalReceiptId});
        };
        const auto Positive=[&](EPrefixOutcome Kind,FName Trigger,EOGNativeReactionMagnitude Metric)
        {
            FOGLargeNumber Actual; FString Why;
            if (!OGNativeReactionEvidence::Read(Event,Trigger,Metric,Actual,Why))
            {
                ExactOutcomeCoverageStart=FMath::Max(ExactOutcomeCoverageStart,Event.Sequence+1);
                return;
            }
            if (Actual.GetSign()>0) Record(Kind,Kind==EPrefixOutcome::HpLost?Actual:FOGLargeNumber());
        };
        switch (Event.Type)
        {
        case EOGCombatLogEventType::DamageApplied:
            Record(EPrefixOutcome::Damage);
            Positive(EPrefixOutcome::HpLost,TEXT("OnDamageDealt"),EOGNativeReactionMagnitude::ActualHpLoss);
            Positive(EPrefixOutcome::BarrierAbsorbed,TEXT("OnBarrierAbsorbed"),EOGNativeReactionMagnitude::BarrierAbsorbed);
            break;
        case EOGCombatLogEventType::HealingApplied:
            Record(EPrefixOutcome::Healing);
            Positive(EPrefixOutcome::HpRestored,TEXT("OnHealingApplied"),EOGNativeReactionMagnitude::ActualHpRestored);
            Positive(EPrefixOutcome::BarrierGranted,TEXT("OnOverhealBarrierGranted"),EOGNativeReactionMagnitude::OverhealBarrierGranted);
            break;
        case EOGCombatLogEventType::UnitDefeated: Record(EPrefixOutcome::Defeat); break;
        case EOGCombatLogEventType::EffectApplied: Record(EPrefixOutcome::EffectApplication); break;
        case EOGCombatLogEventType::CanonicalOperationApplied:
            if (Event.CanonicalReceiptId.IsValid() && Event.PayloadJson!=TEXT("{}")) Record(EPrefixOutcome::CanonicalOperation);
            else OperationCoverageStart=FMath::Max(OperationCoverageStart,Event.Sequence+1);
            break;
        default: break;
        }
    }
    if (Events[Drop-1].Sequence+1!=End) OutcomeCoverageStart=FMath::Max(OutcomeCoverageStart,End);
    ExactOutcomeCoverageStart=FMath::Max(OutcomeCoverageStart,ExactOutcomeCoverageStart);
    OperationCoverageStart=FMath::Max(OutcomeCoverageStart,OperationCoverageStart);
    EarlierOutcomes=MoveTemp(Folded);
    Events.RemoveAt(0,Drop,EAllowShrinking::No);
}

bool FOGCombatLog::ValidateOutcomePrefix(FString& Error) const
{
    const auto Fail=[&](){Error=TEXT("The retained combat consequences contradict the encounter timeline."); return false;};
    const int64 End=Events.IsEmpty()?NextSequence:Events[0].Sequence;
    if (End<0 || End>NextSequence || OutcomeCoverageStart<0 ||
        ExactOutcomeCoverageStart<OutcomeCoverageStart || ExactOutcomeCoverageStart>End ||
        OperationCoverageStart<OutcomeCoverageStart || OperationCoverageStart>End) return Fail();
    if (!VisitEarlierOperationReceipts([](const FOGCombatLogEvent&){return true;},Error)) return false;
    TMap<FOutcomeFoldKey,int64> Earliest,Last;
    int64 Steps=0;
    for (const auto& Row:EarlierOutcomes)
    {
        if (!Row.Source.IsValid() || !Row.Target.IsValid() || !Row.Skill.IsValid() ||
            Row.Kind==EPrefixOutcome::Unspecified || static_cast<uint8>(Row.Kind)>static_cast<uint8>(EPrefixOutcome::BarrierGranted) ||
            Row.First<0 || Row.Last<Row.First || Row.Last>=End || Row.Count<=0 ||
            Row.Count>Row.Last-Row.First+1 || ((Row.First==Row.Last)!=(Row.Count==1)) ||
            !Row.PeakHpLoss.HasValidExactEncoding() ||
            (Row.Kind==EPrefixOutcome::HpLost?Row.PeakHpLoss.GetSign()<=0:!Row.PeakHpLoss.IsZero())) return Fail();
        const FOutcomeFoldKey Key{Row.Source,Row.Target,Row.Skill,Row.Kind,0};
        if (const auto* Earlier=Last.Find(Key); Earlier && *Earlier>=Row.First) return Fail();
        if (!Earliest.Contains(Key)) Earliest.Add(Key,Row.First);
        Last.Add(Key,Row.Last);
        if (static_cast<uint8>(Row.Kind)<=static_cast<uint8>(EPrefixOutcome::CanonicalOperation))
        {
            if (Row.Count>End-Steps) return Fail();
            Steps+=Row.Count;
        }
    }
    // A positive exact quantity must be supported by actual damage/healing
    // events with this very origin, recipient and skill, not another actor.
    TMap<FOutcomeFoldKey,int64> Counts;
    for (const auto& Row:EarlierOutcomes)
    {
        FOutcomeFoldKey Key{Row.Source,Row.Target,Row.Skill,Row.Kind,0};
        auto& Count=Counts.FindOrAdd(Key);
        if (Row.Count>End-Count) return Fail();
        Count+=Row.Count;
    }
    for (const auto& Pair:Counts)
    {
        auto Base=Pair.Key;
        if (Base.Kind==EPrefixOutcome::HpLost || Base.Kind==EPrefixOutcome::BarrierAbsorbed) Base.Kind=EPrefixOutcome::Damage;
        else if (Base.Kind==EPrefixOutcome::HpRestored || Base.Kind==EPrefixOutcome::BarrierGranted) Base.Kind=EPrefixOutcome::Healing;
        else continue;
        if (Pair.Value>Counts.FindRef(Base) || Last.FindRef(Pair.Key)>Last.FindRef(Base) ||
            Earliest.FindRef(Pair.Key)<Earliest.FindRef(Base)) return Fail();
    }
    return true;
}
