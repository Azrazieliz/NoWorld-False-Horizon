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
constexpr int32 CheckpointVersion=18;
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
    static void TrimDiagnostics(FOGTurnBattle& B)
    {
        if (B.Log.Events.Num()>2048) B.Log.Events.RemoveAt(0,B.Log.Events.Num()-2048,EAllowShrinking::No);
    }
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
        if (B.NativeReactionProof.IsSet() || B.WorldExecutionProof.IsSet() || B.NativeDamageRuleContext.IsSet() ||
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
        F.MapWith(B.NativeOwnerActivationCounts,[&](auto& V){F.Field(V.Epoch); F.Field(V.Count);});
        F.MapWith(B.NativePassiveRules,[&](auto& V)
        { F.Field(V.OwnerUnitId); F.Field(V.PassiveSkillId); F.Field(V.Rule); });
        F.Set(B.NativePassiveActionOwners); F.Array(B.LastNativeReactions);
        F.MapWith(B.WorldCasts,[&](auto& V)
        {
            F.Field(V.Root); F.Field(V.Specification); F.Field(V.StartedAt); F.Field(V.Seed);
            F.Set(V.CompletedSteps); F.Map(V.Activations); F.Field(V.bCostsPaid); F.Field(V.bHadContact);
            F.Set(V.BeforeEffectTargets); F.Array(V.ContactTargets);
            if (Version>=NativeSkillVersionWitnessVersion) F.Field(V.AcceptedVersion);
            if (Version>=NativeWorldCastAbilityKeyVersion) F.Field(V.AcceptedAbilityKey);
        });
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
            F.MapWith(B.NativeKitAdmissionHistory,[&](auto& History){ F.Array(History); });
        return !Archive.IsError();
    }
    static bool HasExactEffectClock(const FOGTurnBattle& B,const FOGCombatUnitState& Target,
        const FOGNativeEffectInstance& E,const FOGNativeEffectDefinition& D)
    {
        const auto ExpectedOwner=D.Clock==EOGNativeEffectClock::SourceActions?E.SourceUnitId:Target.UnitEntityId;
        if (E.ClockUnitId!=ExpectedOwner || !B.FindUnit(E.SourceUnitId) ||
            !OGCheckedCombatClock::IsNextActionReady(B.NativeOwnerActions.FindRef(ExpectedOwner),E.AppliedAtOwnerAction))
            return false;
        const auto Kind=D.Effect.Lifetime.Kind;
        const bool bTurnLifetime=Kind==EOGEffectLifetimeKind::Turns;
        if (B.State.ExecutionMode==EOGCombatExecutionMode::Turn)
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
    static bool HasExactEffectCause(const FOGTurnBattle& B,const FOGCombatUnitState& Target,
        const FOGNativeEffectInstance& E,const TMap<FOGEntityId,FEffectApplicationWitness>& LatestApplications,
        bool bHistoryTrimmed)
    {
        const auto* Owner=B.FindUnit(E.SourceUnitId);
        const auto* Ability=Owner && E.SourceSkillId.IsValid()?B.FindNativeAbility(*Owner,E.SourceSkillId):nullptr;
        if (!Ability || !Ability->Effects.ContainsByPredicate([&](const auto& Op)
            {
                return Op.IsEffectApplication() && Op.Id==E.EffectId &&
                    (E.CompositionParentInstanceId.IsValid()?
                        (Op.IsComposedApplication() && Op.SourceEffectId==E.CompositionParentEffectId &&
                            E.CompositionParentInstanceId!=E.InstanceId &&
                            E.CompositionParentHolderId==(Op.Operation==EOGNativeEffectOperation::ReplaceEffect?
                                Target.UnitEntityId:E.SourceUnitId) &&
                            (Op.Operation!=EOGNativeEffectOperation::PropagateEffect || E.SourceUnitId!=Target.UnitEntityId)):
                        (!Op.IsComposedApplication() && !E.CompositionParentHolderId.IsValid() && E.CompositionParentEffectId.IsEmpty())) &&
                    (!Op.bToSource || E.SourceUnitId==Target.UnitEntityId);
            })) return false;

        // A refresh retains the native instance ID. Use the latest available
        // actual application; don't reinterpret the merged contribution rule.
        const auto* Witness=LatestApplications.Find(E.InstanceId);
        if (!Witness) return bHistoryTrimmed;
        const auto* Entry=Witness->Entry;
        return Witness->EffectId==E.EffectId && Entry->SourceUnitId==E.SourceUnitId && Entry->SkillId==E.SourceSkillId &&
            Entry->TargetUnitId==Target.UnitEntityId;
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
            const auto* Source=B.FindUnit(Contribution.SourceUnitId);
            const auto* Ability=Source?B.FindNativeAbility(*Source,Contribution.SourceSkillId):nullptr;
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
            TArray<FOGContentId> Conditions; D.RecipientCondition.CollectEffectReferences(Conditions);
            for (const auto& Id:Conditions) if (!B.NativeEffectDefinitions.Contains(Id))
                return Bad(TEXT("Recovered field conditions lost an admitted exact effect."));
            if ((D.RecipientCondition.RequiresCapabilities() && !B.SourceCapabilities) ||
                (D.RecipientCondition.RequiresSpatialWitnesses() && !B.SpatialConditions) ||
                (D.RecipientCondition.Nodes.ContainsByPredicate([](const auto& Node)
                    { return Node.Kind==EOGNativeConditionKind::CanonicalRequirement; }) && !B.CanonicalConditions))
                return Bad(TEXT("Recovered field conditions lost their canonical read authority."));
            TArray<FOGContentId> ObservedFields; D.RecipientCondition.CollectFieldReferences(ObservedFields);
            for (const auto& Id:ObservedFields) if (!B.NativeFieldDefinitions.Contains(Id))
                return Bad(TEXT("Recovered field conditions lost an observed field definition."));
            for (const auto& Ref:D.StatEffects)
            {
                const auto* Effect=B.NativeEffectDefinitions.Find(Ref.Id);
                if (!Effect || Effect->Mechanic!=EOGNativeEffectMechanic::StatModifier)
                    return Bad(TEXT("Recovered field lost its shared stat modifier definition."));
            }
            for (const auto& Ref:D.RuleEffects)
            {
                const auto* Effect=B.NativeEffectDefinitions.Find(Ref.Id);
                if (!Effect || Effect->Mechanic!=EOGNativeEffectMechanic::RuleModifier || !Effect->FreezeOtherTurnEffectIds.IsEmpty())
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
            if (!B.WorldCasts.IsEmpty() || ContendingTeams.Num()>1)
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
                    (!U.IsAlive() || (S.ExecutionMode==EOGCombatExecutionMode::Turn && E.RemainingActions<=0) ||
                        (S.ExecutionMode==EOGCombatExecutionMode::World && E.ExpiresAtWorldMilliseconds<S.WorldElapsedMilliseconds)))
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
            return !Json.IsEmpty() && Skills.CurrentForm==Owner.SkillSet.CurrentForm && !Skills.HasDuplicateSkills() &&
                FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json),Data) && Data &&
                Data->TryGetStringField(TEXT("schema"),Schema) && Schema==TEXT("noworld.effective_kit.v1") &&
                Data->TryGetStringField(TEXT("entity_id"),Entity) && Entity==Owner.UnitEntityId.ToString() &&
                Data->TryGetStringField(TEXT("identity_id"),Identity) && Identity==Owner.IdentityId.ToString() &&
                Data->TryGetStringField(TEXT("version_id"),VersionText) && VersionText==Skills.CurrentForm.ToString() &&
                Data->TryGetStringField(TEXT("world_tick_exact"),Exact) && LexTryParseString(Tick,*Exact) && Tick>=0 && Exact==LexToString(Tick);
        };
        for (const auto& Pair:B.NativeKitAdmissionHistory)
        {
            const auto* Owner=B.FindUnit(Pair.Key); int64 CurrentTick=-1,PreviousTick=-1;
            if (!Owner || Pair.Value.IsEmpty() || !ReadKitTick(*Owner,Owner->SkillSet,Owner->EffectiveKitAuthorityJson,CurrentTick))
            { Error=TEXT("Retained earned-kit history has no exact current owner/version proof."); return false; }
            for (const auto& Snapshot:Pair.Value)
            {
                int64 Tick=-1;
                if (!ReadKitTick(*Owner,Snapshot.Skills,Snapshot.AuthorityJson,Tick) || Tick<PreviousTick || Tick>CurrentTick)
                { Error=TEXT("Retained earned-kit admissions contradict their original source chronology."); return false; }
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
                if (!B.HasAdmittedReactionExecutor(*Owner,P.Rule,Action)) return Bad();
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
        for (const auto& Pair:B.WorldCasts)
        {
            const auto& C=Pair.Value; const auto* Owner=B.FindUnit(C.Root.SourceUnitId);
            if (S.ExecutionMode!=EOGCombatExecutionMode::World || !Pair.Key.IsValid() || Pair.Key!=C.Root.ActionId ||
                !Owner || Casters.Contains(Owner->UnitEntityId) ||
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
                    RetainedStart=Index;
                    FString AcceptedAbilityKey;
                    if ((Payload->HasField(TEXT("accepted_native_ability_key")) || !C.AcceptedAbilityKey.IsEmpty()) &&
                        (!Payload->TryGetStringField(TEXT("accepted_native_ability_key"),AcceptedAbilityKey) ||
                         AcceptedAbilityKey.IsEmpty() || AcceptedAbilityKey!=C.AcceptedAbilityKey))
                    { Error=TEXT("Held World cast differs from its accepted native ability definition."); return false; }
                    if (E.AcceptedSkillVersionId!=C.AcceptedVersion)
                    { Error=TEXT("Held World cast differs from its accepted source Version."); return false; }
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
                // Acceptance installs a cooldown for this exact source/skill,
                // even at zero. An authored interrupt can rearm that skill
                // after the initial cooldown matures, even while held.
                const FString CooldownKey=C.Root.SourceUnitId.ToString()+TEXT("|")+C.Root.SkillId.ToString();
                const int64* ReadyAt=B.WorldAbilityReadyAt.Find(CooldownKey);
                int64 ExpectedReadyAt=0;
                if (!ReadyAt || !OGCheckedCombatClock::TryAdd(C.StartedAt,C.Specification.CooldownMilliseconds,ExpectedReadyAt))
                { Error=TEXT("Encounter checkpoint cast has no valid accepted World cooldown."); return false; }
                if (*ReadyAt!=ExpectedReadyAt)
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
                    C.bHadContact!=!C.ContactTargets.IsEmpty() ||
                    (C.bHadContact && C.CompletedSteps.IsEmpty()) ||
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
            Casters.Add(Owner->UnitEntityId);
            for (int32 Step:C.CompletedSteps)
                if (!C.Specification.Steps.IsValidIndex(Step) ||
                    (Version>=ExactWorldCastContactVersion &&
                     C.Specification.Steps[Step].OpensAtMilliseconds>S.WorldElapsedMilliseconds-C.StartedAt))
                { Error=TEXT("Encounter checkpoint cast completed a step before its accepted opening."); return false; }
        }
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
                static_cast<uint8>(E.Type)>static_cast<uint8>(EOGCombatLogEventType::FieldPulsed)) return Bad();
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
    // Canonical history remains in SQLite. Keep bounded diagnostic history in the runtime image.
    FOGNativeCombatCheckpointCodec::TrimDiagnostics(Snapshot);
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
    return true;
}
