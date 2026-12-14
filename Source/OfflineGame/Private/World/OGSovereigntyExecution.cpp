#include "World/OGSovereigntyService.h"
#include "World/OGTerritoryControlService.h"
#include "World/OGRealityGraphService.h"
#include "World/OGStrategicRuleExecution.h"
#include "World/OGCharacterWorldStateService.h"
#include "Runtime/OGReportService.h"
#include "Runtime/OGCanonicalClockRuntime.h"
#include "OGSovereigntyJson.h"

using namespace OGSovereigntyJson;

namespace
{
bool ContainsId(const TSharedPtr<FJsonObject>& Object,const TCHAR* Field,const FOGEntityId& Id)
{
    const TArray<TSharedPtr<FJsonValue>>* Values=nullptr;
    if (!Object->TryGetArrayField(Field,Values)) return false;
    for (const auto& Value:*Values) if (Value->AsString()==Id.ToString()) return true;
    return false;
}
bool GrantEnabled(const TSharedPtr<FJsonObject>& State,int64 Tick)
{
    bool Active=false,Suspended=false; int64 Updated=0;
    return State->TryGetBoolField(TEXT("active"),Active) && Active &&
        Integer(State,TEXT("updated_world_tick"),Updated) && Updated<=Tick &&
        (!State->TryGetBoolField(TEXT("suspended"),Suspended) || !Suspended);
}
bool GrantCondition(IOGWorldStore& Store,const TSharedPtr<FJsonObject>& Grant,const FOGEntityId& Parent,
    const FOGEntityId& ChildId,const FOGEntityId& Territory,int64 Tick,bool& Out,FString& Error)
{
    Out=true; FOGEntityId FromFaction,ToFaction;
    if (!Id(Grant,TEXT("consent_from_faction_id"),FromFaction,false) || !Id(Grant,TEXT("consent_to_faction_id"),ToFaction,false))
    { Error=TEXT("Sovereign delegation has invalid retained diplomatic parties."); return false; }
    if (FromFaction.IsValid() || ToFaction.IsValid())
    {
        bool Found=false; FOGFactionLinkRecord Relationship;
        if (!FromFaction.IsValid() || !ToFaction.IsValid() ||
            !Store.TryReadFactionLink(FromFaction,ToFaction,EOGFactionLinkType::Subordination,Found,Relationship,Error)) return false;
        if (!Found || !Relationship.bActive || Relationship.UpdatedWorldTick>Tick) { Out=false; return true; }
    }
    const TSharedPtr<FJsonObject>* Terms=nullptr;
    if (!Grant->TryGetObjectField(TEXT("authority_terms"),Terms)) return true;
    const TSharedPtr<FJsonObject>* Eligibility=nullptr;
    if (!(*Terms)->TryGetObjectField(TEXT("eligibility"),Eligibility)) return true;
    FOGStrategicRuleContext Context; Context.ActorId=Parent; Context.SubjectId=ChildId; Context.TerritoryId=Territory; Context.WorldTick=Tick;
    return FOGStrategicRuleExecution::Evaluate(Store,*Eligibility,Context,Out,Error);
}
}

// One synchronous read, or one common World transaction, only. Index raw
// authored links in their original key order, never an eligibility decision,
// permission result, diplomacy observation or claim. Those are re-read below.
struct FOGSovereigntyService::FGrantIndex
{
    struct FEdge { FOGEntityId ChildId; TSharedPtr<FJsonObject> Grant; };
    TMap<FOGEntityId,TArray<FEdge>> Outgoing;

    bool Read(IOGWorldStore& Source,int64 At,FString& Error,TSet<FOGEntityId>* Rulers=nullptr,
        const TArray<FOGEntityId>* Ordered=nullptr)
    {
        TArray<FOGEntityId> Ids;
        if (!Ordered && !Source.ListEntityIdsByKind(TEXT("sovereign_delegation"),Ids,Error)) return false;
        for (const auto& GrantId:Ordered?*Ordered:Ids)
        {
            bool Found=false; TSharedPtr<FJsonObject> State;
            if (!Load(Source,GrantId,TEXT("sovereign_delegation"),Found,State,Error)) return false;
            if (!Found) continue;
            const bool Enabled=GrantEnabled(State,At);
            FOGEntityId Superior,Subordinate;
            if (!Id(State,TEXT("superior_id"),Superior) || !Id(State,TEXT("subordinate_id"),Subordinate))
            {
                if (!Enabled) continue;
                Error=TEXT("Sovereign delegation has invalid persistent identities."); return false;
            }
            // Disabled edges still identify Rulers whose previous recognition
            // may need to be withdrawn at this boundary.
            if (Rulers) { Rulers->Add(Superior); Rulers->Add(Subordinate); }
            if (Enabled) Outgoing.FindOrAdd(Superior).Add(FEdge{Subordinate,MoveTemp(State)});
        }
        return true;
    }
};

bool FOGSovereigntyService::BuildFacts(const FOGEntityId& RulerId,int64 WorldTick,
    TSharedPtr<FJsonObject>& OutFacts,FString& OutError) const
{
    OutFacts.Reset(); FGrantIndex Index;
    return Index.Read(Store,WorldTick,OutError) && BuildIndexedFacts(Index,RulerId,WorldTick,OutFacts,OutError);
}

bool FOGSovereigntyService::BuildIndexedFacts(const FGrantIndex& Links,const FOGEntityId& RulerId,int64 WorldTick,
    TSharedPtr<FJsonObject>& OutFacts,FString& OutError) const
{
    OutFacts=MakeShared<FJsonObject>();
    auto Holdings=MakeShared<FJsonObject>(),Scope=MakeShared<FJsonObject>();
    TArray<FOGEntityId> Queue; Queue.Add(RulerId);
    TSet<FOGEntityId> Visited,Territories,Worlds,Dimensions,DomainHearts,EffectiveSubordinates,ContinuingSubordinates;
    TMap<FOGEntityId,TSet<FOGEntityId>> GrantedTerritories;
    const auto Granted=[&](const FOGEntityId& Owner,const FOGEntityId& Territory)
    {
        const auto* Held=GrantedTerritories.Find(Owner);
        return Held && Held->Contains(Territory);
    };
    // Reach a finite closure over the exact granted holdings. A subordinate's
    // unrelated acquisitions never enlarge an ancestor's authored jurisdiction.
    for (int32 Index=0;Index<Queue.Num();++Index)
    {
        const auto Sovereign=Queue[Index];
        const auto* Outgoing=Links.Outgoing.Find(Sovereign);
        if (!Outgoing) continue;
        for (const auto& Edge:*Outgoing)
        {
            const auto& Grant=Edge.Grant;
            const auto Subordinate=Edge.ChildId;
            if (Subordinate==RulerId) continue;
            const TArray<TSharedPtr<FJsonValue>>* Values=nullptr;
            if (!Grant->TryGetArrayField(TEXT("territory_ids"),Values)) continue;
            bool Expanded=false;
            for (const auto& Value:*Values)
            {
                FOGEntityId Territory;
                if (!FGuid::Parse(Value->AsString(),Territory.Value) || !Territory.IsValid())
                { OutError=TEXT("A sovereign jurisdiction contains an invalid Territory."); return false; }
                if (Sovereign!=RulerId && !Granted(Sovereign,Territory)) continue;
                bool Applies=false;
                if (!GrantCondition(Store,Grant,Sovereign,Subordinate,Territory,WorldTick,Applies,OutError)) return false;
                if (!Applies || Granted(Subordinate,Territory)) continue;
                GrantedTerritories.FindOrAdd(Subordinate).Add(Territory); Expanded=true;
            }
            if (Expanded) Queue.Add(Subordinate);
        }
    }
    bool EffectiveSovereignty=false,GraceSovereignty=false; int64 Earliest=MAX_int64;
    int32 Direct=0,Delegated=0,GraceHoldings=0;
    FOGEntityId Main;
    for (int32 Index=0;Index<Queue.Num();++Index)
    {
        const FOGEntityId Sovereign=Queue[Index];
        if (Visited.Contains(Sovereign)) continue;
        Visited.Add(Sovereign);
        TArray<FOGTerritoryClaimRecord> Claims;
        if (Sovereign==RulerId)
        {
            if (!FOGTerritoryControlService(Store).ListRetainedHoldings(RulerId,WorldTick,Claims,Main,OutError)) return false;
        }
        else if (!Store.ListTerritoryClaimsByRuler(Sovereign,Claims,OutError)) return false;
        for (const auto& Claim:Claims)
        {
            if (Claim.UpdatedWorldTick>WorldTick || Claim.ClaimStartWorldTick>WorldTick) continue;
            const bool Active=Effective(Claim,WorldTick);
            const bool Grace=Claim.ControlState==TEXT("displaced") && Claim.bHasReclaimDeadline && WorldTick<=Claim.ReclaimDeadlineWorldTick;
            if ((!Active && !Grace) || (Sovereign!=RulerId && !Granted(Sovereign,Claim.TerritoryId))) continue;
            EffectiveSovereignty|=Active; GraceSovereignty|=Grace;
            if (Sovereign!=RulerId) ContinuingSubordinates.Add(Sovereign);
            if (Active && Sovereign!=RulerId) EffectiveSubordinates.Add(Sovereign);
            Earliest=FMath::Min(Earliest,Claim.bHasEffectiveControlStart?Claim.EffectiveControlStartWorldTick:Claim.ClaimStartWorldTick);
            if (Territories.Contains(Claim.TerritoryId))
            {
                const TSharedPtr<FJsonObject>* Prior=nullptr; bool PriorEffective=false;
                if (Holdings->TryGetObjectField(Claim.TerritoryId.ToString(),Prior)) (*Prior)->TryGetBoolField(TEXT("effective"),PriorEffective);
                if (!Active || PriorEffective) continue;
                --GraceHoldings;
            }
            else Territories.Add(Claim.TerritoryId);
            if (Active) { if (Sovereign==RulerId) ++Direct; else ++Delegated; }
            else ++GraceHoldings;
            bool Found=false; FOGTerritoryRecord Territory;
            if (!Store.TryReadTerritory(Claim.TerritoryId,Found,Territory,OutError) || !Found) return false;
            auto Fact=MakeShared<FJsonObject>(); Fact->SetStringField(TEXT("ruler_id"),Sovereign.ToString());
            Fact->SetBoolField(TEXT("effective"),Active); Fact->SetBoolField(TEXT("reclamation_grace"),Grace);
            PutInteger(Fact,TEXT("population"),Territory.Population); Fact->SetNumberField(TEXT("control_strength_bps"),Claim.ControlStrengthBps);
            Fact->SetBoolField(TEXT("direct"),Sovereign==RulerId);
            TSharedPtr<FJsonObject> Geometry;
            if (!Load(Store,StableId(TEXT("territory_geometry"),Claim.TerritoryId.ToString()),TEXT("territory_geometry"),Found,Geometry,OutError)) return false;
            if (Found) Fact->SetObjectField(TEXT("geometry"),Geometry);
            FOGTerritoryDomainStateRecord Domain;
            if (!Store.TryReadTerritoryDomainState(Claim.TerritoryId,Found,Domain,OutError)) return false;
            if (Found)
            {
                Fact->SetStringField(TEXT("domain_state"),Domain.DomainState.ToString());
                Fact->SetStringField(TEXT("core_id"),Domain.ActiveCoreId.ToString());
                if (Active && Domain.ActiveCoreId.IsValid()) DomainHearts.Add(Domain.ActiveCoreId);
            }
            FOGEntityId RealityId,TimeDomainId; FString MissingTime;
            if (FOGRealityGraphService(Store).ResolveLocationRealityTime(Territory.RootLocationId,WorldTick,RealityId,TimeDomainId,MissingTime))
            {
                Fact->SetStringField(TEXT("reality_id"),RealityId.ToString()); Fact->SetStringField(TEXT("time_domain_id"),TimeDomainId.ToString());
                TSet<FOGEntityId> RealityVisited;
                while (RealityId.IsValid())
                {
                    if (RealityVisited.Contains(RealityId)) { OutError=TEXT("Sovereign reality ancestry contains a cycle."); return false; }
                    RealityVisited.Add(RealityId); FOGRealityNodeRecord Reality;
                    if (!Store.TryReadRealityNode(RealityId,Found,Reality,OutError) || !Found) return false;
                    if (Active && Reality.Kind==TEXT("world")) Worlds.Add(RealityId);
                    if (Active && Reality.Kind==TEXT("dimension")) Dimensions.Add(RealityId);
                    RealityId=Reality.ParentRealityId;
                }
            }
            else Fact->SetStringField(TEXT("time_binding_unavailable"),MissingTime);
            Holdings->SetObjectField(Claim.TerritoryId.ToString(),Fact);
        }
    }
    Scope->SetNumberField(TEXT("direct_holdings"),Direct); Scope->SetNumberField(TEXT("delegated_holdings"),Delegated);
    Scope->SetNumberField(TEXT("independent_domain_hearts"),DomainHearts.Num()); Scope->SetNumberField(TEXT("world_count"),Worlds.Num());
    Scope->SetNumberField(TEXT("dimension_count"),Dimensions.Num()); Scope->SetNumberField(TEXT("subordinate_rulers"),EffectiveSubordinates.Num());
    Scope->SetNumberField(TEXT("reclamation_grace_holdings"),GraceHoldings);
    OutFacts->SetBoolField(TEXT("has_effective_sovereignty"),EffectiveSovereignty);
    OutFacts->SetBoolField(TEXT("has_grace_sovereignty"),GraceSovereignty);
    if (Earliest!=MAX_int64) PutInteger(OutFacts,TEXT("earliest_control_tick"),Earliest);
    OutFacts->SetObjectField(TEXT("territories"),Holdings); OutFacts->SetObjectField(TEXT("scope"),Scope);
    TArray<FOGEntityId> ContractRulers=ContinuingSubordinates.Array();
    ContractRulers.Sort([](const auto& A,const auto& B){return A.ToString()<B.ToString();});
    TArray<TSharedPtr<FJsonValue>> Subordinates;
    for (const auto& Ruler:ContractRulers) Subordinates.Add(MakeShared<FJsonValueString>(Ruler.ToString()));
    OutFacts->SetArrayField(TEXT("subordinate_ruler_ids"),Subordinates);
    FOGEntityRankStateRecord Rank; bool Found=false;
    if (!Store.TryReadEntityRankState(RulerId,Found,Rank,OutError)) return false;
    if (Found)
    {
        auto Personal=MakeShared<FJsonObject>(); Personal->SetStringField(TEXT("effective_rank_id"),Rank.EffectiveRankId.ToString());
        Personal->SetNumberField(TEXT("effective_level"),Rank.EffectiveLevel); Personal->SetStringField(TEXT("attained_rank_id"),Rank.AttainedRankId.ToString());
        OutFacts->SetObjectField(TEXT("personal"),Personal);
    }
    if (Main.IsValid()) OutFacts->SetStringField(TEXT("main_territory_id"),Main.ToString());
    return true;
}

bool FOGSovereigntyService::RefreshFromRules(const FOGEntityId& RulerId,int64 WorldTick,
    FOGRulerSovereigntyStateRecord& OutState,FString& OutError,FOGOptionalPackageHost* Host)
{
    return RefreshIndexed(nullptr,RulerId,WorldTick,OutState,OutError,Host);
}

bool FOGSovereigntyService::RefreshIndexed(const FGrantIndex* Links,const FOGEntityId& RulerId,int64 WorldTick,
    FOGRulerSovereigntyStateRecord& OutState,FString& OutError,FOGOptionalPackageHost* Host)
{
    FTransaction Transaction(Store,OutError); if (!Transaction) return false;
    FOGStrategicRuleContext Context; Context.ActorId=RulerId; Context.SubjectId=RulerId; Context.WorldTick=WorldTick; Context.PackageHost=Host;
    if (Links)
    {
        if (!BuildIndexedFacts(*Links,RulerId,WorldTick,Context.Facts,OutError)) return false;
    }
    else if (!BuildFacts(RulerId,WorldTick,Context.Facts,OutError)) return false;
    bool Overlord=false; TArray<TSharedPtr<FJsonValue>> SatisfiedRules,RuleProvenance;
    auto* Library=UOGDefinitionLibrary::Get(); TArray<UDataAsset*> Definitions;
    if (Library) Library->List(UOGSovereigntyRuleDefinition::SystemId(),UOGSovereigntyRuleDefinition::StaticClass(),Definitions);
    for (auto* Asset:Definitions)
    {
        auto* Rule=Cast<UOGSovereigntyRuleDefinition>(Asset); bool Applicable=false,Personal=false,Scope=false;
        if (!Rule || !Rule->ValidateDefinition(OutError) ||
            !FOGStrategicRuleExecution::Evaluate(Store,Rule->ApplicabilityJson,Context,Applicable,OutError)) return false;
        if (!Applicable) continue;
        TSharedPtr<FJsonObject> Provenance;
        if (!FOGStrategicRuleExecution::CaptureDefinitionProvenance(Store,*Rule,Host,Provenance,OutError)) return false;
        RuleProvenance.Add(MakeShared<FJsonValueObject>(Provenance));
        if (!FOGStrategicRuleExecution::Evaluate(Store,Rule->PersonalEligibilityJson,Context,Personal,OutError) ||
            !FOGStrategicRuleExecution::Evaluate(Store,Rule->SovereigntyEligibilityJson,Context,Scope,OutError)) return false;
        if (Personal && Scope) { Overlord=true; SatisfiedRules.Add(MakeShared<FJsonValueString>(Rule->DefinitionId.ToString())); }
    }
    Context.Facts->SetArrayField(TEXT("satisfied_overlord_rules"),SatisfiedRules);
    Context.Facts->SetArrayField(TEXT("evaluated_rule_provenance"),RuleProvenance);
    Context.Facts->SetBoolField(TEXT("overlord_rules_installed"),!Definitions.IsEmpty());
    bool Found=false; FOGRulerSovereigntyStateRecord Previous;
    if (!Store.TryReadRulerSovereigntyState(RulerId,Found,Previous,OutError)) return false;
    if (Found && Previous.UpdatedWorldTick>WorldTick) { OutError=TEXT("Sovereignty recognition cannot predate its latest state."); return false; }
    if (!RefreshSovereigntyState(RulerId,WorldTick,Overlord,Write(Context.Facts),OutState,OutError)) return false;
    if (!Found || Previous.CurrentTitle!=OutState.CurrentTitle)
    {
        auto Payload=MakeShared<FJsonObject>(); Payload->SetStringField(TEXT("previous"),Found?Previous.CurrentTitle.ToString():TEXT("none"));
        Payload->SetStringField(TEXT("current"),OutState.CurrentTitle.ToString()); Payload->SetObjectField(TEXT("facts"),Context.Facts);
        FOGEntityId EventId=FOGEntityId::NewId(),Report;
        if (!Emit(Store,EventId,TEXT("sovereignty.recognition_changed"),RulerId,WorldTick,Payload,{},OutError) ||
            !FOGReportService(Store).CreateReport(RulerId,EventId,TEXT("sovereignty"),FOGReportService::UrgentPriority,WorldTick,Write(Payload),Report,OutError)) return false;
    }
    return Transaction.Commit();
}

bool FOGSovereigntyService::SetMainTerritory(const FOGEntityId& RulerId,const FOGEntityId& TerritoryId,
    const FOGEntityId& RequestId,int64 WorldTick,FString& OutError)
{
    FTransaction Transaction(Store,OutError); if (!Transaction) return false;
    auto Payload=MakeShared<FJsonObject>(); Payload->SetStringField(TEXT("ruler_id"),RulerId.ToString()); Payload->SetStringField(TEXT("territory_id"),TerritoryId.ToString());
    bool Replayed=false;
    if (!Receipt(Store,RequestId,TEXT("sovereignty.main_territory_changed"),RulerId,WorldTick,Payload,Replayed,OutError)) return false;
    if (Replayed) return Transaction.Commit();
    TArray<FOGTerritoryClaimRecord> Claims;
    if (!Store.ListTerritoryClaimsByRuler(RulerId,Claims,OutError)) return false;
    bool Controls=false;
    for (const auto& Claim:Claims) if (Claim.TerritoryId==TerritoryId && Effective(Claim,WorldTick)) Controls=true;
    if (!Controls) { OutError=TEXT("Main Territory designation requires the Ruler's actual effective control."); return false; }
    bool Found=false;
    FOGTerritoryRecord Target;
    if (!Store.TryReadTerritory(TerritoryId,Found,Target,OutError) || !Found) return false;
    TSharedPtr<FJsonObject> Runtime;
    const auto RuntimeId=StableId(TEXT("ruler_sovereignty_runtime"),RulerId.ToString());
    if (!Load(Store,RuntimeId,TEXT("ruler_sovereignty_runtime"),Found,Runtime,OutError)) return false;
    int64 Prior=-1;
    FOGEntityId Owner;
    if (Found && (!Id(Runtime,TEXT("ruler_id"),Owner) || Owner!=RulerId ||
        !Integer(Runtime,TEXT("main_observed_world_tick"),Prior,-1) || Prior>WorldTick))
    { OutError=TEXT("The Main Territory choice requires its current Ruler and chronology."); return false; }

    // Clear the previous sole-owner cache first, even when its claim no
    // longer sorts before the destination. SQLite enforces one main per
    // Ruler at each statement, not just at the end of the transaction.
    TSet<FOGEntityId> Updated;
    for (const auto& Claim:Claims)
    {
        if (Claim.TerritoryId==TerritoryId || Updated.Contains(Claim.TerritoryId)) continue;
        Updated.Add(Claim.TerritoryId);
        FOGTerritoryRecord Other;
        if (!Store.TryReadTerritory(Claim.TerritoryId,Found,Other,OutError)) return false;
        if (!Found || Other.RulerId!=RulerId || !Other.bMainTerritory) continue;
        Other.bMainTerritory=false;
        if (!Store.UpsertTerritory(Other,WorldTick,OutError)) return false;
    }
    // A shared holding can be main for either or both Rulers. No personal
    // selection may alter the other sovereign's view or grant sole control.
    if (Target.RulerId==RulerId && !Target.bMainTerritory)
    {
        Target.bMainTerritory=true;
        if (!Store.UpsertTerritory(Target,WorldTick,OutError)) return false;
    }
    Runtime->SetStringField(TEXT("ruler_id"),RulerId.ToString());
    Runtime->SetStringField(TEXT("main_territory_id"),TerritoryId.ToString());
    Runtime->SetStringField(TEXT("main_receipt_id"),RequestId.ToString());
    PutInteger(Runtime,TEXT("main_observed_world_tick"),WorldTick);
    if (!Save(Store,RuntimeId,TEXT("ruler_sovereignty_runtime"),WorldTick,Runtime,OutError) ||
        !Emit(Store,RequestId,TEXT("sovereignty.main_territory_changed"),RulerId,WorldTick,Payload,{TerritoryId},OutError)) return false;
    return Transaction.Commit();
}

bool FOGSovereigntyService::SetDelegation(const FOGSovereignDelegationRequest& Request,int64 WorldTick,FString& OutError)
{
    if (!Request.SuperiorRulerId.IsValid() || !Request.SubordinateRulerId.IsValid() || Request.SuperiorRulerId==Request.SubordinateRulerId)
    { OutError=TEXT("Sovereign delegation requires distinct persistent Rulers."); return false; }
    FTransaction Transaction(Store,OutError); if (!Transaction) return false;
    TSharedPtr<FJsonObject> Terms;
    if (!Read(Request.AuthorityTermsJson,Terms,OutError)) return false;
    auto Payload=MakeShared<FJsonObject>(); Payload->SetStringField(TEXT("superior_id"),Request.SuperiorRulerId.ToString());
    Payload->SetStringField(TEXT("subordinate_id"),Request.SubordinateRulerId.ToString()); Payload->SetObjectField(TEXT("authority_terms"),Terms);
    Payload->SetStringField(TEXT("consent_event_id"),Request.ConsentEventId.ToString());
    Payload->SetBoolField(TEXT("active"),!Request.bRevoke);
    TArray<TSharedPtr<FJsonValue>> Territories,Permissions;
    for (const auto& Territory:Request.TerritoryIds) Territories.Add(MakeShared<FJsonValueString>(Territory.ToString()));
    for (FName Permission:Request.Permissions) Permissions.Add(MakeShared<FJsonValueString>(Permission.ToString()));
    Payload->SetArrayField(TEXT("territory_ids"),Territories); Payload->SetArrayField(TEXT("permissions"),Permissions);
    bool Replayed=false;
    if (!Receipt(Store,Request.RequestId,TEXT("sovereignty.delegation_changed"),Request.SuperiorRulerId,WorldTick,Payload,Replayed,OutError)) return false;
    if (Replayed) return Transaction.Commit();
    TSharedPtr<FJsonObject> GrantState;
    if (!Read(Write(Payload),GrantState,OutError)) return false;
    PutInteger(GrantState,TEXT("updated_world_tick"),WorldTick);
    const auto GrantId=StableId(TEXT("sovereign_delegation"),Request.SuperiorRulerId.ToString()+Request.SubordinateRulerId.ToString());
    bool Found=false; TSharedPtr<FJsonObject> Previous;
    if (!Load(Store,GrantId,TEXT("sovereign_delegation"),Found,Previous,OutError)) return false;
    if (Request.bRevoke)
    {
        if (!Found) { OutError=TEXT("There is no sovereign delegation to revoke."); return false; }
    }
    else
    {
        FOGRulerSovereigntyStateRecord Superior;
        if (!RefreshFromRules(Request.SuperiorRulerId,WorldTick,Superior,OutError) || Superior.CurrentTitle!=TEXT("overlord"))
        { if (OutError.IsEmpty()) OutError=TEXT("Appointing an independent subordinate Ruler requires actual Overlord Authority."); return false; }
        bool Owned=false; FOGCharacterManifestationRecord Manifestation;
        if (!Store.TryReadCharacterManifestation(Request.SubordinateRulerId,Found,Manifestation,OutError)) return false;
        Owned=Found && Manifestation.OwningRulerId==Request.SuperiorRulerId && Manifestation.IsLiveLifecycle();
        if (!Owned)
        {
            FOGWorldEvent Consent;
            if (!Store.TryReadWorldEvent(Request.ConsentEventId,Found,Consent,OutError)) return false;
            if (!Found || Consent.WorldTick>WorldTick)
            { OutError=TEXT("Independent sovereign appointment requires its actual diplomatic consent."); return false; }
            TSharedPtr<FJsonObject> Agreement;
            if (!Read(Consent.PayloadJson,Agreement,OutError)) return false;
            bool Accepted=false;
            if (!Agreement->TryGetBoolField(TEXT("accepted"),Accepted) || !Accepted)
            { OutError=TEXT("The referenced diplomatic resolution did not accept subordination."); return false; }
            if (Consent.EventType==TEXT("faction.proposal_resolved"))
            {
                FString Command; FOGEntityId From,To; FOGFactionRecord ChildFaction,ParentFaction; FOGFactionLinkRecord Link;
                if (!Agreement->TryGetStringField(TEXT("command"),Command) || Command!=TEXT("offer_subordination") ||
                    !Id(Agreement,TEXT("acting_faction_id"),From) || !Id(Agreement,TEXT("foreign_faction_id"),To) ||
                    !Store.TryReadFaction(From,Found,ChildFaction,OutError) || !Found ||
                    !Store.TryReadFaction(To,Found,ParentFaction,OutError) || !Found ||
                    ChildFaction.LeaderRulerId!=Request.SubordinateRulerId || ParentFaction.LeaderRulerId!=Request.SuperiorRulerId ||
                    !Store.TryReadFactionLink(From,To,EOGFactionLinkType::Subordination,Found,Link,OutError) ||
                    !Found || !Link.bActive || Link.UpdatedWorldTick>WorldTick)
                { if (OutError.IsEmpty()) OutError=TEXT("The accepted faction agreement does not establish these sovereign parties."); return false; }
                GrantState->SetStringField(TEXT("consent_from_faction_id"),From.ToString());
                GrantState->SetStringField(TEXT("consent_to_faction_id"),To.ToString());
            }
            else
            {
                FOGEntityId Superior,Subordinate; FString AgreementKind;
                if (Consent.EventType!=TEXT("diplomacy.resolved") ||
                    !Agreement->TryGetStringField(TEXT("agreement"),AgreementKind) || AgreementKind!=TEXT("sovereign_delegation") ||
                    !Id(Agreement,TEXT("superior_id"),Superior) || !Id(Agreement,TEXT("subordinate_id"),Subordinate) ||
                    Superior!=Request.SuperiorRulerId || Subordinate!=Request.SubordinateRulerId)
                { OutError=TEXT("The diplomatic receipt does not authorize this sovereign relationship."); return false; }
            }
        }
        bool Cycle=false;
        if (!HasDelegatedPermission(Request.SubordinateRulerId,Request.SuperiorRulerId,FOGEntityId(),NAME_None,WorldTick,Cycle,OutError)) return false;
        if (Cycle) { OutError=TEXT("Sovereign delegation cannot form an Authority cycle."); return false; }
        TArray<TSharedPtr<FJsonValue>> Transfers;
        for (const auto& TerritoryId:Request.TerritoryIds)
        {
            TArray<FOGTerritoryClaimRecord> Claims;
            if (!Store.ListTerritoryClaimsByTerritory(TerritoryId,Claims,OutError)) return false;
            bool ChildControls=false; TArray<TSharedPtr<FJsonValue>> PriorIds; int32 PriorStrength=0;
            for (const auto& Claim:Claims)
            {
                if (!Effective(Claim,WorldTick)) continue;
                if (Claim.RulerId==Request.SubordinateRulerId) ChildControls=true;
                if (Claim.RulerId==Request.SuperiorRulerId)
                { PriorIds.Add(MakeShared<FJsonValueString>(Claim.ClaimId.ToString())); PriorStrength=FMath::Max(PriorStrength,Claim.ControlStrengthBps); }
            }
            if (!ChildControls && PriorIds.IsEmpty())
            { OutError=TEXT("Delegation cannot manufacture control of a foreign holding."); return false; }
            if (!ChildControls)
            {
                auto Outcome=MakeShared<FJsonObject>(); Outcome->SetStringField(TEXT("territory_id"),TerritoryId.ToString());
                Outcome->SetStringField(TEXT("ruler_id"),Request.SubordinateRulerId.ToString()); Outcome->SetStringField(TEXT("operation"),TEXT("transfer"));
                Outcome->SetStringField(TEXT("mechanism"),TEXT("delegated_authority")); Outcome->SetNumberField(TEXT("control_strength_bps"),PriorStrength);
                Outcome->SetArrayField(TEXT("transferred_claim_ids"),PriorIds); Transfers.Add(MakeShared<FJsonValueObject>(Outcome));
            }
        }
        if (!Save(Store,GrantId,TEXT("sovereign_delegation"),WorldTick,GrantState,OutError)) return false;
        Payload->SetArrayField(TEXT("territorial_outcomes"),Transfers);
        const auto TransferReceipt=StableId(TEXT("sovereign_appointment"),Request.RequestId.ToString());
        if (!Emit(Store,TransferReceipt,TEXT("sovereignty.appointment_resolved"),Request.SuperiorRulerId,WorldTick,Payload,
            {Request.SubordinateRulerId,Request.ConsentEventId},OutError)) return false;
        for (int32 Index=0;Index<Transfers.Num();++Index)
        {
            FOGTerritoryClaimRecord Claim;
            if (!FOGTerritoryControlService(Store).ApplyResolvedOutcome(TransferReceipt,Index,WorldTick,{},Claim,OutError)) return false;
        }
        // The operation receipt describes the grant, while the separate causal
        // appointment receipt retains every exact physical transfer.
        Payload->RemoveField(TEXT("territorial_outcomes"));
    }
    if (!Save(Store,GrantId,TEXT("sovereign_delegation"),WorldTick,GrantState,OutError) ||
        !Emit(Store,Request.RequestId,TEXT("sovereignty.delegation_changed"),Request.SuperiorRulerId,WorldTick,Payload,
            {Request.SubordinateRulerId,Request.ConsentEventId},OutError)) return false;
    FOGRulerSovereigntyStateRecord State;
    if (!RefreshFromRules(Request.SubordinateRulerId,WorldTick,State,OutError) ||
        !RefreshFromRules(Request.SuperiorRulerId,WorldTick,State,OutError)) return false;
    return Transaction.Commit();
}

bool FOGSovereigntyService::HasDelegatedPermission(const FOGEntityId& Superior,const FOGEntityId& Subordinate,
    const FOGEntityId& TerritoryId,FName Permission,int64 WorldTick,bool& bOutAllowed,FString& OutError) const
{
    bOutAllowed=false; FGrantIndex Links;
    return Links.Read(Store,WorldTick,OutError) &&
        CheckGrantPath(Links,Superior,Subordinate,TerritoryId,Permission,WorldTick,bOutAllowed,OutError);
}

bool FOGSovereigntyService::CheckGrantPath(const FGrantIndex& Links,const FOGEntityId& Superior,
    const FOGEntityId& Subordinate,const FOGEntityId& TerritoryId,FName Permission,int64 WorldTick,
    bool& bOutAllowed,FString& OutError) const
{
    bOutAllowed=false;
    TArray<FOGEntityId> Queue; Queue.Add(Superior);
    TSet<FOGEntityId> Discovered; Discovered.Add(Superior);
    for (int32 I=0;I<Queue.Num();++I)
    {
        const auto Current=Queue[I];
        const auto* Outgoing=Links.Outgoing.Find(Current);
        if (!Outgoing) continue;
        for (const auto& Edge:*Outgoing)
        {
            const auto& Grant=Edge.Grant;
            const auto ChildId=Edge.ChildId;
            if (TerritoryId.IsValid() && !ContainsId(Grant,TEXT("territory_ids"),TerritoryId)) continue;
            if (!Permission.IsNone())
            {
                const TArray<TSharedPtr<FJsonValue>>* Permissions=nullptr; bool Permitted=false;
                if (Grant->TryGetArrayField(TEXT("permissions"),Permissions))
                    for (const auto& Value:*Permissions) if (FName(*Value->AsString())==Permission) Permitted=true;
                if (!Permitted) continue;
                bool EffectiveAuthority=false;
                if (!GrantCondition(Store,Grant,Current,ChildId,TerritoryId,WorldTick,EffectiveAuthority,OutError)) return false;
                if (!EffectiveAuthority) continue;
            }
            if (ChildId==Subordinate)
            {
                if (TerritoryId.IsValid() && !Permission.IsNone())
                {
                    TArray<FOGTerritoryClaimRecord> Claims;
                    if (!Store.ListTerritoryClaimsByRuler(ChildId,Claims,OutError)) return false;
                    for (const auto& Claim:Claims)
                        if (Claim.TerritoryId==TerritoryId && Effective(Claim,WorldTick)) { bOutAllowed=true; break; }
                }
                else bOutAllowed=true;
                return true;
            }
            if (!Discovered.Contains(ChildId)) { Discovered.Add(ChildId); Queue.Add(ChildId); }
        }
    }
    return true;
}

bool FOGSovereigntyService::ListContractRulers(const FOGEntityId& RulerId,int64 WorldTick,FName Permission,
    TArray<FOGEntityId>& OutRulers,FString& OutError) const
{
    OutRulers.Reset();
    if (!RulerId.IsValid() || WorldTick<0) { OutError=TEXT("Contract hierarchy requires a canonical Ruler and chronology."); return false; }
    OutRulers.Add(RulerId);
    TArray<FOGEntityId> Grants;
    if (!Store.ListEntityIdsByKind(TEXT("sovereign_delegation"),Grants,OutError)) return false;
    if (Grants.IsEmpty()) return true;
    if (WorldTick==MAX_int64)
    {
        bool Found=false; TSharedPtr<FJsonObject> Clock;
        if (!Load(Store,FOGCanonicalClockRuntime::ClockEntityId(),TEXT("runtime.canonical_clock"),Found,Clock,OutError) || !Found ||
            !Integer(Clock,TEXT("world_tick"),WorldTick) || WorldTick<0)
        { if (OutError.IsEmpty()) OutError=TEXT("Contract hierarchy projection requires the existing canonical clock."); return false; }
    }
    TSharedPtr<FJsonObject> Facts; FGrantIndex Links;
    if (!Links.Read(Store,WorldTick,OutError,nullptr,&Grants) || !BuildIndexedFacts(Links,RulerId,WorldTick,Facts,OutError)) return false;
    const TArray<TSharedPtr<FJsonValue>>* Values=nullptr;
    if (!Facts->TryGetArrayField(TEXT("subordinate_ruler_ids"),Values)) return true;
    for (const auto& Value:*Values)
    {
        FOGEntityId Owner;
        if (!FGuid::Parse(Value->AsString(),Owner.Value) || !Owner.IsValid()) return false;
        bool Allowed=Permission.IsNone();
        if (!Allowed)
        {
            TArray<FOGTerritoryClaimRecord> Claims;
            if (!Store.ListTerritoryClaimsByRuler(Owner,Claims,OutError)) return false;
            for (const auto& Claim:Claims)
            {
                if (!Effective(Claim,WorldTick)) continue;
                if (!CheckGrantPath(Links,RulerId,Owner,Claim.TerritoryId,Permission,WorldTick,Allowed,OutError)) return false;
                if (Allowed) break;
            }
        }
        if (Allowed) OutRulers.AddUnique(Owner);
    }
    return true;
}

bool FOGSovereigntyService::CanCommandManifestation(const FOGEntityId& ActingRulerId,const FOGEntityId& ManifestationId,
    int64 WorldTick,FName Permission,bool& bOutAllowed,FString& OutError) const
{
    bOutAllowed=false;
    if (!ActingRulerId.IsValid() || !ManifestationId.IsValid() || WorldTick<0)
    { OutError=TEXT("Contract command requires actual acting and controlled identities."); return false; }
    bool Found=false; FName Kind; FString State; int64 Revision=0;
    if (!Store.TryReadEntity(ManifestationId,Found,Kind,State,Revision,OutError)) return false;
    if (!Found || (Kind!=TEXT("ruler") && Kind!=TEXT("character_manifestation") && Kind!=TEXT("npc"))) return true;
    return FOGCharacterWorldStateService(Store).CanCommandIndividual(ActingRulerId,ManifestationId,WorldTick,Permission,bOutAllowed,OutError);
}

bool FOGSovereigntyService::ReadKnownSovereignty(const FOGEntityId& Observer,const FOGEntityId& Ruler,int64 WorldTick,
    bool& bOutKnown,FOGRulerSovereigntyStateRecord& OutState,FString& OutError) const
{
    bOutKnown=false; OutState={};
    if (Observer==Ruler) return Store.TryReadRulerSovereigntyState(Ruler,bOutKnown,OutState,OutError);
    bool Found=false; FOGKnowledgeFactRecord Fact;
    if (!Store.TryReadKnowledgeFact(Observer,TEXT("sovereignty"),Ruler,Found,Fact,OutError)) return false;
    if (!Found || Fact.UpdatedWorldTick>WorldTick || Fact.BeliefState==TEXT("unknown")) return true;
    TSharedPtr<FJsonObject> Known; if (!Read(Fact.ValueJson,Known,OutError)) return false;
    FString Current,Peak;
    if (!Known->TryGetStringField(TEXT("current_title"),Current)) return true;
    Known->TryGetStringField(TEXT("historical_peak_title"),Peak);
    OutState.RulerId=Ruler; OutState.CurrentTitle=FName(*Current); OutState.HistoricalPeakTitle=FName(*Peak);
    OutState.ScopeStateJson=Fact.ValueJson; OutState.UpdatedWorldTick=Fact.bHasEvidenceWorldTick?Fact.EvidenceWorldTick:Fact.LearnedWorldTick;
    bOutKnown=true; return true;
}

bool FOGSovereigntyService::RefreshAll(IOGWorldStore& Store,int64 WorldTick,FString& OutError,FOGOptionalPackageHost* Host)
{
    TArray<FOGEntityId> Claims; TSet<FOGEntityId> Rulers;
    if (!Store.ListEntityIdsByKind(TEXT("territory_claim"),Claims,OutError)) return false;
    for (const auto& Id:Claims)
    {
        bool Found=false; FOGTerritoryClaimRecord Claim;
        if (!Store.TryReadTerritoryClaim(Id,Found,Claim,OutError)) return false;
        if (Found && Claim.ClaimStartWorldTick<=WorldTick) Rulers.Add(Claim.RulerId);
    }
    FGrantIndex Links;
    if (!Links.Read(Store,WorldTick,OutError,&Rulers)) return false;
    const bool bSharedTransaction=Store.IsWriteTransactionActive();
    for (const auto& Ruler:Rulers)
    {
        FOGRulerSovereigntyStateRecord State;
        if (!FOGSovereigntyService(Store).RefreshIndexed(bSharedTransaction?&Links:nullptr,Ruler,WorldTick,State,OutError,Host)) return false;
    }
    return true;
}
