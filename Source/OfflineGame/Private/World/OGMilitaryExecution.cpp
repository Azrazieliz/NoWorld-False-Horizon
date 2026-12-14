#include "World/OGFactionWarService.h"
#include "World/OGTerritoryControlService.h"
#include "World/OGDomainCoreService.h"
#include "World/OGProjectService.h"
#include "Runtime/OGFoundationCharacterRuntime.h"
#include "Combat/OGCombatActionJournal.h"
#include "World/OGStrategicRuleExecution.h"
#include "World/OGSovereigntyService.h"
#include "World/OGStrategicOutcomeScope.h"
#include "World/OGGatheringDispatch.h"
#include "World/OGCharacterWorldStateService.h"
#include "OGMilitaryLogisticsInternal.h"
#include "OGMilitaryIntervention.h"
#include "OGMilitaryAdmission.h"
#include "OGMilitaryObjectives.h"
#include "OGMilitaryWait.h"
#include "JsonObjectConverter.h"
#include "Misc/ScopeExit.h"

using namespace OGMilitaryLogistics;

UOGMilitaryOperationDefinition::UOGMilitaryOperationDefinition() { System=TEXT("world.military_operation"); }
UOGArmyConstitutionDefinition::UOGArmyConstitutionDefinition() { System=TEXT("world.army_constitution"); }

bool UOGMilitaryOperationDefinition::ValidateDefinition_Implementation(FString& Error) const
{
    if (!Super::ValidateDefinition_Implementation(Error) ||
        !FOGStrategicRuleExecution::ValidatePredicate(Plan.CommandRequirementsJson,Error) ||
        !OGMilitaryObjectives::Validate(Plan,Error)) return false;
    if (Plan.Phases.IsEmpty()) { Error=TEXT("Military operation requires authored execution phases."); return false; }
    if (Plan.MaximumOfflineNewLossBps<0 || Plan.MaximumOfflineNewLossBps>10000)
    { Error=TEXT("Military offline allowance must be authored in basis points."); return false; }
    TSet<FName> Decisions;
    for (const auto& Decision:Plan.CommandDecisions)
    {
        if (Decision.DecisionId.IsNone() || Decisions.Contains(Decision.DecisionId) || Decision.ReconsiderationTicks<0 ||
            (Decision.Response!=TEXT("execute") && Decision.Response!=TEXT("refuse") && Decision.Response!=TEXT("delay")) ||
            !FOGStrategicRuleExecution::ValidatePredicate(Decision.RequirementsJson,Error))
        { if (Error.IsEmpty()) Error=TEXT("Military command decision requires a unique identity and an authored response."); return false; }
        Decisions.Add(Decision.DecisionId);
        for (const auto& Comparison:Decision.Comparisons) if (!ValidateComparison(Comparison,Error)) return false;
    }
    for (const auto& Named:Plan.NamedContributions)
    {
        if (!Named.CapabilityId.IsValid() || Named.Magnitude.GetSign()<0 || !Named.Magnitude.HasValidExactEncoding() ||
            (Named.Aggregation!=TEXT("sum") && Named.Aggregation!=TEXT("max")) ||
            !FOGStrategicRuleExecution::ValidatePredicate(Named.RequirementsJson,Error))
        { if (Error.IsEmpty()) Error=TEXT("Named intervention needs a valid capability and canonical conditions."); return false; }
    }
    TSet<FName> Phases;
    for (const auto& Phase:Plan.Phases)
    {
        if (Phase.PhaseId.IsNone() || Phases.Contains(Phase.PhaseId) || Phase.DurationTicks<=0 || Phase.ReevaluationDelayTicks<0 || Phase.Outcomes.IsEmpty() ||
            Phase.RequestedIrreversibleLossBps<0 || Phase.RequestedIrreversibleLossBps>10000)
        { Error=TEXT("Military phase requires a unique identity, positive authored duration and outcomes."); return false; }
        Phases.Add(Phase.PhaseId);
        if (!FOGStrategicRuleExecution::ValidatePredicate(Phase.RequirementsJson,Error) || !ValidCosts(Phase.Costs,Error)) return false;
        if (Phase.RequestedIrreversibleLossBps==0 && Phase.Costs.ContainsByPredicate([](const auto& Cost){return Cost.Amount>0;}))
        { Error=TEXT("Autonomous phase consumption requires an explicit authored offline consequence scope."); return false; }
        for (const auto& Outcome:Phase.Outcomes)
        {
            if (Outcome.Outcome.IsNone() || (Outcome.NextPhase!=INDEX_NONE && !Plan.Phases.IsValidIndex(Outcome.NextPhase)) ||
                (Outcome.bResolveWar && Outcome.WarStatus==EOGWarStatus::Active))
            { Error=TEXT("Military outcome or phase transition is invalid."); return false; }
            if (!FOGStrategicRuleExecution::ValidatePredicate(Outcome.RequirementsJson,Error)) return false;
            for (const auto& Comparison:Outcome.Comparisons) if (!ValidateComparison(Comparison,Error)) return false;
            for (const auto& Change:Outcome.ArmyConsequences)
            {
                if ((Change.CasualtyBps>0 || Change.AdditionalCasualties>0 || Change.State==TEXT("destroyed") ||
                    Change.State==TEXT("captured") || Change.State==TEXT("missing") ||
                    Change.ConsumedResources.ContainsByPredicate([](const auto& Cost){return Cost.Amount>0;}) ||
                    Change.Capabilities.ContainsByPredicate([](const auto& Capability){return Capability.RetainedBps<10000;})) && Phase.RequestedIrreversibleLossBps==0)
                { Error=TEXT("Destructive military phases require an authored offline consequence scope."); return false; }
                if (Change.CasualtyBps<0 || Change.CasualtyBps>10000 || Change.AdditionalCasualties<0 || !ValidCosts(Change.ConsumedResources,Error))
                { Error=TEXT("Military casualties/resource consequences are invalid."); return false; }
                for (const auto& Capability:Change.Capabilities)
                    if (!Capability.CapabilityId.IsValid() || Capability.RetainedBps<0 || Capability.RetainedBps>10000 ||
                        !Capability.AddedMagnitude.HasValidExactEncoding() || Capability.AddedMagnitude.GetSign()<0)
                    { Error=TEXT("Military capability consequence is invalid."); return false; }
            }
            for (const auto& Control:Outcome.TerritorialConsequences)
            {
                if ((Control.Operation==TEXT("neutralize") || Control.Operation==TEXT("displace") || Control.Operation==TEXT("transfer") ||
                    Control.Operation==TEXT("contest") || Control.bDisplaceOpposingClaims || Control.bCaptureActiveCore) && Phase.RequestedIrreversibleLossBps==0)
                { Error=TEXT("Territorial displacement/loss requires an authored offline consequence scope."); return false; }
                if (Control.Operation.IsNone() || Control.Mechanism.IsNone() || Control.ControlStrengthBps<0 || Control.ControlStrengthBps>10000 ||
                    !FOGStrategicRuleExecution::ValidatePredicate(Control.ControlRequirementsJson,Error))
                { if (Error.IsEmpty()) Error=TEXT("Territorial military consequences require authored effective-control proof."); return false; }
            }
            for (const auto& Facility:Outcome.FacilityConsequences)
            {
                if ((Facility.Operation!=TEXT("damage") && Facility.Operation!=TEXT("destroy") && Facility.Operation!=TEXT("capture") &&
                     Facility.Operation!=TEXT("suppress") && Facility.Operation!=TEXT("release_suppression")) ||
                    !Facility.Damage.HasValidExactEncoding() || Facility.Damage.GetSign()<0 ||
                    !FOGStrategicRuleExecution::ValidatePredicate(Facility.RequirementsJson,Error))
                { if (Error.IsEmpty()) Error=TEXT("Military facility consequence is invalid."); return false; }
                if (Facility.Operation!=TEXT("release_suppression") && Phase.RequestedIrreversibleLossBps==0)
                { Error=TEXT("Facility destruction/damage requires an authored offline consequence scope."); return false; }
            }
            for (const auto& Named:Outcome.NamedConsequences)
            {
                if (Named.InjuryState.IsNone() || Named.InjurySeverityBps<0 || Named.InjurySeverityBps>10000 ||
                    !FOGStrategicRuleExecution::ValidatePredicate(Named.RequirementsJson,Error))
                { if (Error.IsEmpty()) Error=TEXT("Named military consequence requires an authored injury state and canonical cause."); return false; }
                if (Named.InjurySeverityBps>0 && Phase.RequestedIrreversibleLossBps==0)
                { Error=TEXT("Named military injury requires an authored offline consequence scope."); return false; }
            }
        }
    }
    return true;
}

bool UOGArmyConstitutionDefinition::ValidateDefinition_Implementation(FString& Error) const
{
    if (!Super::ValidateDefinition_Implementation(Error) ||
        !FOGStrategicRuleExecution::ValidatePredicate(RequirementsJson,Error) ||
        !ValidCosts(FixedCosts,Error) || !ValidCosts(PerUnitCosts,Error)) return false;
    if (!CommanderRequirementsJson.IsEmpty() && !FOGStrategicRuleExecution::ValidatePredicate(CommanderRequirementsJson,Error)) return false;
    if (Capabilities.IsEmpty()) { Error=TEXT("Army constitution requires actual capability vectors."); return false; }
    TSet<FOGContentId> Unique;
    for (const auto& Capability:Capabilities)
    {
        if (!Capability.CapabilityId.IsValid() || Unique.Contains(Capability.CapabilityId) ||
            !Capability.FixedMagnitude.HasValidExactEncoding() || !Capability.PerUnitMagnitude.HasValidExactEncoding() ||
            Capability.FixedMagnitude.GetSign()<0 || Capability.PerUnitMagnitude.GetSign()<0 ||
            (Capability.ReinforcementAggregation!=TEXT("sum") && Capability.ReinforcementAggregation!=TEXT("max")))
        { Error=TEXT("Army constitution capability is invalid or duplicated."); return false; }
        Unique.Add(Capability.CapabilityId);
    }
    return true;
}

bool OGMilitaryLogistics::ForcesOnWarSides(const FOGWarRecord& War,const TArray<FOGArmyRecord>& Own,const TArray<FOGArmyRecord>& Opposing)
{
    TOptional<int32> Side;
    for (const auto& Army:Own)
    {
        const auto* Participant=War.Participants.FindByPredicate([&](const auto& P){return P.FactionId==Army.FactionId;});
        if (!Participant || (Side.IsSet() && Side.GetValue()!=Participant->SideIndex)) return false;
        Side=Participant->SideIndex;
    }
    if (!Side.IsSet()) return false;
    for (const auto& Army:Opposing)
    {
        const auto* Participant=War.Participants.FindByPredicate([&](const auto& P){return P.FactionId==Army.FactionId;});
        if (!Participant || Participant->SideIndex==Side.GetValue()) return false;
    }
    return true;
}
namespace
{
bool ReadWarSide(IOGWorldStore& Store,const FOGEntityId& WarId,const TArray<FOGArmyRecord>& Own,
    const TArray<FOGArmyRecord>& Opposing,FOGWarRecord& War,FString& Error)
{
    bool Found=false;
    if (!Store.TryReadWar(WarId,Found,War,Error)) return false;
    if (!Found || War.Status!=EOGWarStatus::Active || Own.IsEmpty())
    { Error=TEXT("Military execution requires an active War and assigned forces."); return false; }
    TOptional<int32> Side;
    for (const auto& Army:Own)
    {
        const auto* Participant=War.Participants.FindByPredicate([&](const auto& P){return P.FactionId==Army.FactionId;});
        if (!Participant || (Side.IsSet() && Side.GetValue()!=Participant->SideIndex))
        { Error=TEXT("Assigned forces do not belong to one participating War side."); return false; }
        Side=Participant->SideIndex;
    }
    for (const auto& Army:Opposing)
    {
        const auto* Participant=War.Participants.FindByPredicate([&](const auto& P){return P.FactionId==Army.FactionId;});
        if (!Participant || Participant->SideIndex==Side.GetValue())
        { Error=TEXT("Opposing force is not on an opposing active War side."); return false; }
    }
    return true;
}

FOGStrategicRuleContext MilitaryContext(const TSharedPtr<FJsonObject>& State,const FOGEntityId& Operation,
    const TArray<FOGArmyRecord>& Own,const TArray<FOGArmyRecord>& Opposing,int64 At)
{
    FOGStrategicRuleContext Context;
    Context.ActorId=Id(State,TEXT("owner_id")); Context.SubjectId=Operation;
    Context.TargetId=Id(State,TEXT("war_id")); Context.LocationId=Id(State,TEXT("location_id"));
    Context.TerritoryId=Id(State,TEXT("territory_id")); Context.WorldTick=At;
    Context.Bindings.Add(TEXT("war"),Id(State,TEXT("war_id")));
    Context.Bindings.Add(TEXT("front"),Id(State,TEXT("front_id")));
    Context.Bindings.Add(TEXT("order"),Id(State,TEXT("order_id")));
    // Historical pointer-only evidence is not a new tactical entitlement.
    // Only the phase-bound intervention projection may fill this operand.
    Context.Bindings.Add(TEXT("physical_outcome"),FOGEntityId{});
    Context.Evidence=MakeShared<FJsonObject>();
    if (!Own.IsEmpty()) { Context.Bindings.Add(TEXT("army"),Own[0].ArmyId); Context.Bindings.Add(TEXT("faction"),Own[0].FactionId); }
    if (!Opposing.IsEmpty()) { Context.Bindings.Add(TEXT("opponent"),Opposing[0].ArmyId); Context.Bindings.Add(TEXT("opposing_faction"),Opposing[0].FactionId); }
    Context.Facts=MakeShared<FJsonObject>();
    OGMilitaryIntervention::Project(State,Context);
    int64 OwnCount=0,OpponentCount=0; bool OwnPresent=false,OpponentPresent=false;
    for (const auto& Army:Own)
    {
        OwnCount=Army.Headcount>MAX_int64-OwnCount ? MAX_int64 : OwnCount+Army.Headcount;
        OwnPresent|=Army.Headcount>0 && Army.LocationId==Context.LocationId && Army.State!=TEXT("destroyed") && Army.State!=TEXT("captured");
    }
    for (const auto& Army:Opposing)
    {
        OpponentCount=Army.Headcount>MAX_int64-OpponentCount ? MAX_int64 : OpponentCount+Army.Headcount;
        OpponentPresent|=Army.Headcount>0 && Army.LocationId==Context.LocationId && Army.State!=TEXT("destroyed") && Army.State!=TEXT("captured") && Army.State!=TEXT("withdrawn");
    }
    PutTick(Context.Facts,TEXT("own_headcount"),OwnCount);
    PutTick(Context.Facts,TEXT("opposing_headcount"),OpponentCount);
    Context.Facts->SetBoolField(TEXT("own_force_present"),OwnPresent);
    Context.Facts->SetBoolField(TEXT("opposing_force_present"),OpponentPresent);
    return Context;
}

bool SuspendMilitary(IOGWorldStore& Store,const TSharedPtr<FJsonObject>& State,FName Status,
    const FString& Reason,int64 At,int64 Delay,bool bLocal,int64& OutDue,FString& Error)
{
    OutDue=INDEX_NONE;
    if (Delay>0 && !Deadline(Store,Id(State,TEXT("location_id")),At,Delay,bLocal,OutDue,Error)) return false;
    State->SetStringField(TEXT("status"),Status.ToString()); State->SetStringField(TEXT("waiting_reason"),Reason);
    State->SetStringField(TEXT("timer_kind"),TEXT("wait")); PutTick(State,TEXT("wait_start_tick"),At);
    PutTick(State,TEXT("wait_duration_ticks"),Delay); State->SetBoolField(TEXT("wait_local_duration"),bLocal);
    PutTick(State,TEXT("next_due_tick"),OutDue);
    if (Status!=TEXT("awaiting_outcome"))
    { State->SetNumberField(TEXT("requested_loss_bps"),0); State->SetBoolField(TEXT("protected_collapse"),false); }
    State->SetBoolField(TEXT("causally_locked"),false);
    return true;
}
bool ForcesAvailable(IOGWorldStore& Store,const FOGEntityId& Operation,const TArray<FOGArmyRecord>& Own,
    bool& Available,FString& Error)
{
    Available=!Own.IsEmpty();
    for (const auto& Army:Own)
        Available&=Army.Headcount>0 && Army.State!=TEXT("in_transit") && Army.State!=TEXT("captured") && Army.State!=TEXT("destroyed");
    TArray<FOGEntityId> Operations;
    if (!FOGMilitaryCandidateReader::ForCommitments(Store,Own,Operations,Error)) return false;
    for (const auto& ExistingId:Operations)
    {
        if (ExistingId==Operation) continue;
        TSharedPtr<FJsonObject> Existing; int64 Created=0;
        if (!Read(Store,ExistingId,TEXT("military_operation"),Existing,Created,Error)) return false;
        const auto Status=Existing->GetStringField(TEXT("status"));
        if (Status!=TEXT("active") && Status!=TEXT("awaiting_phase") && Status!=TEXT("awaiting_outcome")) continue;
        TArray<FOGEntityId> Bound;
        if (!Ids(Existing,TEXT("army_ids"),Bound,Error)) return false;
        for (const auto& Army:Own) if (Bound.Contains(Army.ArmyId)) Available=false;
    }
    return true;
}
bool PhaseStart(IOGWorldStore& Store,const FOGMilitaryOperationPlan& Plan,const TSharedPtr<FJsonObject>& State,
    const FOGEntityId& Operation,const TArray<FOGArmyRecord>& Own,const TArray<FOGArmyRecord>& Opposing,
    int32 PhaseIndex,int64 At,int64& OutDue,FString& Error)
{
    if (!Plan.Phases.IsValidIndex(PhaseIndex)) { Error=TEXT("Military phase index is invalid."); return false; }
    const auto& Phase=Plan.Phases[PhaseIndex];
    OGMilitaryIntervention::Retire(State);
    State->SetNumberField(TEXT("phase_index"),PhaseIndex);
    State->SetStringField(TEXT("phase_id"),Phase.PhaseId.ToString());
    PutTick(State,TEXT("phase_start_tick"),At);
    auto Context=MilitaryContext(State,Operation,Own,Opposing,At); bool Allowed=false,Resources=false,Available=false;
    if (!ForcesAvailable(Store,Operation,Own,Available,Error) ||
        !Condition(Store,Phase.RequirementsJson,Context,Allowed,Error) || !CanConsume(Store,Context.ActorId,Phase.Costs,At,Resources,Error)) return false;
    if (!Allowed || !Resources || !Available)
        return SuspendMilitary(Store,State,TEXT("awaiting_phase"),
            !Available ? TEXT("Phase awaits the actual assigned forces.") :
            !Allowed ? TEXT("Actual phase prerequisites are currently unsatisfied.") : TEXT("Phase awaits its actual resource requirements."),
            At,Phase.ReevaluationDelayTicks,Phase.bLocalDuration,OutDue,Error);
    if (!Consume(Store,Context.ActorId,Phase.Costs,At,Error) ||
        !Deadline(Store,Context.LocationId,At,Phase.DurationTicks,Phase.bLocalDuration,OutDue,Error)) return false;
    // Reserve the identity of this same transaction's existing operation
    // start/reconsideration receipt, only after successful admission.
    Put(State,TEXT("phase_admission_receipt_id"),FOGEntityId::NewId());
    State->SetStringField(TEXT("status"),TEXT("active")); State->RemoveField(TEXT("waiting_reason"));
    State->SetStringField(TEXT("timer_kind"),TEXT("phase"));
    PutTick(State,TEXT("phase_start_tick"),At); PutTick(State,TEXT("next_due_tick"),OutDue);
    State->SetNumberField(TEXT("requested_loss_bps"),Phase.RequestedIrreversibleLossBps);
    State->SetNumberField(TEXT("maximum_loss_bps"),Plan.MaximumOfflineNewLossBps);
    State->SetBoolField(TEXT("protected_collapse"),Phase.bProtectedCollapse);
    State->SetBoolField(TEXT("causally_locked"),false);
    return true;
}
bool CommandStart(IOGWorldStore& Store,const FOGMilitaryOperationPlan& Plan,const TSharedPtr<FJsonObject>& State,
    const FOGEntityId& Operation,TArray<FOGArmyRecord>& Own,const TArray<FOGArmyRecord>& Opposing,
    int64 At,int64& OutDue,FString& Error)
{
    auto Context=MilitaryContext(State,Operation,Own,Opposing,At);
    bool Authority=false,Available=false;
    if (!Condition(Store,Plan.CommandRequirementsJson,Context,Authority,Error) ||
        !ForcesAvailable(Store,Operation,Own,Available,Error)) return false;
    Context.Facts->SetBoolField(TEXT("command_requirements_satisfied"),Authority);
    Context.Facts->SetBoolField(TEXT("forces_available"),Available);
    const FOGMilitaryCommandDecision* Chosen=nullptr;
    for (const auto& Decision:Plan.CommandDecisions)
    {
        bool Eligible=false;
        if (!Condition(Store,Decision.RequirementsJson,Context,Eligible,Error)) return false;
        if (Eligible && !CompareCapabilities(Store,Own,Opposing,Plan.NamedContributions,Context,Decision.Comparisons,Eligible,Error)) return false;
        if (Eligible) { Chosen=&Decision; break; }
    }
    const FName Response=Chosen ? Chosen->Response : Plan.CommandDecisions.IsEmpty() ? FName(TEXT("execute")) : FName(TEXT("refuse"));
    State->SetObjectField(TEXT("command_facts"),Context.Facts);
    State->SetStringField(TEXT("command_decision"),Chosen ? Chosen->DecisionId.ToString() : TEXT("canonical_admission"));
    if (Response==TEXT("delay"))
        return SuspendMilitary(Store,State,TEXT("awaiting_command"),TEXT("Authored autonomous command response postpones execution."),
            At,Chosen->ReconsiderationTicks,Chosen->bLocalDuration,OutDue,Error);
    if (Response==TEXT("refuse") || !Authority || !Available)
    {
        const FString Reason=!Authority ? TEXT("Actual issuer command requirements are not satisfied.") :
            !Available ? TEXT("Assigned forces are unavailable or committed to another operation.") : TEXT("Authored autonomous command response refuses execution.");
        return SuspendMilitary(Store,State,TEXT("refused"),Reason,At,0,false,OutDue,Error);
    }
    if (!PhaseStart(Store,Plan,State,Operation,Own,Opposing,0,At,OutDue,Error)) return false;
    for (auto& Army:Own) { Army.State=TEXT("deployed"); if (!Store.UpsertArmy(Army,At,Error)) return false; }
    return true;
}
bool SelectMilitaryOutcome(IOGWorldStore& Store,const FOGMilitaryOperationPlan& Plan,
    const FOGMilitaryOperationPhase& Phase,const TSharedPtr<FJsonObject>& State,const FOGEntityId& Operation,
    const TArray<FOGArmyRecord>& Own,const TArray<FOGArmyRecord>& Opposing,int64 At,bool Offline,
    FOGStrategicRuleContext& Context,const FOGMilitaryOutcomeRule*& Selected,FString& Error)
{
    Selected=nullptr;
    if (!OGMilitaryIntervention::Verify(Store,Operation,State,At,Error)) return false;
    Context=MilitaryContext(State,Operation,Own,Opposing,At);
    Context.Facts->SetBoolField(TEXT("offline"),Offline);
    bool PhaseEligible=false;
    if (!Condition(Store,Phase.RequirementsJson,Context,PhaseEligible,Error)) return false;
    Context.Facts->SetBoolField(TEXT("phase_requirements_satisfied"),PhaseEligible);
    for (const auto& Candidate:Phase.Outcomes)
    {
        bool Eligible=false;
        if (!Condition(Store,Candidate.RequirementsJson,Context,Eligible,Error)) return false;
        if (Eligible && !CompareCapabilities(Store,Own,Opposing,Plan.NamedContributions,Context,Candidate.Comparisons,Eligible,Error)) return false;
        if (!Eligible) continue;
        TMap<FOGEntityId,TArray<FOGProjectResourceCost>> Costs;
        for (const auto& Change:Candidate.ArmyConsequences)
            for (const auto& Army:(Change.bOpposingSide ? Opposing : Own)) Costs.FindOrAdd(Army.ArmyId).Append(Change.ConsumedResources);
        for (const auto& Pair:Costs)
        {
            bool Available=false;
            if (!CanConsume(Store,Pair.Key,Pair.Value,At,Available,Error)) return false;
            Eligible&=Available;
        }
        if (Eligible) { Selected=&Candidate; break; }
    }
    return true;
}
struct FPreparedNamedInjury
{
    FOGEntityId Commander,Army;
    FName State;
    int32 Severity=0;
};
struct FPreparedMilitaryConsequences
{
    TArray<TSharedPtr<FJsonValue>> Territorial,Facilities,Withheld;
    TArray<FPreparedNamedInjury> Named;
};
bool PrepareMilitaryConsequences(IOGWorldStore& Store,const TSharedPtr<FJsonObject>& State,const FOGEntityId& Operation,
    const FOGMilitaryOutcomeRule& Selected,const TArray<FOGArmyRecord>& Own,const TArray<FOGArmyRecord>& Opposing,
    FOGStrategicRuleContext& Context,FPreparedMilitaryConsequences& Out,FString& Error)
{
    Out={}; auto AfterOwn=Own,AfterOpposing=Opposing;
    for (const auto& Change:Selected.ArmyConsequences)
        for (auto& Army:Change.bOpposingSide?AfterOpposing:AfterOwn)
        { int64 Lost=0; if (!ProjectArmyPopulation(Army,Change,Lost,Error)) return false; }
    auto After=MilitaryContext(State,Operation,AfterOwn,AfterOpposing,Context.WorldTick);
    Context.Facts->SetObjectField(TEXT("aftermath"),After.Facts);
    const bool SurvivingPresence=After.Facts->GetBoolField(TEXT("own_force_present"));
    FOGEntityId TerritorialRuler=Context.ActorId; bool Found=false;
    if (!Own.IsEmpty())
    {
        FOGFactionRecord Faction;
        if (!Store.TryReadFaction(Own[0].FactionId,Found,Faction,Error)) return false;
        if (Found && Faction.LeaderRulerId.IsValid()) TerritorialRuler=Faction.LeaderRulerId;
    }
    Context.Bindings.Add(TEXT("ruler"),TerritorialRuler);
    for (const auto& Control:Selected.TerritorialConsequences)
    {
        bool Eligible=false;
        if (!Condition(Store,Control.ControlRequirementsJson,Context,Eligible,Error)) return false;
        if (!Eligible) continue;
        if (!Context.TerritoryId.IsValid()) { Error=TEXT("Territorial military outcome has no canonical Territory binding."); return false; }
        if ((Control.Mechanism==TEXT("occupation") || Control.Mechanism==TEXT("conquest")) && !SurvivingPresence)
        {
            auto Withheld=MakeShared<FJsonObject>(); Put(Withheld,TEXT("territory_id"),Context.TerritoryId);
            Withheld->SetStringField(TEXT("operation"),Control.Operation.ToString());
            Withheld->SetStringField(TEXT("reason"),TEXT("No surviving actual military presence remains at this objective."));
            Out.Withheld.Add(MakeShared<FJsonValueObject>(Withheld)); continue;
        }
        auto Row=MakeShared<FJsonObject>(); Row->SetStringField(TEXT("operation"),Control.Operation.ToString());
        Row->SetStringField(TEXT("mechanism"),Control.Mechanism.ToString());
        Put(Row,TEXT("territory_id"),Context.TerritoryId); Put(Row,TEXT("ruler_id"),TerritorialRuler);
        Row->SetNumberField(TEXT("control_strength_bps"),Control.ControlStrengthBps);
        TArray<FOGTerritoryClaimRecord> Claims;
        if (!Store.ListTerritoryClaimsByTerritory(Context.TerritoryId,Claims,Error)) return false;
        TArray<FOGEntityId> Displaced;
        for (const auto& Claim:Claims)
        {
            if (Claim.RulerId==TerritorialRuler && Claim.ControlState!=TEXT("expired") && Claim.ControlState!=TEXT("neutralized")) Put(Row,TEXT("claim_id"),Claim.ClaimId);
            else if (Control.bDisplaceOpposingClaims && Claim.RulerId!=TerritorialRuler &&
                (Claim.ControlState==TEXT("controlled") || Claim.ControlState==TEXT("contested"))) Displaced.Add(Claim.ClaimId);
        }
        PutIds(Row,TEXT("displaced_claim_ids"),Displaced);
        if (Control.bCaptureActiveCore)
        {
            FOGTerritoryDomainStateRecord Domain;
            if (!Store.TryReadTerritoryDomainState(Context.TerritoryId,Found,Domain,Error)) return false;
            if (Found && Domain.ActiveCoreId.IsValid()) Put(Row,TEXT("capture_core_id"),Domain.ActiveCoreId);
        }
        Out.Territorial.Add(MakeShared<FJsonValueObject>(Row));
    }
    TArray<FOGEntityId> FacilityIds;
    if (!Ids(State,TEXT("facility_ids"),FacilityIds,Error)) return false;
    for (const auto& FacilityId:FacilityIds) for (const auto& Consequence:Selected.FacilityConsequences)
    {
        auto Specific=Context; Specific.TargetId=FacilityId; Specific.Bindings.Add(TEXT("facility"),FacilityId);
        bool Eligible=false;
        if (!Condition(Store,Consequence.RequirementsJson,Specific,Eligible,Error)) return false;
        if (!Eligible) continue;
        auto Row=MakeShared<FJsonObject>(); Put(Row,TEXT("facility_id"),FacilityId);
        Row->SetStringField(TEXT("operation"),Consequence.Operation.ToString());
        Row->SetStringField(TEXT("amount_exact"),Consequence.Damage.ToExactString()); Put(Row,TEXT("controller_ruler_id"),TerritorialRuler);
        Out.Facilities.Add(MakeShared<FJsonValueObject>(Row));
    }
    for (const auto& Consequence:Selected.NamedConsequences)
    {
        TSet<FOGEntityId> Added;
        for (const auto& Army:Consequence.bOpposingSide?Opposing:Own) for (const auto& Commander:Army.CommanderEntityIds)
        {
            if (Added.Contains(Commander)) continue;
            auto Specific=Context; Specific.ActorId=Commander; Specific.SubjectId=Army.ArmyId; Specific.Bindings.Add(TEXT("army"),Army.ArmyId);
            bool Eligible=false;
            if (!Condition(Store,Consequence.RequirementsJson,Specific,Eligible,Error)) return false;
            if (!Eligible) continue;
            Out.Named.Add({Commander,Army.ArmyId,Consequence.InjuryState,Consequence.InjurySeverityBps}); Added.Add(Commander);
        }
    }
    return true;
}
bool CollectPreparedMilitaryOwners(IOGWorldStore& Store,const FPreparedMilitaryConsequences& Prepared,
    const TArray<FOGArmyRecord>& Own,const TArray<FOGArmyRecord>& Opposing,int64 Tick,TSet<FOGEntityId>& Scopes,FString& Error)
{
    TArray<TSharedPtr<FJsonValue>> Destructive;
    for (const auto& Value:Prepared.Territorial)
    {
        const auto Row=Value->AsObject(); const auto Operation=Row->GetStringField(TEXT("operation"));
        const auto CoreId=Id(Row,TEXT("capture_core_id"));
        if (CoreId.IsValid())
        {
            bool Found=false; FOGDomainCoreRecord Core;
            if (!Store.TryReadDomainCore(CoreId,Found,Core,Error)) return false;
            if (Found && Core.ControllerRulerId.IsValid()) Scopes.Add(Core.ControllerRulerId);
        }
        const TArray<TSharedPtr<FJsonValue>>* Displaced=nullptr;
        if (Operation==TEXT("displace") || Operation==TEXT("transfer") || Operation==TEXT("neutralize") || Operation==TEXT("contest") ||
            Row->HasField(TEXT("capture_core_id")) || (Row->TryGetArrayField(TEXT("displaced_claim_ids"),Displaced) && !Displaced->IsEmpty()))
            Destructive.Add(Value);
    }
    for (const auto& Value:Prepared.Facilities)
    {
        const auto Row=Value->AsObject(); const auto Operation=Row->GetStringField(TEXT("operation"));
        FOGLargeNumber Damage; if (!FOGLargeNumber::TryParseExactString(Row->GetStringField(TEXT("amount_exact")),Damage))
        { Error=TEXT("Military facility damage lost its exact amount."); return false; }
        if (Operation!=TEXT("release_suppression") && (Operation!=TEXT("damage") || !Damage.IsZero())) Destructive.Add(Value);
    }
    if (!FOGStrategicOutcomeScope::CollectSovereigns(Store,Destructive,Tick,Scopes,Error)) return false;
    for (const auto& Named:Prepared.Named) if (Named.Severity>0)
    {
        FOGWorldIndividualView Individual;
        if (!FOGCharacterWorldStateService(Store).ReadIndividual(Named.Commander,Tick,Individual,Error)) return false;
        FOGEntityId Owner=Individual.ContractRulerId;
        if (!Owner.IsValid() && Individual.EntityKind==TEXT("ruler")) Owner=Named.Commander;
        if (!Owner.IsValid())
        {
            const auto* Army=Own.FindByPredicate([&](const auto& Value){return Value.ArmyId==Named.Army;});
            if (!Army) Army=Opposing.FindByPredicate([&](const auto& Value){return Value.ArmyId==Named.Army;});
            if (!Army || !ArmyConsequenceOwner(Store,*Army,Owner,Error)) return false;
        }
        if (Owner.IsValid()) Scopes.Add(Owner);
    }
    return true;
}
}

bool FOGFactionWarService::ConstituteArmy(const FOGEntityId& IssuerId,const FOGEntityId& FactionId,
    const FOGEntityId& LocationId,const FOGContentId& DefinitionId,int64 Headcount,
    const TArray<FOGEntityId>& Commanders,int64 WorldTick,FOGEntityId& OutArmyId,FString& Error)
{
    OutArmyId={}; Error.Reset();
    auto* Library=UOGDefinitionLibrary::Get();
    auto* Definition=Library ? Cast<UOGArmyConstitutionDefinition>(Library->Resolve(TEXT("world.army_constitution"),DefinitionId)) : nullptr;
    if (!Definition || !Definition->ValidateDefinition(Error) || Headcount<=0 || WorldTick<0)
    { if (Error.IsEmpty()) Error=TEXT("Army formation requires an installed constitution and positive aggregate force."); return false; }
    if (!Store.BeginTransaction(Error)) return false;
    bool Committed=false; ON_SCOPE_EXIT { if (!Committed) { FString RollbackError; Store.RollbackTransaction(RollbackError); } };
    bool Found=false; FOGFactionRecord Faction; FOGLocationRecord Location;
    if (!Store.TryReadFaction(FactionId,Found,Faction,Error) || !Found) { if (Error.IsEmpty()) Error=TEXT("Army faction is absent."); return false; }
    if (!Store.TryReadLocation(LocationId,Found,Location,Error) || !Found || Location.CreatedWorldTick>WorldTick)
    { if (Error.IsEmpty()) Error=TEXT("Army physical formation location is absent."); return false; }
    FOGStrategicRuleContext Context;
    Context.ActorId=IssuerId; Context.SubjectId=FactionId; Context.LocationId=LocationId;
    Context.TerritoryId=Location.TerritoryId; Context.WorldTick=WorldTick;
    Context.Bindings.Add(TEXT("faction"),FactionId);
    Context.Facts=MakeShared<FJsonObject>(); PutTick(Context.Facts,TEXT("headcount"),Headcount);
    Context.Facts->SetBoolField(TEXT("issuer_is_faction_leader"),Faction.LeaderRulerId==IssuerId);
    bool Allowed=false;
    if (!Condition(Store,Definition->RequirementsJson,Context,Allowed,Error) || !Allowed)
    { if (Error.IsEmpty()) Error=TEXT("The actual army formation requirements are not satisfied."); return false; }
    TSet<FOGEntityId> UniqueCommanders,AssignedParticipants;
    if (!Commanders.IsEmpty() && !FOGGatheringDispatch::ReadAssignedParticipants(Store,AssignedParticipants,Error)) return false;
    for (const auto& Commander:Commanders)
    {
        FOGWorldPresenceRecord Presence;
        if (!Store.TryReadWorldPresence(Commander,Found,Presence,Error)) return false;
        bool ProjectCommitted=false;
        if (!FOGProjectService::IsAssigneeCommitted(Store,Commander,WorldTick,MAX_int64,{},ProjectCommitted,Error)) return false;
        if (!Found || Presence.LocationId!=LocationId || Presence.UpdatedWorldTick>WorldTick || UniqueCommanders.Contains(Commander) || AssignedParticipants.Contains(Commander))
        { Error=TEXT("Named formation participants require distinct actual presence at the formation location."); return false; }
        if (ProjectCommitted) { Error=TEXT("Named Army command conflicts with an actual exclusive Project assignment."); return false; }
        UniqueCommanders.Add(Commander);
        bool IsManifestation=false,MayCommand=false; FOGCharacterManifestationRecord Manifestation;
        if (!Store.TryReadCharacterManifestation(Commander,IsManifestation,Manifestation,Error)) return false;
        FOGWorldIndividualView Individual;
        if (!FOGCharacterWorldStateService(Store).ReadIndividual(Commander,WorldTick,Individual,Error) ||
            !FOGCharacterWorldStateService(Store).CanCommandIndividual(IssuerId,Commander,WorldTick,TEXT("military"),MayCommand,Error)) return false;
        if (!Individual.bAvailable) { Error=TEXT("An unavailable individual cannot accept an Army command."); return false; }
        if (IsManifestation || Individual.ContractRulerId.IsValid())
        {
            if (!MayCommand) { Error=TEXT("Army constitution cannot assign an individual outside actual sovereign command rights."); return false; }
        }
        auto NamedContext=Context; NamedContext.TargetId=Commander;
        NamedContext.Bindings.Add(TEXT("commander"),Commander); NamedContext.Facts=MakeShared<FJsonObject>();
        NamedContext.Facts->Values=Context.Facts->Values;
        NamedContext.Facts->SetBoolField(TEXT("commander_is_manifestation"),IsManifestation);
        NamedContext.Facts->SetBoolField(TEXT("commander_is_unique_individual"),Individual.bUniqueWorldIndividual);
        NamedContext.Facts->SetBoolField(TEXT("commander_under_actual_command"),MayCommand);
        if (Definition->CommanderRequirementsJson.IsEmpty())
        { Error=TEXT("Named Army assignments require an authored canonical participant authorization rule."); return false; }
        bool Eligible=false;
        if (!Condition(Store,Definition->CommanderRequirementsJson,NamedContext,Eligible,Error)) return false;
        if (!Eligible) { Error=TEXT("Named participant does not satisfy the actual Army assignment requirements."); return false; }
    }
    TArray<FOGProjectResourceCost> Costs=Definition->FixedCosts;
    for (const auto& PerUnit:Definition->PerUnitCosts)
    {
        if (PerUnit.Amount>0 && Headcount>MAX_int64/PerUnit.Amount)
        { Error=TEXT("Army formation resource requirement cannot be represented."); return false; }
        FOGProjectResourceCost Cost=PerUnit; Cost.Amount*=Headcount; Costs.Add(Cost);
    }
    if (!Consume(Store,IssuerId,Costs,WorldTick,Error)) return false;
    FOGArmyRecord Army; Army.ArmyId=FOGEntityId::NewId(); Army.FactionId=FactionId;
    Army.LocationId=LocationId; Army.Headcount=Headcount; Army.CommanderEntityIds=Commanders;
    Army.State=TEXT("ready");
    if (!Store.UpsertArmy(Army,WorldTick,Error)) return false;
    for (const auto& Part:Definition->Capabilities)
    {
        FOGArmyCapabilityRecord Capability; Capability.ArmyId=Army.ArmyId; Capability.CapabilityId=Part.CapabilityId;
        FOGLargeNumber PerUnit;
        if (!FOGLargeNumber::TryMultiplyByInt64Exact(Part.PerUnitMagnitude,Headcount,PerUnit) ||
            !FOGLargeNumber::TryAccumulate(Part.FixedMagnitude,PerUnit,Capability.Magnitude))
        { Error=TEXT("Army capability constitution cannot be represented exactly."); return false; }
        auto Provenance=MakeShared<FJsonObject>(); Provenance->SetStringField(TEXT("constitution_id"),DefinitionId.ToString());
        Provenance->SetStringField(TEXT("reinforcement_aggregation"),Part.ReinforcementAggregation.ToString());
        PutTick(Provenance,TEXT("formed_tick"),WorldTick); Capability.StateJson=Json(Provenance);
        if (!Store.UpsertArmyCapability(Capability,Error)) return false;
    }
    auto Payload=MakeShared<FJsonObject>(); Payload->SetStringField(TEXT("definition_id"),DefinitionId.ToString());
    PutTick(Payload,TEXT("headcount"),Headcount); Put(Payload,TEXT("issuer_id"),IssuerId);
    FOGEntityId EventId;
    TSharedPtr<FJsonObject> DefinitionProvenance;
    if (!FOGStrategicRuleExecution::CaptureDefinitionProvenance(Store,*Definition,nullptr,DefinitionProvenance,Error)) return false;
    Payload->SetObjectField(TEXT("definition_provenance"),DefinitionProvenance);
    if (!Emit(Store,TEXT("army.constituted"),Army.ArmyId,WorldTick,Payload,{FactionId,LocationId,IssuerId},EventId,Error) ||
        !Store.CommitTransaction(Error)) return false;
    Committed=true; OutArmyId=Army.ArmyId; return true;
}

bool FOGFactionWarService::ReviewMilitaryOperation(const FOGMilitaryOperationRequest& Request,int64 At,
    FOGOptionalPackageHost* Host,FOGMilitaryOperationReview& Out,FString& Error)
{
    Out={}; Error.Reset(); FOGCanonicalReadStamp Stamp;
    if (!IsInGameThread() || At<0 || !Store.IsOpen() || Store.IsWriteTransactionActive() ||
        !Store.TryGetCanonicalReadStamp(Stamp) || !Request.IssuerId.IsValid() || Request.ArmyIds.IsEmpty())
    { Error=TEXT("Military review requires the current canonical read boundary and actual command participants."); return false; }
    auto* Library=UOGDefinitionLibrary::Get();
    auto* Definition=Library?Cast<UOGMilitaryOperationDefinition>(Library->Resolve(TEXT("world.military_operation"),Request.DefinitionId)):nullptr;
    if (!Definition || !Definition->ValidateDefinition(Error))
    { if (Error.IsEmpty()) Error=TEXT("The selected military operation source is unavailable."); return false; }
    FOGMilitaryOperationReview Candidate; Candidate.bMayRequest=true;
    const auto Block=[&](FName Reason){if(Candidate.bMayRequest) Candidate.BlockedReason=Reason; Candidate.bMayRequest=false;};
    TArray<FOGArmyRecord> Opposing; FOGWarRecord War;
    if (!ReadArmies(Store,Request.ArmyIds,Candidate.Armies,Error) || !ReadArmies(Store,Request.OpposingArmyIds,Opposing,Error) ||
        !ReadWarSide(Store,Request.WarId,Candidate.Armies,Opposing,War,Error) || War.StartWorldTick>At) return false;
    bool Found=false; FOGLocationRecord Location;
    if (!Store.TryReadLocation(Request.LocationId,Found,Location,Error) || !Found || Location.CreatedWorldTick>At)
    { if(Error.IsEmpty()) Error=TEXT("The operation needs an existing current location."); return false; }
    FOGWarFrontRecord Front;
    if (Request.FrontId.IsValid())
    {
        if (!Store.TryReadWarFront(Request.FrontId,Found,Front,Error) || !Found || Front.WarId!=Request.WarId ||
            Front.LocationId!=Request.LocationId || Front.StartWorldTick>At || (Front.bHasEndWorldTick && Front.EndWorldTick<=At))
        { if(Error.IsEmpty()) Error=TEXT("The selected front is no longer active at this operation's location."); return false; }
    }
    auto Witness=MakeShared<FJsonObject>(); Witness->SetStringField(TEXT("epoch"),LexToString(Stamp.DatabaseEpoch));
    Put(Witness,TEXT("issuer"),Request.IssuerId); Put(Witness,TEXT("war"),Request.WarId);
    Put(Witness,TEXT("front"),Request.FrontId); Put(Witness,TEXT("territory"),Request.TerritoryId);
    Put(Witness,TEXT("location"),Request.LocationId); Put(Witness,TEXT("order"),Request.OrderId);
    PutIds(Witness,TEXT("facilities"),Request.FacilityIds); Witness->SetStringField(TEXT("objective"),Request.ObjectiveId.ToString());
    FString WarJson,FrontJson,LocationJson,PlanJson;
    if (!FJsonObjectConverter::UStructToJsonObjectString(War,WarJson) ||
        !FJsonObjectConverter::UStructToJsonObjectString(Front,FrontJson) ||
        !FJsonObjectConverter::UStructToJsonObjectString(Location,LocationJson) ||
        !FJsonObjectConverter::UStructToJsonObjectString(Definition->Plan,PlanJson))
    { Error=TEXT("Military review cannot retain its actual state."); return false; }
    Witness->SetStringField(TEXT("war_state"),WarJson); Witness->SetStringField(TEXT("front_state"),FrontJson);
    Witness->SetStringField(TEXT("location_state"),LocationJson); Witness->SetStringField(TEXT("plan"),PlanJson);
    TSharedPtr<FJsonObject> Source;
    if (!FOGStrategicRuleExecution::CaptureDefinitionProvenance(Store,*Definition,Host,Source,Error)) return false;
    Witness->SetObjectField(TEXT("source"),Source);
    TArray<TSharedPtr<FJsonValue>> ForceProof;
    const auto CaptureForces=[&](const TArray<FOGArmyRecord>& Forces,bool Owned)
    {
        for (const auto& Army:Forces)
        {
            auto Row=MakeShared<FJsonObject>(); FString JsonArmy;
            if (!FJsonObjectConverter::UStructToJsonObjectString(Army,JsonArmy)) return false;
            Row->SetStringField(TEXT("army"),JsonArmy); Row->SetBoolField(TEXT("commanded"),Owned);
            TArray<FOGArmyCapabilityRecord> Capabilities;
            if (!Store.ListArmyCapabilities(Army.ArmyId,Capabilities,Error)) return false;
            Capabilities.Sort([](const auto& A,const auto& B){return A.CapabilityId.ToString()<B.CapabilityId.ToString();});
            TArray<TSharedPtr<FJsonValue>> Axes;
            for (const auto& Capability:Capabilities)
            {
                FString JsonAxis; if (!FJsonObjectConverter::UStructToJsonObjectString(Capability,JsonAxis)) return false;
                Axes.Add(MakeShared<FJsonValueString>(JsonAxis));
                if (Owned) Candidate.Capabilities.Add(Capability);
            }
            Row->SetArrayField(TEXT("capabilities"),Axes);
            if (Owned)
            {
                FOGFactionRecord Faction; bool Exists=false,Allowed=false;
                if (!Store.TryReadFaction(Army.FactionId,Exists,Faction,Error) || !Exists) return false;
                Allowed=Faction.LeaderRulerId==Request.IssuerId;
                if (!Allowed && Faction.LeaderRulerId.IsValid() && Request.TerritoryId.IsValid() &&
                    !FOGSovereigntyService(Store).HasDelegatedPermission(Faction.LeaderRulerId,Request.IssuerId,
                        Request.TerritoryId,TEXT("military"),At,Allowed,Error)) return false;
                Row->SetBoolField(TEXT("authority"),Allowed); Put(Row,TEXT("leader"),Faction.LeaderRulerId);
                if (!Allowed) Block(TEXT("authority"));
            }
            ForceProof.Add(MakeShared<FJsonValueObject>(Row));
        }
        return true;
    };
    if (!CaptureForces(Candidate.Armies,true) || !CaptureForces(Opposing,false)) return false;
    FString Denied;
    if (!OGMilitaryAdmission::Admit(Store,Request,Candidate.Armies,At,{},Denied,Error)) return false;
    if (!Denied.IsEmpty()) Block(TEXT("enrollment"));
    Witness->SetArrayField(TEXT("forces"),ForceProof);
    bool Available=false;
    if (!ForcesAvailable(Store,{},Candidate.Armies,Available,Error)) return false;
    Witness->SetBoolField(TEXT("available"),Available); Candidate.bForcesAvailable=Available;
    TSharedPtr<FJsonObject> Objective;
    if (!OGMilitaryObjectives::Choose(Store,Request,Definition->Plan,War,At,Objective,Denied,Error)) return false;
    if (!Denied.IsEmpty()) Block(TEXT("objective"));
    if (Objective) Witness->SetObjectField(TEXT("objective_state"),Objective);
    for (const auto& Id:Request.FacilityIds)
    {
        FName Kind; FString State; int64 Revision=0;
        if (!Store.TryReadEntity(Id,Found,Kind,State,Revision,Error) || !Found) return false;
        Witness->SetStringField(TEXT("facility:")+Id.ToString(),State);
    }
    const auto& Phase=Definition->Plan.Phases[0]; Candidate.InitialDurationTicks=Phase.DurationTicks;
    Candidate.bLocalDuration=Phase.bLocalDuration; Candidate.bAwaitsPhysicalOutcome=Phase.bResolveOnPhysicalCombatReceipt;
    TMap<FOGContentId,int64> Costs;
    for (const auto& Cost:Phase.Costs)
    {
        auto& Amount=Costs.FindOrAdd(Cost.ResourceId);
        if (Cost.Amount<0 || Amount>MAX_int64-Cost.Amount) { Error=TEXT("Military costs exceed exact representation."); return false; }
        Amount+=Cost.Amount;
    }
    TArray<FOGContentId> Keys; Costs.GetKeys(Keys); Keys.Sort([](const auto& A,const auto& B){return A.ToString()<B.ToString();});
    TArray<TSharedPtr<FJsonValue>> CostProof;
    for (const auto& Id:Keys)
    {
        FOGProjectResourceCost Cost; Cost.ResourceId=Id; Cost.Amount=Costs.FindChecked(Id); Candidate.InitialCosts.Add(Cost);
        int64 Balance=0; if (!Store.TryReadResourceBalance(Request.IssuerId,Id,Found,Balance,Error,At)) return false;
        Candidate.ResourceBalances.Add(Id,Balance);
        auto Row=MakeShared<FJsonObject>(); Row->SetStringField(TEXT("resource"),Id.ToString());
        PutTick(Row,TEXT("amount"),Cost.Amount); PutTick(Row,TEXT("balance"),Balance); CostProof.Add(MakeShared<FJsonValueObject>(Row));
        // Insufficient stock may lawfully admit an order waiting for its phase.
        // Preserve that operation; the interface explains that payment is pending.
    }
    Witness->SetArrayField(TEXT("costs"),CostProof);
    FOGCanonicalReadStamp After;
    if (!Store.TryGetCanonicalReadStamp(After) || After!=Stamp)
    { Error=TEXT("The military state changed during review."); return false; }
    // The strategic command retains its input on a durable receipt. Keep
    // unseen enemy capabilities and facility state inside the service.
    if (Candidate.BlockedReason==TEXT("authority") || Candidate.BlockedReason==TEXT("enrollment"))
    {
        Candidate.Armies.Reset(); Candidate.Capabilities.Reset(); Candidate.InitialCosts.Reset();
        Candidate.ResourceBalances.Reset(); Candidate.bForcesAvailable=false;
    }
    Candidate.Witness=OGMilitaryObjectives::Fingerprint(Json(Witness)); Out=MoveTemp(Candidate); return true;
}

bool FOGFactionWarService::StartMilitaryOperation(const FOGMilitaryOperationRequest& Request,int64 WorldTick,
    FOGEntityId& OutOperationId,int64& OutDueWorldTick,FString& Error)
{
    OutOperationId={}; OutDueWorldTick=INDEX_NONE; Error.Reset();
    auto* Library=UOGDefinitionLibrary::Get();
    auto* Definition=Library ? Cast<UOGMilitaryOperationDefinition>(Library->Resolve(TEXT("world.military_operation"),Request.DefinitionId)) : nullptr;
    if (!Definition || !Definition->ValidateDefinition(Error) || WorldTick<0 || !Request.IssuerId.IsValid())
    { if (Error.IsEmpty()) Error=TEXT("Military operation requires an installed authored definition and issuer."); return false; }
    if (!Store.BeginTransaction(Error)) return false;
    bool Committed=false; ON_SCOPE_EXIT { if (!Committed) { FString RollbackError; Store.RollbackTransaction(RollbackError); } };
    TArray<FOGArmyRecord> Own,Opposing; FOGWarRecord War;
    if (!ReadArmies(Store,Request.ArmyIds,Own,Error) || !ReadArmies(Store,Request.OpposingArmyIds,Opposing,Error) ||
        !ReadWarSide(Store,Request.WarId,Own,Opposing,War,Error)) return false;
    const FOGEntityId Operation=FOGEntityId::NewId();
    auto State=MakeShared<FJsonObject>();
    FString Denied;
    if (!OGMilitaryAdmission::Admit(Store,Request,Own,WorldTick,State,Denied,Error)) return false;
    if (War.StartWorldTick>WorldTick || !Denied.IsEmpty())
    { Error=Denied.IsEmpty()?TEXT("The War has not yet started."):Denied; return false; }
    TSharedPtr<FJsonObject> Objective;
    if (!OGMilitaryObjectives::Choose(Store,Request,Definition->Plan,War,WorldTick,Objective,Denied,Error)) return false;
    if (!Denied.IsEmpty()) { Error=Denied; return false; }
    if (Objective) State->SetObjectField(TEXT("objective_choice_v1"),Objective);
    if (!Request.ObjectiveScope.IsNone()) State->SetStringField(TEXT("objective_scope"),Request.ObjectiveScope.ToString());
    if (Request.bDeclareObjective) State->SetBoolField(TEXT("declare_objective"),true);
    State->SetStringField(TEXT("schema"),TEXT("military_operation.v1"));
    State->SetStringField(TEXT("status"),TEXT("active"));
    State->SetStringField(TEXT("definition_id"),Request.DefinitionId.ToString());
    Put(State,TEXT("owner_id"),Request.IssuerId); Put(State,TEXT("war_id"),Request.WarId);
    Put(State,TEXT("front_id"),Request.FrontId); Put(State,TEXT("territory_id"),Request.TerritoryId);
    Put(State,TEXT("location_id"),Request.LocationId);
    State->SetStringField(TEXT("objective_id"),Request.ObjectiveId.ToString());
    PutIds(State,TEXT("army_ids"),Request.ArmyIds); PutIds(State,TEXT("opposing_army_ids"),Request.OpposingArmyIds);
    PutIds(State,TEXT("facility_ids"),Request.FacilityIds);
    PutTick(State,TEXT("created_tick"),WorldTick); PutTick(State,TEXT("sequence"),0);
    PutTick(State,TEXT("phase_start_tick"),WorldTick); State->SetNumberField(TEXT("phase_index"),0);
    State->SetNumberField(TEXT("maximum_loss_bps"),Definition->Plan.MaximumOfflineNewLossBps);
    FOGEntityId OrderId=Request.OrderId;
    if (!OrderId.IsValid() && !IssueWarOrder(Request.WarId,Request.FrontId,Request.IssuerId,Own[0].ArmyId,
        Request.DefinitionId,Json(State),WorldTick,OrderId,Error)) return false;
    Put(State,TEXT("order_id"),OrderId);
    FString PlanJson;
    if (!FJsonObjectConverter::UStructToJsonObjectString(Definition->Plan,PlanJson))
    { Error=TEXT("Military plan snapshot could not be retained."); return false; }
    State->SetStringField(TEXT("plan_json"),PlanJson);
    TSharedPtr<FJsonObject> DefinitionProvenance;
    if (!FOGStrategicRuleExecution::CaptureDefinitionProvenance(Store,*Definition,nullptr,DefinitionProvenance,Error)) return false;
    State->SetObjectField(TEXT("definition_provenance"),DefinitionProvenance);
    if (!CommandStart(Store,Definition->Plan,State,Operation,Own,Opposing,WorldTick,OutDueWorldTick,Error)) return false;
    auto Payload=MakeShared<FJsonObject>(); Put(Payload,TEXT("operation_id"),Operation);
    Payload->SetStringField(TEXT("definition_id"),Request.DefinitionId.ToString());
    const auto Status=State->GetStringField(TEXT("status"));
    Payload->SetStringField(TEXT("status"),Status); Payload->SetStringField(TEXT("decision_id"),State->GetStringField(TEXT("command_decision")));
    if (Status==TEXT("active")) Payload->SetStringField(TEXT("phase_id"),State->GetStringField(TEXT("phase_id")));
    Payload->SetObjectField(TEXT("facts"),State->GetObjectField(TEXT("command_facts")));
    FString WaitingReason; if (State->TryGetStringField(TEXT("waiting_reason"),WaitingReason)) Payload->SetStringField(TEXT("reason"),WaitingReason);
    FOGEntityId EventId;
    const FName OrderState=Status==TEXT("active") ? FName(TEXT("executing")) : Status==TEXT("refused") ? FName(TEXT("refused")) : FName(TEXT("delayed"));
    const auto Reserved=OGMilitaryWait::Reserve(State,Payload,OutDueWorldTick);
    if (!OGMilitaryObjectives::PublishPaid(Store,Operation,State,Payload,Error) ||
        !Write(Store,Operation,TEXT("military_operation"),State,WorldTick,WorldTick,Error) ||
        !RecordWarOrderOutcome(OrderId,OrderState,Json(Payload),WorldTick,Error) ||
        !Emit(Store,Status==TEXT("active") ? FName(TEXT("war.operation_started")) : FName(TEXT("war.command_decided")),Operation,WorldTick,Payload,{Request.WarId,OrderId},EventId,Error,
            Reserved) ||
        !Store.CommitTransaction(Error)) return false;
    Committed=true; OutOperationId=Operation; return true;
}

bool FOGFactionWarService::RefreshMilitaryDeadline(const FOGEntityId& OperationId,int64 WorldTick,FString& Error)
{
    TSharedPtr<FJsonObject> State; int64 Created=0,Due=-1,Start=0,Duration=0;
    if (!Read(Store,OperationId,TEXT("military_operation"),State,Created,Error) || !Tick(State,TEXT("next_due_tick"),Due,Error)) return false;
    if (Due<0) return true;
    const auto Status=State->GetStringField(TEXT("status"));
    if (Status!=TEXT("active") && Status!=TEXT("awaiting_phase") &&
        Status!=TEXT("awaiting_command") && Status!=TEXT("awaiting_outcome")) return true;
    const bool Pending=State->HasField(TEXT("physical_resolution_pending"));
    const bool Legacy=Pending && !State->HasField(TEXT("physical_intervention_v1")) &&
        !State->HasField(TEXT("phase_admission_receipt_id"));
    if (Pending && !Legacy)
    {
        bool Requested=false;
        if ((Status!=TEXT("active") && Status!=TEXT("awaiting_outcome")) ||
            !State->TryGetBoolField(TEXT("physical_resolution_pending"),Requested) || !Requested ||
            !State->HasField(TEXT("physical_intervention_v1")) || !Id(State,TEXT("phase_admission_receipt_id")).IsValid())
        { Error=TEXT("The early military deadline is missing its paid phase or intervention."); return false; }
        return true;
    }
    bool Local=false; FString Timer;
    State->TryGetStringField(TEXT("timer_kind"),Timer);
    if (Timer==TEXT("owner_reconsideration")) return true;
    if (Timer==TEXT("admission"))
    {
        if (!Legacy) return true;
        if (!Tick(State,TEXT("phase_start_tick"),Start,Error)) return false;
    }
    else if (Timer==TEXT("wait"))
    {
        if (!Tick(State,TEXT("wait_start_tick"),Start,Error) || !Tick(State,TEXT("wait_duration_ticks"),Duration,Error)) return false;
        State->TryGetBoolField(TEXT("wait_local_duration"),Local);
    }
    else
    {
        FOGMilitaryOperationPlan Plan;
        if (!FJsonObjectConverter::JsonObjectStringToUStruct(State->GetStringField(TEXT("plan_json")),&Plan,0,0)) return false;
        const int32 Index=static_cast<int32>(State->GetNumberField(TEXT("phase_index")));
        if (!Plan.Phases.IsValidIndex(Index) || !Tick(State,TEXT("phase_start_tick"),Start,Error)) return false;
        Duration=Plan.Phases[Index].DurationTicks; Local=Plan.Phases[Index].bLocalDuration;
    }
    if (!Local && !Legacy) return true;
    int64 Projected=Timer==TEXT("wait") ? INDEX_NONE : Start;
    if (WorldTick<Start) return true;
    if (Duration<0) { Error=TEXT("The retained military timer has a negative duration."); return false; }
    if (Duration>0 && !Deadline(Store,Id(State,TEXT("location_id")),Start,Duration,Local,Projected,Error)) return false;
    if (Projected==Due && !Legacy) return true;
    if (Legacy)
    {
        // A pre-binding shortcut might reflect a passive kit/party event.
        // Restore the original phase or waiting timer (including zero-retry
        // parking), not a newly invented deadline. Immutable history stays.
        int64 Sequence=0;
        if (!Tick(State,TEXT("sequence"),Sequence,Error) || Sequence<0 || Sequence==MAX_int64)
        { Error=TEXT("The military timer cannot retire its prior observation."); return false; }
        OGMilitaryIntervention::Retire(State);
        PutTick(State,TEXT("sequence"),Sequence+1);
    }
    PutTick(State,TEXT("next_due_tick"),Projected);
    // Reprojection does not execute gameplay or advance the operation's causal observation.
    return Store.UpsertEntity(OperationId,TEXT("military_operation"),Created,Json(State),Error);
}

bool FOGFactionWarService::DescribeMilitaryConsequences(const FOGEntityId& OperationId,int64 WorldTick,bool bOffline,
    TSharedPtr<FJsonObject>& Out,FString& Error)
{
    Out=ConsequenceAssessment({},0,0,false);
    TSharedPtr<FJsonObject> State; int64 Created=0,Due=-1;
    if (!Read(Store,OperationId,TEXT("military_operation"),State,Created,Error) || !Tick(State,TEXT("next_due_tick"),Due,Error)) return false;
    const auto Status=State->GetStringField(TEXT("status"));
    if (Due<0 || WorldTick<Due || (Status!=TEXT("active") && Status!=TEXT("awaiting_outcome") &&
        Status!=TEXT("awaiting_phase") && Status!=TEXT("awaiting_command"))) return true;
    FOGMilitaryOperationPlan Plan;
    if (!FJsonObjectConverter::JsonObjectStringToUStruct(State->GetStringField(TEXT("plan_json")),&Plan,0,0)) return false;
    const int32 Index=static_cast<int32>(State->GetNumberField(TEXT("phase_index")));
    if (!Plan.Phases.IsValidIndex(Index)) { Error=TEXT("Military assessment has lost its authored phase."); return false; }
    const auto& Phase=Plan.Phases[Index];
    TArray<FOGEntityId> OwnIds,OpponentIds; TArray<FOGArmyRecord> Own,Opposing;
    if (!Ids(State,TEXT("army_ids"),OwnIds,Error) || !Ids(State,TEXT("opposing_army_ids"),OpponentIds,Error) ||
        !ReadArmies(Store,OwnIds,Own,Error) || !ReadArmies(Store,OpponentIds,Opposing,Error)) return false;
    bool Found=false; FOGWarRecord War;
    if (!Store.TryReadWar(Id(State,TEXT("war_id")),Found,War,Error) || !Found) return false;
    if (War.Status!=EOGWarStatus::Active || !ForcesOnWarSides(War,Own,Opposing)) return true;
    if (Status==TEXT("awaiting_command") || Status==TEXT("awaiting_phase"))
    {
        FString Denied;
        if (!OGMilitaryAdmission::Continue(Store,OperationId,State,Own,WorldTick,Denied,Error)) return false;
        if (!Denied.IsEmpty()) return true; // An interruption, not an unpaid debit.
        if (Status==TEXT("awaiting_phase"))
        {
            bool Available=false;
            if (!ForcesAvailable(Store,OperationId,Own,Available,Error)) return false;
            if (!Available) return true;
        }
    }
    auto Context=MilitaryContext(State,OperationId,Own,Opposing,WorldTick); Context.Facts->SetBoolField(TEXT("offline"),bOffline);
    TSet<FOGEntityId> Scopes;
    if (Status==TEXT("awaiting_phase") || Status==TEXT("awaiting_command"))
    {
        bool Eligible=true,Resources=false;
        if (Status==TEXT("awaiting_command"))
        {
            bool Authority=false,Available=false;
            if (!Condition(Store,Plan.CommandRequirementsJson,Context,Authority,Error) || !ForcesAvailable(Store,OperationId,Own,Available,Error)) return false;
            Context.Facts->SetBoolField(TEXT("command_requirements_satisfied"),Authority);
            Context.Facts->SetBoolField(TEXT("forces_available"),Available);
            Eligible=Authority && Available;
            if (!Plan.CommandDecisions.IsEmpty())
            {
                bool Execute=false;
                for (const auto& Decision:Plan.CommandDecisions)
                {
                    bool Match=false;
                    if (!Condition(Store,Decision.RequirementsJson,Context,Match,Error)) return false;
                    if (Match && !CompareCapabilities(Store,Own,Opposing,Plan.NamedContributions,Context,Decision.Comparisons,Match,Error)) return false;
                    if (Match) { Execute=Decision.Response==TEXT("execute"); break; }
                }
                Eligible&=Execute;
            }
        }
        bool Prerequisite=false;
        if (!Condition(Store,Phase.RequirementsJson,Context,Prerequisite,Error) ||
            !CanConsume(Store,Context.ActorId,Phase.Costs,WorldTick,Resources,Error)) return false;
        if (Eligible && Prerequisite && Resources && Phase.Costs.ContainsByPredicate([](const auto& Cost){return Cost.Amount>0;})) Scopes.Add(Context.ActorId);
        Out=ConsequenceAssessment(Scopes,Phase.RequestedIrreversibleLossBps,Plan.MaximumOfflineNewLossBps,Phase.bProtectedCollapse);
        return true;
    }
    const FOGMilitaryOutcomeRule* Selected=nullptr;
    if (!SelectMilitaryOutcome(Store,Plan,Phase,State,OperationId,Own,Opposing,WorldTick,bOffline,Context,Selected,Error)) return false;
    if (!Selected) return true;
    FPreparedMilitaryConsequences Prepared;
    if (!PrepareMilitaryConsequences(Store,State,OperationId,*Selected,Own,Opposing,Context,Prepared,Error)) return false;
    for (const auto& Change:Selected->ArmyConsequences)
    {
        for (const auto& Army:(Change.bOpposingSide ? Opposing : Own))
        {
            bool Loss=Fraction(Army.Headcount,Change.CasualtyBps)>0 || (Army.Headcount>0 && Change.AdditionalCasualties>0) ||
                (Army.State!=Change.State && (Change.State==TEXT("destroyed") || Change.State==TEXT("captured") || Change.State==TEXT("missing"))) ||
                Change.ConsumedResources.ContainsByPredicate([](const auto& Cost){return Cost.Amount>0;});
            if (!Change.Capabilities.IsEmpty())
            {
                TArray<FOGArmyCapabilityRecord> Capabilities;
                if (!Store.ListArmyCapabilities(Army.ArmyId,Capabilities,Error)) return false;
                for (const auto& Update:Change.Capabilities)
                    if (const auto* Current=Capabilities.FindByPredicate([&](const auto& C){return C.CapabilityId==Update.CapabilityId;}))
                        Loss|=Update.RetainedBps<10000 && Current->Magnitude.GetSign()>0;
            }
            if (Loss) { FOGEntityId Owner; if (!ArmyConsequenceOwner(Store,Army,Owner,Error)) return false; Scopes.Add(Owner); }
        }
    }
    if (!CollectPreparedMilitaryOwners(Store,Prepared,Own,Opposing,WorldTick,Scopes,Error)) return false;
    Out=ConsequenceAssessment(Scopes,Phase.RequestedIrreversibleLossBps,Plan.MaximumOfflineNewLossBps,Phase.bProtectedCollapse);
    Out->SetObjectField(TEXT("due_state_inputs"),Context.Facts);
    Out->SetArrayField(TEXT("territorial_outcomes"),Prepared.Territorial); Out->SetArrayField(TEXT("facility_outcomes"),Prepared.Facilities);
    Out->SetArrayField(TEXT("withheld_territorial_outcomes"),Prepared.Withheld);
    Out->SetStringField(TEXT("outcome"),Selected->Outcome.ToString()); return true;
}

bool FOGFactionWarService::AdvanceMilitaryOperation(const FOGEntityId& OperationId,int64 WorldTick,bool bOffline,
    int64& OutNextDueWorldTick,FString& OutOutcomeJson,FString& Error)
{
    OutNextDueWorldTick=INDEX_NONE; OutOutcomeJson=TEXT("{\"effects_applied\":false}"); Error.Reset();
    if (!Store.BeginTransaction(Error)) return false;
    bool Committed=false; ON_SCOPE_EXIT { if (!Committed) { FString RollbackError; Store.RollbackTransaction(RollbackError); } };
    TSharedPtr<FJsonObject> State; int64 Created=0,Updated=0,Due=0,PhaseStartTick=0,Sequence=0;
    if (!Read(Store,OperationId,TEXT("military_operation"),State,Created,Error) ||
        !Tick(State,TEXT("updated_tick"),Updated,Error) || !Tick(State,TEXT("next_due_tick"),Due,Error) ||
        !Tick(State,TEXT("phase_start_tick"),PhaseStartTick,Error) || !Tick(State,TEXT("sequence"),Sequence,Error)) return false;
    if (WorldTick<Updated) { Error=TEXT("Military execution cannot reverse retained chronology."); return false; }
    const auto Status=State->GetStringField(TEXT("status"));
    if (Status!=TEXT("active") && Status!=TEXT("awaiting_command") && Status!=TEXT("awaiting_phase") && Status!=TEXT("awaiting_outcome"))
    {
        State->TryGetStringField(TEXT("last_outcome_json"),OutOutcomeJson);
        TSharedPtr<FJsonObject> Previous;
        if (!Parse(OutOutcomeJson,Previous,Error)) return false;
        Previous->SetBoolField(TEXT("effects_applied"),false); OutOutcomeJson=Json(Previous);
        if (!Store.CommitTransaction(Error)) return false; Committed=true; return true;
    }
    if (Due<0 || WorldTick<Due) { OutNextDueWorldTick=Due; if (!Store.CommitTransaction(Error)) return false; Committed=true; return true; }
    if (!OGMilitaryWait::ConsumeOwnerWake(Store,OperationId,State,Due,Error)) return false;
    FOGMilitaryOperationPlan Plan;
    if (!FJsonObjectConverter::JsonObjectStringToUStruct(State->GetStringField(TEXT("plan_json")),&Plan,0,0))
    { Error=TEXT("Retained military plan cannot be recovered."); return false; }
    const int32 PhaseIndex=static_cast<int32>(State->GetNumberField(TEXT("phase_index")));
    if (!Plan.Phases.IsValidIndex(PhaseIndex)) { Error=TEXT("Retained military phase is absent."); return false; }
    const auto& Phase=Plan.Phases[PhaseIndex];
    TArray<FOGEntityId> OwnIds,OpponentIds; TArray<FOGArmyRecord> Own,Opposing;
    if (!Ids(State,TEXT("army_ids"),OwnIds,Error) || !Ids(State,TEXT("opposing_army_ids"),OpponentIds,Error) ||
        !ReadArmies(Store,OwnIds,Own,Error) || !ReadArmies(Store,OpponentIds,Opposing,Error)) return false;
    FOGWarRecord War; bool Found=false;
    if (!Store.TryReadWar(Id(State,TEXT("war_id")),Found,War,Error)) return false;
    if (!Found) { Error=TEXT("Military operation's persistent War is absent."); return false; }
    const bool Participating=War.Status==EOGWarStatus::Active && ForcesOnWarSides(War,Own,Opposing);
    FString Denied;
    if (Participating && (Status==TEXT("awaiting_command") || Status==TEXT("awaiting_phase")) &&
        !OGMilitaryAdmission::Continue(Store,OperationId,State,Own,WorldTick,Denied,Error)) return false;
    if (!Participating || !Denied.IsEmpty())
    {
        State->SetStringField(TEXT("status"),TEXT("interrupted")); PutTick(State,TEXT("next_due_tick"),INDEX_NONE);
        OGMilitaryIntervention::Retire(State);
        auto Outcome=MakeShared<FJsonObject>(); Outcome->SetStringField(TEXT("outcome"),TEXT("war_already_resolved"));
        if (War.Status==EOGWarStatus::Active) Outcome->SetStringField(TEXT("outcome"),TEXT("war_participation_changed"));
        if (!Denied.IsEmpty())
        {
            Outcome->SetStringField(TEXT("outcome"),TEXT("command_scope_changed"));
            Outcome->SetStringField(TEXT("reason"),Denied);
        }
        Outcome->SetBoolField(TEXT("effects_applied"),false);
        // A delayed command never reserved the force. In particular it
        // must not release another operation's still-live deployment.
        for (auto& Army:Own) if (Status!=TEXT("awaiting_command") && Army.State==TEXT("deployed"))
        {
            FOGEntityId Scope;
            if (!OGMilitaryAdmission::EnrolledScope(State,Army,Scope)) continue;
            bool Free=false;
            if (!ForcesAvailable(Store,OperationId,{Army},Free,Error)) return false;
            if (Free) { Army.State=TEXT("ready"); if (!Store.UpsertArmy(Army,WorldTick,Error)) return false; }
        }
        Put(Outcome,TEXT("operation_id"),OperationId); OutOutcomeJson=Json(Outcome); State->SetStringField(TEXT("last_outcome_json"),OutOutcomeJson);
        FOGEntityId EventId;
        if (!Write(Store,OperationId,TEXT("military_operation"),State,Created,WorldTick,Error) ||
            !RecordWarOrderOutcome(Id(State,TEXT("order_id")),TEXT("interrupted"),OutOutcomeJson,WorldTick,Error) ||
            !Emit(Store,TEXT("war.operation_interrupted"),OperationId,WorldTick,Outcome,{War.WarId},EventId,Error) ||
            !Store.CommitTransaction(Error)) return false;
        Committed=true; return true;
    }
    if (Status==TEXT("awaiting_command") || Status==TEXT("awaiting_phase"))
    {
        if (Status==TEXT("awaiting_command"))
        {
            if (!ReadWarSide(Store,War.WarId,Own,Opposing,War,Error) ||
                !CommandStart(Store,Plan,State,OperationId,Own,Opposing,WorldTick,OutNextDueWorldTick,Error)) return false;
        }
        else if (!PhaseStart(Store,Plan,State,OperationId,Own,Opposing,PhaseIndex,WorldTick,OutNextDueWorldTick,Error)) return false;
        const auto Current=State->GetStringField(TEXT("status"));
        auto Payload=MakeShared<FJsonObject>(); Put(Payload,TEXT("operation_id"),OperationId);
        Payload->SetStringField(TEXT("outcome"),Current); Payload->SetStringField(TEXT("phase_id"),Phase.PhaseId.ToString());
        Payload->SetBoolField(TEXT("effects_applied"),Current==TEXT("active") && Phase.Costs.ContainsByPredicate([](const auto& Cost){return Cost.Amount>0;}));
        FString Reason; if (State->TryGetStringField(TEXT("waiting_reason"),Reason)) Payload->SetStringField(TEXT("reason"),Reason);
        const auto Reserved=OGMilitaryWait::Reserve(State,Payload,OutNextDueWorldTick);
        if (!OGMilitaryObjectives::PublishPaid(Store,OperationId,State,Payload,Error)) return false;
        OutOutcomeJson=Json(Payload); State->SetStringField(TEXT("last_outcome_json"),OutOutcomeJson);
        const FName OrderState=Current==TEXT("active") ? FName(TEXT("executing")) : Current==TEXT("refused") ? FName(TEXT("refused")) : FName(TEXT("delayed"));
        if (Sequence==MAX_int64) { Error=TEXT("Military command history is exhausted."); return false; }
        PutTick(State,TEXT("sequence"),Sequence+1);
        FOGEntityId EventId;
        if (!Write(Store,OperationId,TEXT("military_operation"),State,Created,WorldTick,Error) ||
            !RecordWarOrderOutcome(Id(State,TEXT("order_id")),OrderState,OutOutcomeJson,WorldTick,Error) ||
            !Emit(Store,TEXT("war.operation_reconsidered"),OperationId,WorldTick,Payload,{War.WarId,Id(State,TEXT("order_id"))},EventId,Error,
                Reserved) ||
            !Store.CommitTransaction(Error)) return false;
        Committed=true; return true;
    }
    int64 ReprojectedDue=0;
    if (Status==TEXT("active") &&
        !Deadline(Store,Id(State,TEXT("location_id")),PhaseStartTick,Phase.DurationTicks,Phase.bLocalDuration,ReprojectedDue,Error)) return false;
    bool Requested=false;
    const bool EarlyPhysical=Phase.bResolveOnPhysicalCombatReceipt &&
        Id(State,TEXT("phase_admission_receipt_id")).IsValid() && State->HasField(TEXT("physical_intervention_v1")) &&
        Id(State,TEXT("physical_outcome_id")).IsValid() &&
        State->TryGetBoolField(TEXT("physical_resolution_pending"),Requested) && Requested;
    if (Status==TEXT("active") && WorldTick<ReprojectedDue && !EarlyPhysical)
    {
        PutTick(State,TEXT("next_due_tick"),ReprojectedDue);
        if (!Write(Store,OperationId,TEXT("military_operation"),State,Created,WorldTick,Error) || !Store.CommitTransaction(Error)) return false;
        OutNextDueWorldTick=ReprojectedDue; Committed=true; return true;
    }
    FOGStrategicRuleContext Context;
    const FOGMilitaryOutcomeRule* Selected=nullptr;
    if (!SelectMilitaryOutcome(Store,Plan,Phase,State,OperationId,Own,Opposing,WorldTick,bOffline,Context,Selected,Error)) return false;
    if (!Selected)
    {
        if (!SuspendMilitary(Store,State,TEXT("awaiting_outcome"),TEXT("No authored outcome currently matches actual capabilities and circumstances."),
            WorldTick,Phase.ReevaluationDelayTicks,Phase.bLocalDuration,OutNextDueWorldTick,Error)) return false;
        auto Waiting=MakeShared<FJsonObject>(); Put(Waiting,TEXT("operation_id"),OperationId);
        Waiting->SetStringField(TEXT("outcome"),TEXT("unresolved")); Waiting->SetObjectField(TEXT("facts"),Context.Facts);
        Waiting->SetBoolField(TEXT("effects_applied"),false);
        // The current wake was consumed even when no outcome matched.
        // A later intervention in the same World tick needs a distinct
        // Director ticket and must not inherit the earlier early wake.
        State->RemoveField(TEXT("physical_resolution_pending"));
        const auto Reserved=OGMilitaryWait::Reserve(State,Waiting,OutNextDueWorldTick);
        if (Sequence==MAX_int64) { Error=TEXT("Military operation history sequence is exhausted."); return false; }
        PutTick(State,TEXT("sequence"),Sequence+1);
        OutOutcomeJson=Json(Waiting); State->SetStringField(TEXT("last_outcome_json"),OutOutcomeJson);
        FOGEntityId EventId;
        if (!Write(Store,OperationId,TEXT("military_operation"),State,Created,WorldTick,Error) ||
            !RecordWarOrderOutcome(Id(State,TEXT("order_id")),TEXT("delayed"),OutOutcomeJson,WorldTick,Error) ||
            !Emit(Store,TEXT("war.operation_unresolved"),OperationId,WorldTick,Waiting,{War.WarId},EventId,Error,Reserved) ||
            !Store.CommitTransaction(Error)) return false;
        Committed=true; return true;
    }
    auto Payload=MakeShared<FJsonObject>();
    Put(Payload,TEXT("operation_id"),OperationId); Put(Payload,TEXT("war_id"),War.WarId);
    Put(Payload,TEXT("order_id"),Id(State,TEXT("order_id"))); Put(Payload,TEXT("front_id"),Id(State,TEXT("front_id")));
    Payload->SetStringField(TEXT("definition_id"),State->GetStringField(TEXT("definition_id")));
    Payload->SetStringField(TEXT("phase_id"),Phase.PhaseId.ToString()); Payload->SetStringField(TEXT("outcome"),Selected->Outcome.ToString());
    PutTick(Payload,TEXT("sequence"),Sequence); Payload->SetBoolField(TEXT("offline"),bOffline);
    FPreparedMilitaryConsequences Prepared;
    if (!PrepareMilitaryConsequences(Store,State,OperationId,*Selected,Own,Opposing,Context,Prepared,Error)) return false;
    Payload->SetObjectField(TEXT("world_state_inputs"),Context.Facts);
    if (const auto Action=Context.Bindings.FindRef(TEXT("physical_outcome")); Action.IsValid())
        Put(Payload,TEXT("physical_outcome_id"),Action);
    Put(Payload,TEXT("actor_id"),Context.ActorId); Put(Payload,TEXT("ruler_id"),Context.Bindings.FindRef(TEXT("ruler")));
    Put(Payload,TEXT("location_id"),Context.LocationId); Put(Payload,TEXT("territory_id"),Context.TerritoryId);
    Payload->SetArrayField(TEXT("withheld_territorial_outcomes"),Prepared.Withheld);
    TArray<TSharedPtr<FJsonValue>> MilitaryChanges;
    bool EffectsApplied=false;
    for (const auto& Change:Selected->ArmyConsequences)
    {
        auto& Side=Change.bOpposingSide ? Opposing : Own;
        for (auto& Army:Side)
        {
            const auto BeforeHeadcount=Army.Headcount; const auto BeforeState=Army.State;
            TSharedPtr<FJsonObject> Evidence;
            if (!ChangeArmy(Store,Army,Change,WorldTick,Evidence,Error)) return false;
            EffectsApplied|=Army.Headcount<BeforeHeadcount ||
                (Army.State!=BeforeState && (Army.State==TEXT("destroyed") || Army.State==TEXT("captured") || Army.State==TEXT("missing"))) ||
                Change.ConsumedResources.ContainsByPredicate([](const auto& Cost){return Cost.Amount>0;}) ||
                Change.Capabilities.ContainsByPredicate([](const auto& Capability){return Capability.RetainedBps<10000;});
            MilitaryChanges.Add(MakeShared<FJsonValueObject>(Evidence));
        }
    }
    Payload->SetArrayField(TEXT("army_consequences"),MilitaryChanges);
    const auto& Territorial=Prepared.Territorial;
    Payload->SetArrayField(TEXT("territorial_outcomes"),Territorial);
    const auto& Facilities=Prepared.Facilities;
    Payload->SetArrayField(TEXT("facility_outcomes"),Facilities);
    TArray<TSharedPtr<FJsonValue>> NamedOutcomes;
    for (const auto& Named:Prepared.Named)
    {
        auto Row=MakeShared<FJsonObject>(); Put(Row,TEXT("individual_id"),Named.Commander); Put(Row,TEXT("army_id"),Named.Army);
        Row->SetStringField(TEXT("injury_state"),Named.State.ToString()); Row->SetNumberField(TEXT("severity_bps"),Named.Severity);
        NamedOutcomes.Add(MakeShared<FJsonValueObject>(Row));
    }
    Payload->SetArrayField(TEXT("named_consequences"),NamedOutcomes);
    const auto Engagement=FOGEntityId::NewId(); bool ObjectiveChanged=false;
    if (!OGMilitaryObjectives::Resolve(Store,OperationId,Engagement,State,*Selected,Payload,ObjectiveChanged,Error)) return false;
    EffectsApplied|=ObjectiveChanged;
    Payload->SetBoolField(TEXT("effects_applied"),EffectsApplied || !Territorial.IsEmpty() || !Facilities.IsEmpty() ||
        Prepared.Named.ContainsByPredicate([](const auto& Injury){return Injury.Severity>0;}));
    FOGEntityId EventId;
    TArray<FOGEntityId> Related={War.WarId,Id(State,TEXT("order_id"))}; Related.Append(OwnIds); Related.Append(OpponentIds);
    for (const auto& Entity:{Context.ActorId,Context.Bindings.FindRef(TEXT("ruler")),Context.LocationId,Context.TerritoryId})
        if (Entity.IsValid()) Related.AddUnique(Entity);
    TArray<FOGEntityId> NamedParticipants;
    for (const auto& Army:Own) for (const auto& Commander:Army.CommanderEntityIds) NamedParticipants.AddUnique(Commander);
    for (const auto& Army:Opposing) for (const auto& Commander:Army.CommanderEntityIds) NamedParticipants.AddUnique(Commander);
    PutIds(Payload,TEXT("named_participant_ids"),NamedParticipants); Related.Append(NamedParticipants);
    if (!Emit(Store,TEXT("war.engagement_resolved"),OperationId,WorldTick,Payload,Related,EventId,Error,Engagement)) return false;
    for (const auto& Named:Prepared.Named)
    {
        FOGFoundationCharacterContext Character; Character.EntityId=Named.Commander;
        if (!FOGFoundationCharacterRuntime(Store).SetInjury(Character,Named.State,Named.Severity,EventId,WorldTick,Error)) return false;
        EffectsApplied|=Named.Severity>0;
    }
    for (int32 Index=0;Index<Territorial.Num();++Index)
    {
        FOGTerritoryClaimRecord Claim;
        if (!FOGTerritoryControlService(Store).ApplyResolvedOutcome(EventId,Index,WorldTick,
            FOGStrategicRuleExecution::CalendarResolver(),Claim,Error)) return false;
    }
    for (int32 Index=0;Index<Facilities.Num();++Index)
    {
        FOGEntityId Receipt;
        if (!FOGProjectService(Store).ApplyFacilityOutcome(EventId,Index,WorldTick,Receipt,Error)) return false;
    }
    if (!Selected->FrontState.IsNone() && Id(State,TEXT("front_id")).IsValid())
    {
        FOGWarFrontRecord Front;
        if (!Store.TryReadWarFront(Id(State,TEXT("front_id")),Found,Front,Error) || !Found) return false;
        if (!EvolveFront(Front.FrontId,EventId,Front.LocationId,Front.RealityId,Selected->FrontState,WorldTick,Error)) return false;
    }
    Put(Payload,TEXT("event_id"),EventId);
    const int32 Next=Selected->NextPhase==INDEX_NONE ? PhaseIndex+1 : Selected->NextPhase;
    if (Selected->bEndOperation || Selected->bResolveWar || !Plan.Phases.IsValidIndex(Next))
    {
        State->SetStringField(TEXT("status"),TEXT("completed")); PutTick(State,TEXT("next_due_tick"),INDEX_NONE);
        for (auto& Army:Own) if (Army.State==TEXT("deployed")) { Army.State=TEXT("ready"); if (!Store.UpsertArmy(Army,WorldTick,Error)) return false; }
    }
    else
    {
        const auto& NextPhase=Plan.Phases[Next];
        State->SetNumberField(TEXT("phase_index"),Next); State->SetStringField(TEXT("phase_id"),NextPhase.PhaseId.ToString());
        State->SetStringField(TEXT("status"),TEXT("awaiting_phase")); State->SetStringField(TEXT("timer_kind"),TEXT("admission"));
        State->SetStringField(TEXT("waiting_reason"),TEXT("The next phase awaits its actual resource and prerequisite admission."));
        PutTick(State,TEXT("phase_start_tick"),WorldTick); PutTick(State,TEXT("next_due_tick"),WorldTick);
        State->SetNumberField(TEXT("requested_loss_bps"),NextPhase.RequestedIrreversibleLossBps);
        State->SetNumberField(TEXT("maximum_loss_bps"),Plan.MaximumOfflineNewLossBps);
        State->SetBoolField(TEXT("protected_collapse"),NextPhase.bProtectedCollapse); State->SetBoolField(TEXT("causally_locked"),false);
        OutNextDueWorldTick=WorldTick;
    }
    EffectsApplied|=!Territorial.IsEmpty() || !Facilities.IsEmpty();
    Payload->SetBoolField(TEXT("effects_applied"),EffectsApplied); OutOutcomeJson=Json(Payload);
    if (Sequence==MAX_int64) { Error=TEXT("Military operation history sequence is exhausted."); return false; }
    PutTick(State,TEXT("sequence"),Sequence+1); State->SetStringField(TEXT("last_outcome_json"),OutOutcomeJson);
    OGMilitaryIntervention::Retire(State);
    const auto CurrentStatus=State->GetStringField(TEXT("status"));
    const FName OrderState=CurrentStatus==TEXT("active") ? FName(TEXT("executing")) :
        CurrentStatus==TEXT("awaiting_phase") ? FName(TEXT("delayed")) : Selected->Outcome;
    if (!Write(Store,OperationId,TEXT("military_operation"),State,Created,WorldTick,Error) ||
        !RecordWarOrderOutcome(Id(State,TEXT("order_id")),OrderState,OutOutcomeJson,WorldTick,Error)) return false;
    if (Selected->bResolveWar && !ResolveWar(War.WarId,Selected->WarStatus,WorldTick,OutOutcomeJson,Error)) return false;
    if (!Store.CommitTransaction(Error)) return false;
    Committed=true; return true;
}

bool FOGFactionWarService::StartPendingMilitaryOrder(const FOGEntityId& OrderId,int64 WorldTick,
    FOGEntityId& OutOperationId,int64& OutDueWorldTick,FString& Error)
{
    OutOperationId={}; OutDueWorldTick=INDEX_NONE; Error.Reset();
    if (!Store.BeginTransaction(Error)) return false;
    bool Committed=false; ON_SCOPE_EXIT { if (!Committed) { FString RollbackError; Store.RollbackTransaction(RollbackError); } };
    bool Found=false; FOGWarOrderRecord Order;
    if (!Store.TryReadWarOrder(OrderId,Found,Order,Error)) return false;
    if (!Found) { Error=TEXT("Military command is absent from canonical history."); return false; }
    if (Order.OutcomeState!=TEXT("pending"))
    {
        TSharedPtr<FJsonObject> Previous;
        if (!Parse(Order.OutcomeJson,Previous,Error)) return false;
        OutOperationId=Id(Previous,TEXT("operation_id"));
        if (OutOperationId.IsValid())
        {
            TSharedPtr<FJsonObject> Operation; int64 Created=0;
            if (!Read(Store,OutOperationId,TEXT("military_operation"),Operation,Created,Error) ||
                !Tick(Operation,TEXT("next_due_tick"),OutDueWorldTick,Error)) return false;
        }
        if (!Store.CommitTransaction(Error)) return false; Committed=true; return true;
    }
    FOGMilitaryOperationRequest Request;
    if (!OGMilitaryAdmission::DecodeOrder(Store,Order,Request,Error)) return false;
    FOGWarRecord War;
    if (!Store.TryReadWar(Order.WarId,Found,War,Error) || !Found) return false;
    const auto Refuse=[&](FName Outcome,const FString& Reason)
    {
        auto Payload=MakeShared<FJsonObject>(); Put(Payload,TEXT("order_id"),Order.OrderId);
        Payload->SetStringField(TEXT("outcome"),Outcome.ToString()); Payload->SetStringField(TEXT("reason"),Reason);
        if (!RecordWarOrderOutcome(Order.OrderId,Outcome,Json(Payload),WorldTick,Error) || !Store.CommitTransaction(Error)) return false;
        Committed=true; return true;
    };
    if (War.Status!=EOGWarStatus::Active) return Refuse(TEXT("interrupted"),TEXT("The actual War has already ended."));
    if (Order.IssuedWorldTick>WorldTick || War.StartWorldTick>WorldTick)
    { Error=TEXT("A pending military order cannot be advanced before its issuance or War."); return false; }
    TArray<FOGArmyRecord> Enrolled;
    TSet<FOGEntityId> Seen;
    TOptional<int32> Side;
    for (const auto& ArmyId:Request.ArmyIds)
    {
        if (Seen.Contains(ArmyId)) return Refuse(TEXT("refused"),TEXT("A force was assigned more than once."));
        Seen.Add(ArmyId);
        FOGArmyRecord Army;
        if (!Store.TryReadArmy(ArmyId,Found,Army,Error)) return false;
        if (!Found) return Refuse(TEXT("refused"),TEXT("An assigned Army does not exist in canonical state."));
        const auto* Participant=War.Participants.FindByPredicate([&](const auto& P){return P.FactionId==Army.FactionId;});
        if (!Participant || (Side.IsSet() && Side.GetValue()!=Participant->SideIndex))
            return Refuse(TEXT("refused"),TEXT("Assigned forces no longer belong to one participating War side."));
        Side=Participant->SideIndex;
        Enrolled.Add(MoveTemp(Army));
    }
    if (!Side.IsSet()) return Refuse(TEXT("refused"),TEXT("No actual force is assigned to the order."));
    for (const auto& ArmyId:Request.OpposingArmyIds)
    {
        if (Seen.Contains(ArmyId)) return Refuse(TEXT("refused"),TEXT("A force was assigned more than once."));
        Seen.Add(ArmyId);
        FOGArmyRecord Army;
        if (!Store.TryReadArmy(ArmyId,Found,Army,Error)) return false;
        if (!Found) return Refuse(TEXT("refused"),TEXT("An opposing Army no longer exists."));
        const auto* Participant=War.Participants.FindByPredicate([&](const auto& P){return P.FactionId==Army.FactionId;});
        if (!Participant || Participant->SideIndex==Side.GetValue())
            return Refuse(TEXT("refused"),TEXT("The intended adversary is no longer an opposing participant in this War."));
    }
    FString Denied;
    if (!OGMilitaryAdmission::Admit(Store,Request,Enrolled,WorldTick,{},Denied,Error)) return false;
    if (!Denied.IsEmpty()) return Refuse(TEXT("refused"),Denied);
    auto* Library=UOGDefinitionLibrary::Get();
    const auto* Definition=Library?Cast<UOGMilitaryOperationDefinition>(Library->Resolve(TEXT("world.military_operation"),Request.DefinitionId)):nullptr;
    if (!Definition || !Definition->ValidateDefinition(Error))
    { if (Error.IsEmpty()) Error=TEXT("The pending order requires its exact installed source."); return false; }
    TSharedPtr<FJsonObject> Objective;
    if (!OGMilitaryObjectives::Choose(Store,Request,Definition->Plan,War,WorldTick,Objective,Denied,Error)) return false;
    if (!Denied.IsEmpty()) return Refuse(TEXT("refused"),Denied);
    if (!StartMilitaryOperation(Request,WorldTick,OutOperationId,OutDueWorldTick,Error) || !Store.CommitTransaction(Error)) return false;
    Committed=true; return true;
}

bool FOGFactionWarService::ObservePhysicalCombatReceipt(const FOGEntityId& ReceiptId,int64 WorldTick,FString& Error)
{
    return OGMilitaryIntervention::Observe(Store,ReceiptId,WorldTick,Error);
}

bool FOGFactionWarService::EvolveFront(const FOGEntityId& FrontId,const FOGEntityId& CauseEventId,
    const FOGEntityId& LocationId,const FOGEntityId& RealityId,FName State,int64 WorldTick,FString& Error)
{
    if (!Store.BeginTransaction(Error)) return false;
    bool Committed=false; ON_SCOPE_EXIT { if (!Committed) { FString RollbackError; Store.RollbackTransaction(RollbackError); } };
    bool Found=false; FOGWarFrontRecord Front; FOGWorldEvent Cause;
    if (!Store.TryReadWarFront(FrontId,Found,Front,Error) || !Found ||
        !Store.TryReadWorldEvent(CauseEventId,Found,Cause,Error) || !Found) return false;
    if (WorldTick<Cause.WorldTick || WorldTick<Front.StartWorldTick || State.IsNone() ||
        (Cause.PrimaryEntity!=Front.WarId && !Cause.RelatedEntities.Contains(Front.WarId)))
    { Error=TEXT("Front evolution requires a causally related canonical War outcome."); return false; }
    auto Payload=MakeShared<FJsonObject>(); Put(Payload,TEXT("cause_event_id"),CauseEventId);
    Payload->SetStringField(TEXT("previous_state"),Front.State.ToString());
    Payload->SetStringField(TEXT("state"),State.ToString());
    Put(Payload,TEXT("previous_location_id"),Front.LocationId); Put(Payload,TEXT("location_id"),LocationId);
    Front.LocationId=LocationId; Front.RealityId=RealityId; Front.State=State;
    if (State==TEXT("resolved") || State==TEXT("withdrawn") || State==TEXT("collapsed"))
    { Front.bHasEndWorldTick=true; Front.EndWorldTick=WorldTick; }
    Front.StateJson=Json(Payload); FOGEntityId EventId;
    if (!Store.UpsertWarFront(Front,Front.StartWorldTick,Error) ||
        !Emit(Store,TEXT("war.front_evolved"),FrontId,WorldTick,Payload,{Front.WarId,CauseEventId},EventId,Error) ||
        !Store.CommitTransaction(Error)) return false;
    Committed=true; return true;
}
