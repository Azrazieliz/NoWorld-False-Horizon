#pragma once

#include "CoreMinimal.h"
#include "Combat/OGCombatTypes.h"
#include "Combat/OGTurnBattle.h"
#include "Events/OGWorldEvent.h"

/** Exact already-accepted boss/phase evidence supplied by the owning World transaction. */
struct FOGCombatPhaseTransitionWitness
{
    FOGContentId EdgeId,CompletedSkillId,BossCompletedVersionId;
    FOGEntityId BossUnitId;
    int64 BossCompletionSequence=-1;
    int64 PreviousPhaseStartSequence=-1;
    int64 NextPhaseStartSequence=-1;
    bool bRequestedByNamedSkillCompletion=false;
    FOGEntityId RequestReceiptId;
    int64 RequestFirstSequence=-1;
};

/**
 * Builds the canonical causal record for an already accepted turn action.
 *
 * This is deliberately separate from FOGTurnBattle execution: callers provide
 * the detached before/after snapshots produced by the authoritative executor,
 * so the journal cannot invent damage, targets or outcomes from UI input.
 */
class OFFLINEGAME_API FOGCombatActionJournal
{
public:
    /** One mechanical receipt vocabulary for encounter recovery and
     * read-only historical traversal. It does not admit adjacent events. */
    static bool DeclaresCombatRoot(FName EventType);
    static bool IsEncounterReceipt(FName EventType);
    /** Terminal payout authority binds the reward-relevant result, not only battle ID. */
    static FString TerminalRewardRosterProof(const FOGTurnBattleState& State);
    /** Stable identities shared by receipt production and canonical admission checks. */
    static FOGEntityId EncounterOpeningReceiptId(const FOGEntityId& Battle);
    static FOGEntityId EncounterRecoveryRecordId(const FOGEntityId& Ruler);
    static bool BuildWorldRuntimeEvent(const FOGTurnBattleState& Before,const FOGTurnBattleState& After,
        const TArray<FOGNativeReactionRecord>& Reactions,const FOGEntityId& Ruler,int64 Tick,FName Operation,
        const FOGResolvedCombatAction* Cause,int32 StepIndex,const TArray<FOGWorldAbilityCastView>& ActiveCasts,
        FOGWorldEvent& Out,FString& Error,const FOGCombatPhaseTransitionWitness* PhaseWitness=nullptr);
    /** Optional exact setup references, never eligibility or a stats snapshot. */
    static TSharedPtr<class FJsonObject> CaptureTurnOpeningSetupReferences(class IOGWorldStore& Store,
        const FOGTurnBattleState& State,const FOGEntityId& Ruler,const struct FOGPlayerTurnTactics& Tactics,
        const FString& DefinitionPackageClosure,const FString& DefinitionSourceClosure);
    static bool MatchesSavedTurnOpeningSetupReferences(class IOGWorldStore& Store,const FOGEntityId& Battle,
        const FOGEntityId& Ruler,int64 WorldTick,const TSharedPtr<class FJsonObject>& Current);
    /** Exact matching setup-reference evidence distinct from trusted replay. */
    static bool PreviousManualTurnOpeningSetupMatches(class IOGWorldStore& Store,const FOGWorldEvent& CurrentOpening,
        const FOGWorldEvent& PreviousVictory,const FOGEntityId& PreviousOpeningId,bool bRequireLiveContinuity=false);
    static bool BuildEncounterStartedEvent(const FOGTurnBattleState& Before,const FOGTurnBattleState& After,
        const TArray<FOGNativeReactionRecord>& Reactions,const FOGEntityId& RulerId,int64 WorldTick,
        FOGWorldEvent& Out,FString& Error,const TSharedPtr<class FJsonObject>& SetupReferences=TSharedPtr<FJsonObject>());
    static bool BuildRulerCommandEvent(const FOGTurnBattleState& Before, const FOGTurnBattleState& After,
        const FOGResolvedCombatAction& Action, const TArray<FOGNativeReactionRecord>& Reactions,
        const FOGEntityId& Ruler, int64 Tick, FOGWorldEvent& Out, FString& Error);
    static bool BuildResolvedActionEvent(const FOGTurnBattleState& Before,const FOGTurnBattleState& After,
        const FOGResolvedCombatAction& Action,const TArray<FOGNativeReactionRecord>& Reactions,
        const FOGEntityId& RulerId,int64 WorldTick,FOGWorldEvent& Out,FString& Error,
        EOGTurnCommandProvenance Provenance=EOGTurnCommandProvenance::Unknown,
        const FOGEntityId& PreviousReceipt=FOGEntityId(),bool bOpeningSetupReferencesMatch=false,
        bool bLiveSetupContinuity=false);
    /** Evidence for the complete ordinary Turn input chain, not auto-clear authorization. */
    static void AnnotateManualTurnParticipation(class IOGWorldStore& Store,FOGWorldEvent& Terminal);
    static bool BuildResolvedActionEvent(
        const FOGTurnBattleState& Before,
        const FOGTurnBattleState& After,
        const FOGResolvedCombatAction& Action,
        const FOGEntityId& OwningRulerId,
        int64 WorldTick,
        FOGWorldEvent& OutEvent,
        FString& OutError);
};
