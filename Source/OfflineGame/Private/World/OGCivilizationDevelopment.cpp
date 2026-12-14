#include "World/OGCivilizationDevelopmentDefinition.h"
#include "World/OGSettlementCharter.h"
#include "World/OGSettlementIndustry.h"
#include "OGWorldCatchment.h"
#include "World/OGWorldSurface.h"

#include "Dom/JsonObject.h"
#include "Misc/LexFromString.h"
#include "Misc/ScopeExit.h"
#include "Runtime/OGCanonicalClockRuntime.h"
#include "Runtime/OGFoundationStrategicRuntime.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "World/OGCivilizationLogisticsService.h"
#include "World/OGStrategicRuleExecution.h"
#include "World/OGStrategicOutcomeScope.h"
#include "World/OGSovereigntyService.h"
#include "World/OGTerritoryControlService.h"
#include "World/OGTerritoryProjectDefinition.h"

namespace
{
bool DevelopmentError(FString& Error, const TCHAR* Message)
{ Error = Message; return false; }

bool DevelopmentObject(const FString& Text, TSharedPtr<FJsonObject>& Object)
{ return FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), Object) && Object.IsValid(); }

FString DevelopmentJson(const TSharedRef<FJsonObject>& Object)
{ FString Text; FJsonSerializer::Serialize(Object, TJsonWriterFactory<>::Create(&Text)); return Text; }

bool DevelopmentTick(const FJsonObject& Object, const TCHAR* Field, int64& Tick)
{
    FString Text;
    return Object.TryGetStringField(Field, Text) && LexTryParseString(Tick, *Text) &&
        Tick >= 0 && Text == LexToString(Tick);
}

bool DevelopmentId(const FJsonObject& Object, const TCHAR* Field, FOGEntityId& Id)
{
    FString Text;
    return Object.TryGetStringField(Field, Text) && FGuid::Parse(Text, Id.Value) && Id.IsValid();
}

FOGEntityId SettlementLocation(const FOGSettlementDevelopmentDefinition& Spec,const TMap<FName,FOGEntityId>& Roles)
{ return Spec.LocationRole.IsNone()?Spec.LocationId:Roles.FindRef(Spec.LocationRole); }

FOGEntityId DecisionLocation(const FOGCivilizationDevelopmentDecision& Decision,const TMap<FName,FOGEntityId>& Roles)
{ return Decision.SettlementRole.IsNone()?Decision.SettlementLocationId:Roles.FindRef(Decision.SettlementRole); }

bool ValidateSettlementRoles(const UOGCivilizationDevelopmentDefinition& Definition,const TMap<FName,FOGEntityId>& Roles,FString& Error)
{
    TSet<FName> Expected; TSet<FOGEntityId> Locations;
    for (const auto& Spec:Definition.Settlements)
    {
        if (!Spec.LocationRole.IsNone()) Expected.Add(Spec.LocationRole);
        const auto Location=SettlementLocation(Spec,Roles);
        if (!Location.IsValid() || Locations.Contains(Location))
            return DevelopmentError(Error,TEXT("Settlement roles require distinct actual canonical Locations."));
        Locations.Add(Location);
    }
    if (Expected.Num()!=Roles.Num()) return DevelopmentError(Error,TEXT("Settlement role bindings do not match the installed program."));
    for (const auto& Pair:Roles) if (!Expected.Contains(Pair.Key))
        return DevelopmentError(Error,TEXT("Settlement program received an unknown source role."));
    return true;
}

bool SettlementSite(IOGWorldStore& Store,const FOGEntityId& Id,const FOGTerritoryRecord& Territory,int64 Tick,
    bool& Member,FString& Error)
{
    return FOGCivilizationLogisticsService::ReadSettlementMembership(Store,Id,Territory,Tick,Member,Error);
}

bool ReadSettlementGround(IOGWorldStore& Store,const FOGEntityId& Place,int64 Tick,
    const TSharedPtr<FJsonObject>& Settlement,bool& Supported,FString& Error,
    OGSettlementIndustry::FWorksite* Worksite=nullptr)
{
    FOGWorldSiteGround Ground;
    if (!FOGWorldSurfaceService::ReadSupportAt(Store,Place,Tick,Ground,Error)) return false;
    Supported=Ground.CanRealize();
    if (Settlement)
    {
        Settlement->SetBoolField(TEXT("site_supported"),Supported);
        if (!OGWorldCatchment::Attach(Store,Place,Tick,Settlement,TEXT("terrain"),Error) ||
            (Worksite && !Worksite->Observe(Store,Tick,Settlement,Error)) ||
            !OGSettlementCharter::Housing(Settlement,Error)) return false;
        if (Ground.Receipt.IsValid()) Settlement->SetStringField(TEXT("ground_receipt_id"),Ground.Receipt.ToString());
        else Settlement->RemoveField(TEXT("ground_receipt_id"));
    }
    return true;
}

// A lost platform is not an expropriation or an automatic population loss.
// Evacuation, aid, restoration and decline still require actual decisions,
// but the absent site cannot house newcomers or produce material output.
bool RequiresIntactSettlement(const FOGCivilizationDevelopmentDecision& Decision)
{ return Decision.PopulationChange>0 || !Decision.Produces.IsEmpty() || Decision.ProjectDefinitionId.IsValid(); }

FOGEntityId DestinationLocation(const FOGCivilizationDevelopmentDecision& Decision,const TMap<FName,FOGEntityId>& Roles)
{
    return Decision.DestinationSettlementRole.IsNone() ? Decision.DestinationSettlementLocationId :
        Roles.FindRef(Decision.DestinationSettlementRole);
}

bool DevelopmentAmountsValid(const TArray<FOGProjectResourceCost>& Amounts)
{
    TSet<FOGContentId> Ids;
    for (const auto& Amount : Amounts)
    {
        if (!Amount.ResourceId.IsValid() || Amount.Amount <= 0 || Ids.Contains(Amount.ResourceId)) return false;
        Ids.Add(Amount.ResourceId);
    }
    return true;
}

bool NeedAmounts(const FOGCivilizationNeedDefinition& Need,int64 Population,TArray<FOGProjectResourceCost>& Amounts)
{
    Amounts=Need.ConsumesWhenSatisfied;
    if (Need.CostPopulationUnit==0) return true;
    if (Population<0 || Need.CostPopulationUnit<0) return false;
    const int64 Groups=Population/Need.CostPopulationUnit+(Population%Need.CostPopulationUnit!=0?1:0);
    for (auto& Amount:Amounts)
    {
        if (Groups>0 && Amount.Amount>MAX_int64/Groups) return false;
        Amount.Amount*=Groups;
    }
    return true;
}

bool ApplyDevelopmentAmounts(IOGWorldStore& Store, const FOGEntityId& Owner, int64 Tick,
    const TArray<FOGProjectResourceCost>& Costs, const TArray<FOGProjectResourceCost>& Outputs,
    bool& Applied, FString& Error)
{
    Applied = false;
    TMap<FOGContentId, int64> Balances;
    auto Read = [&](const FOGContentId& Id)
    {
        if (Balances.Contains(Id)) return true;
        bool Found = false; int64 Amount = 0;
        if (!Store.TryReadResourceBalance(Owner, Id, Found, Amount, Error, Tick)) return false;
        if (Amount < 0) return DevelopmentError(Error, TEXT("Civilization resource balance is invalid."));
        Balances.Add(Id, Found ? Amount : 0); return true;
    };
    for (const auto& Cost : Costs)
    {
        if (!Read(Cost.ResourceId)) return false;
        auto& Amount = Balances.FindChecked(Cost.ResourceId);
        if (Amount < Cost.Amount) return true;
        Amount -= Cost.Amount;
    }
    for (const auto& Output : Outputs)
    {
        if (!Read(Output.ResourceId)) return false;
        auto& Amount = Balances.FindChecked(Output.ResourceId);
        if (Output.Amount > MAX_int64 - Amount)
            return DevelopmentError(Error, TEXT("Civilization output exceeds the canonical resource representation."));
        Amount += Output.Amount;
    }
    for (const auto& Balance : Balances)
        if (!Store.SetResourceBalance(Owner, Balance.Key, Balance.Value, Error, Tick)) return false;
    Applied = true; return true;
}

const UOGCivilizationDevelopmentDefinition* DevelopmentDefinition(const FString& Id)
{
    auto* Library = UOGDefinitionLibrary::Get();
    return Library ? Cast<UOGCivilizationDevelopmentDefinition>(
        Library->Resolve(UOGCivilizationDevelopmentDefinition::DefinitionSystem(), FOGContentId(Id))) : nullptr;
}

bool ReadDevelopment(IOGWorldStore& Store, const FOGEntityId& Civilization,
    FOGCivilizationStateRecord& State, TSharedPtr<FJsonObject>& Json,
    TSharedPtr<FJsonObject>& Development, FString& Error)
{
    bool Found = false;
    if (!Store.TryReadCivilizationState(Civilization, Found, State, Error)) return false;
    if (!Found || !DevelopmentObject(State.StateJson, Json))
        return DevelopmentError(Error, TEXT("Civilization requires its canonical genre and strategic state."));
    const TSharedPtr<FJsonObject>* Object = nullptr;
    if (Json->TryGetObjectField(TEXT("development"), Object) && Object) Development = *Object;
    else Development = MakeShared<FJsonObject>();
    return true;
}

// Territory.Population is an aggregate, not a fresh pool for every
// civilization. Rejoin each prior opening to its live program only at
// admission. Never infer free residents merely because control was lost,
// a settlement was damaged, or a previous population grew or migrated.
bool CanAllocateSettlementPopulation(IOGWorldStore& Store,const FOGEntityId& Civilization,
    const FOGTerritoryRecord& Territory,int64 Proposed,int64 Tick,FString& Error)
{
    if (Proposed<0 || Proposed>Territory.Population)
        return DevelopmentError(Error,TEXT("Settlement allocations exceed the Territory's actual population."));
    if (!Proposed) return true;
    int64 Remaining=Territory.Population-Proposed;
    FOGEntityId After;
    do
    {
        FOGEntityId Next; TArray<TPair<FOGEntityId,FOGEntityId>> Page;
        if (!Store.ListSettlementProgramStartsPage(Territory.TerritoryId,After,32,Page,Next,Error)) return false;
        for (const auto& Entry:Page)
        {
            bool Found=false; FOGWorldEvent Start; TSharedPtr<FJsonObject> Initial;
            FOGEntityId Bound; FString Definition; int64 Began=-1;
            if (Entry.Key==Civilization || !Store.TryReadWorldEvent(Entry.Value,Found,Start,Error) || !Found ||
                Start.WorldTick<0 || Start.WorldTick>Tick || Start.EventType!=TEXT("civilization.development_started") ||
                Start.PrimaryEntity!=Entry.Key || Start.RelatedEntities.IsEmpty() || Start.RelatedEntities[0]!=Territory.TerritoryId ||
                !DevelopmentObject(Start.PayloadJson,Initial) ||
                !DevelopmentId(*Initial,TEXT("territory_id"),Bound) || Bound!=Territory.TerritoryId ||
                !Initial->TryGetStringField(TEXT("definition_id"),Definition) ||
                !DevelopmentTick(*Initial,TEXT("started_world_tick_exact"),Began) || Began!=Start.WorldTick)
                return DevelopmentError(Error,TEXT("Territorial population has an unresolved or future development start."));
            FOGCivilizationStateRecord Existing; TSharedPtr<FJsonObject> Root,Development,Program;
            const TArray<TSharedPtr<FJsonValue>> *Programs=nullptr,*Opening=nullptr,*Current=nullptr;
            if (!ReadDevelopment(Store,Entry.Key,Existing,Root,Development,Error) ||
                !Development->TryGetArrayField(TEXT("programs"),Programs) || !Programs)
                return DevelopmentError(Error,TEXT("An earlier settlement allocation has lost its development history."));
            for (const auto& Value:*Programs)
            {
                const TSharedPtr<FJsonObject>* Object=nullptr;
                if (!Value || !Value->TryGetObject(Object) || !Object || !*Object ||
                    !DevelopmentId(**Object,TEXT("territory_id"),Bound))
                    return DevelopmentError(Error,TEXT("An earlier civilization has an unreadable program scope."));
                if (Bound!=Territory.TerritoryId) continue;
                if (Program) return DevelopmentError(Error,TEXT("A prior civilization claims the same territorial opening twice."));
                Program=*Object;
            }
            FString Installed; int64 Updated=0,Started=0;
            if (!Program || !Program->TryGetStringField(TEXT("definition_id"),Installed) || Installed!=Definition ||
                !DevelopmentTick(*Program,TEXT("started_world_tick_exact"),Started) || Started!=Began ||
                !DevelopmentTick(*Program,TEXT("updated_world_tick_exact"),Updated) || Updated<Started || Updated>Tick ||
                !Initial->TryGetArrayField(TEXT("settlements"),Opening) || !Opening ||
                !Program->TryGetArrayField(TEXT("settlements"),Current) || !Current || Current->Num()!=Opening->Num())
                return DevelopmentError(Error,TEXT("Territorial settlement commitments cannot be proved at this World boundary."));
            TSet<FOGEntityId> Locations;
            for (const auto& Value:*Opening)
            {
                const TSharedPtr<FJsonObject>* Row=nullptr;
                if (!Value || !Value->TryGetObject(Row) || !Row || !*Row ||
                    !DevelopmentId(**Row,TEXT("location_id"),Bound) || Locations.Contains(Bound))
                    return DevelopmentError(Error,TEXT("A previous settlement start contains duplicate or missing locations."));
                Locations.Add(Bound);
            }
            for (const auto& Value:*Current)
            {
                const TSharedPtr<FJsonObject>* Row=nullptr; int64 Residents=0;
                if (!Value || !Value->TryGetObject(Row) || !Row || !*Row ||
                    !DevelopmentId(**Row,TEXT("location_id"),Bound) || !Locations.Remove(Bound) ||
                    !DevelopmentTick(**Row,TEXT("population_exact"),Residents))
                    return DevelopmentError(Error,TEXT("A previous settlement no longer matches its allocation authority."));
                if (Residents>Remaining)
                    return DevelopmentError(Error,TEXT("The requested inhabitants are already committed to another settlement program."));
                Remaining-=Residents;
            }
        }
        if (Next.IsValid() && (Page.IsEmpty() || Next!=Page.Last().Key || Next==After))
            return DevelopmentError(Error,TEXT("Territorial settlement discovery did not advance."));
        After=Next;
    } while (After.IsValid());
    return true;
}

bool DevelopmentControl(IOGWorldStore& Store, const FOGEntityId& Territory,
    const TSharedPtr<FJsonObject>& Program, int64 Tick, FOGTerritoryEffectiveControlResult& Control,
    FOGEntityId& Sovereign, FString& Error)
{
    Sovereign = {};
    if (!FOGTerritoryControlService(Store).EvaluateEffectiveControl(Territory, Tick, Control, Error)) return false;
    FOGEntityId Superior, Manager;
    if (Program)
    {
        DevelopmentId(*Program, TEXT("manager_superior_id"), Superior);
        DevelopmentId(*Program, TEXT("manager_ruler_id"), Manager);
    }
    if (Control.EffectiveRulerIds.Contains(Superior)) Sovereign = Superior;
    else if (Control.EffectiveRulerIds.Contains(Manager)) Sovereign = Manager;
    else if (Control.EffectiveRulerIds.Num() == 1) Sovereign = Control.EffectiveRulerIds[0];
    return true;
}

bool PublishDevelopment(IOGWorldStore& Store, FOGCivilizationStateRecord& State,
    const TSharedRef<FJsonObject>& Json, const TSharedRef<FJsonObject>& Development,
    const TArray<TSharedPtr<FJsonValue>>& Programs, int64 Tick, int64& NextDue, FString& Error)
{
    NextDue = MAX_int64;
    for (const auto& Entry : Programs)
    {
        const auto Program = Entry.IsValid() ? Entry->AsObject() : nullptr;
        int64 Due = -1;
        if (!Program || !DevelopmentTick(*Program, TEXT("next_due_world_tick_exact"), Due))
            return DevelopmentError(Error, TEXT("Civilization development has an unreadable execution boundary."));
        NextDue = FMath::Min(NextDue, Due);
    }
    Development->SetArrayField(TEXT("programs"), Programs);
    Development->SetStringField(TEXT("next_due_world_tick_exact"), LexToString(NextDue));
    TMap<FOGEntityId, TSharedPtr<FJsonObject>> ScopeBudgets;
    for (const auto& Entry : Programs)
    {
        const auto Program = Entry->AsObject(); int64 Due = 0;
        FString DefinitionId; FOGEntityId TerritoryId;
        if (!DevelopmentTick(*Program, TEXT("next_due_world_tick_exact"), Due) || Due != NextDue) continue;
        if (!Program->TryGetStringField(TEXT("definition_id"), DefinitionId) ||
            !DevelopmentId(*Program, TEXT("territory_id"), TerritoryId)) return false;
        const auto* Definition = DevelopmentDefinition(DefinitionId);
        if (!Definition) return DevelopmentError(Error, TEXT("Pending civilization development requires its authored consequence policy."));
        bool Found = false; FOGTerritoryRecord Territory;
        if (!Store.TryReadTerritory(TerritoryId, Found, Territory, Error) || !Found) return false;
        FOGStrategicRuleContext Context;
        FOGTerritoryEffectiveControlResult Control;
        if (!DevelopmentControl(Store, TerritoryId, Program, Tick, Control, Context.ActorId, Error)) return false;
        Context.SubjectId = State.CivilizationEntityId;
        Context.TargetId = TerritoryId; Context.TerritoryId = TerritoryId;
        Context.LocationId = Territory.RootLocationId; Context.WorldTick = Tick;
        FOGEntityId Manager; DevelopmentId(*Program, TEXT("manager_ruler_id"), Manager);
        Context.Bindings.Add(TEXT("manager"), Manager);
        Context.Bindings.Add(TEXT("sovereign"), Context.ActorId);
        Context.Bindings.Add(TEXT("civilization"), State.CivilizationEntityId);
        TSet<FOGEntityId> Scopes;
        TMap<FName,FOGEntityId> Roles;
        if (!FOGCivilizationLogisticsService::DecodeSettlementRoles(Program,nullptr,Roles,Error) ||
            !ValidateSettlementRoles(*Definition,Roles,Error)) return false;
        bool PopulationLoss = false;
        for (const auto& Decision : Definition->Decisions)
        {
            const auto Place=DecisionLocation(Decision,Roles);
            Context.Bindings.Remove(TEXT("settlement"));
            Context.LocationId=Place.IsValid()?Place:Territory.RootLocationId;
            if (Place.IsValid())
            {
                bool Member=false;
                if (!SettlementSite(Store,Place,Territory,Tick,Member,Error)) return false;
                bool Supported=false;
                if (!ReadSettlementGround(Store,Place,Tick,{},Supported,Error)) return false;
                if (!Member || (!Supported && RequiresIntactSettlement(Decision))) continue;
                Context.Bindings.Add(TEXT("settlement"),Place);
            }
            Context.Bindings.Remove(TEXT("destination_settlement"));
            const auto Destination=DestinationLocation(Decision,Roles);
            if (Destination.IsValid())
            {
                bool Member=false;
                if (!SettlementSite(Store,Destination,Territory,Tick,Member,Error)) return false;
                bool Supported=false;
                if (!ReadSettlementGround(Store,Destination,Tick,{},Supported,Error)) return false;
                if (!Member || !Supported) continue;
                Context.Bindings.Add(TEXT("destination_settlement"),Destination);
            }
            PopulationLoss |= Decision.PopulationChange < 0;
            TArray<TSharedPtr<FJsonValue>> Outcomes;
            if (!FOGStrategicOutcomeScope::ResolveArray(Decision.TerritorialOutcomesJson, Context, Outcomes, Error) ||
                !FOGStrategicOutcomeScope::CollectSovereigns(Store, Outcomes, Tick, Scopes, Error)) return false;
        }
        if (PopulationLoss) for (const auto& Ruler : Control.EffectiveRulerIds) Scopes.Add(Ruler);
        if (Scopes.IsEmpty()) Scopes.Add(Context.ActorId.IsValid() ? Context.ActorId : TerritoryId);
        for (const auto& Scope : Scopes)
        {
            auto& Budget = ScopeBudgets.FindOrAdd(Scope);
            if (!Budget)
            {
                Budget = MakeShared<FJsonObject>();
                Budget->SetStringField(TEXT("scope_id"), Scope.ToString());
                Budget->SetNumberField(TEXT("requested_loss_bps"), 0);
                Budget->SetNumberField(TEXT("maximum_loss_bps"), Definition->MaximumOfflineLossBps);
                Budget->SetBoolField(TEXT("causally_locked"), false);
                Budget->SetBoolField(TEXT("protected_collapse"), false);
            }
            int32 Requested = 0, Maximum = 0; bool Protected = false;
            Budget->TryGetNumberField(TEXT("requested_loss_bps"), Requested);
            Budget->TryGetNumberField(TEXT("maximum_loss_bps"), Maximum);
            Budget->TryGetBoolField(TEXT("protected_collapse"), Protected);
            Budget->SetNumberField(TEXT("requested_loss_bps"), FMath::Min(10000, Requested + Definition->RequestedIrreversibleLossBps));
            Budget->SetNumberField(TEXT("maximum_loss_bps"), FMath::Min(Maximum, Definition->MaximumOfflineLossBps));
            Budget->SetBoolField(TEXT("protected_collapse"), Protected || Definition->bProtectedCatastrophicOutcome);
        }
    }
    TArray<FOGEntityId> ScopeIds; ScopeBudgets.GetKeys(ScopeIds);
    ScopeIds.Sort([](const auto& A, const auto& B) { return A.ToString() < B.ToString(); });
    TArray<TSharedPtr<FJsonValue>> Budgets;
    for (const auto& Scope : ScopeIds) Budgets.Add(MakeShared<FJsonValueObject>(ScopeBudgets.FindChecked(Scope)));
    Development->SetArrayField(TEXT("consequence_scopes"), Budgets);
    if (!ScopeIds.IsEmpty())
    {
        const auto& First = ScopeBudgets.FindChecked(ScopeIds[0]);
        Development->SetStringField(TEXT("consequence_scope_id"), ScopeIds[0].ToString());
        for (const TCHAR* Field : {TEXT("requested_loss_bps"), TEXT("maximum_loss_bps"), TEXT("causally_locked"), TEXT("protected_collapse")})
            Development->SetField(Field, First->Values.FindChecked(Field));
    }
    Json->SetObjectField(TEXT("development"), Development);
    State.StateJson = DevelopmentJson(Json);
    return Store.UpsertCivilizationState(State, Error);
}
}

bool UOGCivilizationDevelopmentDefinition::ValidateDefinition_Implementation(FString& Error) const
{
    if (!Super::ValidateDefinition_Implementation(Error)) return false;
    if (System != DefinitionSystem() || OriginalSourceReference.IsEmpty() || !GenreProfileId.IsValid() ||
        EvaluationIntervalWorldTicks <= 0 || RequestedIrreversibleLossBps < 0 || RequestedIrreversibleLossBps > 10000 ||
        MaximumOfflineLossBps < 0 || MaximumOfflineLossBps > 10000)
        return DevelopmentError(Error, TEXT("Development requires its authored identity, genre and positive evaluation interval."));
    TSet<FOGEntityId> Locations; TSet<FName> Roles;
    for (const auto& Settlement : Settlements)
    {
        if (Settlement.LocationId.IsValid()==(!Settlement.LocationRole.IsNone()) ||
            (Settlement.LocationId.IsValid() && Locations.Contains(Settlement.LocationId)) ||
            (!Settlement.LocationRole.IsNone() && Roles.Contains(Settlement.LocationRole)) ||
            Settlement.InitialPopulation < 0 || Settlement.InitialState.IsNone())
            return DevelopmentError(Error, TEXT("Settlement development requires one distinct fixed Location or source role."));
        if (Settlement.LocationId.IsValid()) Locations.Add(Settlement.LocationId);
        else Roles.Add(Settlement.LocationRole);
        TSet<FName> Needs;
        for (const auto& Need : Settlement.Needs)
        {
            if (Need.NeedId.IsNone() || Needs.Contains(Need.NeedId) ||
                Need.CostPopulationUnit<0 || !DevelopmentAmountsValid(Need.ConsumesWhenSatisfied) ||
                !FOGStrategicRuleExecution::ValidatePredicate(Need.SatisfiedWhen, Error)) return false;
            Needs.Add(Need.NeedId);
        }
        if (Settlement.InitialPopulation > 0 &&
            (!Needs.Contains(TEXT("food")) || !Needs.Contains(TEXT("housing")) || !Needs.Contains(TEXT("safety"))))
            return DevelopmentError(Error, TEXT("A populated settlement must author its food, housing and safety means."));
    }
    TSet<FOGContentId> DecisionsSeen;
    bool Destructive = false;
    for (const auto& Decision : Decisions)
    {
        if (!Decision.DecisionId.IsValid() || DecisionsSeen.Contains(Decision.DecisionId) ||
            Decision.CooldownWorldTicks < 0 || !DevelopmentAmountsValid(Decision.Consumes) ||
            !DevelopmentAmountsValid(Decision.Produces) ||
            (Decision.SettlementLocationId.IsValid() && (!Locations.Contains(Decision.SettlementLocationId) || !Decision.SettlementRole.IsNone())) ||
            (!Decision.SettlementRole.IsNone() && !Roles.Contains(Decision.SettlementRole)) ||
            (!Decision.SettlementLocationId.IsValid() && Decision.SettlementRole.IsNone() && (Decision.PopulationChange != 0 ||
                !Decision.ResultSettlementState.IsNone() || Decision.ResultSpecialization.IsValid())))
            return DevelopmentError(Error, TEXT("Development decision has invalid costs, settlement or timing."));
        const bool HasSource=Decision.SettlementLocationId.IsValid() || !Decision.SettlementRole.IsNone();
        const bool HasDestination=Decision.DestinationSettlementLocationId.IsValid() || !Decision.DestinationSettlementRole.IsNone();
        if (Decision.PopulationTransfer<0 || (Decision.PopulationTransfer>0)!=HasDestination ||
            (HasDestination && (!HasSource || Decision.PopulationChange!=0 ||
                Decision.DestinationSettlementLocationId.IsValid()==(!Decision.DestinationSettlementRole.IsNone()) ||
                (Decision.DestinationSettlementLocationId.IsValid() &&
                    (!Locations.Contains(Decision.DestinationSettlementLocationId) ||
                     Decision.DestinationSettlementLocationId==Decision.SettlementLocationId)) ||
                (!Decision.DestinationSettlementRole.IsNone() &&
                    (!Roles.Contains(Decision.DestinationSettlementRole) ||
                     Decision.DestinationSettlementRole==Decision.SettlementRole)))))
            return DevelopmentError(Error,TEXT("Population relocation requires distinct source and destination allocations and a conserved quantity."));
        if (!FOGStrategicRuleExecution::ValidatePredicate(Decision.EligibleWhen, Error)) return false;
        bool TerritorialLoss = false;
        if (!FOGStrategicOutcomeScope::HasDestructiveOutcome(Decision.TerritorialOutcomesJson, TerritorialLoss, Error)) return false;
        Destructive |= TerritorialLoss || Decision.PopulationChange < 0;
        DecisionsSeen.Add(Decision.DecisionId);
        TSet<FOGContentId> DimensionsSeen;
        for (const auto& Change : Decision.Dimensions)
        {
            TSharedPtr<FJsonObject> Patch;
            if (!Change.DimensionId.IsValid() || Change.ResultGrade.IsNone() ||
                DimensionsSeen.Contains(Change.DimensionId) || !DevelopmentObject(Change.StatePatchJson, Patch))
                return DevelopmentError(Error, TEXT("Development dimensions require distinct authored grades and state changes."));
            DimensionsSeen.Add(Change.DimensionId);
        }
        TArray<TSharedPtr<FJsonValue>> Territorial;
        if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Decision.TerritorialOutcomesJson), Territorial))
            return DevelopmentError(Error, TEXT("Civilization territorial consequences must be an authored outcome array."));
    }
    if (Destructive && RequestedIrreversibleLossBps == 0)
        return DevelopmentError(Error, TEXT("Destructive civilization development requires an authored nonzero offline consequence assessment."));
    return true;
}

void UOGCivilizationDevelopmentDefinition::CollectRequiredDefinitions(TArray<FOGDefinitionReference>& Out) const
{
    Super::CollectRequiredDefinitions(Out);
    for (const auto& Decision : Decisions)
        if (Decision.ProjectDefinitionId.IsValid())
        {
            FOGDefinitionReference Reference;
            Reference.System = UOGTerritoryProjectDefinition::DefinitionSystem();
            Reference.Id = Decision.ProjectDefinitionId;
            Out.Add(Reference);
        }
}

bool FOGCivilizationLogisticsService::DecodeSettlementRoles(const TSharedPtr<FJsonObject>& Payload,
    const FOGStrategicRuleContext* Context,TMap<FName,FOGEntityId>& Out,FString& Error)
{
    Out.Reset();
    if (!Payload) return DevelopmentError(Error,TEXT("Settlement role operands require a canonical object."));
    if (!Payload->HasField(TEXT("settlement_roles"))) return true;
    const TSharedPtr<FJsonObject>* Object=nullptr;
    if (!Payload->TryGetObjectField(TEXT("settlement_roles"),Object) || !Object || !*Object)
        return DevelopmentError(Error,TEXT("Settlement roles must be an object of source role to Location."));
    TSet<FOGEntityId> Locations;
    for (const auto& Pair:(*Object)->Values)
    {
        const FName Role(*Pair.Key); FString Operand; FOGEntityId Location;
        if (Role.IsNone() || Out.Contains(Role) || !Pair.Value || !Pair.Value->TryGetString(Operand) || Operand.IsEmpty())
            return DevelopmentError(Error,TEXT("Settlement role identities and operands must be unambiguous."));
        if (Context) Location=FOGStrategicRuleExecution::ResolveEntity(Operand.StartsWith(TEXT("$"))?Operand.Mid(1):Operand,*Context);
        else if (!FGuid::Parse(Operand,Location.Value)) Location={};
        if (!Location.IsValid() || Locations.Contains(Location))
            return DevelopmentError(Error,TEXT("Settlement role must resolve to one distinct canonical Location."));
        Locations.Add(Location); Out.Add(Role,Location);
    }
    return true;
}

bool FOGCivilizationLogisticsService::BeginCivilizationDevelopment(const FOGEntityId& Civilization,
    const FOGEntityId& TerritoryId, const FOGContentId& DefinitionId, int64 Tick, FString& Error,
    const TMap<FName,FOGEntityId>& SettlementRoles)
{
    const auto* Definition = DevelopmentDefinition(DefinitionId.ToString());
    if (!Civilization.IsValid() || !TerritoryId.IsValid() || Tick < 0 || !Definition ||
        !Definition->ValidateDefinition(Error) || Definition->EvaluationIntervalWorldTicks > MAX_int64 - Tick)
        return DevelopmentError(Error, TEXT("Civilization development requires an installed authored program and canonical time."));
    if (!ValidateSettlementRoles(*Definition,SettlementRoles,Error) || !Store.BeginTransaction(Error)) return false;
    bool Committed = false;
    ON_SCOPE_EXIT { if (!Committed) { FString Ignored; Store.RollbackTransaction(Ignored); } };
    bool Found = false; FName Kind; FString EntityState; int64 Revision = 0;
    if (!Store.TryReadEntity(Civilization, Found, Kind, EntityState, Revision, Error) || !Found)
        return DevelopmentError(Error, TEXT("Civilization entity does not exist."));
    FOGTerritoryRecord Territory;
    if (!Store.TryReadTerritory(TerritoryId, Found, Territory, Error) || !Found)
        return DevelopmentError(Error, TEXT("Development requires existing territorial geography."));
    FOGCivilizationStateRecord State;
    if (!Store.TryReadCivilizationState(Civilization, Found, State, Error)) return false;
    if (!Found)
    { State.CivilizationEntityId = Civilization; State.GenreProfileId = Definition->GenreProfileId; }
    if (State.GenreProfileId != Definition->GenreProfileId)
        return DevelopmentError(Error, TEXT("A development program cannot silently replace a civilization's genre."));
    TSharedPtr<FJsonObject> Json;
    if (!DevelopmentObject(State.StateJson, Json)) return DevelopmentError(Error, TEXT("Unreadable civilization state."));
    const TSharedPtr<FJsonObject>* Existing = nullptr;
    auto Development = Json->TryGetObjectField(TEXT("development"), Existing) && Existing ? *Existing : MakeShared<FJsonObject>();
    const TArray<TSharedPtr<FJsonValue>>* ExistingPrograms = nullptr;
    TArray<TSharedPtr<FJsonValue>> Programs;
    if (Development->TryGetArrayField(TEXT("programs"), ExistingPrograms) && ExistingPrograms) Programs = *ExistingPrograms;
    for (const auto& Entry : Programs)
    {
        const auto Program = Entry->AsObject(); FOGEntityId Id;
        if (!Program || !DevelopmentId(*Program, TEXT("territory_id"), Id))
            return DevelopmentError(Error, TEXT("Unreadable civilization territorial program."));
        if (Id == TerritoryId)
        {
            FString ExistingDefinition;
            if (!Program->TryGetStringField(TEXT("definition_id"), ExistingDefinition) || ExistingDefinition != DefinitionId.ToString())
                return DevelopmentError(Error, TEXT("A territorial program already exists; preserve its history."));
            TMap<FName,FOGEntityId> PriorRoles;
            if (!DecodeSettlementRoles(Program,nullptr,PriorRoles,Error) || PriorRoles.Num()!=SettlementRoles.Num())
                return DevelopmentError(Error,TEXT("The existing development program retains different settlement roles."));
            for (const auto& Pair:SettlementRoles) if (PriorRoles.FindRef(Pair.Key)!=Pair.Value)
                return DevelopmentError(Error,TEXT("A development retry cannot relocate an existing settlement."));
            if (!Store.CommitTransaction(Error)) return false;
            Committed = true; return true;
        }
    }
    int64 Allocated = 0;
    TSet<FName> CharteredRoles;
    for (const auto& Decision:Definition->Decisions)
        if (Decision.ProjectDefinitionId.IsValid() && !Decision.SettlementRole.IsNone())
        {
            auto* Library=UOGDefinitionLibrary::Get();
            const auto* Project=Library?Cast<UOGTerritoryProjectDefinition>(Library->Resolve(
                UOGTerritoryProjectDefinition::DefinitionSystem(),Decision.ProjectDefinitionId)):nullptr;
            if (!Project) return DevelopmentError(Error,TEXT("A development role lacks its installed Project."));
            if (Project->IsA<UOGSettlementProjectDefinition>()) CharteredRoles.Add(Decision.SettlementRole);
        }
    TArray<TSharedPtr<FJsonValue>> Settlements;
    for (const auto& Spec : Definition->Settlements)
    {
        const auto Location=SettlementLocation(Spec,SettlementRoles); bool Member=false;
        if (!SettlementSite(Store,Location,Territory,Tick,Member,Error)) return false;
        if (!Member) return DevelopmentError(Error,TEXT("A settlement must occupy actual geography of its Territory."));
        bool Supported=false;
        if (!ReadSettlementGround(Store,Location,Tick,{},Supported,Error)) return false;
        if (!Supported && Spec.InitialPopulation>0)
            return DevelopmentError(Error,TEXT("A settlement cannot populate a site with no remaining physical support."));
        if (Spec.InitialPopulation > MAX_int64 - Allocated)
            return DevelopmentError(Error, TEXT("Settlement population allocation overflows."));
        Allocated += Spec.InitialPopulation;
        auto Settlement = MakeShared<FJsonObject>();
        Settlement->SetStringField(TEXT("location_id"), Location.ToString());
        Settlement->SetBoolField(TEXT("site_supported"),Supported);
        if (!Spec.LocationRole.IsNone()) Settlement->SetStringField(TEXT("location_role"),Spec.LocationRole.ToString());
        Settlement->SetStringField(TEXT("population_exact"), LexToString(Spec.InitialPopulation));
        Settlement->SetStringField(TEXT("state"), Spec.InitialState.ToString());
        Settlement->SetStringField(TEXT("specialization_id"), Spec.InitialSpecialization.ToString());
        if (!OGSettlementCharter::Inspect(Store,Location,Civilization,TerritoryId,DefinitionId,Spec.LocationRole,
            Tick,Settlement,Spec.InitialPopulation,Error)) return false;
        if (CharteredRoles.Contains(Spec.LocationRole) && !Settlement->HasField(TEXT("charter_receipt_id")))
            return DevelopmentError(Error,TEXT("A local settlement Project requires its completed and admitted construction role."));
        Settlements.Add(MakeShared<FJsonValueObject>(Settlement));
    }
    if (!CanAllocateSettlementPopulation(Store,Civilization,Territory,Allocated,Tick,Error)) return false;
    auto Program = MakeShared<FJsonObject>();
    Program->SetStringField(TEXT("territory_id"), TerritoryId.ToString());
    Program->SetStringField(TEXT("definition_id"), DefinitionId.ToString());
    FOGTerritoryEffectiveControlResult InitialControl; FOGEntityId InitialManager;
    if (!DevelopmentControl(Store, TerritoryId, Program, Tick, InitialControl, InitialManager, Error)) return false;
    Program->SetStringField(TEXT("manager_ruler_id"), InitialManager.ToString());
    Program->SetStringField(TEXT("manager_superior_id"), InitialManager.ToString());
    TSharedPtr<FJsonObject> DefinitionProvenance;
    if (!FOGStrategicRuleExecution::CaptureDefinitionProvenance(Store,
        *const_cast<UOGCivilizationDevelopmentDefinition*>(Definition), nullptr, DefinitionProvenance, Error)) return false;
    Program->SetObjectField(TEXT("definition_provenance"), DefinitionProvenance);
    Program->SetStringField(TEXT("started_world_tick_exact"), LexToString(Tick));
    Program->SetStringField(TEXT("updated_world_tick_exact"), LexToString(Tick));
    Program->SetStringField(TEXT("next_due_world_tick_exact"), LexToString(Tick + Definition->EvaluationIntervalWorldTicks));
    if (!SettlementRoles.IsEmpty())
    {
        auto RetainedRoles=MakeShared<FJsonObject>();
        for (const auto& Pair:SettlementRoles) RetainedRoles->SetStringField(Pair.Key.ToString(),Pair.Value.ToString());
        Program->SetObjectField(TEXT("settlement_roles"),RetainedRoles);
    }
    Program->SetArrayField(TEXT("settlements"), MoveTemp(Settlements));
    Program->SetObjectField(TEXT("decision_history"), MakeShared<FJsonObject>());
    Programs.Add(MakeShared<FJsonValueObject>(Program));
    int64 NextDue = 0;
    if (!PublishDevelopment(Store, State, Json.ToSharedRef(), Development.ToSharedRef(), Programs, Tick, NextDue, Error)) return false;
    FOGWorldEvent Event;
    Event.EventId = FOGEntityId::NewId(); Event.EventType = TEXT("civilization.development_started");
    Event.PrimaryEntity = Civilization; Event.RelatedEntities = {TerritoryId}; Event.WorldTick = Tick;
    Event.PayloadJson = DevelopmentJson(Program); Event.bChronicleEligible = true;
    if (!Store.AppendWorldEvent(Event, Error) || !Store.CommitTransaction(Error)) return false;
    Committed = true; return true;
}

bool FOGCivilizationLogisticsService::AdvanceCivilization(const FOGEntityId& Civilization,
    int64 Tick, int64& OutNextDue, FString& Error, FOGCanonicalClockRuntime* Clock)
{
    OutNextDue = MAX_int64;
    if (Tick < 0 || !Civilization.IsValid()) return DevelopmentError(Error, TEXT("Invalid civilization resolution boundary."));
    if (!Store.BeginTransaction(Error)) return false;
    bool Committed = false;
    ON_SCOPE_EXIT { if (!Committed) { FString Ignored; Store.RollbackTransaction(Ignored); } };
    FOGCivilizationStateRecord State;
    TSharedPtr<FJsonObject> Json, Development;
    if (!ReadDevelopment(Store, Civilization, State, Json, Development, Error)) return false;
    const TArray<TSharedPtr<FJsonValue>>* ProgramsPtr = nullptr;
    if (!Development->TryGetArrayField(TEXT("programs"), ProgramsPtr) || !ProgramsPtr)
    { if (!Store.CommitTransaction(Error)) return false; Committed = true; return true; }
    TArray<TSharedPtr<FJsonValue>> Programs = *ProgramsPtr;
    for (auto& Entry : Programs)
    {
        auto Program = Entry->AsObject(); int64 Due = -1; FOGEntityId TerritoryId; FString DefinitionId;
        if (!Program || !DevelopmentTick(*Program, TEXT("next_due_world_tick_exact"), Due) ||
            !DevelopmentId(*Program, TEXT("territory_id"), TerritoryId) ||
            !Program->TryGetStringField(TEXT("definition_id"), DefinitionId))
            return DevelopmentError(Error, TEXT("Unreadable civilization development execution state."));
        if (Tick < Due) continue;
        if (Tick != Due)
            return DevelopmentError(Error, TEXT("Civilization development must resolve its earliest canonical boundary first."));
        const auto* Definition = DevelopmentDefinition(DefinitionId);
        if (!Definition || !Definition->ValidateDefinition(Error) || Definition->GenreProfileId != State.GenreProfileId ||
            Definition->EvaluationIntervalWorldTicks > MAX_int64 - Tick)
            return DevelopmentError(Error, TEXT("The civilization's installed development program is unavailable or incompatible."));
        bool Found = false; FOGTerritoryRecord Territory;
        if (!Store.TryReadTerritory(TerritoryId, Found, Territory, Error) || !Found)
            return DevelopmentError(Error, TEXT("The development Territory no longer exists."));
        TMap<FName,FOGEntityId> Roles;
        if (!DecodeSettlementRoles(Program,nullptr,Roles,Error) || !ValidateSettlementRoles(*Definition,Roles,Error)) return false;
        const TArray<TSharedPtr<FJsonValue>>* SettlementRows = nullptr;
        const TSharedPtr<FJsonObject>* HistoryObject = nullptr;
        if (!Program->TryGetArrayField(TEXT("settlements"), SettlementRows) || !SettlementRows ||
            !Program->TryGetObjectField(TEXT("decision_history"), HistoryObject) || !HistoryObject)
            return DevelopmentError(Error, TEXT("Civilization settlement or decision history is unreadable."));
        TMap<FOGEntityId, TSharedPtr<FJsonObject>> Settlements;
        for (const auto& Row : *SettlementRows)
        {
            auto Settlement = Row->AsObject(); FOGEntityId Location;
            if (!Settlement || !DevelopmentId(*Settlement, TEXT("location_id"), Location) || Settlements.Contains(Location))
                return DevelopmentError(Error, TEXT("Invalid canonical settlement allocation."));
            Settlements.Add(Location, Settlement);
        }
        TMap<FOGEntityId,OGSettlementIndustry::FWorksite> Worksites;
        if (!OGSettlementIndustry::Open(Store,*Definition,Civilization,TerritoryId,Tick,Roles,Settlements,Worksites,Error))
            return false;
        auto History = *HistoryObject;
        TArray<FOGCivilizationDimensionRecord> Dimensions;
        if (!Store.ListCivilizationDimensions(Civilization, Dimensions, Error)) return false;
        auto DimensionFacts = MakeShared<FJsonObject>();
        for (const auto& Dimension : Dimensions)
        {
            TSharedPtr<FJsonObject> Detail;
            if (!DevelopmentObject(Dimension.StateJson, Detail)) return DevelopmentError(Error, TEXT("Unreadable development dimension."));
            Detail->SetStringField(TEXT("grade"), Dimension.Grade.ToString());
            DimensionFacts->SetObjectField(Dimension.DimensionId.ToString(), Detail);
        }
        auto Facts = MakeShared<FJsonObject>();
        Facts->SetObjectField(TEXT("dimensions"), DimensionFacts);
        Facts->SetObjectField(TEXT("civilization"), Json);
        Facts->SetStringField(TEXT("population_exact"), LexToString(Territory.Population));
        FOGStrategicRuleContext Context;
        FOGTerritoryEffectiveControlResult Control;
        if (!DevelopmentControl(Store, TerritoryId, Program, Tick, Control, Context.ActorId, Error)) return false;
        Context.SubjectId = Civilization;
        Context.TargetId = TerritoryId; Context.TerritoryId = TerritoryId;
        Context.LocationId = Territory.RootLocationId; Context.WorldTick = Tick; Context.Facts = Facts;
        Context.Bindings.Add(TEXT("civilization"), Civilization);
        FOGEntityId Manager;
        DevelopmentId(*Program, TEXT("manager_ruler_id"), Manager);
        Context.Bindings.Add(TEXT("manager"), Manager);
        Context.Bindings.Add(TEXT("sovereign"), Context.ActorId);
        TSet<FOGEntityId> CurrentSettlementSites;
        for (const auto& Spec : Definition->Settlements)
        {
            const auto Place=SettlementLocation(Spec,Roles);
            auto* Settlement = Settlements.Find(Place);
            int64 Population = 0;
            if (!Settlement || !DevelopmentTick(**Settlement, TEXT("population_exact"), Population))
                return DevelopmentError(Error, TEXT("Installed settlement program disagrees with saved population allocation."));
            bool Member=false;
            if (!SettlementSite(Store,Place,Territory,Tick,Member,Error)) return false;
            (*Settlement)->SetBoolField(TEXT("site_in_territory"),Member);
            // Retain lost sites and their population history without spending
            // from the previous Territory on their behalf.
            if (!Member) continue;
            CurrentSettlementSites.Add(Place);
            bool Supported=false;
            if (!ReadSettlementGround(Store,Place,Tick,*Settlement,Supported,Error,Worksites.Find(Place))) return false;
            auto Needs = MakeShared<FJsonObject>();
            Context.LocationId = Place;
            Context.Bindings.Add(TEXT("settlement"),Place);
            Facts->SetObjectField(TEXT("settlement"), *Settlement);
            for (const auto& Need : Spec.Needs)
            {
                bool Satisfied = Population == 0;
                if (Population > 0 && Supported && !FOGStrategicRuleExecution::Evaluate(Store, Need.SatisfiedWhen, Context, Satisfied, Error)) return false;
                if (Need.NeedId==TEXT("housing") && (*Settlement)->HasField(TEXT("charter_receipt_id")) &&
                    !(*Settlement)->GetBoolField(TEXT("residents_housed"))) Satisfied=false;
                if (Satisfied && Population > 0)
                {
                    bool Consumed = false;
                    TArray<FOGProjectResourceCost> Costs;
                    // If the authored requirement exceeds representable stock,
                    // it is genuinely unmet; do not corrupt the canonical clock.
                    if (NeedAmounts(Need,Population,Costs) &&
                        !ApplyDevelopmentAmounts(Store,TerritoryId,Tick,Costs,{},Consumed,Error)) return false;
                    Satisfied = Consumed;
                }
                Needs->SetBoolField(Need.NeedId.ToString(), Satisfied);
            }
            (*Settlement)->SetObjectField(TEXT("needs"), Needs);
            (*Settlement)->SetStringField(TEXT("observed_world_tick_exact"), LexToString(Tick));
        }
        TArray<const FOGCivilizationDevelopmentDecision*> Decisions;
        for (const auto& Decision : Definition->Decisions) Decisions.Add(&Decision);
        Decisions.Sort([](const auto& A, const auto& B)
        { return A.Priority != B.Priority ? A.Priority > B.Priority : A.DecisionId.ToString() < B.DecisionId.ToString(); });
        for (const auto* Decision : Decisions)
        {
            // Previous decisions can lawfully change control or geography at
            // this same boundary. Never issue a later decision using the
            // previous sovereign or stale Territory row.
            if (!Store.TryReadTerritory(TerritoryId,Found,Territory,Error) || !Found ||
                !DevelopmentControl(Store,TerritoryId,Program,Tick,Control,Context.ActorId,Error)) return false;
            Facts->SetStringField(TEXT("population_exact"),LexToString(Territory.Population));
            Context.Bindings.Add(TEXT("sovereign"),Context.ActorId);
            const FName ManagementPermission = Decision->RequiredManagementPermission.IsNone() && Decision->ProjectDefinitionId.IsValid()
                ? FName(TEXT("development")) : Decision->RequiredManagementPermission;
            if (!ManagementPermission.IsNone())
            {
                bool Authorized = Manager.IsValid() && Control.EffectiveRulerIds.Contains(Manager);
                if (!Authorized && Manager.IsValid() && Context.ActorId.IsValid() &&
                    !FOGSovereigntyService(Store).HasDelegatedPermission(Context.ActorId, Manager,
                        TerritoryId, ManagementPermission, Tick, Authorized, Error)) return false;
                if (!Authorized) continue; // Society continues; revoked management cannot issue commands.
            }
            const TSharedPtr<FJsonObject>* Prior = nullptr;
            if (History->TryGetObjectField(Decision->DecisionId.ToString(), Prior) && Prior)
            {
                int64 Last = 0;
                if (!DevelopmentTick(**Prior, TEXT("world_tick_exact"), Last))
                    return DevelopmentError(Error, TEXT("Development decision history lacks exact chronology."));
                if (Decision->bOnce || Last > Tick || Tick - Last < Decision->CooldownWorldTicks) continue;
            }
            TSharedPtr<FJsonObject> Settlement;
            const auto Place=DecisionLocation(*Decision,Roles);
            Context.Bindings.Remove(TEXT("settlement"));
            Context.Bindings.Remove(TEXT("destination_settlement"));
            Facts->RemoveField(TEXT("destination_settlement"));
            if (Place.IsValid())
            {
                Settlement = Settlements.FindRef(Place);
                if (!Settlement) return DevelopmentError(Error, TEXT("Development decision has no canonical settlement."));
                bool Member=false;
                if (!SettlementSite(Store,Place,Territory,Tick,Member,Error)) return false;
                Settlement->SetBoolField(TEXT("site_in_territory"),Member);
                if (!CurrentSettlementSites.Contains(Place) || !Member) continue;
                bool Supported=false;
                if (!ReadSettlementGround(Store,Place,Tick,Settlement,Supported,Error,Worksites.Find(Place))) return false;
                if ((!Supported && RequiresIntactSettlement(*Decision)) ||
                    !OGSettlementCharter::HasRoom(Settlement,Decision->PopulationChange)) continue;
                Facts->SetObjectField(TEXT("settlement"), Settlement);
                Context.LocationId = Place;
                Context.Bindings.Add(TEXT("settlement"),Place);
            }
            else { Facts->RemoveField(TEXT("settlement")); Context.LocationId = Territory.RootLocationId; }
            TSharedPtr<FJsonObject> DestinationSettlement;
            const auto Destination=DestinationLocation(*Decision,Roles);
            int64 DestinationPopulation=0,Population=0;
            if (Settlement && (!DevelopmentTick(*Settlement,TEXT("population_exact"),Population) || Population<0)) return false;
            if (Destination.IsValid())
            {
                DestinationSettlement=Settlements.FindRef(Destination);
                bool Member=false;
                if (!DestinationSettlement || !DevelopmentTick(*DestinationSettlement,TEXT("population_exact"),DestinationPopulation) ||
                    DestinationPopulation<0 || !SettlementSite(Store,Destination,Territory,Tick,Member,Error)) return false;
                DestinationSettlement->SetBoolField(TEXT("site_in_territory"),Member);
                bool Supported=false;
                if (!ReadSettlementGround(Store,Destination,Tick,DestinationSettlement,Supported,Error,Worksites.Find(Destination))) return false;
                if (!Member || !Supported || !CurrentSettlementSites.Contains(Destination) ||
                    !OGSettlementCharter::HasRoom(DestinationSettlement,Decision->PopulationTransfer) ||
                    Population<Decision->PopulationTransfer || DestinationPopulation>MAX_int64-Decision->PopulationTransfer) continue;
                Context.Bindings.Add(TEXT("destination_settlement"),Destination);
                Facts->SetObjectField(TEXT("destination_settlement"),DestinationSettlement);
                Facts->SetStringField(TEXT("population_transfer_exact"),LexToString(Decision->PopulationTransfer));
            }
            else Facts->RemoveField(TEXT("population_transfer_exact"));
            // An authored decision may stop being physically achievable. Test
            // population capacity before spending any resources or issuing work.
            if ((Decision->PopulationChange < 0 &&
                    (Decision->PopulationChange == MIN_int64 || Population < -Decision->PopulationChange || Territory.Population < -Decision->PopulationChange)) ||
                (Decision->PopulationChange > 0 &&
                    (Population > MAX_int64 - Decision->PopulationChange || Territory.Population > MAX_int64 - Decision->PopulationChange))) continue;
            bool Eligible = false;
            if (!FOGStrategicRuleExecution::Evaluate(Store, Decision->EligibleWhen, Context, Eligible, Error)) return false;
            if (!Eligible) continue;
            const UOGTerritoryProjectDefinition* Construction = nullptr;
            FOGSettlementEnrollment Enrollment;
            if (Decision->ProjectDefinitionId.IsValid())
            {
                auto* Library = UOGDefinitionLibrary::Get();
                Construction = Library ? Cast<UOGTerritoryProjectDefinition>(
                    Library->Resolve(UOGTerritoryProjectDefinition::DefinitionSystem(), Decision->ProjectDefinitionId)) : nullptr;
                if (!Construction || !Clock || !Construction->ValidateDefinition(Error))
                    return DevelopmentError(Error, TEXT("Autonomous construction requires its installed Project and active canonical clock."));
                bool CanIssue = false;
                if (const auto* Local=Cast<UOGSettlementProjectDefinition>(Construction))
                {
                    if (!OGSettlementIndustry::Prepare(Store,*Local,Definition->DefinitionId,Civilization,TerritoryId,
                        Place,Decision->DecisionId,Settlement,History,Tick,Enrollment,CanIssue,Error)) return false;
                    if (!CanIssue) continue;
                }
                if (!FOGTerritoryControlService(Store).HasSecuredControlAtLocation(
                    Enrollment.Charter.IsValid()?Enrollment.Site:Construction->LocationId,
                    Context.ActorId, TerritoryId, Tick, CanIssue, Error)) return false;
                for (const auto& Cost : Construction->ResourceCosts)
                {
                    bool HasBalance = false; int64 Balance = 0;
                    if (!Store.TryReadResourceBalance(Context.ActorId, Cost.ResourceId, HasBalance, Balance, Error, Tick)) return false;
                    CanIssue &= HasBalance && Balance >= Cost.Amount;
                }
                if (!CanIssue) continue;
            }
            bool Consumed = false;
            if (!ApplyDevelopmentAmounts(Store, TerritoryId, Tick, Decision->Consumes, Decision->Produces, Consumed, Error)) return false;
            if (!Consumed) continue;
            const int64 BeforePopulation=Population,BeforeDestination=DestinationPopulation;
            FOGEntityId IssuedProject, IssuedSchedule;
            if (Construction)
            {
                FOGFoundationStrategicRuntime Runtime(Store);
                if (!Construction->IssueAt(Store, Runtime, Context.ActorId, TerritoryId, Tick, IssuedProject, IssuedSchedule,
                    Error,Clock,Enrollment.Charter.IsValid()?&Enrollment:nullptr)) return false;
            }
            if (Settlement)
            {
                Population += Decision->PopulationChange;
                if (DestinationSettlement)
                {
                    Population-=Decision->PopulationTransfer;
                    DestinationPopulation+=Decision->PopulationTransfer;
                    DestinationSettlement->SetStringField(TEXT("population_exact"),LexToString(DestinationPopulation));
                    DestinationSettlement->SetStringField(TEXT("population_changed_world_tick_exact"),LexToString(Tick));
                    if (!OGSettlementCharter::Housing(DestinationSettlement,Error)) return false;
                }
                Settlement->SetStringField(TEXT("population_exact"), LexToString(Population));
                // New arrivals have not passed this boundary's needs checks.
                // Departing residents cannot be used even if others arrive
                // later during the same ordered set of decisions.
                if (Population<BeforePopulation)
                    if (auto* Site=Worksites.Find(Place))
                        Site->ResidentsAtObservation=FMath::Max<int64>(0,Site->ResidentsAtObservation-(BeforePopulation-Population));
                if (!OGSettlementCharter::Housing(Settlement,Error)) return false;
                if (Decision->PopulationChange!=0 || Decision->PopulationTransfer!=0)
                    Settlement->SetStringField(TEXT("population_changed_world_tick_exact"),LexToString(Tick));
                if (!Decision->ResultSettlementState.IsNone()) Settlement->SetStringField(TEXT("state"), Decision->ResultSettlementState.ToString());
                if (Decision->ResultSpecialization.IsValid()) Settlement->SetStringField(TEXT("specialization_id"), Decision->ResultSpecialization.ToString());
                Territory.Population += Decision->PopulationChange;
                if (Decision->PopulationChange != 0 && !Store.UpsertTerritory(Territory, Tick, Error)) return false;
            }
            for (const auto& Change : Decision->Dimensions)
            {
                auto* Existing = Dimensions.FindByPredicate([&](const auto& D) { return D.DimensionId == Change.DimensionId; });
                FOGCivilizationDimensionRecord Dimension;
                if (Existing) Dimension = *Existing;
                else { Dimension.CivilizationEntityId = Civilization; Dimension.DimensionId = Change.DimensionId; }
                TSharedPtr<FJsonObject> Detail, Patch;
                if (!DevelopmentObject(Dimension.StateJson, Detail) || !DevelopmentObject(Change.StatePatchJson, Patch)) return false;
                for (const auto& Field : Patch->Values) Detail->SetField(Field.Key, Field.Value);
                Detail->SetStringField(TEXT("changed_world_tick_exact"), LexToString(Tick));
                Dimension.StateJson = DevelopmentJson(Detail.ToSharedRef()); Dimension.Grade = Change.ResultGrade;
                if (!Store.UpsertCivilizationDimension(Dimension, Error)) return false;
                if (Existing) *Existing = Dimension; else Dimensions.Add(Dimension);
                Detail->SetStringField(TEXT("grade"), Change.ResultGrade.ToString());
                DimensionFacts->SetObjectField(Change.DimensionId.ToString(), Detail);
            }
            FOGWorldEvent Event;
            Event.EventId = FOGEntityId::NewId(); Event.EventType = TEXT("world.strategic_resolved");
            Event.WorldTick = Tick; Event.PrimaryEntity = Civilization;
            Event.RelatedEntities = {TerritoryId, Territory.RulerId}; Event.bChronicleEligible = true;
            if (Settlement) Event.RelatedEntities.AddUnique(Place);
            if (DestinationSettlement) Event.RelatedEntities.AddUnique(Destination);
            if (IssuedProject.IsValid()) Event.RelatedEntities.AddUnique(IssuedProject);
            auto Payload = MakeShared<FJsonObject>();
            Payload->SetStringField(TEXT("system"), TEXT("civilization_development"));
            Payload->SetStringField(TEXT("definition_id"), DefinitionId);
            Payload->SetStringField(TEXT("decision_id"), Decision->DecisionId.ToString());
            Payload->SetStringField(TEXT("source_reference"), Definition->OriginalSourceReference);
            Payload->SetStringField(TEXT("population_change_exact"), LexToString(Decision->PopulationChange));
            if (Settlement)
            {
                Payload->SetStringField(TEXT("settlement_location_id"),Place.ToString());
                Payload->SetStringField(TEXT("settlement_population_before_exact"),LexToString(BeforePopulation));
                Payload->SetStringField(TEXT("settlement_population_after_exact"),LexToString(Population));
            }
            if (DestinationSettlement)
            {
                Payload->SetStringField(TEXT("destination_settlement_location_id"),Destination.ToString());
                Payload->SetStringField(TEXT("destination_population_before_exact"),LexToString(BeforeDestination));
                Payload->SetStringField(TEXT("destination_population_after_exact"),LexToString(DestinationPopulation));
                Payload->SetStringField(TEXT("population_transfer_exact"),LexToString(Decision->PopulationTransfer));
            }
            Payload->SetStringField(TEXT("project_id"), IssuedProject.ToString());
            if (Enrollment.Charter.IsValid())
            {
                Event.RelatedEntities.AddUnique(Enrollment.Charter);
                Payload->SetStringField(TEXT("settlement_charter_id"),Enrollment.Charter.ToString());
            }
            Payload->SetStringField(TEXT("world_tick_exact"), LexToString(Tick));
            TArray<TSharedPtr<FJsonValue>> Territorial;
            if (!FOGStrategicOutcomeScope::ResolveArray(Decision->TerritorialOutcomesJson, Context, Territorial, Error)) return false;
            Payload->SetArrayField(TEXT("territorial_outcomes"), Territorial);
            Event.PayloadJson = DevelopmentJson(Payload);
            if (!Store.AppendWorldEvent(Event, Error)) return false;
            if (Construction || !Territorial.IsEmpty())
                for (auto& Site:Worksites) Site.Value.Dirty=true;
            for (int32 Index = 0; Index < Territorial.Num(); ++Index)
            {
                FOGTerritoryClaimRecord Claim;
                if (!FOGTerritoryControlService(Store).ApplyResolvedOutcome(Event.EventId, Index, Tick,
                    FOGStrategicRuleExecution::CalendarResolver(), Claim, Error)) return false;
            }
            auto Witness = MakeShared<FJsonObject>();
            Witness->SetStringField(TEXT("world_tick_exact"), LexToString(Tick));
            Witness->SetStringField(TEXT("receipt_event_id"), Event.EventId.ToString());
            if (Enrollment.Charter.IsValid()) Witness->SetStringField(TEXT("project_id"),IssuedProject.ToString());
            History->SetObjectField(Decision->DecisionId.ToString(), Witness);
            Facts->SetStringField(TEXT("population_exact"), LexToString(Territory.Population));
        }
        if (!Worksites.IsEmpty())
        {
            if (!Store.TryReadTerritory(TerritoryId,Found,Territory,Error) || !Found) return false;
            // Use authored order, not TMap iteration, for canonical changes.
            for (const auto& Spec:Definition->Settlements)
            {
                const auto Place=SettlementLocation(Spec,Roles);
                auto* Site=Worksites.Find(Place);
                if (!Site) continue;
                const auto& Settlement=Settlements.FindChecked(Place);
                bool Member=false,Supported=false;
                if (!SettlementSite(Store,Place,Territory,Tick,Member,Error)) return false;
                Settlement->SetBoolField(TEXT("site_in_territory"),Member);
                if (!CurrentSettlementSites.Contains(Place)) Site->ResidentsAtObservation=0;
                if (!ReadSettlementGround(Store,Place,Tick,Settlement,Supported,Error,Site) ||
                    !Site->Allocate(Store,Context,Settlement,Error)) return false;
            }
        }
        Program->SetStringField(TEXT("updated_world_tick_exact"), LexToString(Tick));
        Program->SetStringField(TEXT("next_due_world_tick_exact"), LexToString(Tick + Definition->EvaluationIntervalWorldTicks));
    }
    if (!PublishDevelopment(Store, State, Json.ToSharedRef(), Development.ToSharedRef(), Programs, Tick, OutNextDue, Error) ||
        !Store.CommitTransaction(Error)) return false;
    Committed = true; return true;
}

bool FOGCivilizationLogisticsService::AdvanceCivilizations(int64 WorldTick, FString& Error)
{
    TArray<FOGEntityId> Civilizations;
    if (!Store.ListCivilizationIds(Civilizations, Error)) return false;
    for (const auto& Civilization : Civilizations)
    {
        int64 NextDue = 0;
        if (!AdvanceCivilization(Civilization, WorldTick, NextDue, Error)) return false;
    }
    return true;
}

bool FOGCivilizationLogisticsService::SetCivilizationManager(const FOGEntityId& Civilization,
    const FOGEntityId& Territory, const FOGEntityId& Superior, const FOGEntityId& Manager,
    const FOGEntityId& Request, int64 Tick, FString& Error)
{
    if (!Civilization.IsValid() || !Territory.IsValid() || !Superior.IsValid() || !Request.IsValid() ||
        Tick < 0 || !Store.BeginTransaction(Error)) return false;
    bool Committed = false;
    ON_SCOPE_EXIT { if (!Committed) { FString Ignored; Store.RollbackTransaction(Ignored); } };
    bool Found = false; FOGWorldEvent Previous;
    if (!Store.TryReadWorldEvent(Request, Found, Previous, Error)) return false;
    if (Found)
    {
        TSharedPtr<FJsonObject> Payload; FString SavedManager;
        if (Previous.EventType != TEXT("civilization.management_changed") || Previous.PrimaryEntity != Superior ||
            !Previous.RelatedEntities.Contains(Civilization) || !Previous.RelatedEntities.Contains(Territory) ||
            !DevelopmentObject(Previous.PayloadJson, Payload) || !Payload->TryGetStringField(TEXT("manager_ruler_id"), SavedManager) ||
            SavedManager != Manager.ToString()) return DevelopmentError(Error, TEXT("Management request belongs to a different canonical action."));
        if (!Store.CommitTransaction(Error)) return false; Committed = true; return true;
    }
    FOGTerritoryEffectiveControlResult Control;
    if (!FOGTerritoryControlService(Store).EvaluateEffectiveControl(Territory, Tick, Control, Error)) return false;
    if (!Control.EffectiveRulerIds.Contains(Superior)) return DevelopmentError(Error, TEXT("Management can only be appointed by an effective territorial sovereign."));
    if (Manager.IsValid() && Manager != Superior)
    {
        bool Delegated = false;
        if (!FOGSovereigntyService(Store).HasDelegatedPermission(Superior, Manager, Territory,
            TEXT("development"), Tick, Delegated, Error)) return false;
        if (!Delegated) return DevelopmentError(Error, TEXT("The independent manager lacks a valid development delegation."));
    }
    FOGCivilizationStateRecord State; TSharedPtr<FJsonObject> Json, Development;
    if (!ReadDevelopment(Store, Civilization, State, Json, Development, Error)) return false;
    const TArray<TSharedPtr<FJsonValue>>* Rows = nullptr;
    if (!Development->TryGetArrayField(TEXT("programs"), Rows) || !Rows) return false;
    TArray<TSharedPtr<FJsonValue>> Programs = *Rows;
    bool Changed = false;
    for (const auto& Entry : Programs)
    {
        const auto Program = Entry->AsObject(); FOGEntityId Id;
        if (!Program || !DevelopmentId(*Program, TEXT("territory_id"), Id)) return false;
        if (Id != Territory) continue;
        Program->SetStringField(TEXT("manager_ruler_id"), Manager.ToString());
        Program->SetStringField(TEXT("manager_superior_id"), Superior.ToString());
        Program->SetStringField(TEXT("management_receipt_event_id"), Request.ToString());
        Changed = true;
    }
    if (!Changed) return DevelopmentError(Error, TEXT("The civilization has no development program in this Territory."));
    auto Payload = MakeShared<FJsonObject>();
    Payload->SetStringField(TEXT("manager_ruler_id"), Manager.ToString());
    Payload->SetStringField(TEXT("territory_id"), Territory.ToString());
    FOGWorldEvent Event; Event.EventId = Request; Event.EventType = TEXT("civilization.management_changed");
    Event.WorldTick = Tick; Event.PrimaryEntity = Superior; Event.RelatedEntities = {Civilization, Territory};
    if (Manager.IsValid()) Event.RelatedEntities.AddUnique(Manager);
    Event.PayloadJson = DevelopmentJson(Payload); Event.bChronicleEligible = true;
    int64 Due = 0;
    if (!Store.AppendWorldEvent(Event, Error) ||
        !PublishDevelopment(Store, State, Json.ToSharedRef(), Development.ToSharedRef(), Programs, Tick, Due, Error) ||
        !Store.CommitTransaction(Error)) return false;
    Committed = true; return true;
}

// Both development and native presentation use the same canonical membership.
bool FOGCivilizationLogisticsService::ReadSettlementMembership(IOGWorldStore& Store,const FOGEntityId& Id,
    const FOGTerritoryRecord& Territory,int64 Tick,bool& Member,FString& Error)
{
    Member=false; bool Found=false; FOGLocationRecord Location;
    if (!Store.TryReadLocation(Id,Found,Location,Error)) return false;
    if (!Found) return true;
    if (Location.CreatedWorldTick>Tick || Location.LatestGeometryWorldTick>Tick)
    { Error=TEXT("Settlement geography cannot be observed before its canonical revision."); return false; }
    int32 Coverage=0;
    if (!Store.ReadLocationTerritoryCoverage(Id,Territory.TerritoryId,Tick,Found,Coverage,Error)) return false;
    Member=Found ? Coverage>0 :
        (Location.LocationId==Territory.RootLocationId || Location.TerritoryId==Territory.TerritoryId);
    return true;
}
