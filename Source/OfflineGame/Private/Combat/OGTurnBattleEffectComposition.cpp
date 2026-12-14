#include "Combat/OGTurnBattle.h"
#include "Combat/OGCombatMath.h"
#include "Random/OGDeterministicRng.h"

bool FOGTurnBattle::ExecuteNativeEffectComposition(const FOGResolvedCombatAction& Action,
    const FOGNativeAbilityEffectOperation& Op,int32 Index,const FOGEntityId& TargetId,
    FOGDeterministicRng& Rng,FString& Error)
{
    const bool Replacing=Op.Operation==EOGNativeEffectOperation::ReplaceEffect;
    const bool Moving=Op.IsMovedApplication();
    const bool Stealing=Op.Operation==EOGNativeEffectOperation::StealEffect;
    const bool Consuming=Replacing || Moving;
    const auto* Source=FindUnit(Action.SourceUnitId); const auto* Target=FindUnit(TargetId);
    if (!Source || !Target || !Op.IsComposedApplication())
    { Error=TEXT("Effect composition requires its actual source, recipient and admitted operation."); return false; }
    if (!Target->IsAlive() || Target->Presence==EOGCombatPresence::Removed || (!Replacing && TargetId==Action.SourceUnitId)) return true;
    const auto* Original=NativeEffectDefinitions.Find(Op.SourceEffectId);
    const auto* Destination=NativeEffectDefinitions.Find(Op.Id);
    if (!Original || !Destination)
    { Error=TEXT("Effect composition has lost an exact admitted source or destination definition."); return false; }
    const FOGEntityId HolderId=(Replacing || Stealing)?TargetId:Action.SourceUnitId;
    const FOGEntityId RecipientId=Stealing?Action.SourceUnitId:TargetId;
    const auto* Holder=FindUnit(HolderId);
    const auto* Recipient=FindUnit(RecipientId);
    if (!Holder || !Recipient || !Recipient->IsAlive() || Recipient->Presence==EOGCombatPresence::Removed) return true;
    if (Moving)
    {
        const bool Layer=Original->Mechanic==EOGNativeEffectMechanic::Barrier ||
            Original->Mechanic==EOGNativeEffectMechanic::OverflowHp || Original->Mechanic==EOGNativeEffectMechanic::OverhealBarrier;
        if (Op.bCopyRemainingLayerBalance!=Layer)
        { Error=TEXT("Moving a status must retain its exact existing layer balance when it has a vitality layer."); return false; }
    }
    // A movement is a full snapshot, not an implicit merge or refresh. If an
    // authored stack scope cannot admit the whole snapshot, leave its donor
    // intact. This check is repeated as earlier inputs can fill that scope.
    const auto CanMove=[&](const FOGNativeEffectInstance& Snapshot)
    {
        if (!Moving) return true;
        const auto* Current=FindUnit(RecipientId);
        if (!Current || !Current->IsAlive() || Current->Presence==EOGCombatPresence::Removed) return false;
        int64 Occupied=0;
        for (const auto& Effect:Current->NativeEffects)
        {
            if (Effect.EffectId!=Op.Id || (Destination->bPerSource && Effect.SourceUnitId!=Action.SourceUnitId)) continue;
            if (Destination->Stacking!=EOGNativeEffectStacking::Independent) return false;
            Occupied+=Effect.Stacks;
        }
        return Snapshot.Stacks>0 && Occupied+Snapshot.Stacks<=Destination->Effect.MaxStacks;
    };
    TArray<FOGNativeEffectInstance> Inputs;
    for (const auto& Instance:Holder->NativeEffects)
    {
        if (Instance.EffectId!=Op.SourceEffectId ||
            (Consuming && !Op.CanRemoveEffect(*Original)) ||
            (Op.bOnlyOwnSource && !IsNativeEffectExclusivelyOwned(*Original,Instance,Action.SourceUnitId)) ||
            (Op.DispelSelection==EOGNativeDispelSelection::Beneficial && !Original->bBeneficial) ||
            (Op.DispelSelection==EOGNativeDispelSelection::Harmful && Original->bBeneficial) ||
            (Op.MinimumDispelPotencyTier>=0 && Original->Effect.PotencyTier<Op.MinimumDispelPotencyTier) ||
            (Op.MaximumDispelPotencyTier>=0 && Original->Effect.PotencyTier>Op.MaximumDispelPotencyTier) ||
            (!Op.AllowedDispelMechanics.IsEmpty() && !Op.AllowedDispelMechanics.Contains(Original->Mechanic)) ||
            !CanMove(Instance)) continue;
        Inputs.Add(Instance);
    }
    if (Inputs.IsEmpty()) return true;
    Inputs.Sort([](const auto& A,const auto& B){return A.InstanceId.ToString()<B.InstanceId.ToString();});
    int32 Penetration=10000;
    // Theft contests the selected holder; harmful transfer contests the
    // recipient. The original source's prior application is never rerolled.
    if ((Stealing || !Destination->bBeneficial) && Action.SourceUnitId!=TargetId && Op.RankChannelBypassSourceReference.IsEmpty())
    {
        const FName Channel=Op.bUseControlRankChannel?OGRankSuppressionChannels::Control():OGRankSuppressionChannels::EffectPenetration();
        if (!ResolveRankSuppressionMultiplier(Action.SourceUnitId,TargetId,Channel,Penetration,Error)) return false;
    }
    if (!FOGCombatMath::RollBasisPoints(static_cast<int32>(static_cast<int64>(Op.ApplicationChanceBps)*Penetration/10000),Rng))
    {
        FOGNativeEffectInstance Resisted; Resisted.EffectId=Op.Id;
        RecordNativeEffect(EOGCombatLogEventType::EffectResisted,Action.SourceUnitId,TargetId,Action.SkillId,Resisted,TEXT("composition_resisted"));
        return true;
    }
    // Capture original instances once. Newly produced instances cannot
    // recursively become inputs to this operation.
    const int32 Count=FMath::Min(Op.MaximumRemovals,Inputs.Num());
    for (int32 Input=0;Input<Count;++Input)
    {
        const auto& Snapshot=Inputs[Input]; FOGNativeAbilityEffectOperation Application=Op;
        if (!CanMove(Snapshot)) continue;
        if (Op.bCopySourceStacks) Application.Stacks=Snapshot.Stacks;
        bool Applied=false;
        if (!ApplyNativeEffect(*Destination,Application,Action,RecipientId,Index,Error,&Snapshot,HolderId,&Applied)) return false;
        if (!Applied || !Consuming) continue;
        if (Moving)
        {
            const auto* Updated=FindUnit(RecipientId);
            const auto* Received=Updated?Updated->NativeEffects.FindByPredicate([&](const auto& Effect)
            {
                return Effect.CompositionParentInstanceId==Snapshot.InstanceId &&
                    Effect.CompositionParentHolderId==HolderId && Effect.SourceUnitId==Action.SourceUnitId &&
                    Effect.SourceSkillId==Action.SkillId && Effect.EffectId==Snapshot.EffectId;
            }):nullptr;
            if (!Received || Received->Stacks!=Snapshot.Stacks || !(Received->MagnitudePerStack==Snapshot.MagnitudePerStack) ||
                !(Received->BarrierRemaining==Snapshot.BarrierRemaining) || Received->RemainingActions!=Snapshot.RemainingActions ||
                Received->NextOwnerPulseActions!=Snapshot.NextOwnerPulseActions ||
                Received->ExpiresAtWorldMilliseconds!=Snapshot.ExpiresAtWorldMilliseconds ||
                Received->NextWorldTickMilliseconds!=Snapshot.NextWorldTickMilliseconds ||
                Received->WorldTickIntervalMilliseconds!=Snapshot.WorldTickIntervalMilliseconds ||
                Received->bUsesExactClock!=Snapshot.bUsesExactClock ||
                Received->ExactClockRemainingUnits!=Snapshot.ExactClockRemainingUnits ||
                Received->ExactClockPulseCarryUnits!=Snapshot.ExactClockPulseCarryUnits ||
                Received->ExactClockNextPulseUnits!=Snapshot.ExactClockNextPulseUnits)
            { Error=TEXT("Status movement could not retain the complete original snapshot; the action is rolled back."); return false; }
        }
        auto* MutableHolder=FindMutableUnit(HolderId);
        const int32 At=MutableHolder?MutableHolder->NativeEffects.IndexOfByPredicate(
            [&](const auto& Effect){return Effect.InstanceId==Snapshot.InstanceId;}):INDEX_NONE;
        if (At==INDEX_NONE)
        { Error=TEXT("A consuming composition lost its actual donor before committing the same atomic operation."); return false; }
        const auto Removed=MutableHolder->NativeEffects[At]; MutableHolder->NativeEffects.RemoveAt(At);
        RecordNativeEffect(EOGCombatLogEventType::EffectRemoved,Action.SourceUnitId,HolderId,Action.SkillId,Removed,
            Stealing?TEXT("stolen_after_actual_application"):Moving?TEXT("transferred_after_actual_application"):TEXT("replaced_after_actual_application"));
    }
    return true;
}
