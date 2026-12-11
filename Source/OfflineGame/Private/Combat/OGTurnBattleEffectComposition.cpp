#include "Combat/OGTurnBattle.h"
#include "Combat/OGCombatMath.h"
#include "Random/OGDeterministicRng.h"

bool FOGTurnBattle::ExecuteNativeEffectComposition(const FOGResolvedCombatAction& Action,
    const FOGNativeAbilityEffectOperation& Op,int32 Index,const FOGEntityId& TargetId,
    FOGDeterministicRng& Rng,FString& Error)
{
    const bool Replacing=Op.Operation==EOGNativeEffectOperation::ReplaceEffect;
    const auto* Source=FindUnit(Action.SourceUnitId); const auto* Target=FindUnit(TargetId);
    if (!Source || !Target || !Op.IsComposedApplication())
    { Error=TEXT("Effect composition requires its actual source, recipient and admitted operation."); return false; }
    if (!Target->IsAlive() || Target->Presence==EOGCombatPresence::Removed || (!Replacing && TargetId==Action.SourceUnitId)) return true;
    const auto* Original=NativeEffectDefinitions.Find(Op.SourceEffectId);
    const auto* Destination=NativeEffectDefinitions.Find(Op.Id);
    if (!Original || !Destination)
    { Error=TEXT("Effect composition has lost an exact admitted source or destination definition."); return false; }
    const FOGEntityId HolderId=Replacing?TargetId:Action.SourceUnitId;
    const auto* Holder=FindUnit(HolderId);
    TArray<FOGNativeEffectInstance> Inputs;
    for (const auto& Instance:Holder->NativeEffects)
    {
        if (Instance.EffectId!=Op.SourceEffectId ||
            (Replacing && (!Original->bDispellable || FOGRulePriority::Compare(Op.RemovalPriority,Original->Effect.RulePriority)<0)) ||
            (Op.bOnlyOwnSource && !IsNativeEffectExclusivelyOwned(*Original,Instance,Action.SourceUnitId)) ||
            (Op.DispelSelection==EOGNativeDispelSelection::Beneficial && !Original->bBeneficial) ||
            (Op.DispelSelection==EOGNativeDispelSelection::Harmful && Original->bBeneficial) ||
            (Op.MinimumDispelPotencyTier>=0 && Original->Effect.PotencyTier<Op.MinimumDispelPotencyTier) ||
            (Op.MaximumDispelPotencyTier>=0 && Original->Effect.PotencyTier>Op.MaximumDispelPotencyTier) ||
            (!Op.AllowedDispelMechanics.IsEmpty() && !Op.AllowedDispelMechanics.Contains(Original->Mechanic))) continue;
        Inputs.Add(Instance);
    }
    if (Inputs.IsEmpty()) return true;
    Inputs.Sort([](const auto& A,const auto& B){return A.InstanceId.ToString()<B.InstanceId.ToString();});
    int32 Penetration=10000;
    if (!Destination->bBeneficial && Action.SourceUnitId!=TargetId && Op.RankChannelBypassSourceReference.IsEmpty())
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
    // Capture the original source instances once for this recipient. Newly
    // produced instances cannot recursively become extra inputs to this same
    // operation; propagation never modifies its donor's state.
    const int32 Count=FMath::Min(Op.MaximumRemovals,Inputs.Num());
    for (int32 Input=0;Input<Count;++Input)
    {
        const auto& Snapshot=Inputs[Input]; FOGNativeAbilityEffectOperation Application=Op;
        if (Op.bCopySourceStacks) Application.Stacks=Snapshot.Stacks;
        bool Applied=false;
        if (!ApplyNativeEffect(*Destination,Application,Action,TargetId,Index,Error,&Snapshot,HolderId,&Applied)) return false;
        if (!Applied || !Replacing) continue;
        auto* MutableHolder=FindMutableUnit(HolderId);
        const int32 At=MutableHolder?MutableHolder->NativeEffects.IndexOfByPredicate(
            [&](const auto& Effect){return Effect.InstanceId==Snapshot.InstanceId;}):INDEX_NONE;
        if (At==INDEX_NONE)
        { Error=TEXT("A replacement lost its actual source before committing the same atomic operation."); return false; }
        const auto Removed=MutableHolder->NativeEffects[At]; MutableHolder->NativeEffects.RemoveAt(At);
        RecordNativeEffect(EOGCombatLogEventType::EffectRemoved,Action.SourceUnitId,HolderId,Action.SkillId,Removed,TEXT("replaced_after_actual_application"));
    }
    return true;
}
