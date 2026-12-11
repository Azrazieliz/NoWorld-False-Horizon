#include "Gacha/OGRulerPreparationAllocationDefinition.h"
#include "Gacha/OGRulerGachaAccessService.h"
#include "World/OGSovereigntyService.h"
#include "World/OGStrategicRuleExecution.h"
#include "Runtime/OGReportService.h"
#include "../World/OGSovereigntyJson.h"

using namespace OGSovereigntyJson;

bool UOGRulerPreparationAllocationDefinition::ValidateDefinition_Implementation(FString& Error) const
{
    if (!Super::ValidateDefinition_Implementation(Error)) return false;
    if (System!=SystemId() || OriginalSourceReference.TrimStartAndEnd().IsEmpty() || Resources.IsEmpty() ||
        !FOGStrategicRuleExecution::ValidatePredicate(EligibilityJson,Error))
    { if (Error.IsEmpty()) Error=TEXT("The first-Ruler allocation requires sourced dimensional eligibility and resource amounts."); return false; }
    TSet<FOGContentId> Seen;
    for (const auto& Resource:Resources)
    {
        if (!Resource.ResourceId.IsValid() || Resource.Amount<=0 || Seen.Contains(Resource.ResourceId))
        { Error=TEXT("First-Ruler allocation resources must be distinct positive authored amounts."); return false; }
        Seen.Add(Resource.ResourceId);
    }
    return true;
}

bool FOGRulerGachaAccessService::EnsureInitialDimensionalAllocation(const FOGEntityId& RulerId,int64 WorldTick,
    bool& bOutGranted,FString& OutError)
{
    bOutGranted=false; FTransaction Transaction(Store,OutError); if (!Transaction) return false;
    bool Found=false; FOGRulerGachaAccessRecord Access;
    if (!Store.TryReadRulerGachaAccess(RulerId,Found,Access,OutError)) return false;
    if (!Found || !Access.bPermanentlyUnlocked || !Access.bHasUnlockedWorldTick || Access.UnlockedWorldTick>WorldTick)
        return Transaction.Commit();
    const auto AllocationId=StableId(TEXT("initial_dimensional_allocation"),RulerId.ToString());
    TSharedPtr<FJsonObject> State;
    if (!Load(Store,AllocationId,TEXT("initial_dimensional_allocation"),Found,State,OutError)) return false;
    FString Status; State->TryGetStringField(TEXT("status"),Status);
    if (Status==TEXT("granted")) { bOutGranted=true; return Transaction.Commit(); }
    FOGStrategicRuleContext Context; Context.ActorId=RulerId; Context.SubjectId=RulerId; Context.WorldTick=WorldTick;
    if (!FOGSovereigntyService(Store).BuildFacts(RulerId,WorldTick,Context.Facts,OutError)) return false;
    TSharedPtr<FJsonObject> Clock;
    if (!Load(Store,StableId(TEXT("ruler_gacha_clock"),RulerId.ToString()),TEXT("ruler_gacha_clock"),Found,Clock,OutError)) return false;
    if (Found)
    {
        Context.Facts->SetObjectField(TEXT("qualification"),Clock);
        FOGEntityId Territory,Time;
        if (Id(Clock,TEXT("origin_territory_id"),Territory,false)) Context.TerritoryId=Territory;
        if (Id(Clock,TEXT("qualification_time_domain_id"),Time,false) && Time.IsValid()) Context.Bindings.Add(TEXT("qualification_time_domain"),Time);
    }
    PutInteger(Context.Facts,TEXT("gacha_unlocked_world_tick"),Access.UnlockedWorldTick);
    auto* Library=UOGDefinitionLibrary::Get(); TArray<UDataAsset*> Definitions;
    if (Library) Library->List(UOGRulerPreparationAllocationDefinition::SystemId(),UOGRulerPreparationAllocationDefinition::StaticClass(),Definitions);
    TArray<UOGRulerPreparationAllocationDefinition*> Eligible;
    for (auto* Asset:Definitions)
    {
        auto* Definition=Cast<UOGRulerPreparationAllocationDefinition>(Asset); bool Matches=false;
        if (!Definition || !Definition->ValidateDefinition(OutError) ||
            !FOGStrategicRuleExecution::Evaluate(Store,Definition->EligibilityJson,Context,Matches,OutError)) return false;
        if (Matches) Eligible.Add(Definition);
    }
    State->SetStringField(TEXT("ruler_id"),RulerId.ToString());
    PutInteger(State,TEXT("qualified_world_tick"),Access.UnlockedWorldTick); PutInteger(State,TEXT("updated_world_tick"),WorldTick);
    if (Eligible.Num()!=1)
    {
        State->SetStringField(TEXT("status"),Eligible.IsEmpty()?TEXT("pending_authored_allocation"):TEXT("ambiguous_authored_allocation"));
        if (!Save(Store,AllocationId,TEXT("initial_dimensional_allocation"),WorldTick,State,OutError)) return false;
        return Transaction.Commit();
    }
    auto* Definition=Eligible[0]; TArray<TSharedPtr<FJsonValue>> Granted; TSharedPtr<FJsonObject> DefinitionProvenance;
    if (!FOGStrategicRuleExecution::CaptureDefinitionProvenance(Store,*Definition,nullptr,DefinitionProvenance,OutError)) return false;
    State->SetObjectField(TEXT("provenance"),DefinitionProvenance);
    State->SetObjectField(TEXT("definition_provenance"),DefinitionProvenance);
    for (const auto& Resource:Definition->Resources)
    {
        int64 Balance=0;
        if (!Store.TryReadResourceBalance(RulerId,Resource.ResourceId,Found,Balance,OutError,WorldTick)) return false;
        if (Balance>MAX_int64-Resource.Amount) { OutError=TEXT("The authored dimensional allocation exceeds resource storage."); return false; }
        if (!Store.SetResourceBalance(RulerId,Resource.ResourceId,Balance+Resource.Amount,OutError,WorldTick)) return false;
        auto Amount=MakeShared<FJsonObject>(); Amount->SetStringField(TEXT("resource_id"),Resource.ResourceId.ToString()); PutInteger(Amount,TEXT("amount"),Resource.Amount);
        Granted.Add(MakeShared<FJsonValueObject>(Amount));
    }
    State->SetStringField(TEXT("status"),TEXT("granted")); State->SetStringField(TEXT("definition_id"),Definition->DefinitionId.ToString());
    State->SetStringField(TEXT("source"),Definition->OriginalSourceReference); State->SetArrayField(TEXT("resources"),Granted);
    const auto ReceiptId=StableId(TEXT("initial_dimensional_allocation_receipt"),RulerId.ToString()); FOGEntityId Report;
    if (!Save(Store,AllocationId,TEXT("initial_dimensional_allocation"),WorldTick,State,OutError) ||
        !Emit(Store,ReceiptId,TEXT("gacha.initial_dimensional_allocation"),RulerId,WorldTick,State,{},OutError) ||
        !FOGReportService(Store).CreateReport(RulerId,ReceiptId,TEXT("acquisition"),FOGReportService::UrgentPriority,WorldTick,Write(State),Report,OutError)) return false;
    bOutGranted=true; return Transaction.Commit();
}
