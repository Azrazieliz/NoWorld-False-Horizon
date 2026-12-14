#include "Math/OGStackedEffectArithmetic.h"
#include "Math/OGCheckedCombatClock.h"
#include "Combat/OGTurnBattle.h"
#include "Combat/OGRulerTurnCommand.h"
#include "Combat/OGNativeCombatMechanism.h"
#include "OGCombatCheckpointFields.h"
#include "Serialization/MemoryReader.h"
#include "Serialization/MemoryWriter.h"
#include "Serialization/ObjectAndNameAsStringProxyArchive.h"
#include "Misc/Crc.h"
#include "Misc/Base64.h"
#include "Misc/LexFromString.h"
#include "Misc/SecureHash.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "UObject/Class.h"

namespace
{
// v6 preserves exact accumulated decimals and canonical-operation receipts.
// v1-v5 remain readable through the existing tagged-struct representation.
// v7 admits distinct temporary HP/overheal layers without changing nominal vitality.
// v8 records explicitly scoped specialized passive-action bindings.
// v9 uses the same payload but requires live-authored effect clock invariants.
// v20 adds separately authored World clock isolation to the tagged effect definition.
// v21 admits explicit whole-snapshot status transfer/theft and removal authority.
// v22 retains exact accepted native source identity for effects and each merged contribution.
// v23 adds standalone clock isolation and authored aggregate detonation operations.
// v24 retains the ordered independently launched deliveries of each source step.
// v25 preserves authored rational cooldown progress and its exact source.
// v26 retains exact source-authored finite effect time and periodic phase.
// v27 retains ordered material-gated body passages for independent deliveries.
// v28 retains exact solid traversal geometry and material capacity in the journal.
// v29 retains body transfers. v30 folds older consequences without turning
// the bounded diagnostic window into a gameplay memory limit.
// v31 identifies a real permanent change of Version separately from a
// same-Version earned kit refresh. No older record can imply that authority.
// v32 distinguishes the admitted spell definition from the actual
// controller of a returned status, including surviving stack shares.
constexpr int32 CheckpointVersion=32;
constexpr int32 ReturnedEffectAuthorityVersion=32;
constexpr int32 ContinuingVersionHistoryVersion=31;
constexpr int32 NativeProjectileVersion=19;
constexpr int32 EarnedKitAdmissionVersion=18;
constexpr int32 NativeFieldVersion=17;
constexpr int32 NativeRuleBudgetVersion=16;
constexpr int32 NativeWorldCastAbilityKeyVersion=14;
constexpr int32 NativeSkillVersionWitnessVersion=13;
constexpr int32 NativeCombatPhaseBoundaryVersion=12;
constexpr int32 NativePriorSkillHistoryVersion=11;
constexpr int32 CrossSourceStackOwnershipVersion=10;
constexpr int32 ExactEffectClockVersion=9;
constexpr int32 ExactPassiveBindingVersion=9;
constexpr int32 ExactWorldCastContactVersion=9;
enum ECallbackRequirement : uint32 { IdentityCallback=1,ConditionCallback=2,RankCallback=4,SkillCallback=8,CanonicalConditionCallback=16,FieldWitnessCallback=32,SpatialConditionCallback=64 };
constexpr int32 MaximumCheckpointBytes=16*1024*1024;
}

// Friend access is limited to this exact checkpoint codec. No gameplay callbacks
// or executable permissions are read from a saved World record.
class FOGNativeCombatCheckpointCodec
{
public:
    static uint32 Requirements(const FOGTurnBattle& B)
    {
        uint32 Mask=0;
        if (B.IdentityContext.Override) Mask|=IdentityCallback;
        if (B.NativeFallbackConditions || B.TriggerRuntime.ConditionEvaluator) Mask|=ConditionCallback;
        if (B.RankSuppressionResolver) Mask|=RankCallback;
        if (B.SkillAuthority) Mask|=SkillCallback;
        if (B.CanonicalConditions) Mask|=CanonicalConditionCallback;
        if (B.NativeFieldWitnesses) Mask|=FieldWitnessCallback;
        if (B.SpatialConditions) Mask|=SpatialConditionCallback;
        return Mask;
    }
    static bool Supported(const FOGTurnBattle& B,FString& Error)
    {
        if (!B.ValidateCombatSequenceAdmission(Error)) return false;
        if (B.NativeReactionProof.IsSet() || B.WorldExecutionProof.IsSet() || B.NativeProjectileProof.IsSet() ||
            B.bSettlingIndependentDelivery || B.NativeDamageRuleContext.IsSet() ||
            !B.NativeDamageRecipientPath.IsEmpty() || B.bAuthorizedRevivalHealInProgress || B.bRefreshingNativeFields || B.NativeRootActivationBudget ||
            !B.PendingTriggeredActions.IsEmpty() || !B.OutstandingTriggeredActionSequences.IsEmpty() ||
            !B.PendingDefeatedUnitIds.IsEmpty() || !B.TriggerRuntime.QueuedActions.IsEmpty())
        { Error=TEXT("Encounter checkpoint requires a fully settled action boundary."); return false; }
        for (const auto& Pair:B.MechanismStates)
            if (!Pair.Value.Value || !Pair.Value.Value->IsSettled())
            { Error=TEXT("Encounter mechanism has an unsettled state transaction."); return false; }
        return true;
    }
    static bool Serialize(FOGTurnBattle& B,FArchive& Archive,int32 Version,uint32& Required,FString& Error)
    {
        FCheckpointFields F(Archive);
        F.Field(B.State); F.Field(B.bRequireNativeExecutors); F.Field(B.NativeAbilityRevision);
        F.Map(B.NativeAbilities); F.Map(B.NativeResourceSpecifications); F.Map(B.NativeEffectDefinitions);
        F.Map(B.WorldAbilities); F.Map(B.NativeOwnerActions); F.Map(B.NativeAbilityReadyActions);
        F.Map(B.NativeOwnerActionEpochs); F.Map(B.WorldAbilityReadyAt);
        if (Version>=25) F.MapWith(B.NativeCooldownClocks,[&](auto& V)
        {
            F.Field(V.SourceUnitId); F.Field(V.OriginActionId); F.Field(V.SkillId); F.Field(V.AcceptedVersion);
            F.Field(V.WorldDefinitionId); F.Field(V.AcceptedAbilityKey); F.Field(V.Mode); F.Field(V.RemainingUnits);
            F.Field(V.AnchorWorldMilliseconds); F.Field(V.AnchorOwnerActions); F.Field(V.LastSequence);
        });
        else if (Archive.IsLoading()) B.NativeCooldownClocks.Reset();
        F.MapWith(B.NativeOwnerActivationCounts,[&](auto& V){F.Field(V.Epoch); F.Field(V.Count);});
        F.MapWith(B.NativePassiveRules,[&](auto& V)
        { F.Field(V.OwnerUnitId); F.Field(V.PassiveSkillId); F.Field(V.Rule); });
        F.Set(B.NativePassiveActionOwners); F.Array(B.LastNativeReactions);
        const auto Cast=[&](auto& V)
        {
            F.Field(V.Root); F.Field(V.Specification); F.Field(V.StartedAt); F.Field(V.Seed);
            F.Set(V.CompletedSteps); F.Map(V.Activations); F.Field(V.bCostsPaid); F.Field(V.bHadContact);
            F.Set(V.BeforeEffectTargets); F.Array(V.ContactTargets);
            if (Version>=29) F.Array(V.TransferredContactTargets);
            else if (Archive.IsLoading()) V.TransferredContactTargets.Reset();
            if (Version>=NativeSkillVersionWitnessVersion) F.Field(V.AcceptedVersion);
            if (Version>=NativeWorldCastAbilityKeyVersion) F.Field(V.AcceptedAbilityKey);
            if (Version>=NativeProjectileVersion) F.Set(V.DispatchedProjectileSteps);
            else if (Archive.IsLoading()) V.DispatchedProjectileSteps.Reset();
            if (Version>=24) F.Map(V.ProjectileLaunchCounts);
            else if (Archive.IsLoading())
            {
                V.ProjectileLaunchCounts.Reset();
                for (const int32 Step:V.DispatchedProjectileSteps) V.ProjectileLaunchCounts.Add(Step,1);
            }
        };
        F.MapWith(B.WorldCasts,Cast);
        F.Map(B.LastEffectiveHpDamage);
        F.Array(B.Log.Events); F.Field(B.Log.NextSequence);
        F.Array(B.TriggerRuntime.Bindings); F.Field(B.TriggerRuntime.NextQueueSequence);
        if (Archive.IsLoading() && Version<4) B.Log.RecoverLegacyContributions();
        if (Version<2) return !Archive.IsError(); // Original generic images retain their exact prefix.
        F.Field(Required);
        if (Version==2)
        {
            if (!Archive.IsLoading() || (Required&~uint32(127))!=0 ||
                !FOGNativeCombatMechanisms::DecodeLegacyCheckpointV2(Archive,Required,B,Error)) return false;
            Required&=7u; // Legacy adapter owns the remaining callback requirements.
            return !Archive.IsError();
        }
        // v3: separately versioned typed state blocks, no character-specific
        // slots or callbacks in the canonical checkpoint envelope.
        int32 Count=F.Count(B.MechanismStates.Num());
        if (Archive.IsLoading())
        {
            B.MechanismStates.Reset();
            for (int32 I=0;I<Count && !Archive.IsError();++I)
            {
                FName Id; int32 StateVersion=0,Length=0;
                F.Field(Id); F.Field(StateVersion); F.Field(Length);
                const auto* Authority=FOGNativeCombatMechanisms::FindAuthority(Id);
                if (!Authority || !Authority->CreateState || B.MechanismStates.Contains(Id) ||
                    StateVersion<Authority->MinimumReadableVersion || StateVersion>Authority->Version ||
                    Length<0 || Length>MaximumCheckpointBytes || Length>Archive.TotalSize()-Archive.Tell())
                { Error=TEXT("Checkpoint needs an installed compatible mechanism state codec: ")+Id.ToString(); return false; }
                TArray<uint8> Bytes; Bytes.SetNumUninitialized(Length);
                if (Length) Archive.Serialize(Bytes.GetData(),Length);
                auto Value=Authority->CreateState();
                FMemoryReader Memory(Bytes,true); FObjectAndNameAsStringProxyArchive Child(Memory,false);
                if (!Value || !Value->SerializeCheckpoint(Child,StateVersion,Error) ||
                    Child.IsError() || Memory.Tell()!=Memory.TotalSize())
                { if (Error.IsEmpty()) Error=TEXT("Cannot decode exact mechanism state: ")+Id.ToString(); return false; }
                FOGNativeCombatExtensionSlot Slot; Slot.Value=MoveTemp(Value);
                B.MechanismStates.Add(Id,MoveTemp(Slot));
            }
        }
        else
        {
            TArray<FName> Ids; B.MechanismStates.GetKeys(Ids);
            Ids.Sort([](FName A,FName C){return A.ToString()<C.ToString();});
            for (FName Id:Ids)
            {
                const auto* Authority=FOGNativeCombatMechanisms::FindAuthority(Id);
                auto& Slot=B.MechanismStates.FindChecked(Id);
                if (!Authority || !Authority->CreateState || !Slot.Value)
                { Error=TEXT("Encounter mechanism state codec disappeared: ")+Id.ToString(); return false; }
                int32 StateVersion=Authority->Version;
                TArray<uint8> Bytes; FMemoryWriter Memory(Bytes,true); FObjectAndNameAsStringProxyArchive Child(Memory,false);
                if (!Slot.Value->SerializeCheckpoint(Child,StateVersion,Error) || Child.IsError() ||
                    Bytes.Num()>MaximumCheckpointBytes) return false;
                int32 Length=Bytes.Num();
                F.Field(Id); F.Field(StateVersion); F.Field(Length);
                if (Length) Archive.Serialize(Bytes.GetData(),Length);
            }
        }
        if (Version>=4)
        {
            F.Map(B.Log.Contributions);
            F.Field(B.Log.bRecapPartial);
        }
        if (Version>=5) F.Map(B.NativeAbilityAssetPaths);
        if (Version>=NativePriorSkillHistoryVersion)
            F.MapWith(B.NativeCompletedSkills,[&](auto& History){ F.Map(History); });
        if (Version>=NativeCombatPhaseBoundaryVersion) F.Field(B.NativePhaseStartSequence);
        if (Version>=NativeSkillVersionWitnessVersion) F.Map(B.NativeCompletionVersions);
        if (Version>=NativeRuleBudgetVersion)
            F.MapWith(B.NativeRuleBudgets,[&](auto& Budget)
            {
                F.Field(Budget.SourceId); F.Field(Budget.RecipientId); F.Field(Budget.InstanceId); F.Field(Budget.ClockUnitId);
                F.Field(Budget.EffectId); F.Field(Budget.RuleIndex); F.Field(Budget.Terms);
                F.Field(Budget.Epoch); F.Field(Budget.EncounterUses); F.Field(Budget.EpochUses);
            });
        if (Version>=NativeFieldVersion)
        { F.Map(B.NativeFieldDefinitions); F.Map(B.NativeFields); }
        if (Version>=EarnedKitAdmissionVersion)
            F.MapWith(B.NativeKitAdmissionHistory,[&](auto& History)
            {
                F.ArrayWith(History,[&](auto& Snapshot)
                {
                    F.Field(Snapshot);
                    if (Version>=ContinuingVersionHistoryVersion)
                    {
                        F.Field(Snapshot.VersionRuleId); F.Field(Snapshot.TransitionId);
                        F.Field(Snapshot.CombatReceiptId); F.Field(Snapshot.PriorCombatReceiptId);
                        F.Field(Snapshot.TransitionLifeId); F.Field(Snapshot.TransitionSequence); F.Field(Snapshot.TransitionRevision);
                    }
                });
            });
        if (Version>=NativeProjectileVersion)
        {
            F.MapWith(B.WorldDeliveryRoots,[&](auto& V)
            { Cast(V.Cast); F.Field(V.bCompletedNormally); F.Field(V.bAfterEffectsSettled); });
            F.Map(B.WorldProjectiles);
        }
        else if (Archive.IsLoading())
        { B.WorldDeliveryRoots.Reset(); B.WorldProjectiles.Reset(); }
        if (Version>=30)
        {
            F.Field(B.Log.OutcomeCoverageStart); F.Field(B.Log.ExactOutcomeCoverageStart); F.Field(B.Log.OperationCoverageStart);
            F.ArrayWith(B.Log.EarlierOutcomes,[&](auto& Segment)
            {
                uint8 Kind=static_cast<uint8>(Segment.Kind);
                Archive<<Segment.Source.Value<<Segment.Target.Value;
                F.Field(Segment.Skill.Value); F.Field(Kind);
                if (Archive.IsLoading()) Segment.Kind=static_cast<EOGNativeConsequenceKind>(Kind);
                F.Field(Segment.First); F.Field(Segment.Last); F.Field(Segment.Count);
                if (Segment.Kind==EOGNativeConsequenceKind::HpLost) F.Field(Segment.PeakHpLoss);
                if (Segment.Kind==EOGNativeConsequenceKind::CanonicalOperation)
                    Archive<<Segment.FirstOperationReceipt.Value<<Segment.LastOperationReceipt.Value;
            });
        }
        else if (Archive.IsLoading())
        {
            B.Log.EarlierOutcomes.Reset();
            B.Log.OutcomeCoverageStart=B.Log.ExactOutcomeCoverageStart=B.Log.OperationCoverageStart=
                B.Log.Events.IsEmpty()?B.Log.NextSequence:B.Log.Events[0].Sequence;
        }
        return !Archive.IsError();
    }
    static bool HasExactEffectClock(const FOGTurnBattle& B,const FOGCombatUnitState& Target,
        const FOGNativeEffectInstance& E,const FOGNativeEffectDefinition& D)
    {
        const auto ExpectedOwner=D.Clock==EOGNativeEffectClock::SourceActions?E.SourceUnitId:Target.UnitEntityId;
        if (E.ClockUnitId!=ExpectedOwner || !B.FindUnit(E.SourceUnitId) ||
            !OGCheckedCombatClock::IsNextActionReady(B.NativeOwnerActions.FindRef(ExpectedOwner),E.AppliedAtOwnerAction))
            return false;
        const bool Actions=B.State.ExecutionMode==EOGCombatExecutionMode::Turn || D.bUseOwnerActionClockInWorld;
        if (Actions && !D.HasClockConversion() && D.OwnerPulseInterval()>1)
        {
            if (E.NextOwnerPulseActions<=0 || E.NextOwnerPulseActions>D.OwnerPulseInterval()) return false;
        }
        else if (E.NextOwnerPulseActions!=-1) return false;
        if (D.HasClockConversion() || E.bUsesExactClock)
        { FString Error; return B.ValidateNativeEffectClock(Target,E,D,Error); }
        if (E.ExactClockRemainingUnits!=-1 || E.ExactClockNextPulseUnits!=-1 ||
            E.ExactClockConversionSequence!=-1 || E.ExactClockPulseCarryUnits!=0) return false;
        const auto Kind=D.Effect.Lifetime.Kind;
        const bool bTurnLifetime=Kind==EOGEffectLifetimeKind::Turns;
        if (Actions)
            return (bTurnLifetime?(E.RemainingActions>0 && E.RemainingActions<=D.Effect.Lifetime.Magnitude):
                    (Kind==EOGEffectLifetimeKind::Encounter && E.RemainingActions==-1)) &&
                E.ExpiresAtWorldMilliseconds==-1 && E.NextWorldTickMilliseconds==-1 && E.WorldTickIntervalMilliseconds==0;

        const auto Now=B.State.WorldElapsedMilliseconds;
        const auto Interval=D.WorldTickIntervalMilliseconds;
        FString TimingError;
        if (!B.ValidateNativeWorldEffectTiming(D,TimingError) || E.WorldTickIntervalMilliseconds!=Interval ||
            E.RemainingActions!=(bTurnLifetime?D.Effect.Lifetime.Magnitude:-1))
            return false;
        const bool bFinite=Kind!=EOGEffectLifetimeKind::Encounter;
        const auto Duration=Kind==EOGEffectLifetimeKind::RealTimeMilliseconds?
            D.Effect.Lifetime.Magnitude:D.WorldDurationMilliseconds;
        // A deadline exactly at Now can remain due when a catch-up budget
        // ends or multiple effects share a timestamp; do not discard it.
        if (bFinite?(E.ExpiresAtWorldMilliseconds<Now || E.ExpiresAtWorldMilliseconds-Now>Duration):
                    E.ExpiresAtWorldMilliseconds!=-1)
            return false;
        if (Interval==0) return E.NextWorldTickMilliseconds==-1;
        if (E.NextWorldTickMilliseconds==-1)
            return bFinite ? E.ExpiresAtWorldMilliseconds-Now<Interval :
                Interval>MAX_int64-Now; // Last representable tick already committed.
        return E.NextWorldTickMilliseconds>=Now && E.NextWorldTickMilliseconds-Now<=Interval &&
            (!bFinite || E.NextWorldTickMilliseconds<=E.ExpiresAtWorldMilliseconds);
    }
    struct FEffectApplicationWitness
    {
        const FOGCombatLogEvent* Entry;
        FOGContentId EffectId;
    };
    static const FOGNativeAbilityDefinition* ResolveEffectAbility(const FOGTurnBattle& B,
        const FOGEntityId& Source,const FOGContentId& Skill,const FOGContentId& Version,const FString& Key)
    {
        const auto* Owner=B.FindUnit(Source);
        if (!Owner || !Skill.IsValid()) return nullptr;
        // A pre-v22 image had no retained exact key. Keep the existing
        // legacy verification; do not write an inferred historical key.
        if (Key.IsEmpty() && Version.IsEmpty()) return B.FindNativeAbility(*Owner,Skill);
        if (Key.IsEmpty() || !Version.IsValid()) return nullptr;
        const auto* Definition=B.NativeAbilities.Find(Key);
        return Definition && Definition->SkillId==Skill && B.NativeAbilityStorageKey(*Definition)==Key &&
            Definition->MatchesSource(Owner->IdentityId,Version)?Definition:nullptr;
    }
    static const FOGNativeAbilityDefinition* ResolveAppliedAbility(const FOGTurnBattle& B,
        const FOGCombatUnitState& Target,const FOGEntityId& Executor,const FOGContentId& Skill,
        const FOGContentId& Version,const FString& Key,const FOGContentId& Effect,
        const FOGReturnedEffectAuthority& Return)
    {
        if (!Return.IsSet()) return ResolveEffectAbility(B,Executor,Skill,Version,Key);
        const auto* Author=B.FindUnit(Return.OriginalPayer);
        const auto* Controller=B.FindUnit(Executor);
        const auto* Ability=ResolveEffectAbility(B,Return.OriginalPayer,Skill,Version,Key);
        if (!Author || !Controller || Key.IsEmpty() || !Version.IsValid() || !Ability ||
            !Ability->bAllowReturnedRecipientEffects || !Ability->AllowsReturnedContact() ||
            !Ability->Effects.IsValidIndex(Return.OperationIndex) ||
            !B.MatchesNativeAbilityTargetIdentity(*Controller,Target,*Ability) ||
            !Return.OriginalAction.IsValid() || !Return.Delivery.IsValid() || Return.Transfers.IsEmpty() ||
            FOGTurnBattle::WorldProjectileId(Return.OriginalAction,Return.StepIndex,Return.DeliveryIndex)!=Return.Delivery ||
            Return.LaunchSequence<0 || Return.ApplicationSequence<=Return.LaunchSequence ||
            Return.ApplicationSequence>=B.Log.NextSequence) return nullptr;
        const auto& Operation=Ability->Effects[Return.OperationIndex];
        if (Operation.bToSource || Operation.Operation!=EOGNativeEffectOperation::Apply || Operation.Id!=Effect) return nullptr;
        auto Accepted=*Author; Accepted.SkillSet.CurrentForm=Version;
        const auto* Spell=B.FindWorldAbility(Accepted,Skill);
        if (!Spell || !Spell->Steps.IsValidIndex(Return.StepIndex) ||
            !Spell->Steps[Return.StepIndex].IsProjectileDeliveryIndex(Return.DeliveryIndex) ||
            Spell->Steps[Return.StepIndex].ProjectileLifecycle.Lifetime!=EOGWorldProjectileLifetime::Independent)
            return nullptr;

        auto Owner=Return.OriginalPayer;
        int64 Sequence=Return.LaunchSequence,Observation=-1;
        for (const auto& Transfer:Return.Transfers)
        {
            const auto* Field=B.FindNativeFieldDefinition(Transfer.FieldDefinition);
            if (Transfer.PriorOwner!=Owner || Transfer.NewOwner==Owner || !B.FindUnit(Transfer.NewOwner) ||
                !Transfer.FieldInstance.IsValid() || !Transfer.FieldAction.IsValid() ||
                !Field || !Field->bTransferReturnedProjectileOwnership ||
                Transfer.Sequence<=Sequence || Transfer.Sequence>=Return.ApplicationSequence ||
                Transfer.Observation<=Observation) return nullptr;
            Sequence=Transfer.Sequence; Observation=Transfer.Observation; Owner=Transfer.NewOwner;
        }
        // A retained delivery can have changed hands again since application.
        // Never reinterpret an older status using today's active controller.
        if (const auto* Live=B.WorldProjectiles.Find(Return.Delivery))
        {
            if (Live->SourceUnitId!=Return.OriginalPayer || Live->CastId!=Return.OriginalAction ||
                Live->LaunchSequence!=Return.LaunchSequence || Live->AcceptedAbilityKey!=Key ||
                Live->AcceptedVersion!=Version || Live->OwnershipTransfers.Num()<Return.Transfers.Num()) return nullptr;
            for (int32 Index=0;Index<Return.Transfers.Num();++Index)
                if (!(Live->OwnershipTransfers[Index]==Return.Transfers[Index])) return nullptr;
            if (Live->OwnershipTransfers.IsValidIndex(Return.Transfers.Num()) &&
                Live->OwnershipTransfers[Return.Transfers.Num()].Sequence<=Return.ApplicationSequence) return nullptr;
        }
        if (const auto* Cast=B.FindWorldDeliveryCast(Return.OriginalAction))
        {
            if (!Cast->bCostsPaid || !Cast->TransferredContactTargets.Contains(Target.UnitEntityId) ||
                Cast->BeforeEffectTargets.Contains(Target.UnitEntityId) || Cast->Root.SourceUnitId!=Return.OriginalPayer ||
                Cast->Root.SkillId!=Skill || Cast->AcceptedAbilityKey!=Key || Cast->AcceptedVersion!=Version) return nullptr;
        }
        return Owner==Executor?Ability:nullptr;
    }
    static bool MatchesEffectApplicationSource(const FOGCombatLogEvent& Entry,const TSharedPtr<FJsonObject>& Payload,
        const FOGContentId& Version,const FString& Key)
    {
        if (Key.IsEmpty() && Version.IsEmpty()) return true; // legacy record
        FString SavedKey,SavedVersion;
        return Payload && Entry.AcceptedSkillVersionId==Version &&
            Payload->TryGetStringField(TEXT("source_ability_key"),SavedKey) && SavedKey==Key &&
            Payload->TryGetStringField(TEXT("source_version_id"),SavedVersion) && SavedVersion==Version.ToString();
    }
    static bool HasExactEffectCause(const FOGTurnBattle& B,const FOGCombatUnitState& Target,
        const FOGNativeEffectInstance& E,const TMap<FOGEntityId,FEffectApplicationWitness>& LatestApplications,
        bool bHistoryTrimmed)
    {
        const auto* Ability=ResolveAppliedAbility(B,Target,E.SourceUnitId,E.SourceSkillId,
            E.SourceVersionId,E.SourceAbilityKey,E.EffectId,E.ReturnedBy);
        const auto MatchesOperation=[&](const FOGNativeAbilityEffectOperation& Op)
            {
                return Op.IsEffectApplication() && Op.Id==E.EffectId &&
                    (E.CompositionParentInstanceId.IsValid()?
                        (Op.IsComposedApplication() && Op.SourceEffectId==E.CompositionParentEffectId &&
                            E.CompositionParentInstanceId!=E.InstanceId &&
                            (Op.Operation==EOGNativeEffectOperation::StealEffect?
                                (E.SourceUnitId==Target.UnitEntityId && E.CompositionParentHolderId!=Target.UnitEntityId &&
                                    B.FindUnit(E.CompositionParentHolderId)!=nullptr):
                                (E.CompositionParentHolderId==(Op.Operation==EOGNativeEffectOperation::ReplaceEffect?
                                    Target.UnitEntityId:E.SourceUnitId) &&
                                    (Op.Operation==EOGNativeEffectOperation::ReplaceEffect || E.SourceUnitId!=Target.UnitEntityId)))):
                        (!Op.IsComposedApplication() && !E.CompositionParentHolderId.IsValid() && E.CompositionParentEffectId.IsEmpty())) &&
                    (!Op.bToSource || E.SourceUnitId==Target.UnitEntityId);
            };
        if (!Ability || !Ability->Effects.ContainsByPredicate(MatchesOperation)) return false;

        // A refresh retains the native instance ID. Use the latest available
        // actual application; don't reinterpret the merged contribution rule.
        const auto* Witness=LatestApplications.Find(E.InstanceId);
        if (!Witness)
            return bHistoryTrimmed && (!E.ReturnedBy.IsSet() || B.Log.Events.IsEmpty() ||
                E.ReturnedBy.ApplicationSequence<B.Log.Events[0].Sequence);
        const auto* Entry=Witness->Entry;
        if (Witness->EffectId!=E.EffectId || Entry->SourceUnitId!=E.SourceUnitId || Entry->SkillId!=E.SourceSkillId ||
            Entry->TargetUnitId!=Target.UnitEntityId) return false;
        TSharedPtr<FJsonObject> Application;
        if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Entry->PayloadJson),Application) || !Application ||
            !MatchesEffectApplicationSource(*Entry,Application,E.SourceVersionId,E.SourceAbilityKey) ||
            !E.ReturnedBy.Matches(*Application) ||
            (E.ReturnedBy.IsSet() && E.ReturnedBy.ApplicationSequence!=Entry->Sequence)) return false;
        if (!E.SourceAbilityKey.IsEmpty())
        {
            double Index=0;
            if (!Application->TryGetNumberField(TEXT("operation_index"),Index) || !FMath::IsFinite(Index) ||
                Index<0 || Index>MAX_int32 || FMath::FloorToDouble(Index)!=Index ||
                !Ability->Effects.IsValidIndex(static_cast<int32>(Index)) ||
                !MatchesOperation(Ability->Effects[static_cast<int32>(Index)])) return false;
        }
        if (!E.CompositionParentInstanceId.IsValid()) return true;
        const TSharedPtr<FJsonObject>* Parent=nullptr;
        FString ParentInstance,ParentHolder,ParentEffect;
        if (!Application->TryGetObjectField(TEXT("composition_source"),Parent) || !Parent || !Parent->IsValid() ||
            !(*Parent)->TryGetStringField(TEXT("instance_id"),ParentInstance) ||
            !(*Parent)->TryGetStringField(TEXT("holder_id"),ParentHolder) ||
            !(*Parent)->TryGetStringField(TEXT("effect_id"),ParentEffect)) return false;
        return ParentInstance==E.CompositionParentInstanceId.ToString() &&
            ParentHolder==E.CompositionParentHolderId.ToString() && ParentEffect==E.CompositionParentEffectId.ToString();
    }

    static void MigrateLegacyCrossSourceStackOwnership(FOGTurnBattle& B,int32 Version)
    {
        if (Version>=CrossSourceStackOwnershipVersion) return;
        for (auto& Target:B.State.Units) for (auto& Effect:Target.NativeEffects)
            if (const auto* Definition=B.NativeEffectDefinitions.Find(Effect.EffectId); Definition && Definition->HasMergedSourceStacks())
            {
                Effect.StackContributions.Reset();
                Effect.LegacyUnattributedStacks=Effect.Stacks;
            }
    }
    static bool HasConsistentStackOwnership(const FOGTurnBattle& B,const FOGCombatUnitState& Target,
        const FOGNativeEffectInstance& E,const FOGNativeEffectDefinition& D,
        const TMap<int64,const FOGCombatLogEvent*>& RetainedApplications,int64 FirstRetainedSequence)
    {
        if (!D.HasMergedSourceStacks())
            return E.StackContributions.IsEmpty() && E.LegacyUnattributedStacks==0;
        if (E.LegacyUnattributedStacks<0 || E.LegacyUnattributedStacks>E.Stacks) return false;
        int32 Accounted=E.LegacyUnattributedStacks;
        int64 LastSequence=-1;
        for (const auto& Contribution:E.StackContributions)
        {
            const auto* Ability=ResolveAppliedAbility(B,Target,Contribution.SourceUnitId,Contribution.SourceSkillId,
                Contribution.SourceVersionId,Contribution.SourceAbilityKey,E.EffectId,Contribution.ReturnedBy);
            if (Contribution.ReturnedBy.IsSet() &&
                (Contribution.ReturnedBy.ApplicationSequence!=Contribution.ApplicationSequence ||
                 Contribution.ReturnedBy.OperationIndex!=Contribution.OperationIndex ||
                 Contribution.ReturnedBy.OriginalAction!=Contribution.ActionId)) return false;
            if (!Ability || !Ability->Effects.IsValidIndex(Contribution.OperationIndex) ||
                !Ability->Effects[Contribution.OperationIndex].IsEffectApplication() ||
                Ability->Effects[Contribution.OperationIndex].Id!=E.EffectId ||
                Contribution.Stacks<=0 || Contribution.Stacks>E.Stacks-Accounted ||
                Contribution.ApplicationSequence<=LastSequence || Contribution.ApplicationSequence>=B.Log.NextSequence)
                return false;
            if (Contribution.ApplicationSequence>=FirstRetainedSequence)
            {
                const auto* Entry=RetainedApplications.FindRef(Contribution.ApplicationSequence);
                TSharedPtr<FJsonObject> Receipt;
                FString InstanceText,ActionText;
                double Index=0,Added=0;
                if (!Entry || Entry->SourceUnitId!=Contribution.SourceUnitId || Entry->SkillId!=Contribution.SourceSkillId ||
                    Entry->TargetUnitId!=Target.UnitEntityId ||
                    !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Entry->PayloadJson),Receipt) || !Receipt ||
                    !MatchesEffectApplicationSource(*Entry,Receipt,Contribution.SourceVersionId,Contribution.SourceAbilityKey) ||
                    !Contribution.ReturnedBy.Matches(*Receipt) ||
                    !Receipt->TryGetStringField(TEXT("instance_id"),InstanceText) || InstanceText!=E.InstanceId.ToString() ||
                    !Receipt->TryGetStringField(TEXT("application_action_id"),ActionText) || ActionText!=Contribution.ActionId.ToString() ||
                    !Receipt->TryGetNumberField(TEXT("operation_index"),Index) || Index!=Contribution.OperationIndex ||
                    !Receipt->TryGetNumberField(TEXT("net_stack_delta"),Added) || Added!=Contribution.Stacks)
                    return false;
            }
            Accounted+=Contribution.Stacks;
            LastSequence=Contribution.ApplicationSequence;
        }
        return Accounted==E.Stacks;
    }
    static bool HasAdmittedCooldownOwner(const FOGTurnBattle& B,const FString& Key,int64 Deadline,bool bWorld)
    {
        if (const auto* Clock=B.NativeCooldownClocks.Find(Key))
        {
            FString Error;
            const auto* Actual=bWorld?B.WorldAbilityReadyAt.Find(Key):B.NativeAbilityReadyActions.Find(Key);
            return (Clock->Mode==EOGCombatExecutionMode::World)==bWorld && Actual && *Actual==Deadline &&
                B.ValidateNativeCooldownClock(Key,*Clock,Error);
        }
        FString OwnerText,SkillText;
        FGuid Guid;
        if (!Key.Split(TEXT("|"),&OwnerText,&SkillText) || !FGuid::Parse(OwnerText,Guid) || !Guid.IsValid()) return false;
        const FOGEntityId UnitId(Guid);
        const FOGContentId Skill(MoveTemp(SkillText));
        if (UnitId.ToString()!=OwnerText || !Skill.IsValid() || !B.FindUnit(UnitId)) return false;
        const auto* Unit=B.FindUnit(UnitId);

        // A cooldown can outlive a Form, so match the actual Unit and
        // installed source Identity without requiring its current Version.
        if (bWorld)
        {
            for (const auto& Entry:B.WorldAbilities)
            {
                const auto& Spec=Entry.Value;
                if (Spec.SkillId==Skill && (Spec.IdentityId.IsEmpty() || Spec.IdentityId==Unit->IdentityId) &&
                    Spec.CooldownMilliseconds>=0 && Deadline>=Spec.CooldownMilliseconds &&
                    Deadline-Spec.CooldownMilliseconds<=B.State.WorldElapsedMilliseconds)
                    return true; // An accepted start/rearm cannot lie after the World cursor.
            }
            return false;
        }
        const int64 Completed=B.NativeOwnerActions.FindRef(UnitId);
        for (const auto& Entry:B.NativeAbilities)
        {
            const auto& Ability=Entry.Value;
            if (Ability.SkillId==Skill && (Ability.IdentityId.IsEmpty() || Ability.IdentityId==Unit->IdentityId) &&
                Ability.CooldownOwnerActions>0 && Deadline>0 &&
                (Deadline<=Completed || Deadline-Completed<=static_cast<int64>(Ability.CooldownOwnerActions)+1))
                return true; // Actual writers reserve N intervening actions, then the next index.
        }
        return false;
    }
    static bool ValidateFields(const FOGTurnBattle& B,FString& Error)
    {
        const auto Bad=[&](const TCHAR* Detail){ Error=Detail; return false; };
        if ((!B.NativeFields.IsEmpty() || !B.NativeFieldDefinitions.IsEmpty()) && !B.NativeFieldWitnesses)
            return Bad(TEXT("Recovered fields require the installed native geometry authority."));
        if (!B.NativeFields.IsEmpty() && B.State.Status!=EOGTurnBattleStatus::Running)
            return Bad(TEXT("An ended encounter cannot retain its field overlays."));
        for (const auto& Pair:B.NativeFieldDefinitions)
        {
            const auto& D=Pair.Value;
            if (Pair.Key!=D.FieldId || !D.Validate(Error)) return false;
            TArray<FOGContentId> Conditions; D.CollectConditionEffectReferences(Conditions);
            for (const auto& Id:Conditions) if (!B.NativeEffectDefinitions.Contains(Id))
                return Bad(TEXT("Recovered field conditions lost an admitted exact effect."));
            const auto Canonical=[](const auto& Condition)
            { return Condition.Nodes.ContainsByPredicate([](const auto& Node)
                { return Node.Kind==EOGNativeConditionKind::CanonicalRequirement; }); };
            if ((D.RequiresCapabilities() && !B.SourceCapabilities) ||
                (D.RequiresSpatialWitnesses() && !B.SpatialConditions) ||
                ((Canonical(D.RecipientCondition) || Canonical(D.ProjectileCondition)) && !B.CanonicalConditions))
                return Bad(TEXT("Recovered field conditions lost their canonical read authority."));
            TArray<FOGContentId> ObservedFields; D.CollectFieldReferences(ObservedFields);
            for (const auto& Id:ObservedFields) if (!B.NativeFieldDefinitions.Contains(Id))
                return Bad(TEXT("Recovered field conditions lost an observed field definition."));
            for (const auto& Ref:D.StatEffects)
            {
                const auto* Effect=B.NativeEffectDefinitions.Find(Ref.Id);
                if (!Effect || Effect->Mechanic!=EOGNativeEffectMechanic::StatModifier ||
                    !Effect->FreezeOtherTurnEffectIds.IsEmpty() || !Effect->FreezeOtherWorldEffectIds.IsEmpty())
                    return Bad(TEXT("Recovered field lost its shared stat modifier definition."));
            }
            for (const auto& Ref:D.RuleEffects)
            {
                const auto* Effect=B.NativeEffectDefinitions.Find(Ref.Id);
                if (!Effect || Effect->Mechanic!=EOGNativeEffectMechanic::RuleModifier || !Effect->FreezeOtherTurnEffectIds.IsEmpty() || !Effect->FreezeOtherWorldEffectIds.IsEmpty())
                    return Bad(TEXT("Recovered field lost its contextual Authority clauses."));
            }
        }
        TMap<FOGEntityId,const FOGCombatLogEvent*> Starts;
        TSet<FOGEntityId> Ended;
        for (const auto& Event:B.Log.Events)
        {
            if (Event.Type!=EOGCombatLogEventType::FieldStarted && Event.Type!=EOGCombatLogEventType::FieldEnded) continue;
            TSharedPtr<FJsonObject> Data; FString Text; FGuid Id;
            if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Event.PayloadJson),Data) || !Data ||
                !Data->TryGetStringField(TEXT("field_instance_id"),Text) || !FGuid::Parse(Text,Id) || !Id.IsValid())
                return Bad(TEXT("Retained field lifecycle receipt has no exact instance."));
            if (Event.Type==EOGCombatLogEventType::FieldStarted)
            {
                if (Starts.Contains(FOGEntityId(Id)) || Ended.Contains(FOGEntityId(Id)))
                    return Bad(TEXT("One accepted field activation cannot be replayed."));
                Starts.Add(FOGEntityId(Id),&Event);
            }
            else Ended.Add(FOGEntityId(Id));
        }
        const bool Trimmed=B.Log.Events.IsEmpty()?B.Log.NextSequence>0:B.Log.Events[0].Sequence>0;
        for (const auto& Pair:B.NativeFields)
        {
            const auto& F=Pair.Value; const auto* D=B.NativeFieldDefinitions.Find(F.DefinitionId);
            const auto* Owner=B.FindUnit(F.OwnerUnitId); const auto* Anchor=B.FindUnit(F.AnchorUnitId);
            const auto* Ability=B.NativeAbilities.Find(F.SourceAbilityKey);
            if (!Pair.Key.IsValid() || Pair.Key!=F.InstanceId || !D || !Owner || !Anchor || !B.FindUnit(F.SourceTargetId) ||
                !F.SourceActionId.IsValid() || !F.SourceSkillId.IsValid() || !F.SourceVersionId.IsValid() ||
                !Ability || Ability->SkillId!=F.SourceSkillId || !Ability->MatchesSource(Owner->IdentityId,F.SourceVersionId) ||
                !Ability->Effects.IsValidIndex(F.SourceOperationIndex) ||
                !F.bHasAnchorTransform || F.AnchorTransform.ContainsNaN() ||
                F.AppliedAtOwnerAction<0 || !OGCheckedCombatClock::IsNextActionReady(
                    B.NativeOwnerActions.FindRef(F.OwnerUnitId),F.AppliedAtOwnerAction) ||
                (D->TurnOwnerActions==-1?F.RemainingOwnerActions!=-1:
                    (F.RemainingOwnerActions<=0 || F.RemainingOwnerActions>D->TurnOwnerActions)) ||
                (D->WorldDurationMilliseconds==-1?F.ExpiresAtWorldMilliseconds!=-1:
                    (F.ExpiresAtWorldMilliseconds<B.State.WorldElapsedMilliseconds ||
                     F.ExpiresAtWorldMilliseconds-B.State.WorldElapsedMilliseconds>D->WorldDurationMilliseconds)) ||
                (D->bRequiresLivingOwner && (!Owner->IsAlive() || Owner->Presence==EOGCombatPresence::Removed)) ||
                (D->bFollowAnchor && (!Anchor->IsAlive() || Anchor->Presence==EOGCombatPresence::Removed)))
                return Bad(TEXT("Recovered field has inconsistent source, anchor, accepted ability or exact lifetime."));
            if (!F.ValidateGeometryWitnesses(*D,Error)) return false;
            for (const auto& Volume:F.GeometryWitnesses)
                for (const auto& Member:Volume.Members)
                    if (!B.FindUnit(Member)) return Bad(TEXT("Recovered compound field geometry contains a foreign participant."));
            const auto& Operation=Ability->Effects[F.SourceOperationIndex];
            const int64 Pulse=D->WorldPulseIntervalMilliseconds,Now=B.State.WorldElapsedMilliseconds;
            if ((D->TurnPulseIntervalOwnerActions==0?F.RemainingOwnerActionsToPulse!=0:
                    (F.RemainingOwnerActionsToPulse<1 || F.RemainingOwnerActionsToPulse>D->TurnPulseIntervalOwnerActions)) ||
                (Pulse==0?F.NextWorldPulseMilliseconds!=-1:
                    (F.NextWorldPulseMilliseconds==-1?
                        (F.ExpiresAtWorldMilliseconds>=0?F.ExpiresAtWorldMilliseconds-Now>=Pulse:Pulse<=MAX_int64-Now):
                        (F.NextWorldPulseMilliseconds<Now || F.NextWorldPulseMilliseconds-Now>Pulse ||
                         (F.ExpiresAtWorldMilliseconds>=0 && F.NextWorldPulseMilliseconds>F.ExpiresAtWorldMilliseconds)))))
                return Bad(TEXT("Recovered field pulse cursor contradicts its authored mode-specific interval."));
            if (Operation.Operation!=EOGNativeEffectOperation::BeginField || Operation.Id!=F.DefinitionId ||
                (Operation.bToSource && F.SourceTargetId!=F.OwnerUnitId) ||
                F.AnchorUnitId!=(D->bAnchorToTarget?F.SourceTargetId:F.OwnerUnitId) || Ended.Contains(F.InstanceId))
                return Bad(TEXT("Recovered field contradicts its actual activating operation or ended lifecycle."));
            const FString Key=TEXT("combat-field|")+B.State.BattleId.ToString()+TEXT("|")+F.SourceActionId.ToString()+
                TEXT("|")+LexToString(F.SourceOperationIndex)+TEXT("|")+F.SourceTargetId.ToString();
            FGuid Expected; FGuid::ParseExact(FMD5::HashAnsiString(*Key),EGuidFormats::Digits,Expected);
            if (F.InstanceId!=FOGEntityId(Expected)) return Bad(TEXT("Recovered field instance differs from its exact accepted action."));
            TSet<FOGEntityId> Members,Effective;
            for (const auto& Member:F.Members)
            {
                if (!B.FindUnit(Member) || Members.Contains(Member)) return Bad(TEXT("Recovered field has foreign or repeated native members."));
                Members.Add(Member);
            }
            for (const auto& Member:F.EffectiveMembers)
            {
                if (!Members.Contains(Member) || Effective.Contains(Member)) return Bad(TEXT("Recovered effective field membership lacks its physical witness."));
                Effective.Add(Member);
            }
            const auto* const* Started=Starts.Find(F.InstanceId);
            if (!Started)
            { if (!Trimmed) return Bad(TEXT("Recovered field has no retained activation receipt.")); continue; }
            const auto& Event=**Started; TSharedPtr<FJsonObject> Data;
            if (Event.SourceUnitId!=F.OwnerUnitId || Event.TargetUnitId!=F.AnchorUnitId || Event.SkillId!=F.SourceSkillId ||
                !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Event.PayloadJson),Data) || !Data)
                return Bad(TEXT("Recovered field activation receipt belongs to another source."));
            const auto Matches=[&](const TCHAR* Name,const FString& Value)
            { FString Found; return Data->TryGetStringField(Name,Found) && Found==Value; };
            double OperationIndex=-1;
            if (!Matches(TEXT("field_id"),F.DefinitionId.ToString()) || !Matches(TEXT("field_owner_id"),F.OwnerUnitId.ToString()) ||
                !Matches(TEXT("field_anchor_id"),F.AnchorUnitId.ToString()) || !Matches(TEXT("source_target_id"),F.SourceTargetId.ToString()) ||
                !Matches(TEXT("source_action_id"),F.SourceActionId.ToString()) || !Matches(TEXT("source_version_id"),F.SourceVersionId.ToString()) ||
                !Matches(TEXT("source_ability_key"),F.SourceAbilityKey) ||
                !Data->TryGetNumberField(TEXT("source_operation_index"),OperationIndex) || OperationIndex!=F.SourceOperationIndex)
                return Bad(TEXT("Recovered field activation differs from its immutable causal receipt."));
            FString StartedText; int64 StartedAt=-1;
            if (!Data->TryGetStringField(TEXT("observed_world_ms_exact"),StartedText) ||
                !LexTryParseString(StartedAt,*StartedText) || StartedText!=LexToString(StartedAt) || StartedAt<0 || StartedAt>Now ||
                (F.NextWorldPulseMilliseconds>=0 &&
                    (F.NextWorldPulseMilliseconds<StartedAt || (F.NextWorldPulseMilliseconds-StartedAt)%Pulse!=0)))
                return Bad(TEXT("Recovered field pulse cadence differs from its actual activation clock."));
        }
        // Geometry and recipient/overlap reconstruction run only after the
        // owning Core reconnects the actual saved native bodies and leases.
        return true;
    }
    static bool ValidateProjectiles(const FOGTurnBattle& B,int32 Version,FString& Error)
    {
        const auto Bad=[&](const TCHAR* Text){Error=Text; return false;};
        if (Version<NativeProjectileVersion)
        {
            if (!B.WorldProjectiles.IsEmpty() || !B.WorldDeliveryRoots.IsEmpty() || B.Log.Events.ContainsByPredicate([](const auto& Event)
                { return Event.Type==EOGCombatLogEventType::ProjectileLaunched || Event.Type==EOGCombatLogEventType::ProjectileContact ||
                    Event.Type==EOGCombatLogEventType::ProjectileRetired || Event.Type==EOGCombatLogEventType::FieldProjectileIntercepted; }))
                return Bad(TEXT("Legacy checkpoint versions cannot assert independently delivered projectile history."));
            return true;
        }
        const int64 First=B.Log.Events.IsEmpty()?B.Log.NextSequence:B.Log.Events[0].Sequence;
        const bool Trimmed=First>0;
        struct FHistory
        {
            FOGWorldProjectileView View;
            bool Launched=false,Contacted=false,Retired=false;
            int64 LastSequence=-1,LastWorldTime=-1,CastStarted=-1;
            FString ContactReason;
        };
        TMap<FOGEntityId,FHistory> Histories;
        const auto Exact=[](const TSharedPtr<FJsonObject>& Data,const TCHAR* Key,int64& Value)
        { FString Text; return Data->TryGetStringField(Key,Text) && LexTryParseString(Value,*Text) && Text==LexToString(Value); };
        const auto Entity=[](const TSharedPtr<FJsonObject>& Data,const TCHAR* Key,FOGEntityId& Value)
        {
            FString Text; FGuid Guid;
            if (!Data->TryGetStringField(Key,Text) || !FGuid::Parse(Text,Guid) || !Guid.IsValid()) return false;
            Value=FOGEntityId(Guid); return Text==Value.ToString();
        };
        const auto Vector=[](const TSharedPtr<FJsonObject>& Data,const TCHAR* Key,FVector& Value)
        {
            const TArray<TSharedPtr<FJsonValue>>* Rows=nullptr;
            if (!Data->TryGetArrayField(Key,Rows) || Rows->Num()!=3) return false;
            double Axis[3];
            for (int32 I=0;I<3;++I) if (!(*Rows)[I] || !(*Rows)[I]->TryGetNumber(Axis[I]) || !FMath::IsFinite(Axis[I])) return false;
            Value=FVector(Axis[0],Axis[1],Axis[2]); return Value.IsFinite();
        };
        const auto Same=[](const FOGWorldProjectileView& A,const FOGWorldProjectileView& C)
        { return FOGWorldProjectileView::StaticStruct()->CompareScriptStruct(&A,&C,0); };
        const auto ExactVector=[](const TSharedPtr<FJsonObject>& Data,const TCHAR* Key,FVector& Value)
        {
            const TArray<TSharedPtr<FJsonValue>>* Rows=nullptr;
            if (!Data->TryGetArrayField(Key,Rows) || Rows->Num()!=3) return false;
            double Axes[3];
            for (int32 I=0;I<3;++I)
            {
                FString Text;
                if (!(*Rows)[I] || !(*Rows)[I]->TryGetString(Text) || !LexTryParseString(Axes[I],*Text) ||
                    !FMath::IsFinite(Axes[I]) || Text!=FString::Printf(TEXT("%.17g"),Axes[I])) return false;
            }
            Value=FVector(Axes[0],Axes[1],Axes[2]); return true;
        };
        // A returned interception references exactly one preceding material
        // response on this launch. It cannot authorize a later retirement.
        TMap<FOGEntityId,int64> PendingReturns;
        int64 LastDeflectionObservation=-1;
        for (const auto& Event:B.Log.Events)
        {
            if (Event.Type==EOGCombatLogEventType::FieldProjectileIntercepted)
            {
                TSharedPtr<FJsonObject> Witness; bool Returned=false;
                if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Event.PayloadJson),Witness) || !Witness ||
                    (Witness->HasField(TEXT("returned_by_material")) &&
                    !Witness->TryGetBoolField(TEXT("returned_by_material"),Returned)))
                    return Bad(TEXT("Invalid retained interception evidence."));
                if (Returned)
                {
                    FString Definition; FOGEntityId Flight,Owner; int64 Order=-1;
                    if (!Witness->TryGetStringField(TEXT("field_id"),Definition) ||
                        !Entity(Witness,TEXT("projectile_id"),Flight) || !Entity(Witness,TEXT("field_owner_id"),Owner) ||
                        Owner!=Event.SourceUnitId || !Exact(Witness,TEXT("observation_ordinal_exact"),Order) || Order<0)
                        return Bad(TEXT("Field return lost its original identity and observation."));
                    const auto* Rule=B.FindNativeFieldDefinition(FOGContentId(Definition));
                    const auto* Issued=PendingReturns.Find(Flight);
                    const auto* History=Histories.Find(Flight);
                    if (Version<27 || !Rule || !Rule->bReturnByMaterialResponse ||
                        (Issued?(*Issued!=Order || !History || History->View.LastSurfaceDeflectionSequence!=Event.Sequence-1 ||
                            (History->View.OwnershipTransfers.IsEmpty()?History->View.SourceUnitId:
                                (History->View.OwnershipTransfers.Last().Sequence==Event.Sequence-1?
                                 History->View.OwnershipTransfers.Last().PriorOwner:History->View.GetControllingOwner()))!=Event.TargetUnitId):(!Trimmed || Event.Sequence!=First)))
                        return Bad(TEXT("Field return has no corresponding source-authorized deflection."));
                    if (History && !History->View.OwnershipTransfers.IsEmpty() &&
                        History->View.OwnershipTransfers.Last().Sequence==Event.Sequence-1)
                    {
                        const auto& Transfer=History->View.OwnershipTransfers.Last();
                        FOGEntityId Instance,Action,Prior,Next; bool Transferred=false;
                        if (!Rule->bTransferReturnedProjectileOwnership || Transfer.NewOwner!=Owner ||
                            Transfer.FieldDefinition!=FOGContentId(Definition) || Transfer.Observation!=Order ||
                            !Entity(Witness,TEXT("field_instance_id"),Instance) || Instance!=Transfer.FieldInstance ||
                            !Entity(Witness,TEXT("source_action_id"),Action) || Action!=Transfer.FieldAction ||
                            !Entity(Witness,TEXT("prior_controller_id"),Prior) || Prior!=Transfer.PriorOwner ||
                            !Entity(Witness,TEXT("next_controller_id"),Next) || Next!=Transfer.NewOwner ||
                            !Witness->TryGetBoolField(TEXT("ownership_transferred"),Transferred) || !Transferred)
                            return Bad(TEXT("Field receipt contradicts the actual custody transfer."));
                    }
                    else if (History)
                    {
                        bool Transferred=false; FOGEntityId Prior,Next;
                        if ((Witness->HasField(TEXT("prior_controller_id")) &&
                            (!Entity(Witness,TEXT("prior_controller_id"),Prior) || !Entity(Witness,TEXT("next_controller_id"),Next) ||
                             Prior!=History->View.GetControllingOwner() || Next!=Prior)) ||
                            (Witness->TryGetBoolField(TEXT("ownership_transferred"),Transferred) && Transferred))
                            return Bad(TEXT("Field receipt asserts uncommitted custody."));
                    }
                    PendingReturns.Remove(Flight);
                    LastDeflectionObservation=FMath::Max(LastDeflectionObservation,Order);
                }
                else if (Witness->HasField(TEXT("observation_ordinal_exact")))
                {
                    int64 Order=-1;
                    if (!Exact(Witness,TEXT("observation_ordinal_exact"),Order) || Order<=LastDeflectionObservation || Order==MAX_int64)
                        return Bad(TEXT("Native field contact repeats its physical observation."));
                    LastDeflectionObservation=Order;
                }
                continue;
            }
            if (Event.Type!=EOGCombatLogEventType::ProjectileLaunched && Event.Type!=EOGCombatLogEventType::ProjectileContact &&
                Event.Type!=EOGCombatLogEventType::ProjectileRetired) continue;
            TSharedPtr<FJsonObject> Data; FOGWorldProjectileView View; FString Reason; double Step=-1; int64 At=-1,CastStarted=-1;
            View.SourceUnitId=Event.SourceUnitId; View.SkillId=Event.SkillId; View.AcceptedVersion=Event.AcceptedSkillVersionId;
            if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Event.PayloadJson),Data) || !Data ||
                !Entity(Data,TEXT("projectile_id"),View.ProjectileId) || !Entity(Data,TEXT("cast_id"),View.CastId) ||
                !Data->TryGetNumberField(TEXT("step_index"),Step) || !FMath::IsFinite(Step) || Step<0 || Step>MAX_int32 || Step!=static_cast<int32>(Step) ||
                !Data->TryGetStringField(TEXT("accepted_native_ability_key"),View.AcceptedAbilityKey) || View.AcceptedAbilityKey.IsEmpty() ||
                !Exact(Data,TEXT("launched_at_ms_exact"),View.LaunchedAtMilliseconds) ||
                !Exact(Data,TEXT("expires_at_ms_exact"),View.ExpiresAtMilliseconds) || !Exact(Data,TEXT("launch_sequence_exact"),View.LaunchSequence) ||
                !Exact(Data,TEXT("cast_started_at_ms_exact"),CastStarted) ||
                !Exact(Data,TEXT("world_ms_exact"),At) || !Data->TryGetStringField(TEXT("reason"),Reason) ||
                !Vector(Data,TEXT("launch_origin"),View.LaunchOrigin) || !Vector(Data,TEXT("launch_direction"),View.LaunchDirection) ||
                !View.LaunchDirection.IsNormalized() || !B.FindUnit(View.SourceUnitId) || !View.SkillId.IsValid() || !View.AcceptedVersion.IsValid() ||
                CastStarted<0 || View.LaunchedAtMilliseconds<CastStarted || At<View.LaunchedAtMilliseconds || At>B.State.WorldElapsedMilliseconds ||
                View.LaunchSequence<0 || View.LaunchSequence>Event.Sequence || Event.Sequence>=B.Log.NextSequence)
                return Bad(TEXT("Recovered projectile history has malformed physical launch or original source evidence."));
            View.StepIndex=static_cast<int32>(Step);
            if (Data->HasField(TEXT("delivery_index")))
            {
                double Delivery=-1;
                if (!Data->TryGetNumberField(TEXT("delivery_index"),Delivery) || !FMath::IsFinite(Delivery) ||
                    Delivery<0 || Delivery>MAX_int32 || Delivery!=FMath::FloorToDouble(Delivery))
                    return Bad(TEXT("Recovered projectile has an invalid source delivery ordinal."));
                View.DeliveryIndex=static_cast<int32>(Delivery);
            }
            if (View.ProjectileId!=FOGTurnBattle::WorldProjectileId(View.CastId,View.StepIndex,View.DeliveryIndex))
                return Bad(TEXT("Recovered projectile identity differs from its exact source action and delivery step."));
            auto AcceptedOwner=*B.FindUnit(View.SourceUnitId); AcceptedOwner.SkillSet.CurrentForm=View.AcceptedVersion;
            const auto* Spec=B.FindWorldAbility(AcceptedOwner,View.SkillId);
            FOGTurnBattle::FWorldCast Accepted; Accepted.Root.SourceUnitId=View.SourceUnitId; Accepted.Root.SkillId=View.SkillId;
            Accepted.AcceptedVersion=View.AcceptedVersion; Accepted.AcceptedAbilityKey=View.AcceptedAbilityKey;
            const auto* Ability=B.FindAcceptedWorldCastAbility(Accepted,AcceptedOwner); int64 Expires=-1;
            if (!Spec || !Ability || !Spec->Steps.IsValidIndex(View.StepIndex) || !Spec->ValidatePackets(*Ability,Error))
                return Bad(TEXT("Recovered projectile history lost its admitted source staging and packet definition."));
            const auto& Terms=Spec->Steps[View.StepIndex];
            if (!Terms.IsProjectileDeliveryIndex(View.DeliveryIndex) || (Version<24 && !Terms.ProjectileDeliveries.IsEmpty()))
                return Bad(TEXT("Recovered projectile ordinal differs from its original source delivery contract."));
            if (Data->HasField(TEXT("surface_deflections")))
            {
                double Count=-1,Index=-1;
                if (!Data->TryGetNumberField(TEXT("surface_deflections"),Count) || !FMath::IsFinite(Count) ||
                    Count<0 || Count>MAX_int32 || Count!=FMath::FloorToDouble(Count))
                    return Bad(TEXT("Recovered projectile has an invalid native surface count."));
                View.SurfaceDeflections=static_cast<int32>(Count);
                if (View.SurfaceDeflections>0)
                {
                    if (!Data->TryGetNumberField(TEXT("surface_response_index"),Index) || !FMath::IsFinite(Index) ||
                        Index<0 || Index>MAX_int32 || Index!=FMath::FloorToDouble(Index) ||
                        !Exact(Data,TEXT("surface_sequence_exact"),View.LastSurfaceDeflectionSequence) ||
                        !Exact(Data,TEXT("surface_observation_ordinal_exact"),View.LastSurfaceObservationOrdinal) ||
                        !ExactVector(Data,TEXT("surface_incoming_exact"),View.LastSurfaceIncomingVelocity) ||
                        !ExactVector(Data,TEXT("surface_normal_exact"),View.LastSurfaceNormal) ||
                        !ExactVector(Data,TEXT("surface_velocity_exact"),View.LastSurfaceVelocity) ||
                        !Data->TryGetBoolField(TEXT("guidance_suppressed"),View.bGuidanceSuppressed))
                        return Bad(TEXT("Recovered native deflection lost its exact source response and incoming geometry."));
                    View.LastSurfaceResponseIndex=static_cast<int32>(Index);
                }
            }
            if (Data->HasField(TEXT("body_passes")))
            {
                const TArray<TSharedPtr<FJsonValue>>* Rows=nullptr;
                int64 LastOrder=-1;
                if (Version<27 || !Data->TryGetArrayField(TEXT("body_passes"),Rows) || Rows->IsEmpty() ||
                    Rows->Num()>Terms.BodyPassCapacity || !Exact(Data,TEXT("body_observation_ordinal_exact"),LastOrder))
                    return Bad(TEXT("Invalid retained body passage list."));
                for (const auto& Value:*Rows)
                {
                    const TSharedPtr<FJsonObject>* Row=nullptr; double Index=-1;
                    auto& Pass=View.BodyPasses.AddDefaulted_GetRef();
                    if (!Value || !Value->TryGetObject(Row) || !Row || !Row->IsValid() ||
                        !Exact(*Row,TEXT("ordinal"),Pass.Observation) || !Exact(*Row,TEXT("sequence"),Pass.Sequence) ||
                        !(*Row)->TryGetNumberField(TEXT("rule"),Index) || !FMath::IsFinite(Index) ||
                        Index<0 || Index>MAX_int32 || Index!=FMath::FloorToDouble(Index))
                        return Bad(TEXT("Invalid retained body passage evidence."));
                    Pass.RuleIndex=static_cast<int32>(Index);
                    FString UnitText;
                    if (!(*Row)->TryGetStringField(TEXT("unit_id"),UnitText))
                        return Bad(TEXT("Solid traversal is missing its original recipient identity."));
                    const FOGEntityId EmptyId;
                    if (UnitText!=EmptyId.ToString() &&
                        (!Entity(*Row,TEXT("unit_id"),Pass.UnitId) || !B.FindUnit(Pass.UnitId)))
                        return Bad(TEXT("Solid traversal references an unknown original recipient."));
                    if ((*Row)->HasField(TEXT("solid_geometry_base64")))
                    {
                        FString Encoded; TArray<uint8> Bytes; double Paid=0;
                        if (Version<28 || !(*Row)->TryGetStringField(TEXT("solid_geometry_base64"),Encoded) ||
                            !FBase64::Decode(Encoded,Bytes) || Bytes.IsEmpty() ||
                            !(*Row)->TryGetNumberField(TEXT("paid_capacity"),Paid) || Paid<=0 || Paid>MAX_int32 ||
                            Paid!=FMath::FloorToDouble(Paid) || !(*Row)->TryGetBoolField(TEXT("settled_body"),Pass.bSettledBody))
                            return Bad(TEXT("Invalid retained solid traversal geometry or cost."));
                        FMemoryReader Memory(Bytes,true); FObjectAndNameAsStringProxyArchive Archive(Memory,false);
                        FOGWorldSolidTraversal::StaticStruct()->SerializeItem(Archive,&Pass.SolidTraversal,nullptr);
                        if (Archive.IsError() || Memory.IsError() || !Memory.AtEnd() || !Pass.SolidTraversal.Validate())
                            return Bad(TEXT("Solid traversal geometry does not reconstruct exactly."));
                        Pass.bHasSolidTraversal=true; Pass.PaidCapacity=static_cast<int32>(Paid);
                    }
                    else if (!Pass.UnitId.IsValid()) return Bad(TEXT("Legacy body passage requires an original recipient."));
                }
                if (LastOrder!=View.BodyPasses.Last().Observation)
                    return Bad(TEXT("Body passage observation order is inconsistent."));
            }
            else if (Data->HasField(TEXT("body_observation_ordinal_exact")))
                return Bad(TEXT("A body observation requires its actual recipients."));
            if (Data->HasField(TEXT("ownership_transfers")))
            {
                const TArray<TSharedPtr<FJsonValue>>* Rows=nullptr;
                if (Version<29 || !Data->TryGetArrayField(TEXT("ownership_transfers"),Rows) || Rows->IsEmpty() ||
                    Rows->Num()>View.SurfaceDeflections || !Ability->AllowsReturnedContact())
                    return Bad(TEXT("Invalid ownership transfer history or returned contact authority."));
                for (const auto& Value:*Rows)
                {
                    const TSharedPtr<FJsonObject>* Row=nullptr; FString Definition;
                    auto& Transfer=View.OwnershipTransfers.AddDefaulted_GetRef();
                    if (!Value || !Value->TryGetObject(Row) || !Row || !Row->IsValid() ||
                        !Entity(*Row,TEXT("prior_owner"),Transfer.PriorOwner) || !Entity(*Row,TEXT("new_owner"),Transfer.NewOwner) ||
                        !B.FindUnit(Transfer.PriorOwner) || !B.FindUnit(Transfer.NewOwner) ||
                        !Entity(*Row,TEXT("field_instance"),Transfer.FieldInstance) || !Entity(*Row,TEXT("field_action"),Transfer.FieldAction) ||
                        !(*Row)->TryGetStringField(TEXT("field_definition"),Definition) ||
                        !Exact(*Row,TEXT("sequence"),Transfer.Sequence) || !Exact(*Row,TEXT("observation"),Transfer.Observation))
                        return Bad(TEXT("Ownership transfer has incomplete field and causal evidence."));
                    Transfer.FieldDefinition=FOGContentId(Definition);
                    const auto* Field=B.FindNativeFieldDefinition(Transfer.FieldDefinition);
                    if (!Field || !Field->bTransferReturnedProjectileOwnership)
                        return Bad(TEXT("Projectile ownership was not authorized by its field."));
                }
            }
            if (Data->HasField(TEXT("controlling_owner_id")))
            {
                FOGEntityId Controller;
                if (!Entity(Data,TEXT("controlling_owner_id"),Controller) || Controller!=View.GetControllingOwner())
                    return Bad(TEXT("Projectile controller differs from its ordered custody history."));
            }
            else if (!View.OwnershipTransfers.IsEmpty()) return Bad(TEXT("Transferred delivery requires its actual controller."));
            if (!View.ValidateSurfaceState(Terms,Event.Sequence+1,Error)) return false;
            if (Terms.Delivery!=EOGWorldAbilityDelivery::Projectile || Terms.ProjectileLifecycle.Lifetime!=EOGWorldProjectileLifetime::Independent ||
                !OGCheckedCombatClock::TryAdd(View.LaunchedAtMilliseconds,Terms.ProjectileLifecycle.LifetimeMilliseconds,Expires) ||
                View.ExpiresAtMilliseconds!=Expires || View.LaunchedAtMilliseconds-CastStarted<Terms.OpensAtMilliseconds ||
                View.LaunchedAtMilliseconds-CastStarted>Terms.ClosesAtMilliseconds || View.LaunchedAtMilliseconds-CastStarted>Spec->DurationMilliseconds)
                return Bad(TEXT("Recovered projectile expiry does not follow its original authored lifetime."));
            if (const auto* Cast=B.FindWorldDeliveryCast(View.CastId); Cast && Cast->StartedAt!=CastStarted)
                return Bad(TEXT("Recovered projectile changed the original accepted source start time."));
            auto* Previous=Histories.Find(View.ProjectileId);
            const bool Deflection=Event.Type==EOGCombatLogEventType::ProjectileContact && Reason==TEXT("physical_surface_deflection");
            if (Previous && (!Previous->View.HasSameLaunch(View) || Previous->CastStarted!=CastStarted || Previous->Retired || Event.Sequence<=Previous->LastSequence || At<Previous->LastWorldTime))
                return Bad(TEXT("Recovered projectile replays or contradicts an already consumed physical delivery."));
            const bool Passed=Event.Type==EOGCombatLogEventType::ProjectileContact && Reason==TEXT("accepted_body_pass");
            if (Passed)
            {
                if (View.BodyPasses.IsEmpty() || View.BodyPasses.Last().Sequence!=Event.Sequence ||
                    View.BodyPasses.Last().Observation<=LastDeflectionObservation)
                    return Bad(TEXT("Recovered body passage is out of contact order."));
                auto Prior=View; Prior.BodyPasses.Pop();
                if (Previous && (Previous->Contacted || !Same(Prior,Previous->View)))
                    return Bad(TEXT("Body passage rewrote an earlier flight."));
                LastDeflectionObservation=View.BodyPasses.Last().Observation;
            }
            else if (Deflection)
            {
                if (Previous)
                {
                    auto Exactly=View; Exactly.BodyPasses=Previous->View.BodyPasses;
                    if (!Same(Exactly,View)) return Bad(TEXT("Reflection changed body passage history."));
                    auto Prior=View;
                    if (!Prior.OwnershipTransfers.IsEmpty() && Prior.OwnershipTransfers.Last().Sequence==Event.Sequence)
                        Prior.OwnershipTransfers.Pop();
                    Exactly=Prior; Exactly.OwnershipTransfers=Previous->View.OwnershipTransfers;
                    if (!Same(Exactly,Prior)) return Bad(TEXT("Reflection rewrote its earlier ownership history."));
                }
                if (View.SurfaceDeflections<1 || View.LastSurfaceDeflectionSequence!=Event.Sequence ||
                    View.LastSurfaceObservationOrdinal<=LastDeflectionObservation ||
                    (Previous && (Previous->Contacted || Previous->View.SurfaceDeflections==MAX_int32 ||
                        View.SurfaceDeflections!=Previous->View.SurfaceDeflections+1 ||
                        View.LastSurfaceObservationOrdinal<=Previous->View.LastSurfaceObservationOrdinal ||
                        View.bGuidanceSuppressed!=(Previous->View.bGuidanceSuppressed ||
                            Terms.ProjectileSurfaceResponses[View.LastSurfaceResponseIndex].bSuppressFurtherGuidance))))
                    return Bad(TEXT("Recovered projectile repeats a surface contact or changes its authored guidance continuation."));
                if (!View.OwnershipTransfers.IsEmpty() && View.OwnershipTransfers.Last().Sequence==Event.Sequence)
                {
                    const auto& Transfer=View.OwnershipTransfers.Last();
                    if (Transfer.Observation!=View.LastSurfaceObservationOrdinal ||
                        !Terms.ProjectileSurfaceResponses[View.LastSurfaceResponseIndex].bAllowOwnershipTransfer)
                        return Bad(TEXT("Ownership transfer differs from the accepted material response."));
                    const auto* Next=B.Log.Events.FindByPredicate([&](const auto& E){return E.Sequence==Event.Sequence+1;});
                    if (!Next || Next->Type!=EOGCombatLogEventType::FieldProjectileIntercepted || Next->SourceUnitId!=Transfer.NewOwner)
                        return Bad(TEXT("Transferred custody lacks its immediate native field receipt."));
                }
                LastDeflectionObservation=View.LastSurfaceObservationOrdinal;
                PendingReturns.Add(View.ProjectileId,LastDeflectionObservation);
            }
            else if ((Previous && !Same(Previous->View,View)) || View.LastSurfaceDeflectionSequence>=Event.Sequence)
                return Bad(TEXT("A projectile lifecycle event cannot invent a new physical surface response."));
            if (!Previous)
            {
                FHistory History; History.View=View; History.CastStarted=CastStarted; Histories.Add(View.ProjectileId,MoveTemp(History));
                Previous=Histories.Find(View.ProjectileId);
            }
            if (Event.Type==EOGCombatLogEventType::ProjectileLaunched)
            {
                if (Previous->Launched || Previous->Contacted || !View.BodyPasses.IsEmpty() || View.SurfaceDeflections!=0 || View.LaunchSequence!=Event.Sequence || At!=View.LaunchedAtMilliseconds || Reason!=TEXT("physical_launch"))
                    return Bad(TEXT("Recovered projectile has a duplicate or inconsistent original physical launch."));
                int32 Declarations=0;
                for (const auto& Declaration:B.Log.Events)
                {
                    if (Declaration.Type!=EOGCombatLogEventType::ActionDeclared || Declaration.bInterrupt ||
                        Declaration.SourceUnitId!=View.SourceUnitId || Declaration.SkillId!=View.SkillId || Declaration.Sequence>=Event.Sequence) continue;
                    TSharedPtr<FJsonObject> Start; FString Id,Key; bool World=false;
                    if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Declaration.PayloadJson),Start) || !Start ||
                        !Start->TryGetStringField(TEXT("action_id"),Id) || Id!=View.CastId.ToString()) continue;
                    if (!Start->TryGetBoolField(TEXT("world_cast"),World) || !World ||
                        !Start->TryGetStringField(TEXT("accepted_native_ability_key"),Key) || Key!=View.AcceptedAbilityKey ||
                        Declaration.AcceptedSkillVersionId!=View.AcceptedVersion)
                        return Bad(TEXT("Physical projectile launch differs from its actual accepted source action."));
                    if (Start->HasField(TEXT("started_at_ms_exact")))
                    {
                        int64 Started=-1;
                        if (!Exact(Start,TEXT("started_at_ms_exact"),Started) || Started!=CastStarted || Started<0 || Started>At ||
                            At-Started<Terms.OpensAtMilliseconds || At-Started>Terms.ClosesAtMilliseconds || At-Started>Spec->DurationMilliseconds)
                            return Bad(TEXT("Recovered projectile launch was outside its accepted source timing window."));
                    }
                    ++Declarations;
                }
                if (Declarations>1 || (Declarations==0 && !Trimmed))
                    return Bad(TEXT("Physical projectile launch lacks one original accepted World declaration."));
                Previous->Launched=true;
            }
            else
            {
                if (!Previous->Launched && (!Trimmed || View.LaunchSequence>=First))
                    return Bad(TEXT("Recovered projectile consequence precedes its retained launch."));
                if (Event.Type==EOGCombatLogEventType::ProjectileContact)
                {
                    if (Previous->Contacted || At>=View.ExpiresAtMilliseconds ||
                        (!Deflection && !Passed && Reason!=TEXT("accepted_impact") && Reason!=TEXT("unpaid_impact") && Reason!=TEXT("physical_obstruction")))
                        return Bad(TEXT("Recovered projectile has repeated contact or an invalid actual impact outcome."));
                    if (Data->HasField(TEXT("contact_observation_ordinal_exact")))
                    {
                        int64 ContactOrder=-1;
                        if (!Exact(Data,TEXT("contact_observation_ordinal_exact"),ContactOrder) || ContactOrder<0 || ContactOrder==MAX_int64 ||
                            (Passed?ContactOrder!=View.BodyPasses.Last().Observation:ContactOrder<=LastDeflectionObservation))
                            return Bad(TEXT("Physical contact repeats or changes its exact observation order."));
                        LastDeflectionObservation=ContactOrder;
                    }
                    if (!Deflection && !Passed) { Previous->Contacted=true; Previous->ContactReason=Reason; }
                }
                else
                {
                    const bool Contact=Reason==TEXT("accepted_impact") || Reason==TEXT("unpaid_impact") || Reason==TEXT("physical_obstruction");
                    const bool Lifecycle=Reason==TEXT("source_action_completed") || Reason==TEXT("source_action_cancelled") ||
                        Reason==TEXT("encounter_ended") || Reason==TEXT("world_phase_exited") || Reason==TEXT("authored_lifetime_expired") ||
                        Reason==TEXT("authored_source_requirement_lost") || Reason==TEXT("physical_range_exhausted") || Reason==TEXT("field_intercepted");
                    if ((!Contact && !Lifecycle) || (Previous->Contacted && Contact && Reason!=Previous->ContactReason) ||
                        (Contact && !Previous->Contacted && (!Trimmed || View.LaunchSequence>=First)))
                        return Bad(TEXT("Recovered projectile retirement lacks its exact contact or authored lifecycle cause."));
                    if (Reason==TEXT("field_intercepted"))
                    {
                        int32 Witnesses=0;
                        for (const auto& Intercept:B.Log.Events)
                        {
                            if (Intercept.Type!=EOGCombatLogEventType::FieldProjectileIntercepted || Intercept.Sequence>=Event.Sequence) continue;
                            TSharedPtr<FJsonObject> Hit; FString Id,Skill,VersionText,Key; FOGEntityId Cast,Source; int64 Sequence=-1; double Index=-1;
                            if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Intercept.PayloadJson),Hit) || !Hit ||
                                !Hit->TryGetStringField(TEXT("projectile_id"),Id) || Id!=View.ProjectileId.ToString()) continue;
                            FOGEntityId PriorController=View.SourceUnitId;
                            for (const auto& Transfer:View.OwnershipTransfers)
                                if (Transfer.Sequence<Intercept.Sequence-1) PriorController=Transfer.NewOwner;
                            if (!Entity(Hit,TEXT("projectile_cast_id"),Cast) || Cast!=View.CastId ||
                                !Entity(Hit,TEXT("projectile_source_id"),Source) || Source!=View.SourceUnitId || Intercept.TargetUnitId!=PriorController ||
                                !Hit->TryGetStringField(TEXT("projectile_skill_id"),Skill) || FOGContentId(Skill)!=View.SkillId ||
                                !Hit->TryGetStringField(TEXT("projectile_version_id"),VersionText) || FOGContentId(VersionText)!=View.AcceptedVersion ||
                                !Hit->TryGetStringField(TEXT("projectile_ability_key"),Key) || Key!=View.AcceptedAbilityKey ||
                                !Hit->TryGetNumberField(TEXT("projectile_step_index"),Index) || Index!=View.StepIndex ||
                                !Exact(Hit,TEXT("projectile_launch_sequence_exact"),Sequence) || Sequence!=View.LaunchSequence ||
                                Intercept.Sequence<=View.LaunchSequence)
                                return Bad(TEXT("Recovered projectile interception differs from its exact original physical delivery."));
                            bool Returned=false;
                            if (Hit->HasField(TEXT("returned_by_material")) &&
                                !Hit->TryGetBoolField(TEXT("returned_by_material"),Returned))
                                return Bad(TEXT("Invalid field return disposition."));
                            if (!Returned) ++Witnesses;
                        }
                        if (Witnesses>1 || (Witnesses==0 && (!Trimmed || View.LaunchSequence>=First)))
                            return Bad(TEXT("Recovered intercepted projectile has no exact retained native field interception witness."));
                    }
                    Previous->Retired=true;
                }
            }
            Previous->View=View; Previous->LastSequence=Event.Sequence; Previous->LastWorldTime=At;
        }
        TSet<FOGEntityId> RootsWithFlight;
        for (const auto& Pair:B.WorldProjectiles)
        {
            const auto& P=Pair.Value; const auto* Cast=B.FindWorldDeliveryCast(P.CastId); int64 Expires=-1;
            if (B.State.Status!=EOGTurnBattleStatus::Running || Pair.Key!=P.ProjectileId ||
                Pair.Key!=FOGTurnBattle::WorldProjectileId(P.CastId,P.StepIndex,P.DeliveryIndex) || !Cast || !Cast->Specification.Steps.IsValidIndex(P.StepIndex) ||
                P.SourceUnitId!=Cast->Root.SourceUnitId || P.SkillId!=Cast->Root.SkillId || P.AcceptedVersion!=Cast->AcceptedVersion ||
                P.AcceptedAbilityKey!=Cast->AcceptedAbilityKey || P.AcceptedAbilityKey.IsEmpty() || !P.AcceptedVersion.IsValid() ||
                !Cast->DispatchedProjectileSteps.Contains(P.StepIndex) || Cast->CompletedSteps.Contains(P.StepIndex) ||
                P.DeliveryIndex<0 || P.DeliveryIndex>=Cast->ProjectileLaunchCounts.FindRef(P.StepIndex) ||
                !Cast->Specification.Steps[P.StepIndex].IsProjectileDeliveryIndex(P.DeliveryIndex) ||
                P.LaunchedAtMilliseconds<Cast->StartedAt || P.LaunchedAtMilliseconds>B.State.WorldElapsedMilliseconds ||
                P.ExpiresAtMilliseconds<=B.State.WorldElapsedMilliseconds || P.LaunchSequence<0 || P.LaunchSequence>=B.Log.NextSequence ||
                !P.LaunchOrigin.IsFinite() || !P.LaunchDirection.IsFinite() || !P.LaunchDirection.IsNormalized())
                return Bad(TEXT("Recovered live projectile does not own one unconsumed original launch."));
            const auto& Step=Cast->Specification.Steps[P.StepIndex]; const auto& Policy=Step.ProjectileLifecycle;
            if (!P.ValidateSurfaceState(Step,B.Log.NextSequence,Error)) return false;
            if (Version<27 && !P.BodyPasses.IsEmpty()) return Bad(TEXT("Unsupported body passage history."));
            for (const auto& Pass:P.BodyPasses)
                if ((Pass.UnitId.IsValid() && (!B.FindUnit(Pass.UnitId) || !Cast->bCostsPaid || !Cast->bHadContact ||
                    ((!Cast->ContactTargets.Contains(Pass.UnitId) || !Cast->BeforeEffectTargets.Contains(Pass.UnitId)) &&
                     !Cast->TransferredContactTargets.Contains(Pass.UnitId)))) ||
                    (!Pass.UnitId.IsValid() && (!Pass.bHasSolidTraversal || Pass.bSettledBody)))
                    return Bad(TEXT("Live body passage lost its paid root or actual recipient."));
            const int64 Elapsed=P.LaunchedAtMilliseconds-Cast->StartedAt;
            if (Step.Delivery!=EOGWorldAbilityDelivery::Projectile || Policy.Lifetime!=EOGWorldProjectileLifetime::Independent ||
                Elapsed<Step.OpensAtMilliseconds || Elapsed>Step.ClosesAtMilliseconds || Elapsed>Cast->Specification.DurationMilliseconds ||
                !OGCheckedCombatClock::TryAdd(P.LaunchedAtMilliseconds,Policy.LifetimeMilliseconds,Expires) || Expires!=P.ExpiresAtMilliseconds ||
                (B.State.ExecutionMode!=EOGCombatExecutionMode::World && Policy.OnModeExit!=EOGWorldProjectileModeExit::PauseUntilWorld))
                return Bad(TEXT("Recovered live projectile violates its accepted launch window, lifetime or phase policy."));
            if (const auto* Root=B.WorldDeliveryRoots.Find(P.CastId))
                if ((Root->bCompletedNormally?Policy.OnCastCompleted:Policy.OnCastCancelled)!=EOGWorldProjectileContinuation::Continue)
                    return Bad(TEXT("Recovered projectile survived an authored source-action retirement boundary."));
            const auto* History=Histories.Find(P.ProjectileId);
            if (History?(History->Contacted || History->Retired || !Same(History->View,P)):
                (!Trimmed || P.LaunchSequence>=First))
                return Bad(TEXT("Recovered live projectile contradicts its exact retained lifecycle journal."));
            bool Allowed=false;
            if (!B.QueryWorldProjectileSource(P,Allowed,Error)) return false;
            if (!Allowed) return Bad(TEXT("Recovered projectile no longer satisfies its authored source-maintenance requirement."));
            RootsWithFlight.Add(P.CastId);
        }
        const auto CheckDispatched=[&](const FOGTurnBattle::FWorldCast& Cast)
        {
            for (const int32 Step:Cast.DispatchedProjectileSteps)
            {
                const int32 Count=Cast.ProjectileLaunchCounts.FindRef(Step);
                bool HasFlight=false;
                int64 PreviousLaunch=-1;
                for (int32 Delivery=0;Delivery<Count;++Delivery)
                {
                    const auto Id=FOGTurnBattle::WorldProjectileId(Cast.Root.ActionId,Step,Delivery);
                    const bool Live=B.WorldProjectiles.Contains(Id); HasFlight|=Live;
                    const auto* History=Histories.Find(Id);
                    if (!Live && (History?!History->Retired:!Trimmed))
                        return Bad(TEXT("Recovered consumed delivery lacks its actual independent retirement history."));
                    if (History)
                    {
                        if (History->View.LaunchSequence<=PreviousLaunch)
                            return Bad(TEXT("Recovered deliveries differ from their source-authored launch ordering."));
                        PreviousLaunch=History->View.LaunchSequence;
                    }
                }
                const bool FullyLaunched=Count==Cast.Specification.Steps[Step].GetProjectileDeliveryCount();
                const bool CanStillLaunch=B.WorldCasts.Contains(Cast.Root.ActionId) && !FullyLaunched;
                if (Cast.CompletedSteps.Contains(Step)!=(!HasFlight && !CanStillLaunch))
                    return Bad(TEXT("Recovered delivery step contradicts its remaining original launches or flights."));
            }
            return true;
        };
        for (const auto& Pair:B.WorldCasts) if (!CheckDispatched(Pair.Value)) return false;
        for (const auto& Pair:B.WorldDeliveryRoots)
            if (!RootsWithFlight.Contains(Pair.Key) || !CheckDispatched(Pair.Value.Cast))
            { if (Error.IsEmpty()) Error=TEXT("Recovered delivery root has no pending projectile and should already be settled."); return false; }
        return true;
    }
    static bool Validate(const FOGTurnBattle& B,int32 Version,FString& Error)
    {
        const auto& S=B.State;
        auto Bad=[&](){Error=TEXT("Encounter checkpoint contains inconsistent native state."); return false;};
        if (!S.BattleId.IsValid() || S.Teams.Num()<2 || S.Units.IsEmpty() ||
            (S.Status!=EOGTurnBattleStatus::Running && S.Status!=EOGTurnBattleStatus::Completed) ||
            (S.ExecutionMode!=EOGCombatExecutionMode::Turn && S.ExecutionMode!=EOGCombatExecutionMode::World) ||
            S.WorldElapsedMilliseconds<0 || S.CurrentActionValue<0 ||
            B.Log.NextSequence<0 || B.TriggerRuntime.NextQueueSequence<0 ||
            B.NativeAbilityRevision<0 || B.bNativeAbilityRevisionFailure) return Bad();
        if (Version>=NativeCombatPhaseBoundaryVersion && S.Status==EOGTurnBattleStatus::Completed)
        {
            TSet<int32> ContendingTeams;
            for (const auto& Unit:S.Units)
            {
                if (S.KeepsTeamInContention(Unit)) ContendingTeams.Add(Unit.TeamIndex);
                if (!Unit.NativeEffects.IsEmpty())
                { Error=TEXT("A completed encounter cannot retain cleared native effects."); return false; }
            }
            if (!B.WorldCasts.IsEmpty() || !B.WorldDeliveryRoots.IsEmpty() || !B.WorldProjectiles.IsEmpty() || ContendingTeams.Num()>1)
            { Error=TEXT("Completed encounter still contains accepted casts or opposing contenders."); return false; }
        }
        if (S.ResolvedOrdinaryTurns < 0 || (!S.RulerCommandSlots.IsEmpty() &&
            S.RulerCommandSlots.Num() != UOGRulerTurnCommand::SlotCount)) return Bad();
        TSet<FOGContentId> Commands;
        for (const auto& Id : S.RulerCommandSlots)
        {
            if (Id.IsEmpty()) continue;
            if (!Id.IsValid() || Commands.Contains(Id)) return Bad();
            Commands.Add(Id);
        }
        for (const auto& Usage : S.RulerCommandUses)
            if (!Commands.Contains(Usage.Key) || Usage.Value < 0) return Bad();
        for (const auto& Cooldown : S.RulerCommandReadyAt)
            if (!Commands.Contains(Cooldown.Key) || Cooldown.Value < 0) return Bad();
        TMap<FOGEntityId,FEffectApplicationWitness> LatestApplications;
        TMap<int64,const FOGCombatLogEvent*> RetainedApplications;
        const int64 FirstRetainedSequence=B.Log.Events.IsEmpty()?B.Log.NextSequence:B.Log.Events[0].Sequence;
        if (!B.Log.ValidateOutcomePrefix(Error)) return false;
        const bool bHistoryTrimmed=B.Log.Events.IsEmpty()?B.Log.NextSequence>0:B.Log.Events[0].Sequence>0;
        if (Version>=ExactEffectClockVersion &&
            S.Units.ContainsByPredicate([](const auto& U){return !U.NativeEffects.IsEmpty();}))
            for (const auto& Entry:B.Log.Events)
            {
                if (Entry.Type!=EOGCombatLogEventType::EffectApplied) continue;
                FString InstanceText,EffectText; FGuid Instance;
                TSharedPtr<FJsonObject> Application;
                if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Entry.PayloadJson),Application) ||
                    !Application || !Application->TryGetStringField(TEXT("instance_id"),InstanceText) ||
                    !Application->TryGetStringField(TEXT("effect_id"),EffectText) ||
                    !FGuid::Parse(InstanceText,Instance) || !Instance.IsValid()) return Bad();
                FOGContentId EffectId(EffectText);
                if (!EffectId.IsValid()) return Bad();
                LatestApplications.Add(FOGEntityId(Instance),FEffectApplicationWitness{&Entry,MoveTemp(EffectId)});
                if (Version>=CrossSourceStackOwnershipVersion) RetainedApplications.Add(Entry.Sequence,&Entry);
            }
        TSet<int32> Teams; TSet<FOGEntityId> Units; TSet<FString> Occupied; TSet<FString> ResourceKeys;
        for (const auto& T:S.Teams) { if (Teams.Contains(T.TeamIndex)) return Bad(); Teams.Add(T.TeamIndex); }
        for (const auto& U:S.Units)
        {
            if (!U.UnitEntityId.IsValid() || !U.IdentityId.IsValid() || !U.SkillSet.CurrentForm.IsValid() ||
                Units.Contains(U.UnitEntityId) || !Teams.Contains(U.TeamIndex) || U.Stats.MaxHp.GetSign()<=0 ||
                !U.CurrentHp.HasValidExactEncoding() || !U.Stats.MaxHp.HasValidExactEncoding() ||
                U.CurrentHp.GetSign()<0 || FOGLargeNumber::Compare(U.CurrentHp,U.Stats.MaxHp)>0 ||
                U.NextActionValue<0 || U.DefaultActionDelay<=0 || U.EquipmentDelayReference<0 ||
                (U.EquipmentDelayReference==0 && U.EquipmentSpeedReference!=0) ||
                static_cast<uint8>(U.Presence)>static_cast<uint8>(EOGCombatPresence::Removed)) return Bad();
            Units.Add(U.UnitEntityId);
            if (S.ExecutionMode==EOGCombatExecutionMode::Turn && U.CanAct())
            {
                const FString Slot=LexToString(U.TeamIndex)+TEXT("|")+LexToString(U.OccupiedLaneIndex);
                if (U.OccupiedLaneIndex<0 || U.OccupiedLaneIndex>=FOGTurnTeamState::MaxLaneCount ||
                    (Version>=NativeCombatPhaseBoundaryVersion && !B.HasAuthoredTurnLane(U.TeamIndex,U.OccupiedLaneIndex)) ||
                    Occupied.Contains(Slot)) return Bad();
                Occupied.Add(Slot);
            }
            for (const auto& R:U.BattleResources)
            {
                const FString Key=U.UnitEntityId.ToString()+TEXT("|")+R.ResourceId.ToString();
                if (ResourceKeys.Contains(Key) || !B.ValidateNativeResource(U,R,Error)) return Bad();
                ResourceKeys.Add(Key);
            }
            if (U.NativeEffects.Num()>OGStackedEffectArithmetic::MaximumInstancesPerTarget)
                return Bad();
            TSet<FOGEntityId> EffectInstances;
            for (const auto& E:U.NativeEffects)
            {
                const auto* D=B.NativeEffectDefinitions.Find(E.EffectId);
                if (!E.InstanceId.IsValid() || EffectInstances.Contains(E.InstanceId) || !D || !E.SourceUnitId.IsValid() ||
                    !E.BarrierRemaining.HasValidExactEncoding() || E.BarrierRemaining.GetSign()<0 ||
                    !E.MagnitudePerStack.HasValidExactEncoding() || E.MagnitudePerStack.GetSign()<0 ||
                    E.Stacks<1 || E.Stacks>D->Effect.MaxStacks) return Bad();
                EffectInstances.Add(E.InstanceId);
                if (Version<ReturnedEffectAuthorityVersion && (E.ReturnedBy.IsSet() ||
                    E.StackContributions.ContainsByPredicate([](const auto& Share){return Share.ReturnedBy.IsSet();})))
                    return Bad();
                if (!HasConsistentStackOwnership(B,U,E,*D,RetainedApplications,FirstRetainedSequence))
                {
                    Error=TEXT("Encounter checkpoint effect has inconsistent ordered stack ownership.");
                    return false;
                }
                if (Version>=ExactEffectClockVersion && !HasExactEffectClock(B,U,E,*D))
                {
                    Error=TEXT("Encounter checkpoint effect has no consistent authored clock and lifetime.");
                    return false;
                }
                if (Version>=ExactEffectClockVersion && !HasExactEffectCause(B,U,E,LatestApplications,bHistoryTrimmed))
                {
                    Error=TEXT("Encounter checkpoint effect has no consistent authored application source.");
                    return false;
                }
                const bool Layer=D->Mechanic==EOGNativeEffectMechanic::Barrier ||
                    D->Mechanic==EOGNativeEffectMechanic::OverflowHp || D->Mechanic==EOGNativeEffectMechanic::OverhealBarrier;
                if (!Layer && !E.BarrierRemaining.IsZero()) return Bad();
                if (D->Mechanic==EOGNativeEffectMechanic::ClockIsolation && !E.MagnitudePerStack.IsZero()) return Bad();
                if (Layer)
                {
                    FOGLargeNumber ExactCapacity;
                    if (!FOGLargeNumber::TryMultiplyByInt64Exact(E.MagnitudePerStack,E.Stacks,ExactCapacity)) return Bad();
                    // Previously serialized layers may have been rounded upwards.
                    // Preserve their committed balance rather than silently deleting it.
                    const auto Legacy=FOGLargeNumber::Multiply(E.MagnitudePerStack,FOGLargeNumber::FromInt64(E.Stacks));
                    const auto& Limit=FOGLargeNumber::Compare(ExactCapacity,Legacy)>=0?ExactCapacity:Legacy;
                    if (FOGLargeNumber::Compare(E.BarrierRemaining,Limit)>0) return Bad();
                }
                if ((D->Mechanic==EOGNativeEffectMechanic::OverflowHp || D->Mechanic==EOGNativeEffectMechanic::OverhealBarrier) &&
                    (!U.IsAlive() || ((S.ExecutionMode==EOGCombatExecutionMode::Turn || D->bUseOwnerActionClockInWorld) &&
                        E.RemainingActions<=0) ||
                        (S.ExecutionMode==EOGCombatExecutionMode::World && !D->bUseOwnerActionClockInWorld &&
                            E.ExpiresAtWorldMilliseconds<S.WorldElapsedMilliseconds)))
                    return Bad();
            }
        }
        if (ResourceKeys.Num()!=B.NativeResourceSpecifications.Num()) return Bad();
        for (const auto& Pair:B.NativeOwnerActions)
            if (!Units.Contains(Pair.Key) || Pair.Value<0 ||
                (Version>=NativeCombatPhaseBoundaryVersion && Pair.Value>B.NativeOwnerActionEpochs.FindRef(Pair.Key)))
            { Error=TEXT("Encounter checkpoint has a completed action without an admitted owner epoch."); return false; }
        for (const auto& Pair:B.NativeOwnerActionEpochs)
            if (!Units.Contains(Pair.Key) || Pair.Value<0) return Bad();
        for (const auto& Pair:B.NativeCooldownClocks)
            if (Version<25 || !B.ValidateNativeCooldownClock(Pair.Key,Pair.Value,Error)) return false;
        for (const auto& Pair:B.NativeAbilityReadyActions)
            if (Pair.Value<0 || (Version>=NativeCombatPhaseBoundaryVersion && !HasAdmittedCooldownOwner(B,Pair.Key,Pair.Value,false)))
            { Error=TEXT("Encounter checkpoint own-action cooldown has no admitted owner, skill or deadline."); return false; }
        for (const auto& Pair:B.WorldAbilityReadyAt)
            if (Pair.Value<0 || (Version>=NativeCombatPhaseBoundaryVersion && !HasAdmittedCooldownOwner(B,Pair.Key,Pair.Value,true)))
            { Error=TEXT("Encounter checkpoint World cooldown has no admitted owner, skill or deadline."); return false; }
        TSet<FOGEntityId> Formed;
        for (const auto& Team:S.Teams)
        {
            if (Team.GetRosterSize()>FOGTurnTeamState::MaxRosterSize || Team.Lanes.Num()>FOGTurnTeamState::MaxLaneCount) return Bad();
            if (Team.LeaderUnitId.IsValid() && !Team.Lanes.ContainsByPredicate(
                [&](const auto& Lane) { return Lane.OrderedUnitIds.Contains(Team.LeaderUnitId); })) return Bad();
            TSet<int32> Lanes;
            for (const auto& Lane:Team.Lanes)
            {
                if (Lane.LaneIndex<0 || Lane.LaneIndex>=FOGTurnTeamState::MaxLaneCount || Lanes.Contains(Lane.LaneIndex) ||
                    Lane.OrderedUnitIds.IsEmpty() || Lane.OrderedUnitIds.Num()>FOGTurnTeamState::MaxLaneSize) return Bad();
                Lanes.Add(Lane.LaneIndex);
                for (const auto& Id:Lane.OrderedUnitIds)
                {
                    const auto* Unit=B.FindUnit(Id);
                    if (!Unit || Unit->TeamIndex!=Team.TeamIndex || Formed.Contains(Id)) return Bad();
                    Formed.Add(Id);
                }
            }
        }
        if (S.ExecutionMode==EOGCombatExecutionMode::Turn && Formed.Num()!=S.Units.Num()) return Bad();
        const bool bExactPassiveBindings=Version>=ExactPassiveBindingVersion;
        TMap<FString,const FOGCombatTriggerBinding*> QueueBindings;
        if (bExactPassiveBindings) for (const auto& Binding:B.TriggerRuntime.Bindings)
        {
            const auto Key=FOGTurnBattle::NativePassiveKey(Binding.OwnerUnitId,Binding.Trigger.TriggerId);
            // Old generic bindings are separate; an ambiguous native owner/
            // trigger key, however, cannot produce its one authored binding.
            if (auto* Existing=QueueBindings.Find(Key)) *Existing=nullptr;
            else QueueBindings.Add(Key,&Binding);
        }
        const auto ReadKitTick=[&](const FOGCombatUnitState& Owner,const FOGResolvedSkillSet& Skills,
            const FString& Json,int64& Tick)
        {
            TSharedPtr<FJsonObject> Data; FString Schema,Entity,Identity,VersionText,Exact;
            return !Json.IsEmpty() && Skills.CurrentForm.IsValid() && !Skills.HasDuplicateSkills() &&
                FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json),Data) && Data &&
                Data->TryGetStringField(TEXT("schema"),Schema) && Schema==TEXT("noworld.effective_kit.v1") &&
                Data->TryGetStringField(TEXT("entity_id"),Entity) && Entity==Owner.UnitEntityId.ToString() &&
                Data->TryGetStringField(TEXT("identity_id"),Identity) && Identity==Owner.IdentityId.ToString() &&
                Data->TryGetStringField(TEXT("version_id"),VersionText) && VersionText==Skills.CurrentForm.ToString() &&
                Data->TryGetStringField(TEXT("world_tick_exact"),Exact) && LexTryParseString(Tick,*Exact) && Tick>=0 && Exact==LexToString(Tick);
        };
        TSet<FOGEntityId> VersionReceipts;
        for (const auto& Pair:B.NativeKitAdmissionHistory)
        {
            const auto* Owner=B.FindUnit(Pair.Key); int64 CurrentTick=-1,PreviousTick=-1;
            int64 PriorChangeSequence=-1,PriorChangeRevision=-1;
            if (!Owner || Pair.Value.IsEmpty() || !ReadKitTick(*Owner,Owner->SkillSet,Owner->EffectiveKitAuthorityJson,CurrentTick))
            { Error=TEXT("Retained earned-kit history has no exact current owner/version proof."); return false; }
            for (int32 Index=0;Index<Pair.Value.Num();++Index)
            {
                const auto& Snapshot=Pair.Value[Index];
                const auto& Next=Pair.Value.IsValidIndex(Index+1)?Pair.Value[Index+1].Skills:Owner->SkillSet;
                int64 Tick=-1;
                if (!ReadKitTick(*Owner,Snapshot.Skills,Snapshot.AuthorityJson,Tick) || Tick<PreviousTick || Tick>CurrentTick)
                { Error=TEXT("Retained earned-kit admissions contradict their original source chronology."); return false; }
                if (Snapshot.Skills.CurrentForm!=Next.CurrentForm)
                {
                    if (Version<ContinuingVersionHistoryVersion || !Snapshot.VersionRuleId.IsValid() ||
                        !Snapshot.TransitionLifeId.IsValid() || Snapshot.TransitionSequence<0 ||
                        Snapshot.TransitionSequence<PriorChangeSequence || Snapshot.TransitionSequence>B.Log.GetNextSequence() ||
                        Snapshot.TransitionRevision<=PriorChangeRevision || Snapshot.TransitionRevision>B.NativeAbilityRevision ||
                        !Snapshot.TransitionId.IsValid() || !Snapshot.CombatReceiptId.IsValid() || !Snapshot.PriorCombatReceiptId.IsValid() ||
                        Snapshot.TransitionId==Snapshot.CombatReceiptId || Snapshot.TransitionId==Snapshot.PriorCombatReceiptId ||
                        Snapshot.CombatReceiptId==Snapshot.PriorCombatReceiptId ||
                        VersionReceipts.Contains(Snapshot.TransitionId) || VersionReceipts.Contains(Snapshot.CombatReceiptId))
                    { Error=TEXT("A retained change of Version needs its own acquired transition and preceding combat receipt."); return false; }
                    VersionReceipts.Add(Snapshot.TransitionId); VersionReceipts.Add(Snapshot.CombatReceiptId);
                    PriorChangeSequence=Snapshot.TransitionSequence; PriorChangeRevision=Snapshot.TransitionRevision;
                }
                else if (!Snapshot.VersionRuleId.IsEmpty() || Snapshot.TransitionId.IsValid() ||
                    Snapshot.TransitionLifeId.IsValid() || Snapshot.TransitionSequence!=-1 || Snapshot.TransitionRevision!=-1 ||
                    Snapshot.CombatReceiptId.IsValid() || Snapshot.PriorCombatReceiptId.IsValid())
                { Error=TEXT("An ordinary earned kit cannot claim a permanent change of Version."); return false; }
                PreviousTick=Tick;
            }
        }
        TSet<FString> PassiveActionOwners;
        for (const auto& Pair:B.NativePassiveRules)
        {
            const auto& P=Pair.Value;
            const auto* Owner=B.FindUnit(P.OwnerUnitId);
            const auto* Binding=QueueBindings.FindRef(Pair.Key);
            bool Owned=Owner && Owner->SkillSet.PassiveSkills.Contains(P.PassiveSkillId);
            if (!Owned && Owner)
                if (const auto* History=B.NativeKitAdmissionHistory.Find(Owner->UnitEntityId))
                    Owned=History->ContainsByPredicate([&](const auto& Prior){return Prior.Skills.PassiveSkills.Contains(P.PassiveSkillId);});
            if (!Owner || !Owned) return Bad();
            if (bExactPassiveBindings &&
                (Pair.Key!=FOGTurnBattle::NativePassiveKey(P.OwnerUnitId,P.Rule.Trigger.TriggerId) || !Binding ||
                 Binding->bAllowReactionOrigin!=P.Rule.bAllowReactionOrigin ||
                 !FOGTriggerDefinition::StaticStruct()->CompareScriptStruct(&Binding->Trigger,&P.Rule.Trigger,0)))
            {
                Error=TEXT("Encounter checkpoint passive rule differs from its owned trigger binding.");
                return false;
            }
            for (const auto& Action:P.Rule.Trigger.ActionIds)
            {
                if (!B.HasAdmittedReactionExecutor(*Owner,P.Rule,Action))
                {
                    // A retired passive's budget and binding still belong
                    // to the original form. Never use historical permission
                    // to repair an invalid *current* reaction executor.
                    if (Version<ContinuingVersionHistoryVersion || Owner->SkillSet.PassiveSkills.Contains(P.PassiveSkillId)) return Bad();
                    const auto* History=B.NativeKitAdmissionHistory.Find(P.OwnerUnitId);
                    if (!History || !History->ContainsByPredicate([&](const auto& Prior)
                    {
                        if (!Prior.Skills.PassiveSkills.Contains(P.PassiveSkillId) ||
                            Prior.Skills.CurrentForm==Owner->SkillSet.CurrentForm) return false;
                        auto Historical=*Owner; Historical.SkillSet=Prior.Skills;
                        Historical.EffectiveKitAuthorityJson=Prior.AuthorityJson;
                        return B.HasAdmittedReactionExecutor(Historical,P.Rule,Action);
                    })) return Bad();
                }
                if (bExactPassiveBindings)
                    PassiveActionOwners.Add(FOGTurnBattle::NativePassiveKey(P.OwnerUnitId,Action));
            }
        }
        if (Version>=NativeCombatPhaseBoundaryVersion)
            for (const auto& Used:B.NativeOwnerActivationCounts)
            {
                const auto* Rule=B.NativePassiveRules.Find(Used.Key);
                // Old epochs can remain as history until the next real trigger.
                // Per-owner limit zero is unlimited and never increments this counter.
                if (!Rule || Used.Value.Epoch<0 || Used.Value.Epoch>B.NativeOwnerActionEpochs.FindRef(Rule->OwnerUnitId) ||
                    Used.Value.Count<0 || Used.Value.Count>Rule->Rule.MaximumActivationsPerOwnerAction)
                { Error=TEXT("Encounter checkpoint passive budget has no lawful owner epoch or authored limit."); return false; }
            }
        if (bExactPassiveBindings)
        {
            if (PassiveActionOwners.Num()!=B.NativePassiveActionOwners.Num()) return Bad();
            for (const auto& Key:PassiveActionOwners)
                if (!B.NativePassiveActionOwners.Contains(Key)) return Bad();
        }
        for (const auto& Pair:B.NativeAbilities)
        {
            if (!Pair.Value.Validate(Error)) return false;
            if (Version<ReturnedEffectAuthorityVersion && Pair.Value.bAllowReturnedRecipientEffects) return Bad();
            for (const auto& Packet:Pair.Value.Packets)
            {
                if (!Packet.DamageConversionSourceEffectId.IsEmpty() && !B.NativeEffectDefinitions.Contains(Packet.DamageConversionSourceEffectId))
                { Error=TEXT("Encounter checkpoint packet lacks its damage conversion definition."); return false; }
                for (const auto& Scale:Packet.Scaling)
                    if (Scale.IsEffectStackScale() && !B.NativeEffectDefinitions.Contains(Scale.EffectStackTypeId))
                    { Error=TEXT("Encounter checkpoint packet lacks its exact stack scaling effect definition."); return false; }
            }
            for (const auto& Condition:Pair.Value.SourceEffectReadiness)
                if (!B.NativeEffectDefinitions.Contains(Condition.EffectId))
                { Error=TEXT("Encounter checkpoint ability is missing an admitted effect readiness definition."); return false; }
            TArray<FOGContentId> MechanicalEffects; Pair.Value.CollectMechanicalEffectReferences(MechanicalEffects);
            for (const auto& Id:MechanicalEffects) if (!B.NativeEffectDefinitions.Contains(Id))
            { Error=TEXT("Recovered mechanical composition lost an admitted effect definition."); return false; }
            TArray<FOGContentId> Fields; Pair.Value.CollectFieldReferences(Fields);
            for (const auto& Id:Fields) if (!B.NativeFieldDefinitions.Contains(Id))
            { Error=TEXT("Recovered ability lost its exact admitted native field definition."); return false; }
            if (Pair.Value.RequiresMechanicalCapabilities() && !B.SourceCapabilities)
            { Error=TEXT("Encounter recovery requires installed canonical constitution authority."); return false; }
            if (Pair.Value.RequiresSpatialWitnesses() && !B.SpatialConditions)
            { Error=TEXT("Encounter recovery requires the actual native spatial condition authority."); return false; }
            if (!B.CanonicalOperations && Pair.Value.Effects.ContainsByPredicate([](const auto& Op){return Op.Operation==EOGNativeEffectOperation::CanonicalOperation;}))
            { Error=TEXT("Encounter recovery requires installed canonical operation authority."); return false; }
            for (const auto& Unit:S.Units)
                if (Pair.Value.MatchesSource(Unit.IdentityId,Unit.SkillSet.CurrentForm) &&
                    !FOGNativeCombatMechanisms::FindForSkill(Unit,Pair.Value.SkillId) && B.CanAdmitNativeAbility(Unit,Pair.Value.SkillId) &&
                    !B.ValidateNativeReactionInputDefinitions(Unit,Pair.Value,Error)) return false;
        }
        for (const auto& Pair:B.NativeAbilityAssetPaths)
            if (!B.NativeAbilities.Contains(Pair.Key) || !FSoftObjectPath(Pair.Value).IsValid() ||
                !Pair.Value.StartsWith(TEXT("/Game/"))) return Bad();
        for (const auto& Pair:B.NativeEffectDefinitions)
        {
            if (!Pair.Value.Validate(Error)) return false;
            TArray<FOGContentId> RequiredEffects; Pair.Value.CollectMechanicalEffectReferences(RequiredEffects);
            for (const auto& Id:RequiredEffects) if (!B.NativeEffectDefinitions.Contains(Id))
            { Error=TEXT("Recovered native effect lost its exact mechanical condition authority."); return false; }
            if (Pair.Value.RequiresMechanicalCapabilities() && !B.SourceCapabilities)
            { Error=TEXT("Recovered native rule requires canonical capability authority."); return false; }
            if (Pair.Value.RequiresSpatialWitnesses() && !B.SpatialConditions)
            { Error=TEXT("Recovered native rule requires actual native spatial authority."); return false; }
            TArray<FOGContentId> ObservedFields; Pair.Value.CollectFieldReferences(ObservedFields);
            for (const auto& Id:ObservedFields) if (!B.NativeFieldDefinitions.Contains(Id))
            { Error=TEXT("Recovered native rule lost an observed field definition."); return false; }
        }
        for (const auto& Pair:B.NativeRuleBudgets)
        {
            const auto& Used=Pair.Value;
            if (!Used.Terms.Validate(Error) || !Used.Terms.BudgetId.IsValid() || !Used.SourceId.IsValid() ||
                !B.FindUnit(Used.RecipientId) || !Used.InstanceId.IsValid() || !Used.EffectId.IsValid() || Used.RuleIndex<0 ||
                Used.Epoch<0 || Used.EncounterUses<=0 || Used.EpochUses<0 || Used.EpochUses>Used.EncounterUses ||
                Pair.Key!=B.NativeRuleBudgetKey(Used) ||
                (Used.Terms.MaximumUsesPerEncounter>0 && Used.EncounterUses>Used.Terms.MaximumUsesPerEncounter) ||
                (Used.Terms.MaximumUsesPerOwnerAction>0 &&
                    (!B.FindUnit(Used.ClockUnitId) || Used.Epoch>B.NativeOwnerActionEpochs.FindRef(Used.ClockUnitId) ||
                     Used.EpochUses>Used.Terms.MaximumUsesPerOwnerAction)) ||
                (Used.Terms.MaximumUsesPerOwnerAction==0 && (Used.ClockUnitId.IsValid() || Used.Epoch!=0 || Used.EpochUses!=0)))
            { if (Error.IsEmpty()) Error=TEXT("Recovered rule budget differs from its authored allowance or real owner clock."); return false; }
        }
        if (!ValidateFields(B,Error)) return false;
        TMap<FOGContentId,TArray<const FOGWorldAbilitySpecification*>> WorldStagingBySkill;
        for (const auto& Pair:B.WorldAbilities)
        {
            if (!Pair.Value.Validate(Error)) return false;
            if (!Pair.Value.AcceptsDefinitionId(Pair.Key))
            { Error=TEXT("Encounter checkpoint World staging does not match an authored definition key."); return false; }
            auto& Peers=WorldStagingBySkill.FindOrAdd(Pair.Value.SkillId);
            for (const auto* Previous:Peers)
                if (Previous->OverlapsSourceScope(Pair.Value))
                { Error=TEXT("Encounter checkpoint has ambiguous source scopes for one World skill."); return false; }
            Peers.Add(&Pair.Value);
        }
        TSet<FOGEntityId> Casters;
        const auto ValidateCast=[&](const FOGEntityId& CastId,const FOGTurnBattle::FWorldCast& C,bool Retained)
        {
            const auto* Owner=B.FindUnit(C.Root.SourceUnitId);
            if (!CastId.IsValid() || CastId!=C.Root.ActionId || !Owner ||
                (!Retained && (S.ExecutionMode!=EOGCombatExecutionMode::World || Casters.Contains(Owner->UnitEntityId))) ||
                C.Root.SkillId!=C.Specification.SkillId || C.StartedAt<0 || C.StartedAt>S.WorldElapsedMilliseconds ||
                C.Specification.DurationMilliseconds>MAX_int64-C.StartedAt || !C.Specification.Validate(Error)) return Bad();
            auto StagingOwner=*Owner;
            if (!C.AcceptedAbilityKey.IsEmpty()) StagingOwner.SkillSet.CurrentForm=C.AcceptedVersion;
            if (!C.Specification.Matches(StagingOwner)) return Bad();
            const auto* Staging=B.FindWorldAbility(StagingOwner,C.Root.SkillId);
            const auto* Ability=C.AcceptedAbilityKey.IsEmpty()?B.FindNativeAbility(*Owner,C.Root.SkillId):
                B.FindAcceptedWorldCastAbility(C,*Owner);
            if (!Staging || !Ability ||
                !FOGWorldAbilitySpecification::StaticStruct()->CompareScriptStruct(Staging,&C.Specification,0) ||
                !Staging->ValidatePackets(*Ability,Error))
            {
                if (Error.IsEmpty()) Error=TEXT("Encounter checkpoint cast differs from its admitted World staging and packet authority.");
                return false;
            }
            TArray<FOGEntityId> GuidanceTargets;
            if (!Staging->ReadGuidanceTargets(C.Root.TargetUnitIds,GuidanceTargets,Error)) return false;
            if (Version>=NativeCombatPhaseBoundaryVersion)
                for (const auto& Used:C.Activations)
                {
                    const auto* Rule=B.NativePassiveRules.Find(Used.Key);
                    if (!Rule || Used.Value<=0 || Used.Value>Rule->Rule.MaximumActivationsPerRoot)
                    { Error=TEXT("Encounter checkpoint cast carries an invalid authored passive activation budget."); return false; }
                }
            if (Version>=ExactWorldCastContactVersion)
            {
                int32 RetainedStart=INDEX_NONE;
                for (int32 Index=B.Log.Events.Num()-1;Index>=0;--Index)
                {
                    const auto& E=B.Log.Events[Index];
                    if (E.Type!=EOGCombatLogEventType::ActionDeclared || E.bInterrupt ||
                        E.SourceUnitId!=C.Root.SourceUnitId || E.SkillId!=C.Root.SkillId) continue;
                    TSharedPtr<FJsonObject> Payload;
                    bool bWorldCast=false;
                    if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(E.PayloadJson),Payload) || !Payload ||
                        !Payload->TryGetBoolField(TEXT("world_cast"),bWorldCast) || !bWorldCast) continue;
                    FString DeclaredAction;
                    if (Payload->TryGetStringField(TEXT("action_id"),DeclaredAction) && DeclaredAction!=C.Root.ActionId.ToString()) continue;
                    RetainedStart=Index;
                    FString AcceptedAbilityKey;
                    if ((Payload->HasField(TEXT("accepted_native_ability_key")) || !C.AcceptedAbilityKey.IsEmpty()) &&
                        (!Payload->TryGetStringField(TEXT("accepted_native_ability_key"),AcceptedAbilityKey) ||
                         AcceptedAbilityKey.IsEmpty() || AcceptedAbilityKey!=C.AcceptedAbilityKey))
                    { Error=TEXT("Held World cast differs from its accepted native ability definition."); return false; }
                    if (E.AcceptedSkillVersionId!=C.AcceptedVersion)
                    { Error=TEXT("Held World cast differs from its accepted source Version."); return false; }
                    if (!GuidanceTargets.IsEmpty() || Payload->HasField(TEXT("guided_target_ids")))
                    {
                        const TArray<TSharedPtr<FJsonValue>>* OriginalTargets=nullptr;
                        if (!Payload->TryGetArrayField(TEXT("guided_target_ids"),OriginalTargets) ||
                            !OriginalTargets || OriginalTargets->Num()!=GuidanceTargets.Num())
                            return Bad(TEXT("Recovered World guidance differs from the accepted target receipt."));
                        for (int32 TargetIndex=0;TargetIndex<GuidanceTargets.Num();++TargetIndex)
                        {
                            const auto& Original=(*OriginalTargets)[TargetIndex]; FString Target;
                            if (!Original || !Original->TryGetString(Target) || Target!=GuidanceTargets[TargetIndex].ToString())
                                return Bad(TEXT("Recovered World guidance differs from the accepted target receipt."));
                        }
                    }
                    if (Payload->HasField(TEXT("started_at_ms_exact")))
                    {
                        FString Started; int64 Value=-1;
                        if (!Payload->TryGetStringField(TEXT("started_at_ms_exact"),Started) ||
                            !LexTryParseString(Value,*Started) || Started!=LexToString(Value) || Value!=C.StartedAt)
                        { Error=TEXT("Recovered World source changed its original accepted start time."); return false; }
                    }
                    if (Payload->HasField(TEXT("seed_sequence_exact")) || Payload->HasField(TEXT("action_id")))
                    {
                        FString ActionText,SequenceText; int64 SeedSequence=-1;
                        if (!Payload->TryGetStringField(TEXT("action_id"),ActionText) || ActionText!=C.Root.ActionId.ToString() ||
                            !Payload->TryGetStringField(TEXT("seed_sequence_exact"),SequenceText) ||
                            !LexTryParseString(SeedSequence,*SequenceText) || SequenceText!=LexToString(SeedSequence) ||
                            SeedSequence<0 || SeedSequence>E.Sequence ||
                            C.Seed!=FOGTurnBattle::BuildWorldCastSeed(S.BattleId,C.Root.SourceUnitId,C.Root.SkillId,SeedSequence))
                        { Error=TEXT("Encounter checkpoint cast contradicts its accepted deterministic seed."); return false; }
                    }
                    break;
                }
                if (Version>=NativeProjectileVersion && RetainedStart==INDEX_NONE && !bHistoryTrimmed)
                { Error=TEXT("Recovered delivery has no original accepted World action declaration."); return false; }
                // Acceptance installs a cooldown for this exact source/skill,
                // even at zero. An authored interrupt can rearm that skill
                // after the initial cooldown matures, even while held.
                const FString CooldownKey=C.Root.SourceUnitId.ToString()+TEXT("|")+C.Root.SkillId.ToString();
                const int64* ReadyAt=B.WorldAbilityReadyAt.Find(CooldownKey);
                int64 ExpectedReadyAt=0;
                if (!Retained && (!ReadyAt || !OGCheckedCombatClock::TryAdd(C.StartedAt,C.Specification.CooldownMilliseconds,ExpectedReadyAt)))
                { Error=TEXT("Encounter checkpoint cast has no valid accepted World cooldown."); return false; }
                if (!Retained && *ReadyAt!=ExpectedReadyAt)
                {
                    bool bRearmedByReaction=false;
                    if (*ReadyAt>ExpectedReadyAt)
                    {
                        const int64 RearmedAt=*ReadyAt-C.Specification.CooldownMilliseconds;
                        if (RearmedAt>=ExpectedReadyAt && RearmedAt<=S.WorldElapsedMilliseconds)
                        {
                            bRearmedByReaction=bHistoryTrimmed && RetainedStart==INDEX_NONE;
                            for (int32 Index=B.Log.Events.Num()-1;Index>RetainedStart;--Index)
                            {
                                const auto& E=B.Log.Events[Index];
                                if (E.SourceUnitId!=C.Root.SourceUnitId || E.SkillId!=C.Root.SkillId) continue;
                                if (E.Type==EOGCombatLogEventType::ActionResolved && E.bInterrupt)
                                { bRearmedByReaction=true; break; }
                            }
                        }
                    }
                    if (!bRearmedByReaction)
                    { Error=TEXT("Encounter checkpoint cast contradicts its accepted World cooldown."); return false; }
                }
                // The live executor creates these claims together: start-timed
                // costs settle at acceptance; first-contact costs, joined target
                // evidence, and a completed step settle on the first real impact.
                const bool ExpectedPaid=C.Specification.CostTiming==EOGWorldAbilityCostTiming::AcceptedStart || C.bHadContact;
                if (C.Root.InterruptPriority!=0 || C.bCostsPaid!=ExpectedPaid ||
                    C.bHadContact!=(!C.ContactTargets.IsEmpty() || !C.TransferredContactTargets.IsEmpty()) ||
                    (C.bHadContact && C.CompletedSteps.IsEmpty() && C.DispatchedProjectileSteps.IsEmpty()) ||
                    C.BeforeEffectTargets.Num()!=C.ContactTargets.Num())
                { Error=TEXT("Encounter checkpoint cast contradicts its committed cost and contact history."); return false; }
                // Historical participants may now be defeated, but the
                // original target identity, allegiance and lock do not change.
                const bool bSelf=Ability->Targets==EOGNativeAbilityTargets::Self;
                const bool bSingle=bSelf || Ability->Targets==EOGNativeAbilityTargets::SingleAlly ||
                    Ability->Targets==EOGNativeAbilityTargets::SingleEnemy;
                if ((bSelf && C.Root.TargetUnitIds.Num()!=1) || (bSingle && C.Root.TargetUnitIds.Num()>1))
                { Error=TEXT("Encounter checkpoint cast contradicts its declared target shape."); return false; }
                TSet<FOGEntityId> Declared;
                for (const auto& Id:C.Root.TargetUnitIds)
                {
                    const auto* Participant=B.FindUnit(Id);
                    if (!Participant || Declared.Contains(Id) || !B.MatchesNativeAbilityTargetIdentity(*Owner,*Participant,*Ability))
                    { Error=TEXT("Encounter checkpoint cast has an invalid declared participant."); return false; }
                    Declared.Add(Id);
                }
                TSet<FOGEntityId> Transferred;
                for (const auto& Target:C.TransferredContactTargets)
                {
                    if (!B.FindUnit(Target) || Transferred.Contains(Target) || C.DispatchedProjectileSteps.IsEmpty() ||
                        !Ability->AllowsReturnedContact())
                    { Error=TEXT("Recovered transferred contacts lack their accepted root authority."); return false; }
                    Transferred.Add(Target);
                }
                TSet<FOGEntityId> Contacted;
                for (const auto& Target:C.ContactTargets)
                {
                    const auto* Participant=B.FindUnit(Target);
                    if (!Participant || !B.MatchesNativeAbilityTargetIdentity(*Owner,*Participant,*Ability) ||
                        (bSingle && !C.Root.TargetUnitIds.IsEmpty() && Target!=C.Root.TargetUnitIds[0]) ||
                        Contacted.Contains(Target) || !C.BeforeEffectTargets.Contains(Target))
                    { Error=TEXT("Encounter checkpoint cast has an inconsistent contacted participant."); return false; }
                    Contacted.Add(Target);
                }
            }
            if (!Retained) Casters.Add(Owner->UnitEntityId);
            for (int32 Step:C.CompletedSteps)
                if (!C.Specification.Steps.IsValidIndex(Step) ||
                    (Version>=ExactWorldCastContactVersion &&
                     C.Specification.Steps[Step].OpensAtMilliseconds>S.WorldElapsedMilliseconds-C.StartedAt))
                { Error=TEXT("Encounter checkpoint cast completed a step before its accepted opening."); return false; }
            if (C.ProjectileLaunchCounts.Num()!=C.DispatchedProjectileSteps.Num())
            { Error=TEXT("Recovered delivery counts differ from the actual dispatched source steps."); return false; }
            for (const auto& Count:C.ProjectileLaunchCounts)
                if (!C.DispatchedProjectileSteps.Contains(Count.Key) || Count.Value<1 ||
                    !C.Specification.Steps.IsValidIndex(Count.Key) || Count.Value>C.Specification.Steps[Count.Key].GetProjectileDeliveryCount())
                { Error=TEXT("Recovered delivery launch count exceeds or contradicts the actual source contract."); return false; }
            for (const int32 Step:C.DispatchedProjectileSteps)
                if (!C.Specification.Steps.IsValidIndex(Step) ||
                    C.Specification.Steps[Step].Delivery!=EOGWorldAbilityDelivery::Projectile ||
                    C.Specification.Steps[Step].ProjectileLifecycle.Lifetime!=EOGWorldProjectileLifetime::Independent ||
                    C.Specification.Steps[Step].OpensAtMilliseconds>S.WorldElapsedMilliseconds-C.StartedAt)
                { Error=TEXT("Recovered source dispatched a nonexistent or unopened independent projectile step."); return false; }
            for (const int32 Step:C.CompletedSteps)
                if (C.Specification.Steps[Step].ProjectileLifecycle.Lifetime==EOGWorldProjectileLifetime::Independent &&
                    !C.DispatchedProjectileSteps.Contains(Step))
                { Error=TEXT("An independent delivery cannot complete without its original consumed launch."); return false; }
            return true;
        };
        for (const auto& Pair:B.WorldCasts) if (!ValidateCast(Pair.Key,Pair.Value,false)) return false;
        for (const auto& Pair:B.WorldDeliveryRoots)
        {
            const auto& Root=Pair.Value; const auto& C=Root.Cast;
            if (!ValidateCast(Pair.Key,C,true)) return false;
            if (B.WorldCasts.Contains(Pair.Key) || C.DispatchedProjectileSteps.IsEmpty() ||
                (Root.bCompletedNormally && (C.StartedAt+C.Specification.DurationMilliseconds>S.WorldElapsedMilliseconds || !B.WorldCastDispatchComplete(C))) ||
                Root.bAfterEffectsSettled!=(!Root.bCompletedNormally || C.Specification.IndependentDeliverySettlement==EOGWorldDeliverySettlement::SourceActionEnd))
            { Error=TEXT("Recovered projectile source contradicts its actual action-end and deferred settlement contract."); return false; }
            int32 Terminals=0;
            for (const auto& Event:B.Log.Events)
            {
                if (Event.Type!=EOGCombatLogEventType::ActionResolved || Event.bInterrupt ||
                    Event.SourceUnitId!=C.Root.SourceUnitId || Event.SkillId!=C.Root.SkillId) continue;
                TSharedPtr<FJsonObject> Terminal; FString Id; bool Completed=false,Cancelled=false;
                if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Event.PayloadJson),Terminal) || !Terminal ||
                    !Terminal->TryGetStringField(TEXT("world_terminal_cast_id"),Id) || Id!=Pair.Key.ToString()) continue;
                Terminal->TryGetBoolField(TEXT("world_action_complete"),Completed);
                Terminal->TryGetBoolField(TEXT("world_cast_cancelled"),Cancelled);
                if (Completed==Cancelled || Completed!=Root.bCompletedNormally ||
                    (Completed && Event.AcceptedSkillVersionId!=C.AcceptedVersion))
                { Error=TEXT("Recovered delivery source contradicts its actual normal completion or cancellation."); return false; }
                for (const auto& Flight:B.WorldProjectiles)
                    if (Flight.Value.CastId==Pair.Key && Event.Sequence<=Flight.Value.LaunchSequence)
                    { Error=TEXT("Recovered projectile was launched after its source action ended."); return false; }
                ++Terminals;
            }
            if (Terminals>1 || (Terminals==0 && !bHistoryTrimmed))
            { Error=TEXT("Recovered delivery root lacks its single original source-action terminal witness."); return false; }
        }
        if (!ValidateProjectiles(B,Version,Error)) return false;
        for (const auto& Row:B.Log.EarlierOutcomes)
            if (!Units.Contains(Row.Source) || !Units.Contains(Row.Target)) return Bad();
        for (const auto& Entry:B.Log.Contributions)
            if (!Entry.Key.IsValid() || !Entry.Value.DirectDamage.HasValidExactEncoding() ||
                !Entry.Value.PeriodicDamage.HasValidExactEncoding() || !Entry.Value.Healing.HasValidExactEncoding() ||
                Entry.Value.DirectDamage.GetSign()<0 || Entry.Value.PeriodicDamage.GetSign()<0 ||
                Entry.Value.Healing.GetSign()<0) return Bad();
        for (const auto& Pair:B.LastEffectiveHpDamage)
            if (!Units.Contains(Pair.Key) || !Pair.Value.HasValidExactEncoding() || Pair.Value.GetSign()<0) return Bad();
        int64 Previous=-1;
        int32 BattleEndReceipts=0;
        TSet<FOGEntityId> OperationReceipts;
        struct FRetainedQueueWitness
        {
            FOGEntityId Owner;
            FOGContentId Action,Trigger;
            int64 SourceSequence,LogSequence;
        };
        TMap<int64,FRetainedQueueWitness> RetainedQueueWitnesses;
        TMap<int64,const FOGCombatLogEvent*> ResolvedSkillReceipts;
        for (const auto& E:B.Log.Events)
        {
            if (E.Sequence<=Previous || E.Sequence>=B.Log.NextSequence ||
                static_cast<uint8>(E.Type)>static_cast<uint8>(EOGCombatLogEventType::EffectClockConverted)) return Bad();
            if (E.Type==EOGCombatLogEventType::BattleEnded) ++BattleEndReceipts;
            if (E.Type==EOGCombatLogEventType::CanonicalOperationApplied)
            {
                if (!E.CanonicalReceiptId.IsValid() || OperationReceipts.Contains(E.CanonicalReceiptId) ||
                    !Units.Contains(E.SourceUnitId) || !Units.Contains(E.TargetUnitId) || !E.SkillId.IsValid()) return Bad();
                OperationReceipts.Add(E.CanonicalReceiptId);
            }
            else if (E.CanonicalReceiptId.IsValid()) return Bad();
            if (Version>=NativeCombatPhaseBoundaryVersion && E.Type==EOGCombatLogEventType::TriggeredActionQueued)
            {
                TSharedPtr<FJsonObject> Queue;
                if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(E.PayloadJson),Queue) || !Queue) return Bad();
                // Older native logs retain only the numeric projections. Do not
                // reinterpret their potentially rounded JSON doubles as exact.
                if (Queue->HasField(TEXT("queue_sequence_exact")) || Queue->HasField(TEXT("source_sequence_exact")))
                {
                    FString QueueText,SourceText,TriggerText; int64 QueueSequence=-1,SourceSequence=-1;
                    if (!Queue->TryGetStringField(TEXT("queue_sequence_exact"),QueueText) ||
                        !Queue->TryGetStringField(TEXT("source_sequence_exact"),SourceText) ||
                        !Queue->TryGetStringField(TEXT("trigger"),TriggerText) ||
                        !LexTryParseString(QueueSequence,*QueueText) || QueueText!=LexToString(QueueSequence) ||
                        !LexTryParseString(SourceSequence,*SourceText) || SourceText!=LexToString(SourceSequence) ||
                        QueueSequence<0 || QueueSequence>=B.TriggerRuntime.NextQueueSequence ||
                        SourceSequence<0 || SourceSequence>=E.Sequence || RetainedQueueWitnesses.Contains(QueueSequence))
                        return Bad();
                    RetainedQueueWitnesses.Add(QueueSequence,FRetainedQueueWitness{
                        E.SourceUnitId,E.SkillId,FOGContentId(MoveTemp(TriggerText)),SourceSequence,E.Sequence});
                }
            }
            Previous=E.Sequence;
            if (E.Type==EOGCombatLogEventType::ActionResolved && !E.bInterrupt)
            {
                bool Cancelled=false;
                TSharedPtr<FJsonObject> Terminal;
                if (FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(E.PayloadJson),Terminal) && Terminal)
                {
                    bool CancelledOwnerAction=false;
                    Terminal->TryGetBoolField(TEXT("world_cast_cancelled"),Cancelled);
                    Terminal->TryGetBoolField(TEXT("world_action_cancelled_owner_action"),CancelledOwnerAction);
                    Cancelled|=CancelledOwnerAction;
                }
                if (!Cancelled) ResolvedSkillReceipts.Add(E.Sequence,&E);
            }
        }
        if (Version>=NativeCombatPhaseBoundaryVersion &&
            BattleEndReceipts!=(S.Status==EOGTurnBattleStatus::Completed?1:0))
        { Error=TEXT("Encounter checkpoint outcome contradicts its terminal combat receipt."); return false; }
        if (Version>=NativeCombatPhaseBoundaryVersion)
        {
            TSet<int64> RecentQueues;
            for (const auto& Reaction:B.LastNativeReactions)
            {
                const auto* Rule=B.NativePassiveRules.Find(FOGTurnBattle::NativePassiveKey(Reaction.Action.SourceUnitId,Reaction.TriggerId));
                if (!Rule || Rule->Rule.Trigger.TriggerId!=Reaction.TriggerId || Rule->PassiveSkillId!=Reaction.PassiveSkillId ||
                    Rule->Rule.Trigger.EventType!=Reaction.EventType || !Rule->Rule.Trigger.ActionIds.Contains(Reaction.Action.SkillId) ||
                    Reaction.QueueSequence<0 || Reaction.QueueSequence>=B.TriggerRuntime.NextQueueSequence ||
                    Reaction.SourceSequence<0 || Reaction.SourceSequence>=B.Log.NextSequence ||
                    RecentQueues.Contains(Reaction.QueueSequence) || Reaction.Outcome.IsEmpty()) return Bad();
                RecentQueues.Add(Reaction.QueueSequence);
                if (const auto* Witness=RetainedQueueWitnesses.Find(Reaction.QueueSequence))
                    if (Witness->Owner!=Reaction.Action.SourceUnitId || Witness->Action!=Reaction.Action.SkillId ||
                        Witness->Trigger!=Reaction.TriggerId || Witness->SourceSequence!=Reaction.SourceSequence ||
                        Witness->LogSequence<=Reaction.SourceSequence) return Bad();
                if (Reaction.bExecuted &&
                    (Reaction.Action.ActionId!=FOGTurnBattle::NativeReactionActionId(S.BattleId,Reaction.QueueSequence) ||
                     Reaction.Action.InterruptPriority!=Rule->Rule.Priority)) return Bad();
            }
        }
        if (B.NativePhaseStartSequence<0 || B.NativePhaseStartSequence>B.Log.NextSequence) return Bad();
        TSet<int64> ClaimedSkillReceipts;
        for (const auto& OwnerHistory:B.NativeCompletedSkills)
        {
            if (!Units.Contains(OwnerHistory.Key) || OwnerHistory.Value.IsEmpty()) return Bad();
            for (const auto& SkillReceipt:OwnerHistory.Value)
            {
                if (!SkillReceipt.Key.IsValid() || SkillReceipt.Value<0 || SkillReceipt.Value>=B.Log.NextSequence ||
                    ClaimedSkillReceipts.Contains(SkillReceipt.Value)) return Bad();
                ClaimedSkillReceipts.Add(SkillReceipt.Value);
                if (SkillReceipt.Value>=FirstRetainedSequence)
                {
                    const auto* Entry=ResolvedSkillReceipts.FindRef(SkillReceipt.Value);
                    if (!Entry || Entry->SourceUnitId!=OwnerHistory.Key || Entry->SkillId!=SkillReceipt.Key ||
                        Entry->AcceptedSkillVersionId!=B.NativeCompletionVersions.FindRef(SkillReceipt.Value)) return Bad();
                }
            }
        }
        for (const auto& Witness:B.NativeCompletionVersions)
            if (!ClaimedSkillReceipts.Contains(Witness.Key) || !Witness.Value.IsValid()) return Bad();
        if (!B.ValidateWorldPartyState(Error) || !B.ValidateWorldWithdrawalState(Error)) return false;
        if (!B.ValidateMechanismStateClosure(Error)) return false;
        for (const auto& Pair:B.MechanismStates)
            if (!Pair.Value.Value->Validate(B,Error)) return false;
        return ValidateLocalIdentityExclusivity(S.Units,B.IdentityContext,Error);
    }
};

bool FOGTurnBattle::ExportNativeCheckpoint(TArray<uint8>& Out,FString& Error) const
{
    Out.Reset(); Error.Reset();
    if (!CanBeginRootCombatMutation(Error)) return false;
    if (!FOGNativeCombatCheckpointCodec::Supported(*this,Error) ||
        !FOGNativeCombatCheckpointCodec::Validate(*this,CheckpointVersion,Error)) return false;
    FOGTurnBattle Snapshot=*this;
    // Canonical action receipts remain in SQLite. Compact only the settled
    // prefix, retaining gameplay evidence the diagnostic tail cannot cover.
    Snapshot.CompactSettledHistory(true);
    if (!Snapshot.Log.ValidateOutcomePrefix(Error)) return false;
    TArray<uint8> Payload;
    FMemoryWriter Memory(Payload,true); FObjectAndNameAsStringProxyArchive Archive(Memory,false);
    uint32 Required=FOGNativeCombatCheckpointCodec::Requirements(Snapshot);
    if (!FOGNativeCombatCheckpointCodec::Serialize(Snapshot,Archive,CheckpointVersion,Required,Error) ||
        Archive.IsError() || Payload.IsEmpty() || Payload.Num()>MaximumCheckpointBytes)
    { if (Error.IsEmpty()) Error=TEXT("Cannot serialize the native encounter checkpoint."); return false; }
    FMemoryWriter Envelope(Out,true);
    int32 Version=CheckpointVersion; uint32 Crc=FCrc::MemCrc32(Payload.GetData(),Payload.Num());
    Envelope<<Version; Envelope<<Crc; Envelope.Serialize(Payload.GetData(),Payload.Num());
    return !Envelope.IsError();
}
bool FOGTurnBattle::RestoreNativeCheckpoint(const TArray<uint8>& Bytes,FOGRankSuppressionResolver Rank,FString& Error)
{
    FOGCombatRecoveryBindings Bindings; Bindings.Rank=MoveTemp(Rank);
    return RestoreNativeCheckpointWithBindings(Bytes,MoveTemp(Bindings),Error);
}
bool FOGTurnBattle::RestoreNativeCheckpointWithBindings(const TArray<uint8>& Bytes,FOGCombatRecoveryBindings Bindings,FString& Error)
{
    Error.Reset();
    if (!CanBeginRootCombatMutation(Error)) return false;
    if (Bytes.Num()<9 || Bytes.Num()>MaximumCheckpointBytes+8)
    { Error=TEXT("Native encounter checkpoint size is invalid."); return false; }
    FMemoryReader Envelope(Bytes,true); int32 Version=0; uint32 Crc=0;
    Envelope<<Version; Envelope<<Crc;
    if ((Version<1 || Version>CheckpointVersion) || Crc!=FCrc::MemCrc32(Bytes.GetData()+8,Bytes.Num()-8))
    { Error=TEXT("Native encounter checkpoint version or integrity differs; saved bytes preserved."); return false; }
    TArray<uint8> Payload; Payload.Append(Bytes.GetData()+8,Bytes.Num()-8);
    FMemoryReader Memory(Payload,true); FObjectAndNameAsStringProxyArchive Archive(Memory,false);
    FOGTurnBattle Candidate; uint32 Required=0;
    if (!FOGNativeCombatCheckpointCodec::Serialize(Candidate,Archive,Version,Required,Error) ||
        Archive.IsError() || Memory.Tell()!=Memory.TotalSize() || (Required&~uint32(127))!=0)
    { if (Error.IsEmpty()) Error=TEXT("Native encounter checkpoint could not be decoded atomically."); return false; }
    FOGNativeCombatCheckpointCodec::MigrateLegacyCrossSourceStackOwnership(Candidate,Version);
    const bool SpecializedState=!FOGNativeCombatMechanisms::ActiveAuthorities(Candidate.State.Units).IsEmpty();
    if (!Candidate.ValidateMechanismStateClosure(Error)) return false;
    if ((SpecializedState && !Bindings.RebindSpecialized) ||
        ((Required&IdentityCallback) && !Bindings.Identity.Override) ||
        ((Required&ConditionCallback) && !Bindings.Conditions) ||
        ((Required&RankCallback) && !Bindings.Rank) || ((Required&SkillCallback) && !Bindings.SkillAuthority) ||
        ((Required&CanonicalConditionCallback) && !Bindings.CanonicalConditions) ||
        ((Required&FieldWitnessCallback) && !Bindings.FieldWitnesses) ||
        ((Required&SpatialConditionCallback) && !Bindings.SpatialConditions))
    { Error=TEXT("Installed native recovery provider has not rebuilt all required callback authority."); return false; }
    Candidate.IdentityContext=MoveTemp(Bindings.Identity);
    Candidate.NativeFallbackConditions=Bindings.Conditions;
    Candidate.TriggerRuntime.SetConditionEvaluator(MoveTemp(Bindings.Conditions));
    Candidate.RankSuppressionResolver=MoveTemp(Bindings.Rank);
    Candidate.SourceCapabilities=MoveTemp(Bindings.SourceCapabilities);
    Candidate.SkillAuthority=MoveTemp(Bindings.SkillAuthority);
    Candidate.CanonicalConditions=MoveTemp(Bindings.CanonicalConditions);
    Candidate.NativeFieldWitnesses=MoveTemp(Bindings.FieldWitnesses);
    Candidate.SpatialConditions=MoveTemp(Bindings.SpatialConditions);
    Candidate.CanonicalOperations=MoveTemp(Bindings.CanonicalOperations);
    if (Bindings.RebindSpecialized && !Bindings.RebindSpecialized(Candidate,Error)) return false;
    if ((FOGNativeCombatCheckpointCodec::Requirements(Candidate)&Required)!=Required)
    { Error=TEXT("Restored callback authority differs from the captured native contract."); return false; }
    if (!FOGNativeCombatCheckpointCodec::Validate(Candidate,Version,Error))
    { if (Error.IsEmpty()) Error=TEXT("Native encounter checkpoint validation failed."); return false; }
    // No Initialize(), opening triggers, costs, resource grants or rewards run on restore.
    *this=MoveTemp(Candidate); return true;
}
bool FOGTurnBattle::ReadWorldCastRecovery(const FOGEntityId& Cast,FOGResolvedCombatAction& Root,
    FOGWorldAbilitySpecification& Specification,TSet<int32>& Completed,int64& Started) const
{
    const auto* Found=WorldCasts.Find(Cast); if (!Found) return false;
    Root=Found->Root; Specification=Found->Specification; Completed=Found->CompletedSteps; Started=Found->StartedAt;
    for (const int32 Step:Found->DispatchedProjectileSteps)
        if (Found->ProjectileLaunchCounts.FindRef(Step)==Found->Specification.Steps[Step].GetProjectileDeliveryCount()) Completed.Add(Step);
    return true;
}
