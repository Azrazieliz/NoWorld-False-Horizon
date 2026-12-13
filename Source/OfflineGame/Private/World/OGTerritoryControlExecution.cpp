#include "World/OGTerritoryControlService.h"
#include "World/OGDomainCoreService.h"
#include "World/OGRealityGraphService.h"
#include "World/OGSovereigntyService.h"
#include "World/OGStrategicRuleExecution.h"
#include "Runtime/OGReportService.h"
#include "OGSovereigntyJson.h"

using namespace OGSovereigntyJson;

namespace
{
bool ControlProducer(FName Type)
{
    return Type==TEXT("war.engagement_resolved") || Type==TEXT("dispatch.resolved") ||
        Type==TEXT("dispatch.authored_resolved") || Type==TEXT("dispatch.gathering_resolved") ||
        Type==TEXT("project.completed") || Type==TEXT("project.phase_resolved") ||
        Type==TEXT("diplomacy.resolved") || Type==TEXT("world.strategic_resolved") ||
        Type==TEXT("sovereignty.succession_resolved") || Type==TEXT("sovereignty.appointment_resolved") ||
        Type==TEXT("territory.acquisition_resolved") || Type==TEXT("noworld.narrative.command_applied") ||
        Type==TEXT("individual.action_resolved") || Type==TEXT("individual.promoted") || Type==TEXT("individual.state_changed") ||
        Type==TEXT("individual.died") || Type==TEXT("individual.revived") || Type==TEXT("individual.recruited") ||
        Type==TEXT("individual.existentially_destroyed") || Type==TEXT("individual.regressed") ||
        Type==TEXT("individual.reincarnated") || Type==TEXT("individual.terminated") ||
        Type==TEXT("individual.released") || Type==TEXT("individual.heroified") || Type==TEXT("relationship.resolved") ||
        Type==TEXT("individual.generated") || Type==TEXT("world.exploration_resolved") || Type==TEXT("object_action_applied");
}
}

bool FOGTerritoryControlService::ResolveAcquisition(const FOGEntityId& RulerId,const FOGEntityId& TerritoryId,
    const FOGContentId& DefinitionId,const FOGEntityId& SourceEventId,const FOGEntityId& RequestId,
    int64 WorldTick,FOGTerritoryClaimRecord& OutClaim,FString& OutError)
{
    OutClaim={}; FTransaction Transaction(Store,OutError); if (!Transaction) return false;
    bool Found=false; FOGWorldEvent Previous;
    if (!Store.TryReadWorldEvent(RequestId,Found,Previous,OutError)) return false;
    if (Found)
    {
        TSharedPtr<FJsonObject> PreviousJson; FString PriorRule,PriorRuler,PriorCause;
        if (Previous.EventType!=TEXT("territory.acquisition_resolved") || Previous.PrimaryEntity!=TerritoryId ||
            !Read(Previous.PayloadJson,PreviousJson,OutError) || !PreviousJson->TryGetStringField(TEXT("definition_id"),PriorRule) ||
            !PreviousJson->TryGetStringField(TEXT("ruler_id"),PriorRuler) || !PreviousJson->TryGetStringField(TEXT("source_event_id"),PriorCause) ||
            PriorRule!=DefinitionId.ToString() || PriorRuler!=RulerId.ToString() || PriorCause!=SourceEventId.ToString())
        { OutError=TEXT("The territorial acquisition request was already used for a different action."); return false; }
        if (!ApplyResolvedOutcome(RequestId,0,WorldTick,{},OutClaim,OutError)) return false;
        return Transaction.Commit();
    }
    auto* Library=UOGDefinitionLibrary::Get();
    auto* Definition=Library?Cast<UOGTerritorialAcquisitionDefinition>(Library->Resolve(UOGTerritorialAcquisitionDefinition::SystemId(),DefinitionId)):nullptr;
    if (!Definition || !Definition->ValidateDefinition(OutError))
    { if (OutError.IsEmpty()) OutError=TEXT("Territorial acquisition requires an installed gameplay mechanism."); return false; }
    TSharedPtr<FJsonObject> DefinitionProvenance;
    if (!FOGStrategicRuleExecution::CaptureDefinitionProvenance(Store,*Definition,nullptr,DefinitionProvenance,OutError)) return false;
    FOGTerritoryRecord Territory;
    if (!Store.TryReadTerritory(TerritoryId,Found,Territory,OutError) || !Found)
    { if (OutError.IsEmpty()) OutError=TEXT("The target physical Territory does not exist."); return false; }
    FOGStrategicRuleContext Context; Context.ActorId=RulerId; Context.SubjectId=TerritoryId; Context.TerritoryId=TerritoryId;
    Context.LocationId=Territory.RootLocationId; Context.WorldTick=WorldTick;
    if (!FOGSovereigntyService(Store).BuildFacts(RulerId,WorldTick,Context.Facts,OutError)) return false;
    if (Definition->bRequiresPhysicalPresence)
    {
        FOGWorldPresenceRecord Presence;
        if (!Store.TryReadWorldPresence(RulerId,Found,Presence,OutError)) return false;
        if (!Found || Presence.LocationId!=Territory.RootLocationId || Presence.UpdatedWorldTick>WorldTick)
        { OutError=TEXT("This acquisition mechanism requires the Ruler's actual physical presence."); return false; }
    }
    if (SourceEventId.IsValid() || !Definition->RequiredOutcomeEventType.IsNone())
    {
        FOGWorldEvent Source;
        if (!Store.TryReadWorldEvent(SourceEventId,Found,Source,OutError)) return false;
        if (!Found || Source.WorldTick>WorldTick || (!Definition->RequiredOutcomeEventType.IsNone() && Source.EventType!=Definition->RequiredOutcomeEventType) ||
            (Source.PrimaryEntity!=TerritoryId && Source.PrimaryEntity!=Territory.RootLocationId &&
             !Source.RelatedEntities.Contains(TerritoryId) && !Source.RelatedEntities.Contains(Territory.RootLocationId)))
        { OutError=TEXT("The acquisition mechanism requires its actual target-bound gameplay outcome."); return false; }
        TSharedPtr<FJsonObject> Evidence; if (!Read(Source.PayloadJson,Evidence,OutError)) return false;
        Context.Facts->SetObjectField(TEXT("source_outcome"),Evidence); Context.TargetId=Source.PrimaryEntity;
    }
    bool Eligible=false;
    if (!FOGStrategicRuleExecution::Evaluate(Store,Definition->EligibilityJson,Context,Eligible,OutError)) return false;
    if (!Eligible) { OutError=TEXT("Actual control has not been established by the selected acquisition mechanism."); return false; }
    if (!Spend(Store,RulerId,Definition->Costs,WorldTick,OutError)) return false;
    auto Outcome=MakeShared<FJsonObject>(); Outcome->SetStringField(TEXT("territory_id"),TerritoryId.ToString());
    Outcome->SetStringField(TEXT("ruler_id"),RulerId.ToString()); Outcome->SetStringField(TEXT("operation"),TEXT("establish"));
    Outcome->SetStringField(TEXT("mechanism"),Definition->Mechanism.ToString());
    Outcome->SetNumberField(TEXT("control_strength_bps"),Definition->EstablishedControlStrengthBps);
    TArray<FOGTerritoryClaimRecord> Claims; if (!Store.ListTerritoryClaimsByTerritory(TerritoryId,Claims,OutError)) return false;
    TArray<TSharedPtr<FJsonValue>> Displaced;
    if (Definition->bDisplacesOpposingControl)
        for (const auto& Claim:Claims) if (Claim.RulerId!=RulerId && Effective(Claim,WorldTick)) Displaced.Add(MakeShared<FJsonValueString>(Claim.ClaimId.ToString()));
    Outcome->SetArrayField(TEXT("displaced_claim_ids"),Displaced);
    auto Payload=MakeShared<FJsonObject>(); Payload->SetStringField(TEXT("definition_id"),DefinitionId.ToString());
    Payload->SetObjectField(TEXT("definition_provenance"),DefinitionProvenance);
    Payload->SetStringField(TEXT("ruler_id"),RulerId.ToString()); Payload->SetStringField(TEXT("source_event_id"),SourceEventId.ToString());
    Payload->SetArrayField(TEXT("territorial_outcomes"),{MakeShared<FJsonValueObject>(Outcome)});
    if (!Emit(Store,RequestId,TEXT("territory.acquisition_resolved"),TerritoryId,WorldTick,Payload,{RulerId,SourceEventId,Territory.RootLocationId},OutError) ||
        !ApplyResolvedOutcome(RequestId,0,WorldTick,{},OutClaim,OutError)) return false;
    return Transaction.Commit();
}

bool FOGTerritoryControlService::ApplyResolvedOutcome(const FOGEntityId& SourceEventId,int32 OutcomeOrdinal,
    int64 WorldTick,const FOGCalendarElapsedResolver& CalendarResolver,FOGTerritoryClaimRecord& OutClaim,FString& OutError)
{
    OutClaim={}; OutError.Reset();
    FTransaction Transaction(Store,OutError); if (!Transaction) return false;
    bool Found=false; FOGWorldEvent Source;
    if (!Store.TryReadWorldEvent(SourceEventId,Found,Source,OutError)) return false;
    if (!Found || !ControlProducer(Source.EventType) || Source.WorldTick>WorldTick)
    { OutError=TEXT("Territorial control requires an actual resolved gameplay producer receipt."); return false; }
    TSharedPtr<FJsonObject> SourceJson;
    if (!Read(Source.PayloadJson,SourceJson,OutError)) return false;
    const TArray<TSharedPtr<FJsonValue>>* Outcomes=nullptr;
    if (!SourceJson->TryGetArrayField(TEXT("territorial_outcomes"),Outcomes) || !Outcomes->IsValidIndex(OutcomeOrdinal))
    { OutError=TEXT("The gameplay receipt contains no requested territorial consequence."); return false; }
    auto Outcome=(*Outcomes)[OutcomeOrdinal]->AsObject(); FOGEntityId TerritoryId,RulerId,ClaimId;
    FString Operation,Mechanism; int64 Strength=0;
    if (!Outcome || !Id(Outcome,TEXT("territory_id"),TerritoryId) || !Id(Outcome,TEXT("ruler_id"),RulerId) ||
        !Id(Outcome,TEXT("claim_id"),ClaimId,false) || !Outcome->TryGetStringField(TEXT("operation"),Operation) ||
        !Outcome->TryGetStringField(TEXT("mechanism"),Mechanism) || Mechanism.IsEmpty() ||
        !Integer(Outcome,TEXT("control_strength_bps"),Strength) || Strength<0 || Strength>10000)
    { OutError=TEXT("A resolved territorial consequence lacks its identities, causal mechanism or coverage."); return false; }
    const FOGEntityId RequestId=StableId(TEXT("territorial_outcome"),SourceEventId.ToString()+TEXT(":")+FString::FromInt(OutcomeOrdinal));
    FOGWorldEvent Applied;
    if (!Store.TryReadWorldEvent(RequestId,Found,Applied,OutError)) return false;
    if (Found)
    {
        TSharedPtr<FJsonObject> Prior;
        if (Applied.EventType!=TEXT("territory.outcome_applied") || Applied.PrimaryEntity!=TerritoryId ||
            !Read(Applied.PayloadJson,Prior,OutError) || !Id(Prior,TEXT("claim_id"),ClaimId))
        { OutError=TEXT("Territorial consequence receipt has an incompatible identity."); return false; }
        if (!Store.TryReadTerritoryClaim(ClaimId,Found,OutClaim,OutError) || !Found) return false;
        return Transaction.Commit();
    }
    FOGTerritoryRecord Territory;
    if (!Store.TryReadTerritory(TerritoryId,Found,Territory,OutError) || !Found)
    { if (OutError.IsEmpty()) OutError=TEXT("Control cannot create physical territory from an unsupported declaration."); return false; }
    FOGTerritoryDomainStateRecord DomainBefore;
    if (!Store.TryReadTerritoryDomainState(TerritoryId,Found,DomainBefore,OutError)) return false;
    if (Found && DomainBefore.ActiveCoreId.IsValid() &&
        !FOGDomainCoreService(Store).RefreshOperationalState(DomainBefore.ActiveCoreId,WorldTick,OutError)) return false;
    TArray<FOGTerritoryClaimRecord> Claims;
    if (!Store.ListTerritoryClaimsByTerritory(TerritoryId,Claims,OutError)) return false;
    FOGTerritoryClaimRecord Claim; bool Existing=false;
    if (ClaimId.IsValid())
    {
        if (!Store.TryReadTerritoryClaim(ClaimId,Existing,Claim,OutError)) return false;
        if (Existing && (Claim.TerritoryId!=TerritoryId || Claim.RulerId!=RulerId))
        { OutError=TEXT("Resolved control cannot change a claim's persistent territorial or sovereign identity."); return false; }
    }
    else
        for (const auto& Candidate:Claims)
            if (Candidate.RulerId==RulerId && (Effective(Candidate,WorldTick) || Candidate.ControlState==TEXT("displaced")))
            { Claim=Candidate; ClaimId=Candidate.ClaimId; Existing=true; break; }
    if (Existing && Claim.UpdatedWorldTick>WorldTick)
    { OutError=TEXT("Resolved control cannot predate the current claim state."); return false; }
    if (!Existing)
    {
        if (Operation!=TEXT("establish") && Operation!=TEXT("transfer") && Operation!=TEXT("contest"))
        { OutError=TEXT("This territorial transition requires an existing claim."); return false; }
        if (!ClaimId.IsValid()) ClaimId=StableId(TEXT("claim_from_outcome"),RequestId.ToString());
        Claim.ClaimId=ClaimId; Claim.TerritoryId=TerritoryId; Claim.RulerId=RulerId;
        Claim.ClaimStartWorldTick=WorldTick; Claim.UpdatedWorldTick=WorldTick;
    }
    TSet<FOGEntityId> Affected; Affected.Add(RulerId);
    const auto Displace=[&](const FOGEntityId& IdToDisplace)->bool
    {
        FOGTerritoryClaimRecord Rival; bool Present=false;
        if (!Store.TryReadTerritoryClaim(IdToDisplace,Present,Rival,OutError)) return false;
        if (!Present || Rival.TerritoryId!=TerritoryId)
        { OutError=TEXT("A resolved territorial defeat references a foreign claim."); return false; }
        if (Rival.ControlState==TEXT("displaced")) return true;
        if (!Effective(Rival,WorldTick))
        { OutError=TEXT("Only actual effective control can enter territorial displacement."); return false; }
        int64 Deadline=0;
        if (!FOGRealityGraphService(Store).ResolveLocalDurationDeadline(Territory.RootLocationId,WorldTick,
            TEXT("day"),5,false,CalendarResolver,Deadline,OutError) ||
            !BeginDisplacement(Rival.ClaimId,WorldTick,Deadline,OutError)) return false;
        Affected.Add(Rival.RulerId); return true;
    };
    const TArray<TSharedPtr<FJsonValue>>* Displaced=nullptr;
    if (Outcome->TryGetArrayField(TEXT("displaced_claim_ids"),Displaced))
        for (const auto& Value:*Displaced)
        {
            FOGEntityId RivalId;
            if (!FGuid::Parse(Value->AsString(),RivalId.Value) || !Displace(RivalId)) return false;
        }
    if (Operation==TEXT("displace"))
    {
        if (!Displace(ClaimId) || !Store.TryReadTerritoryClaim(ClaimId,Found,Claim,OutError)) return false;
    }
    else if (Operation==TEXT("neutralize") || Operation==TEXT("transfer"))
    {
        const TArray<TSharedPtr<FJsonValue>>* Transferred=nullptr;
        if (Operation==TEXT("transfer") && Outcome->TryGetArrayField(TEXT("transferred_claim_ids"),Transferred))
            for (const auto& Value:*Transferred)
            {
                FOGEntityId PriorId; FOGTerritoryClaimRecord Prior;
                if (!FGuid::Parse(Value->AsString(),PriorId.Value) || !Store.TryReadTerritoryClaim(PriorId,Found,Prior,OutError)) return false;
                if (!Found || Prior.TerritoryId!=TerritoryId || !Effective(Prior,WorldTick))
                { OutError=TEXT("A sovereignty transfer requires the actual previous effective claims."); return false; }
                Prior.ControlState=TEXT("transferred"); Prior.UpdatedWorldTick=WorldTick;
                Prior.bHasDisplacedWorldTick=false; Prior.bHasReclaimDeadline=false;
                if (!Store.UpsertTerritoryClaim(Prior,Prior.ClaimStartWorldTick,OutError)) return false;
                Affected.Add(Prior.RulerId);
            }
        Claim.ControlState=Operation==TEXT("neutralize")?FName(TEXT("neutralized")):FName(TEXT("controlled"));
        Claim.bHasDisplacedWorldTick=false; Claim.bHasReclaimDeadline=false;
        if (Operation==TEXT("transfer")) { Claim.bHasEffectiveControlStart=true; Claim.EffectiveControlStartWorldTick=WorldTick; }
    }
    else if (Operation==TEXT("reclaim"))
    {
        if (!ReclaimTerritory(ClaimId,WorldTick,OutError) || !Store.TryReadTerritoryClaim(ClaimId,Found,Claim,OutError)) return false;
    }
    else if (Operation==TEXT("establish") || Operation==TEXT("reinforce") || Operation==TEXT("contest"))
    {
        if (Existing && Claim.ControlState==TEXT("displaced"))
        {
            if (Claim.bHasReclaimDeadline && WorldTick<=Claim.ReclaimDeadlineWorldTick)
            {
                if (!ReclaimTerritory(ClaimId,WorldTick,OutError) || !Store.TryReadTerritoryClaim(ClaimId,Found,Claim,OutError)) return false;
            }
            else { Claim.bHasEffectiveControlStart=true; Claim.EffectiveControlStartWorldTick=WorldTick; }
        }
        if (!Claim.bHasEffectiveControlStart || Claim.ControlState==TEXT("lost") || Claim.ControlState==TEXT("neutralized") || Claim.ControlState==TEXT("transferred"))
        { Claim.bHasEffectiveControlStart=true; Claim.EffectiveControlStartWorldTick=WorldTick; }
        Claim.ControlState=TEXT("controlled"); Claim.bHasDisplacedWorldTick=false; Claim.bHasReclaimDeadline=false;
    }
    else { OutError=TEXT("The resolved territorial transition is not supported."); return false; }
    Claim.ControlStrengthBps=static_cast<int32>(Strength); Claim.ClaimKind=FName(*Mechanism); Claim.UpdatedWorldTick=WorldTick;
    TSharedPtr<FJsonObject> ClaimState;
    if (!Read(Claim.StateJson,ClaimState,OutError)) return false;
    ClaimState->SetStringField(TEXT("source_event_id"),SourceEventId.ToString());
    FString Joint;
    if (Outcome->TryGetStringField(TEXT("co_sovereignty_id"),Joint)) ClaimState->SetStringField(TEXT("co_sovereignty_id"),Joint);
    Claim.StateJson=Write(ClaimState);
    if (!Store.UpsertTerritoryClaim(Claim,Claim.ClaimStartWorldTick,OutError)) return false;
    FOGTerritoryEffectiveControlResult Control;
    if (!EvaluateEffectiveControl(TerritoryId,WorldTick,Control,OutError)) return false;
    Territory.RulerId=Control.EffectiveRulerIds.Num()==1?Control.EffectiveRulerIds[0]:FOGEntityId();
    Territory.ControlState=Control.EffectiveRulerIds.IsEmpty()?FName(TEXT("neutral")):
        (Control.bContested?FName(TEXT("contested")):(Control.EffectiveRulerIds.Num()>1?FName(TEXT("co_sovereign")):FName(TEXT("controlled"))));
    if (!Store.UpsertTerritory(Territory,WorldTick,OutError)) return false;
    FOGEntityId CaptureCore;
    if (!Id(Outcome,TEXT("capture_core_id"),CaptureCore,false)) { OutError=TEXT("Invalid captured Core identity."); return false; }
    if (CaptureCore.IsValid() && !FOGDomainCoreService(Store).CaptureIntactCore(CaptureCore,RulerId,WorldTick,OutError)) return false;
    if (DomainBefore.ActiveCoreId.IsValid() &&
        !FOGDomainCoreService(Store).RefreshOperationalState(DomainBefore.ActiveCoreId,WorldTick,OutError)) return false;
    auto AppliedPayload=MakeShared<FJsonObject>(); AppliedPayload->SetStringField(TEXT("source_event_id"),SourceEventId.ToString());
    AppliedPayload->SetStringField(TEXT("claim_id"),ClaimId.ToString()); AppliedPayload->SetObjectField(TEXT("outcome"),Outcome);
    if (!Emit(Store,RequestId,TEXT("territory.outcome_applied"),TerritoryId,WorldTick,AppliedPayload,{SourceEventId,RulerId,ClaimId},OutError)) return false;
    for (const auto& Ruler:Affected)
    {
        FOGRulerSovereigntyStateRecord State;
        if (!FOGSovereigntyService(Store).RefreshFromRules(Ruler,WorldTick,State,OutError)) return false;
    }
    OutClaim=Claim; return Transaction.Commit();
}

bool FOGTerritoryControlService::RefreshReclamationWindows(int64 WorldTick,const FOGCalendarElapsedResolver& CalendarResolver,
    TArray<FOGEntityId>& OutAffectedRulers,FString& OutError)
{
    OutAffectedRulers.Reset(); TArray<FOGEntityId> Ids;
    if (!Store.ListEntityIdsByKind(TEXT("territory_claim"),Ids,OutError)) return false;
    for (const auto& ClaimId:Ids)
    {
        bool Found=false; FOGTerritoryClaimRecord Claim;
        if (!Store.TryReadTerritoryClaim(ClaimId,Found,Claim,OutError)) return false;
        if (!Found || Claim.ControlState!=TEXT("displaced") || !Claim.bHasDisplacedWorldTick || Claim.DisplacedWorldTick>WorldTick) continue;
        FTransaction Transaction(Store,OutError); if (!Transaction) return false;
        FOGTerritoryRecord Territory;
        if (!Store.TryReadTerritory(Claim.TerritoryId,Found,Territory,OutError) || !Found) return false;
        int64 Deadline=0;
        if (!FOGRealityGraphService(Store).ResolveLocalDurationDeadline(Territory.RootLocationId,Claim.DisplacedWorldTick,
            TEXT("day"),5,false,CalendarResolver,Deadline,OutError)) return false;
        if (!Claim.bHasReclaimDeadline || Claim.ReclaimDeadlineWorldTick!=Deadline)
        {
            Claim.bHasReclaimDeadline=true; Claim.ReclaimDeadlineWorldTick=Deadline; Claim.UpdatedWorldTick=WorldTick;
            if (!Store.UpsertTerritoryClaim(Claim,Claim.ClaimStartWorldTick,OutError)) return false;
        }
        bool Expired=false;
        if (!ExpireReclamationIfDue(ClaimId,WorldTick,Expired,OutError)) return false;
        if (Expired)
        {
            OutAffectedRulers.AddUnique(Claim.RulerId);
            FOGTerritoryEffectiveControlResult Control;
            if (!EvaluateEffectiveControl(Claim.TerritoryId,WorldTick,Control,OutError)) return false;
            Territory.RulerId=Control.EffectiveRulerIds.Num()==1?Control.EffectiveRulerIds[0]:FOGEntityId();
            Territory.ControlState=Control.EffectiveRulerIds.IsEmpty()?FName(TEXT("neutral")):
                (Control.bContested?FName(TEXT("contested")):FName(TEXT("controlled")));
            if (!Store.UpsertTerritory(Territory,WorldTick,OutError)) return false;
            FOGEntityId Report;
            auto Payload=MakeShared<FJsonObject>(); Payload->SetStringField(TEXT("summary"),TEXT("The local-calendar reclamation window expired; sovereign continuity was lost."));
            const FOGEntityId EventId=StableId(TEXT("reclamation_expired_report"),ClaimId.ToString()+TEXT(":")+FString::Printf(TEXT("%lld"),(long long)Claim.DisplacedWorldTick));
            if (!Emit(Store,EventId,TEXT("territory.continuity_lost"),Claim.TerritoryId,WorldTick,Payload,{Claim.RulerId,ClaimId},OutError) ||
                !FOGReportService(Store).CreateReport(Claim.RulerId,EventId,TEXT("territory"),FOGReportService::UrgentPriority,WorldTick,Write(Payload),Report,OutError)) return false;
        }
        if (!Transaction.Commit()) return false;
    }
    return true;
}
