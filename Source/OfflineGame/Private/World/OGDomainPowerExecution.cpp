#include "World/OGDomainPowerExecution.h"
#include "World/OGDomainCoreService.h"
#include "World/OGDomainConceptSynthesis.h"
#include "World/OGStrategicRuleExecution.h"
#include "Combat/OGTurnBattle.h"
#include "Combat/OGRulerTurnCommand.h"
#include "Effects/OGNativeCombatEffect.h"
#include "Misc/SecureHash.h"
#include "OGMilitaryLogisticsInternal.h"

namespace { thread_local const IOGWorldStore* ResolvingDomainStore=nullptr; }
bool FOGDomainPowerExecution::IsResolvingProjection(const IOGWorldStore& Store)
{ return ResolvingDomainStore==&Store; }

bool UOGDomainCombatPowerDefinition::ValidateDefinition_Implementation(FString& Error) const
{
    if (!Super::ValidateDefinition_Implementation(Error) ||
        !FOGStrategicRuleExecution::ValidatePredicate(RecipientRequirementsJson,Error)) return false;
    if (!PersonalWorldInteractionJson.IsEmpty() && !FOGStrategicRuleExecution::ValidatePredicate(PersonalWorldInteractionJson,Error)) return false;
    if (ConflictGroup.IsNone() || (OverlapPolicy!=TEXT("exclusive") && OverlapPolicy!=TEXT("additive")) ||
        (StatEffects.IsEmpty() && RuleEffects.IsEmpty() && GrantedCapabilities.IsEmpty() && RulerCommands.IsEmpty()))
    { Error=TEXT("Domain combat power requires executable effects/capabilities/commands and an authored overlap rule."); return false; }
    for (const auto& Ref:StatEffects) if (Ref.System!=TEXT("effect") || !Ref.Id.IsValid())
    { Error=TEXT("Domain stat effects must reference existing shared effect definitions."); return false; }
    TSet<FOGContentId> SeenRules;
    for (const auto& Ref:RuleEffects)
    {
        if (Ref.System!=TEXT("effect") || !Ref.Id.IsValid() || SeenRules.Contains(Ref.Id))
        { Error=TEXT("Domain rule effects require distinct exact shared effect definitions."); return false; }
        SeenRules.Add(Ref.Id);
    }
    for (const auto& Ref:RulerCommands) if (Ref.System!=UOGRulerTurnCommand::SystemId() || !Ref.Id.IsValid())
    { Error=TEXT("Domain commands must reference the existing native Ruler command system."); return false; }
    for (const auto& Capability:GrantedCapabilities) if (Capability.IsNone())
    { Error=TEXT("Domain capability identities cannot be empty."); return false; }
    return true;
}
void UOGDomainCombatPowerDefinition::CollectRequiredDefinitions(TArray<FOGDefinitionReference>& Out) const
{ Super::CollectRequiredDefinitions(Out); Out.Append(StatEffects); Out.Append(RuleEffects); Out.Append(RulerCommands); }
bool UOGDomainCombatPowerDefinition::ValidateResolvedReferences(const FOGDefinitionResolver& Resolve,FString& Error) const
{
    for (const auto& Ref:StatEffects)
    {
        const auto* Effect=Cast<UOGNativeCombatEffect>(Resolve(Ref.System,Ref.Id));
        if (!Effect || !Effect->ValidateDefinition(Error) || Effect->Specification.Mechanic!=EOGNativeEffectMechanic::StatModifier ||
            !Effect->Specification.FreezeOtherTurnEffectIds.IsEmpty() || !Effect->Specification.FreezeOtherWorldEffectIds.IsEmpty())
        { if (Error.IsEmpty()) Error=TEXT("Domain ambient stat powers require the shared StatModifier executor; use a native command for a one-shot action."); return false; }
    }
    for (const auto& Ref:RulerCommands)
    {
        const auto* Command=Cast<UOGRulerTurnCommand>(Resolve(Ref.System,Ref.Id));
        if (!Command || !Command->ValidateDefinition(Error) || !Command->bRequiresDomainAuthority)
        { if (Error.IsEmpty()) Error=TEXT("Domain command references must require actual Domain authority."); return false; }
    }
    for (const auto& Ref:RuleEffects)
    {
        const auto* Effect=Cast<UOGNativeCombatEffect>(Resolve(Ref.System,Ref.Id));
        if (!Effect || !Effect->ValidateDefinition(Error) || !Effect->ValidateResolvedReferences(Resolve,Error) ||
            Effect->Specification.Mechanic!=EOGNativeEffectMechanic::RuleModifier ||
            !Effect->Specification.FreezeOtherTurnEffectIds.IsEmpty() || !Effect->Specification.FreezeOtherWorldEffectIds.IsEmpty())
        { if (Error.IsEmpty()) Error=TEXT("Domain ambient rules require sourced native rule clauses without status-clock side effects."); return false; }
    }
    return true;
}

bool FOGDomainPowerExecution::ReadForEntity(IOGWorldStore& Store,const FOGEntityId& Entity,int64 WorldTick,
    FOGDomainCombatProjection& Out,FString& Error,FOGOptionalPackageHost* Host)
{
    using namespace OGMilitaryLogistics;
    TGuardValue<const IOGWorldStore*> ProjectionGuard(ResolvingDomainStore,&Store);
    Out={}; Error.Reset();
    bool Found=false; FOGWorldPresenceRecord Presence;
    if (!Store.TryReadWorldPresence(Entity,Found,Presence,Error)) return false;
    if (!Found) return true;
    if (Presence.UpdatedWorldTick>WorldTick) { Error=TEXT("Domain combat projection cannot use future physical presence."); return false; }
    FOGStrategicDefinitionScope Scope(Store,Host);
    auto* Library=UOGDefinitionLibrary::Get();
    TArray<FOGEntityId> RuntimeIds;
    if (!Store.ListEntityIdsByKind(TEXT("domain_core_runtime"),RuntimeIds,Error)) return false;
    struct FGrant
    {
        FOGEntityId Core,Controller;
        UOGDomainCombatPowerDefinition* Definition=nullptr;
        TSharedPtr<FOGDomainConstructedPower> Constructed;
    };
    TArray<FGrant> Grants;
    TArray<TSharedPtr<FJsonValue>> AppliedSources;
    for (const auto& RuntimeId:RuntimeIds)
    {
        // Historical Cores without an admitted operational profile have no manufactured power.
        FName Kind; FString EntityJson; int64 Revision=0;
        if (!Store.TryReadEntity(RuntimeId,Found,Kind,EntityJson,Revision,Error)) return false;
        if (!Found || Kind!=TEXT("domain_core_runtime"))
        { Error=TEXT("The indexed Domain runtime no longer has its canonical entity kind."); return false; }
        TSharedPtr<FJsonObject> CoreState;
        if (!Parse(EntityJson,CoreState,Error)) return false;
        const FOGEntityId CoreId=Id(CoreState,TEXT("core_id"));
        if (!CoreId.IsValid()) { Error=TEXT("Operational Domain profile has lost its Core identity."); return false; }
        FOGDomainPowerProjection Powers;
        if (!FOGDomainCoreService(Store).ReadAvailablePowers(CoreId,Presence.LocationId,WorldTick,Powers,Error,Host)) return false;
        TArray<FGrant> Candidates;
        for (const auto& Ref:Powers.Powers)
        {
            if (Ref.System!=UOGDomainCombatPowerDefinition::SystemId())
            {
                // Other explicitly authored Domain components are not advertised as combat effects.
                if (Ref.System==TEXT("domain_profile") || Ref.System==TEXT("domain_concept")) continue;
                Error=TEXT("Active Domain power has no admitted combat adapter: ")+Ref.System.ToString()+TEXT("/")+Ref.Id.ToString(); return false;
            }
            auto* Definition=Library ? Cast<UOGDomainCombatPowerDefinition>(Library->Resolve(Ref.System,Ref.Id)) : nullptr;
            if (!Definition || !Definition->ValidateDefinition(Error) ||
                !Definition->ValidateResolvedReferences([&](FName System,const FOGContentId& Id){return Library->Resolve(System,Id);},Error)) return false;
            Candidates.Add({CoreId,Powers.ControllerRulerId,Definition,nullptr});
        }
        for (const auto& Concept:Powers.ConstructedPowerConcepts)
        {
            TSharedPtr<FOGDomainConstructedPower> Power;
            if (!FOGDomainConceptSynthesisService::ReadPower(Store,Host,CoreId,Concept,WorldTick,Power,Error)) return false;
            Candidates.Add({CoreId,Powers.ControllerRulerId,Power->Definition.Get(),Power});
        }
        for (const auto& Candidate:Candidates)
        {
            auto* Definition=Candidate.Definition;
            FOGStrategicRuleContext Context;
            Context.ActorId=Powers.ControllerRulerId; Context.SubjectId=CoreId; Context.TargetId=Entity;
            Context.LocationId=Presence.LocationId; Context.TerritoryId=Powers.TerritoryId; Context.WorldTick=WorldTick; Context.PackageHost=Host;
            Context.Bindings.Add(TEXT("core"),CoreId); Context.Bindings.Add(TEXT("recipient"),Entity);
            Context.Facts=MakeShared<FJsonObject>(); Context.Facts->SetBoolField(TEXT("contested"),Powers.bContested);
            Context.Facts->SetBoolField(TEXT("recipient_is_controller"),Entity==Powers.ControllerRulerId);
            bool Eligible=false;
            if (!FOGStrategicRuleExecution::Evaluate(Store,Definition->RecipientRequirementsJson,Context,Eligible,Error)) return false;
            if (!Eligible) continue;
            FOGProtagonistWorldManifestationStateRecord Personal; bool HasPersonal=false;
            if (!Store.TryReadProtagonistWorldManifestationState(Entity,HasPersonal,Personal,Error)) return false;
            if (HasPersonal)
            {
                TSharedPtr<FJsonObject> PersonalState;
                if (!Parse(Personal.EvolutionStateJson,PersonalState,Error)) return false;
                Context.Facts->SetObjectField(TEXT("personal_world"),PersonalState);
                if (Definition->PersonalWorldInteractionJson.IsEmpty()) continue;
                if (!FOGStrategicRuleExecution::Evaluate(Store,Definition->PersonalWorldInteractionJson,Context,Eligible,Error)) return false;
                if (!Eligible) continue;
            }
            const auto* Previous=Grants.FindByPredicate([&](const auto& Grant){return Grant.Core==CoreId && Grant.Definition->DefinitionId==Definition->DefinitionId;});
            if (Previous && Previous->Definition!=Definition)
            { Error=TEXT("The actual Core has conflicting installed and constructed native power identities."); return false; }
            if (!Previous) Grants.Add(Candidate);
        }
    }
    TMap<FName,TArray<FGrant>> Groups;
    for (const auto& Grant:Grants) Groups.FindOrAdd(Grant.Definition->ConflictGroup).Add(Grant);
    for (const auto& Pair:Groups)
    {
        const auto& Group=Pair.Value;
        const bool Additive=!Group.ContainsByPredicate([](const auto& G){return G.Definition->OverlapPolicy!=TEXT("additive");});
        TArray<FGrant> Selected;
        if (Additive) Selected=Group;
        else
        {
            const FGrant* Winner=nullptr; bool Ambiguous=false;
            for (const auto& Grant:Group)
            {
                if (Grant.Definition->OverlapPolicy==TEXT("additive") && Group.Num()>1)
                { Error=TEXT("Overlapping Domain powers disagree on their authored composition policy."); return false; }
                const int32 Priority=Winner?FOGRulePriority::Compare(Grant.Definition->Priority,Winner->Definition->Priority):1;
                if (Priority>0) { Winner=&Grant; Ambiguous=false; }
                else if (Priority==0 &&
                    (Grant.Core!=Winner->Core || Grant.Definition->DefinitionId!=Winner->Definition->DefinitionId))
                    Ambiguous=true;
            }
            if (Ambiguous) { Error=TEXT("Equal-authority Domain contest requires an explicit authored interaction rule."); return false; }
            if (Winner) Selected.Add(*Winner);
        }
        for (const auto& Grant:Selected)
        {
            TSharedPtr<FJsonObject> Provenance;
            if (Grant.Constructed)
            { Provenance=Grant.Constructed->Provenance; Out.ConstructedPowerConsumers.AddUnique(Grant.Constructed); }
            else if (!FOGStrategicRuleExecution::CaptureDefinitionProvenance(Store,*Grant.Definition,Host,Provenance,Error)) return false;
            auto Source=MakeShared<FJsonObject>();
            Put(Source,TEXT("core_id"),Grant.Core); Put(Source,TEXT("controller_ruler_id"),Grant.Controller);
            Source->SetStringField(TEXT("power_id"),Grant.Definition->DefinitionId.ToString());
            Source->SetObjectField(Grant.Constructed?TEXT("construction_provenance"):TEXT("definition_provenance"),Provenance);
            AppliedSources.Add(MakeShared<FJsonValueObject>(Source));
            Out.SourceCoreIds.AddUnique(Grant.Core); Out.SourcePowerIds.AddUnique(Grant.Definition->DefinitionId);
            for (const auto& Capability:Grant.Definition->GrantedCapabilities) Out.Capabilities.AddUnique(Capability);
            for (const auto& Ref:Grant.Definition->StatEffects)
            {
                const auto* Effect=Library?Cast<UOGNativeCombatEffect>(Library->Resolve(Ref.System,Ref.Id)):nullptr;
                if (!Effect) { Error=TEXT("A projected Domain statistic lost its installed native effect source."); return false; }
                Out.Modifiers.Append(Effect->Specification.Modifiers);
            }
            TArray<TSharedPtr<FJsonValue>> RuleSources;
            for (const auto& Ref:Grant.Definition->RuleEffects)
            {
                auto* Effect=Library?Cast<UOGNativeCombatEffect>(Library->Resolve(Ref.System,Ref.Id)):nullptr;
                if (!Effect) { Error=TEXT("A projected Domain rule lost its installed native effect source."); return false; }
                TSharedPtr<FJsonObject> RuleProvenance;
                if (!FOGStrategicRuleExecution::CaptureDefinitionProvenance(Store,*Effect,Host,RuleProvenance,Error)) return false;
                RuleSources.Add(MakeShared<FJsonValueObject>(RuleProvenance));
                FOGNativeContextualRule Rule;
                Rule.SourceCoreId=Grant.Core; Rule.SourcePowerId=Grant.Definition->DefinitionId;
                Rule.SourceUnitId=Grant.Controller;
                Rule.Definition=Effect->Specification;
                const FString Key=Entity.ToString()+TEXT("|domain_rule|")+Grant.Core.ToString()+TEXT("|")+
                    Rule.SourcePowerId.ToString()+TEXT("|")+Ref.Id.ToString();
                FGuid Id; FGuid::ParseExact(FMD5::HashAnsiString(*Key),EGuidFormats::Digits,Id);
                Rule.InstanceId=FOGEntityId(Id);
                Rule.Definition.CollectMechanicalEffectReferences(Out.ConditionEffectIds);
                Out.Rules.Add(MoveTemp(Rule));
            }
            Source->SetArrayField(TEXT("rule_effect_provenance"),MoveTemp(RuleSources));
            if (Grant.Controller==Entity) for (const auto& Ref:Grant.Definition->RulerCommands)
            {
                if (const auto* Previous=Out.CommandCoreIds.Find(Ref.Id); Previous && *Previous!=Grant.Core)
                { Error=TEXT("Domain command has multiple active resource authorities; authored overlap must choose its source."); return false; }
                Out.RulerCommandIds.AddUnique(Ref.Id); Out.CommandCoreIds.Add(Ref.Id,Grant.Core);
            }
        }
    }
    auto Evidence=MakeShared<FJsonObject>();
    Put(Evidence,TEXT("recipient_id"),Entity); Put(Evidence,TEXT("location_id"),Presence.LocationId);
    PutTick(Evidence,TEXT("world_tick"),WorldTick); Evidence->SetArrayField(TEXT("sources"),MoveTemp(AppliedSources));
    TArray<TSharedPtr<FJsonValue>> Capabilities,Commands;
    for (const auto& Capability:Out.Capabilities) Capabilities.Add(MakeShared<FJsonValueString>(Capability.ToString()));
    for (const auto& Command:Out.RulerCommandIds) Commands.Add(MakeShared<FJsonValueString>(Command.ToString()));
    Evidence->SetArrayField(TEXT("capabilities"),MoveTemp(Capabilities));
    Evidence->SetArrayField(TEXT("ruler_commands"),MoveTemp(Commands));
    Out.EvidenceJson=Json(Evidence);
    return true;
}

bool FOGDomainPowerExecution::ApplyCombatProjection(IOGWorldStore& Store,FOGTurnBattle& Battle,
    int64 WorldTick,FOGOptionalPackageHost* Host,FString& Error,const FOGEntityId& AdditionalSource)
{
    using namespace OGMilitaryLogistics;
    TMap<FOGEntityId,TArray<FOGNativeEffectModifier>> Projected;
    TMap<FOGEntityId,TArray<FOGNativeContextualRule>> ProjectedRules;
    TSet<FOGContentId> ConditionEffects;
    TArray<TSharedPtr<FOGDomainConstructedPower>> ConstructedConsumers;
    TArray<FOGEntityId> Recipients;
    for (const auto& Unit:Battle.GetState().Units) Recipients.AddUnique(Unit.UnitEntityId);
    if (AdditionalSource.IsValid()) Recipients.AddUnique(AdditionalSource);
    TArray<TSharedPtr<FJsonValue>> Evidence;
    for (const auto& Entity:Recipients)
    {
        FOGDomainCombatProjection Projection;
        if (!ReadForEntity(Store,Entity,WorldTick,Projection,Error,Host)) return false;
        if (!Projection.Modifiers.IsEmpty()) Projected.Add(Entity,MoveTemp(Projection.Modifiers));
        if (!Projection.Rules.IsEmpty()) ProjectedRules.Add(Entity,MoveTemp(Projection.Rules));
        for (const auto& Id:Projection.ConditionEffectIds) ConditionEffects.Add(Id);
        ConstructedConsumers.Append(MoveTemp(Projection.ConstructedPowerConsumers));
        if (!Projection.SourceCoreIds.IsEmpty())
        {
            TSharedPtr<FJsonObject> Applied;
            if (!Parse(Projection.EvidenceJson,Applied,Error)) return false;
            Evidence.Add(MakeShared<FJsonValueObject>(Applied));
        }
    }
    auto Applied=MakeShared<FJsonObject>(); Applied->SetArrayField(TEXT("domain_projections"),MoveTemp(Evidence));
    Battle.DomainStatProjections=MoveTemp(Projected);
    Battle.DomainRuleProjections=MoveTemp(ProjectedRules);
    Battle.DomainConditionEffectIds=MoveTemp(ConditionEffects);
    Battle.DomainConstructedPowerConsumers=MoveTemp(ConstructedConsumers);
    Battle.DomainProjectionEvidenceJson=Json(Applied);
    return true;
}

bool FOGDomainPowerExecution::ProjectExternalCombatSource(IOGWorldStore& Store,const FOGTurnBattle& Battle,
    FOGCombatUnitState& Source,int64 WorldTick,FOGOptionalPackageHost* Host,FString& Error)
{
    FOGDomainCombatProjection Projection;
    if (!ReadForEntity(Store,Source.UnitEntityId,WorldTick,Projection,Error,Host)) return false;
    FOGTurnBattle::FNativeWideRates Rates;
    Source.Stats=Battle.ProjectNativeStatsWithRates(Source,&Projection.Modifiers,Rates);
    return true;
}

bool FOGDomainPowerExecution::AttachCombatEvidence(const FOGTurnBattle& Battle,FOGWorldEvent& Event,FString& Error)
{
    using namespace OGMilitaryLogistics;
    if (Battle.DomainProjectionEvidenceJson.IsEmpty()) return true;
    TSharedPtr<FJsonObject> Applied,Payload;
    if (!Parse(Battle.DomainProjectionEvidenceJson,Applied,Error) || !Parse(Event.PayloadJson,Payload,Error)) return false;
    const TArray<TSharedPtr<FJsonValue>>* Projections=nullptr;
    if (!Applied->TryGetArrayField(TEXT("domain_projections"),Projections))
    { Error=TEXT("The owning combat candidate has lost its Domain projection evidence."); return false; }
    Payload->SetArrayField(TEXT("domain_projections"),*Projections);
    for (const auto& Value:*Projections)
    {
        const auto Projection=Value->AsObject();
        Event.RelatedEntities.AddUnique(Id(Projection,TEXT("recipient_id")));
        for (const auto& Source:Projection->GetArrayField(TEXT("sources")))
            Event.RelatedEntities.AddUnique(Id(Source->AsObject(),TEXT("core_id")));
    }
    Event.PayloadJson=Json(Payload);
    return true;
}

bool FOGDomainPowerExecution::ReadCommandAuthority(IOGWorldStore& Store,const FOGEntityId& Ruler,
    const UOGRulerTurnCommand& Command,int64 WorldTick,bool& Allowed,FOGEntityId& OutCore,FString& Error,FOGOptionalPackageHost* Host)
{
    Allowed=!Command.bRequiresDomainAuthority; OutCore={};
    if (!Command.bRequiresDomainAuthority) return true;
    FOGDomainCombatProjection Projection;
    if (!ReadForEntity(Store,Ruler,WorldTick,Projection,Error,Host)) return false;
    if (const auto* Core=Projection.CommandCoreIds.Find(Command.DefinitionId)) { OutCore=*Core; Allowed=true; }
    return true;
}
bool FOGDomainPowerExecution::ConsumeCommandAuthority(IOGWorldStore& Store,const FOGEntityId& Ruler,
    const UOGRulerTurnCommand& Command,const FOGEntityId& Target,const FOGEntityId& ActionId,
    int64 WorldTick,FString& Error,FOGOptionalPackageHost* Host)
{
    bool Allowed=false; FOGEntityId Core;
    if (!ReadCommandAuthority(Store,Ruler,Command,WorldTick,Allowed,Core,Error,Host)) return false;
    if (!Allowed) { Error=TEXT("The Ruler command's actual Domain power is no longer available."); return false; }
    if (!Command.DomainUseOperationId.IsValid()) return true;
    return FOGDomainCoreService(Store).ExecuteOperation(Ruler,Core,Command.DomainUseOperationId,Target,ActionId,WorldTick,Error,Host);
}
