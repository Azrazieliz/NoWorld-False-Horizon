#include "Gacha/OGRulerGachaAccessService.h"
#include "World/OGRealityGraphService.h"
#include "World/OGStrategicRuleExecution.h"
#include "../World/OGSovereigntyJson.h"

using namespace OGSovereigntyJson;

bool FOGRulerGachaAccessService::RefreshFromPhysicalControl(const FOGEntityId& RulerId,int64 WorldTick,
    const FOGCalendarElapsedResolver& CalendarResolver,FOGRulerGachaAccessRecord& OutAccess,FString& OutError)
{
    FTransaction Transaction(Store,OutError); if (!Transaction) return false;
    const auto BindingId=StableId(TEXT("ruler_gacha_clock"),RulerId.ToString());
    bool Bound=false; TSharedPtr<FJsonObject> Binding;
    if (!Load(Store,BindingId,TEXT("ruler_gacha_clock"),Bound,Binding,OutError)) return false;
    bool Found=false; FOGRulerGachaAccessRecord Prior;
    if (!Store.TryReadRulerGachaAccess(RulerId,Found,Prior,OutError)) return false;
    if (Found && Prior.bPermanentlyUnlocked)
    {
        Binding->SetStringField(TEXT("ruler_id"),RulerId.ToString()); Binding->RemoveField(TEXT("next_due_tick"));
        PutInteger(Binding,TEXT("updated_world_tick"),WorldTick);
        if (!Save(Store,BindingId,TEXT("ruler_gacha_clock"),WorldTick,Binding,OutError)) return false;
        bool Granted=false;
        if (!EnsureInitialDimensionalAllocation(RulerId,WorldTick,Granted,OutError)) return false;
        OutAccess=Prior; return Transaction.Commit();
    }
    FOGEntityId TimeDomain;
    if (Bound && !Id(Binding,TEXT("qualification_time_domain_id"),TimeDomain,false))
    { OutError=TEXT("The retained gacha qualification clock is invalid."); return false; }
    TArray<FOGTerritoryClaimRecord> Claims;
    if (!Store.ListTerritoryClaimsByRuler(RulerId,Claims,OutError)) return false;
    const FOGTerritoryClaimRecord* Earliest=nullptr; int64 EarliestStart=MAX_int64;
    for (const auto& Claim:Claims)
    {
        if (Claim.ClaimStartWorldTick>WorldTick || Claim.UpdatedWorldTick>WorldTick) continue;
        const bool Grace=Claim.ControlState==TEXT("displaced") && Claim.bHasReclaimDeadline && WorldTick<=Claim.ReclaimDeadlineWorldTick;
        if (!Effective(Claim,WorldTick) && !Grace) continue;
        const int64 Start=Claim.bHasEffectiveControlStart?Claim.EffectiveControlStartWorldTick:Claim.ClaimStartWorldTick;
        if (!Earliest || Start<EarliestStart || (Start==EarliestStart && Claim.ClaimId.ToString()<Earliest->ClaimId.ToString()))
        { Earliest=&Claim; EarliestStart=Start; }
    }
    if (!TimeDomain.IsValid() && Earliest)
    {
        FOGTerritoryRecord Territory; FOGEntityId Reality;
        if (!Store.TryReadTerritory(Earliest->TerritoryId,Found,Territory,OutError) || !Found ||
            !FOGRealityGraphService(Store).ResolveLocationRealityTime(Territory.RootLocationId,EarliestStart,Reality,TimeDomain,OutError)) return false;
        Binding->SetStringField(TEXT("ruler_id"),RulerId.ToString());
        Binding->SetStringField(TEXT("qualification_time_domain_id"),TimeDomain.ToString());
        Binding->SetStringField(TEXT("origin_territory_id"),Territory.TerritoryId.ToString());
        Binding->SetStringField(TEXT("origin_claim_id"),Earliest->ClaimId.ToString());
        PutInteger(Binding,TEXT("origin_world_tick"),EarliestStart);
    }
    if (!RefreshGachaQualification(RulerId,WorldTick,TimeDomain,FOGStrategicRuleExecution::CalendarResolver(CalendarResolver),OutAccess,OutError)) return false;
    if (!OutAccess.bHasQualificationStart && !OutAccess.bPermanentlyUnlocked)
    {
        // History remains in canonical claims/events. This clock identity is
        // cleared only after all applicable continuity genuinely ended.
        Binding->RemoveField(TEXT("qualification_time_domain_id")); Binding->RemoveField(TEXT("origin_claim_id"));
        Binding->RemoveField(TEXT("origin_territory_id")); Binding->RemoveField(TEXT("origin_world_tick"));
    }
    Binding->SetStringField(TEXT("ruler_id"),RulerId.ToString());
    PutInteger(Binding,TEXT("updated_world_tick"),WorldTick); Binding->RemoveField(TEXT("next_due_tick"));
    if (!Save(Store,BindingId,TEXT("ruler_gacha_clock"),WorldTick,Binding,OutError)) return false;
    TOptional<int64> Next;
    if (!NextQualificationDeadline(RulerId,WorldTick,CalendarResolver,Next,OutError)) return false;
    if (Next.IsSet()) PutInteger(Binding,TEXT("next_due_tick"),Next.GetValue());
    if (!Save(Store,BindingId,TEXT("ruler_gacha_clock"),WorldTick,Binding,OutError)) return false;
    if (OutAccess.bPermanentlyUnlocked)
    { bool Granted=false; if (!EnsureInitialDimensionalAllocation(RulerId,WorldTick,Granted,OutError)) return false; }
    return Transaction.Commit();
}

bool FOGRulerGachaAccessService::NextQualificationDeadline(const FOGEntityId& RulerId,int64 WorldTick,
    const FOGCalendarElapsedResolver& CalendarResolver,TOptional<int64>& OutDeadline,FString& OutError) const
{
    OutDeadline.Reset(); bool Found=false; FOGRulerGachaAccessRecord Access;
    if (!Store.TryReadRulerGachaAccess(RulerId,Found,Access,OutError)) return false;
    if (!Found || Access.bPermanentlyUnlocked || !Access.bHasQualificationStart || Access.bHasQualificationSuspendedTick) return true;
    TSharedPtr<FJsonObject> Binding; FOGEntityId TimeDomain;
    if (!Load(Store,StableId(TEXT("ruler_gacha_clock"),RulerId.ToString()),TEXT("ruler_gacha_clock"),Found,Binding,OutError) ||
        !Found || !Id(Binding,TEXT("qualification_time_domain_id"),TimeDomain))
    { if (OutError.IsEmpty()) OutError=TEXT("Active gacha qualification has no retained physical calendar binding."); return false; }
    const auto Resolver=FOGStrategicRuleExecution::CalendarResolver(CalendarResolver); FOGWorldTimeService Time(Store);
    int64 Low=Access.QualificationStartWorldTick,High=Low,Step=1; bool Elapsed=false;
    if (!Time.HasStrictlyMoreThanCalendarDuration(TimeDomain,Access.QualificationStartWorldTick,High,TEXT("month"),1,Resolver,Elapsed,OutError)) return false;
    while (!Elapsed)
    {
        if (High==MAX_int64) { OutError=TEXT("Gacha qualification has no representable canonical deadline."); return false; }
        Low=High; High=Step>MAX_int64-High?MAX_int64:High+Step; Step=Step>MAX_int64/2?MAX_int64:Step*2;
        if (!Time.HasStrictlyMoreThanCalendarDuration(TimeDomain,Access.QualificationStartWorldTick,High,TEXT("month"),1,Resolver,Elapsed,OutError)) return false;
    }
    while (High-Low>1)
    {
        const int64 Middle=Low+(High-Low)/2;
        if (!Time.HasStrictlyMoreThanCalendarDuration(TimeDomain,Access.QualificationStartWorldTick,Middle,TEXT("month"),1,Resolver,Elapsed,OutError)) return false;
        if (Elapsed) High=Middle; else Low=Middle;
    }
    OutDeadline=High; return true;
}

bool FOGRulerGachaAccessService::RefreshAll(IOGWorldStore& Store,int64 WorldTick,
    const FOGCalendarElapsedResolver& CalendarResolver,FString& OutError)
{
    TArray<FOGEntityId> ClaimIds; TSet<FOGEntityId> Rulers;
    if (!Store.ListEntityIdsByKind(TEXT("territory_claim"),ClaimIds,OutError)) return false;
    for (const auto& ClaimId:ClaimIds)
    {
        bool Found=false; FOGTerritoryClaimRecord Claim;
        if (!Store.TryReadTerritoryClaim(ClaimId,Found,Claim,OutError)) return false;
        if (Found && Claim.ClaimStartWorldTick<=WorldTick) Rulers.Add(Claim.RulerId);
    }
    TArray<FOGEntityId> Bindings;
    if (!Store.ListEntityIdsByKind(TEXT("ruler_gacha_clock"),Bindings,OutError)) return false;
    for (const auto& BindingId:Bindings)
    {
        bool Found=false; TSharedPtr<FJsonObject> State; FOGEntityId Ruler;
        if (!Load(Store,BindingId,TEXT("ruler_gacha_clock"),Found,State,OutError)) return false;
        if (Found && Id(State,TEXT("ruler_id"),Ruler)) Rulers.Add(Ruler);
    }
    for (const auto& Ruler:Rulers)
    {
        FOGRulerGachaAccessRecord Access;
        if (!FOGRulerGachaAccessService(Store).RefreshFromPhysicalControl(Ruler,WorldTick,CalendarResolver,Access,OutError)) return false;
    }
    return true;
}
