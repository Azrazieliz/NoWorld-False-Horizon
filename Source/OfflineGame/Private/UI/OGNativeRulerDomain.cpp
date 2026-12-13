#include "UI/OGGate12NativeRulerWidget.h"

#include "OGNativeTerritoryPresentation.h"
#include "Blueprint/WidgetTree.h"
#include "Components/ComboBoxString.h"
#include "Components/EditableTextBox.h"
#include "Components/VerticalBox.h"
#include "Components/VerticalBoxSlot.h"
#include "Content/OGDefinitionLibrary.h"
#include "Engine/GameInstance.h"
#include "Persistence/OGWorldStore.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "Runtime/OGGate12RulerSessionSubsystem.h"
#include "Runtime/OGWorldStrategicRuntime.h"
#include "UI/OGNativeUiStyle.h"
#include "UI/OGNativeDomainConceptWidget.h"
#include "World/OGProjectService.h"
#include "World/OGTerritoryControlService.h"

using namespace OGNativeTerritoryPresentation;
namespace
{
const FLinearColor DomainGold(.78f,.68f,.47f,1.f),DomainMuted(.63f,.65f,.70f,1.f),DomainWarning(.9f,.63f,.44f,1.f);

FString ConditionTitle(FName Condition)
{
    if (Condition==TEXT("sealed")) return TEXT("Sealed");
    if (Condition==TEXT("suppressed")) return TEXT("Suppressed");
    if (Condition==TEXT("isolated")) return TEXT("Isolated");
    if (Condition==TEXT("corrupted")) return TEXT("Corrupted");
    if (Condition==TEXT("unstable")) return TEXT("Unstable");
    if (Condition==TEXT("exhausted")) return TEXT("Exhausted");
    return TEXT("Condition unavailable");
}
FString ConceptState(const FString& Json)
{
    TSharedPtr<FJsonObject> Object; FString State;
    if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json),Object) || !Object)
        return TEXT("State unavailable");
    if (!Object->TryGetStringField(TEXT("state"),State) || State==TEXT("active")) return TEXT("Active");
    if (State==TEXT("suppressed")) return TEXT("Suppressed");
    if (State==TEXT("corrupted")) return TEXT("Corrupted");
    if (State==TEXT("lost")) return TEXT("Lost; history retained");
    return TEXT("State unavailable");
}
FString ReviewPayload(const FString& Witness)
{
    auto Object=MakeShared<FJsonObject>(); Object->SetStringField(TEXT("management_review_witness"),Witness);
    FString Json; FJsonSerializer::Serialize(Object,TJsonWriterFactory<>::Create(&Json)); return Json;
}
bool ParseEntity(const FString& Value,FOGEntityId& Id)
{ FGuid Guid; if (!FGuid::Parse(Value,Guid) || !Guid.IsValid()) return false; Id=FOGEntityId(Guid); return true; }
}

void UOGGate12NativeRulerWidget::HandleDomainTarget(FString Option,ESelectInfo::Type)
{
    const auto* Target=DomainTargetOptions.Find(Option);
    if (!Target || bTerritoryCommandBusy || *Target==SelectedDomainTarget) return;
    SelectedDomainTarget=*Target; ClearTerritoryStrategyReview(); TerritoryFeedback.Reset(); BuildCurrentPage();
}

void UOGGate12NativeRulerWidget::BuildDomainManagement(UOGGate12RulerSessionSubsystem& Session,
    const FOGTerritorySummaryViewModel& Holding)
{
    auto* Core=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
    auto* Store=Core && Core->IsCoreReady()?Core->GetWorldStore():nullptr;
    if (!Store || !Content || !WidgetTree) return;
    auto* Host=Core->GetOptionalPackageHost(); const int64 Tick=Core->GetCanonicalWorldTick();
    AddMessage(Content,TEXT("DOMAIN AND HEART"),23,DomainGold);
    AddAction(Content,TEXT("REFRESH DOMAIN"),TEXT("strategy/refresh"));
    TArray<FOGDomainCoreRecord> Cores;
    for (const auto& Pair:VisibleDomainCores) if (Pair.Value.TerritoryId==Holding.TerritoryId) Cores.Add(Pair.Value);
    Cores.Sort([](const auto& A,const auto& B)
    {
        const bool OldA=A.Lifecycle==EOGDomainCoreLifecycle::Absorbed,OldB=B.Lifecycle==EOGDomainCoreLifecycle::Absorbed;
        if (OldA!=OldB) return !OldA;
        if (A.CreatedWorldTick!=B.CreatedWorldTick) return A.CreatedWorldTick>B.CreatedWorldTick;
        return A.CoreId.ToString()<B.CoreId.ToString();
    });
    if (!Cores.ContainsByPredicate([&](const auto& Value){return Value.CoreId==SelectedDomainCore;}))
    {
        const FOGEntityId Next=Cores.IsEmpty()?FOGEntityId():Cores[0].CoreId;
        if (SelectedDomainCore!=Next)
        {
            SelectedDomainCore=Next; SelectedDomainTarget=FOGEntityId(); ClearTerritoryStrategyReview();
        }
    }
    for (int32 I=0;I<Cores.Num();++I)
    {
        const auto& Record=Cores[I];
        const FString Name=KnownEntityTitle(*Store,Record.CoreId,*LifecycleLabel(Record.Lifecycle));
        AddAction(Content,(Record.CoreId==SelectedDomainCore?TEXT("SELECTED · "):TEXT(""))+Name+
            (Cores.Num()>1?FString::Printf(TEXT(" · %d"),I+1):FString()),TEXT("strategy/core/")+Record.CoreId.ToString());
    }

    FString Error; FOGDomainCoreInspection Inspection;
    if (SelectedDomainCore.IsValid())
    {
        if (!FOGDomainManagement::Inspect(*Store,Host,Session.BoundRulerId,SelectedDomainCore,Tick,Inspection,Error))
        {
            ClearTerritoryStrategyReview(); DomainTargetOptions.Reset(); SelectedDomainTarget=FOGEntityId();
            AddMessage(Content,TEXT("The Core's stored history is retained. Its current management source or Authority is unavailable."),17,DomainWarning);
            FOGNativeUiStyle::ActionFailure(TEXT("strategy"),Error); return;
        }
        AddMessage(Content,LifecycleLabel(Inspection.Core.Lifecycle),21);
        AddMessage(Content,TEXT("Durability · ")+FOGUiNumberFormatter::Format(Inspection.Core.CurrentDurability,true,false)+
            TEXT(" / ")+FOGUiNumberFormatter::Format(Inspection.Core.MaxDurability,true,false),18);
        if (Inspection.bHasDomainState) AddMessage(Content,DomainLabel(Inspection.Domain.DomainState),18,DomainMuted);
        for (const auto& Condition:Inspection.Conditions) AddMessage(Content,ConditionTitle(Condition),17,DomainWarning);
        if (Inspection.ReserveResourceId.IsValid())
        {
            AddMessage(Content,Label(TEXT("resource"),Inspection.ReserveResourceId,TEXT("Domain Reserve"))+TEXT(" · ")+
                FText::AsNumber(Inspection.StoredReserve).ToString()+TEXT(" stored"),18);
            if (Inspection.ReserveDebt>0) AddMessage(Content,TEXT("Reserve debt · ")+
                FText::AsNumber(Inspection.ReserveDebt).ToString(),17,DomainWarning);
            AddMessage(Content,TEXT("This is the stored Reserve. Generation settles with the Domain's actual local time when it advances or acts."),16,DomainMuted);
        }
        if (Inspection.Core.Lifecycle==EOGDomainCoreLifecycle::Broken)
            AddMessage(Content,TEXT("A broken heart has no active controller. Its recovery requires the Domain's exceptional reconstitution path; ordinary repair does not restore it."),17,DomainWarning);
        AddMessage(Content,TEXT("CONCEPTS"),21,DomainGold);
        if (Inspection.Concepts.IsEmpty()) AddMessage(Content,TEXT("No Concepts are recorded in this Core."),17,DomainMuted);
        for (const auto& Concept:Inspection.Concepts)
        {
            AddMessage(Content,Label(TEXT("concept"),Concept.ConceptId,TEXT("Known Concept")),19);
            AddMessage(Content,TEXT("Grade · ")+FText::AsNumber(Concept.Grade).ToString()+TEXT(" · ")+ConceptState(Concept.StateJson),17,DomainMuted);
            if (Concept.OriginSourceCoreId==SelectedDomainCore) AddMessage(Content,TEXT("Origin · This Core"),16,DomainMuted);
            else if (Concept.OriginSourceCoreId.IsValid())
            {
                const FString Origin=VisibleDomainCores.Contains(Concept.OriginSourceCoreId)
                    ?KnownEntityTitle(*Store,Concept.OriginSourceCoreId,TEXT("Inherited Core")):FString(TEXT("Inherited Core"));
                AddMessage(Content,TEXT("Origin · ")+Origin,16,DomainMuted);
            }
            if (Concept.SynthesisRuleId.IsValid()) AddMessage(Content,TEXT("Synthesis history retained"),16,DomainMuted);
        }
        TArray<FOGDomainCoreLineageRecord> Lineage;
        if (Store->ListDomainCoreLineage(SelectedDomainCore,Lineage,Error) && !Lineage.IsEmpty())
        {
            AddMessage(Content,TEXT("INHERITED HISTORY"),20,DomainGold);
            for (const auto& Entry:Lineage)
            {
                const FString Name=VisibleDomainCores.Contains(Entry.SourceCoreId)
                    ?KnownEntityTitle(*Store,Entry.SourceCoreId,TEXT("Inherited Core")):FString(TEXT("Inherited Core"));
                AddMessage(Content,Name+(Entry.LineageRole==TEXT("absorber")?TEXT(" · Absorbing Core"):
                    Entry.LineageRole==TEXT("absorbed")?TEXT(" · Absorbed Core"):TEXT(" · Retained source")),16,DomainMuted);
            }
        }

        DomainTargetOptions.Reset();
        auto* Targets=WidgetTree->ConstructWidget<UComboBoxString>();
        FString SelectedOption;
        TSet<FOGEntityId> Added;
        const auto AddTarget=[&](const FOGEntityId& Id,const FString& Title)
        {
            if (Added.Contains(Id)) return;
            Added.Add(Id); FString Unique=Title; int32 Ordinal=2;
            while (DomainTargetOptions.Contains(Unique)) Unique=Title+FString::Printf(TEXT(" · %d"),Ordinal++);
            DomainTargetOptions.Add(Unique,Id); Targets->AddOption(Unique);
            if (Id==SelectedDomainTarget) SelectedOption=Unique;
        };
        AddTarget(FOGEntityId(),TEXT("No additional target"));
        AddTarget(Session.BoundRulerId,TEXT("Your Ruler"));
        AddTarget(Holding.TerritoryId,TerritoryNames.FindRef(Holding.TerritoryId).ToString());
        if (Holding.RootLocationId.IsValid()) AddTarget(Holding.RootLocationId,
            TEXT("Location · ")+KnownEntityTitle(*Store,Holding.RootLocationId,TEXT("This holding")));
        for (const auto& Identity:Session.OwnedRoster)
            for (const auto& Manifestation:Identity.Manifestations)
            {
                if (Manifestation.bLocked || Manifestation.AcquisitionWorldTick>Tick) continue;
                FString Name=Label(TEXT("identity"),Identity.IdentityId,TEXT("Known Manifestation"));
                if (!Manifestation.BuildLabel.TrimStartAndEnd().IsEmpty()) Name+=TEXT(" · ")+Manifestation.BuildLabel.TrimStartAndEnd();
                AddTarget(Manifestation.ManifestationId,Name);
            }
        TArray<FOGProjectRecord> Projects;
        if (FOGProjectService(*Store).ListOwnedProjects(Session.BoundRulerId,Holding.RootLocationId,Projects,Error))
            for (const auto& Project:Projects)
                if (Project.Status==EOGProjectStatus::Completed && Project.ResolveWorldTick<=Tick)
                    AddTarget(Project.ProjectId,TEXT("Completed Project · ")+
                        Label(TEXT("project"),Project.ProjectTypeId,TEXT("Local Project")));
        if (SelectedOption.IsEmpty())
        { SelectedDomainTarget=FOGEntityId(); SelectedOption=TEXT("No additional target"); ClearTerritoryStrategyReview(); }
        AddMessage(Content,TEXT("ACTION TARGET"),19,DomainGold);
        AddMessage(Content,TEXT("Choose an additional subject only when the action needs one."),16,DomainMuted);
        Targets->SetSelectedOption(SelectedOption);
        Targets->OnSelectionChanged.AddDynamic(this,&ThisClass::HandleDomainTarget);
        Content->AddChildToVerticalBox(Targets);
        AddMessage(Content,TEXT("CORE ACTIONS"),21,DomainGold);
        if (Inspection.Operations.IsEmpty()) AddMessage(Content,TEXT("This Core has no available management actions."),17,DomainMuted);
        for (const auto& Operation:Inspection.Operations)
            AddAction(Content,OperationName(Operation),TEXT("strategy/operation/")+Operation.OperationId.ToString(),!bTerritoryCommandBusy);
        if (SelectedDomainConstruction.IsValid())
        {
            const auto* Operation=Inspection.Operations.FindByPredicate([&](const auto& Value)
                {return Value.OperationId==SelectedDomainConstruction && Value.ConceptSynthesis.Id.IsValid();});
            if (!Operation) ClearTerritoryStrategyReview();
            else
            {
                if (!NativeDomainConceptPanel)
                {
                    NativeDomainConceptPanel=WidgetTree->ConstructWidget<UOGNativeDomainConceptWidget>();
                    NativeDomainConceptPanel->SetAppliedCallback(FSimpleDelegate::CreateUObject(
                        this,&ThisClass::HandleDomainConstructionApplied));
                }
                NativeDomainConceptPanel->BindContext(Session.BoundRulerId,Holding.TerritoryId,SelectedDomainCore,SelectedDomainTarget,SelectedDomainConstruction);
                Content->AddChildToVerticalBox(NativeDomainConceptPanel)->SetPadding(FMargin(0.f,16.f));
                AddAction(Content,TEXT("CLOSE CONSTRUCTION"),TEXT("strategy/cancel"));
            }
        }
        if (!Error.IsEmpty()) FOGNativeUiStyle::ActionFailure(TEXT("strategy"),Error);
    }
    else
    {
        DomainTargetOptions.Reset(); SelectedDomainTarget=FOGEntityId();
        AddMessage(Content,TEXT("No manageable Core is recorded in this holding."),17,DomainMuted);
        if (Holding.ControlState!=TEXT("displaced")) AddMessage(Content,DomainLabel(Holding.DomainState),18,DomainMuted);
    }

    // Enumerate only genesis paths whose real owned conditions are already met.
    // Installed future profiles, their names and their predicates stay concealed.
    VisibleGenesisProfiles.Reset(); TArray<UDataAsset*> Profiles;
    if (auto* Library=UOGDefinitionLibrary::Get()) Library->List(UOGDomainProfileDefinition::SystemId(),UOGDomainProfileDefinition::StaticClass(),Profiles);
    for (auto* Asset:Profiles)
    {
        const auto* Profile=Cast<UOGDomainProfileDefinition>(Asset); if (!Profile) continue;
        FOGDomainGenesisReview Review; FString Unavailable;
        if (!FOGDomainManagement::ReviewGenesis(*Store,Host,Session.BoundRulerId,Holding.TerritoryId,
            Profile->DefinitionId,Tick,Review,Unavailable) || !Review.bAvailable) continue;
        VisibleGenesisProfiles.Add(Profile->DefinitionId);
        AddAction(Content,Label(TEXT("domain_profile"),Profile->DefinitionId,TEXT("Crystallize a Domain Core")),
            TEXT("strategy/genesis/")+Profile->DefinitionId.ToString(),!bTerritoryCommandBusy);
    }

    if (PendingTerritoryAction==TEXT("operation") && PendingDomainOperation.CoreId==SelectedDomainCore)
    {
        const auto* Operation=Inspection.Operations.FindByPredicate([&](const auto& Value)
            {return Value.OperationId==PendingDomainOperation.OperationId;});
        if (!Operation) { ClearTerritoryStrategyReview(); return; }
        AddMessage(Content,TEXT("REVIEW · ")+OperationName(*Operation),22,DomainGold);
        for (const auto& Cost:PendingDomainOperation.Resources)
            AddMessage(Content,Label(TEXT("resource"),Cost.Id,TEXT("Required resource"))+TEXT(" · ")+
                FText::AsNumber(Cost.Cost).ToString()+TEXT(" required · ")+FText::AsNumber(Cost.Balance).ToString()+TEXT(" owned"),17);
        if (PendingDomainOperation.ReserveCost>0)
            AddMessage(Content,TEXT("Reserve · ")+FText::AsNumber(PendingDomainOperation.ReserveCost).ToString()+
                TEXT(" required · ")+FText::AsNumber(PendingDomainOperation.StoredReserve).ToString()+TEXT(" stored"),17);
        if (PendingDomainOperation.ReserveDebt>0) AddMessage(Content,TEXT("Existing Reserve debt · ")+
            FText::AsNumber(PendingDomainOperation.ReserveDebt).ToString(),17,DomainWarning);
        if (PendingDomainOperation.DurabilityChange.GetSign()!=0) AddMessage(Content,TEXT("Authored durability change · ")+
            FOGUiNumberFormatter::Format(PendingDomainOperation.DurabilityChange,true,false),17);
        if (PendingDomainOperation.NewMaximumDurability.GetSign()>0) AddMessage(Content,TEXT("New maximum durability · ")+
            FOGUiNumberFormatter::Format(PendingDomainOperation.NewMaximumDurability,true,false),17);
        if (PendingDomainOperation.bAllowsOverdraw && PendingDomainOperation.ReserveCost>PendingDomainOperation.StoredReserve)
            AddMessage(Content,TEXT("If settled Reserve is insufficient, this action permits debt and its authored overdraw consequences. Durability cost on overdraw · ")+
                FOGUiNumberFormatter::Format(PendingDomainOperation.OverdrawDamage,true,false),17,DomainWarning);
        if (PendingDomainOperation.Kind==EOGDomainOperationKind::Destroy)
            AddMessage(Content,TEXT("Destroying the heart can leave the Domain declining. A broken Core cannot be captured intact."),18,DomainWarning);
        AddMessage(Content,TEXT("These are the current recorded costs. Reserve generation and final eligibility are checked when the action is applied."),16,DomainMuted);
        if (!PendingDomainOperation.bMayRequest) AddMessage(Content,BlockedLabel(PendingDomainOperation.BlockedReason),17,DomainWarning);
        AddAction(Content,TEXT("APPLY ACTION"),TEXT("strategy/confirm"),PendingDomainOperation.bMayRequest && !bTerritoryCommandBusy);
        AddAction(Content,TEXT("CANCEL"),TEXT("strategy/cancel"));
    }
    else if (PendingTerritoryAction==TEXT("genesis"))
    {
        if (PendingDomainGenesis.TerritoryId!=Holding.TerritoryId || !VisibleGenesisProfiles.Contains(PendingDomainGenesis.ProfileId))
        { ClearTerritoryStrategyReview(); return; }
        AddMessage(Content,TEXT("REVIEW CORE CRYSTALLIZATION"),22,DomainGold);
        AddMessage(Content,Label(TEXT("domain_profile"),PendingDomainGenesis.ProfileId,TEXT("Domain Core")),19);
        AddMessage(Content,TEXT("Initial durability · ")+FOGUiNumberFormatter::Format(PendingDomainGenesis.InitialDurability,true,false),17);
        AddMessage(Content,TEXT("This creates a dormant Core in the selected Territory. Its awakening remains a separate action governed by its actual conditions."),17,DomainMuted);
        AddAction(Content,TEXT("CRYSTALLIZE CORE"),TEXT("strategy/confirm"),PendingDomainGenesis.bAvailable && !bTerritoryCommandBusy);
        AddAction(Content,TEXT("CANCEL"),TEXT("strategy/cancel"));
    }
}

void UOGGate12NativeRulerWidget::HandleDomainConstructionApplied()
{
    auto* Session=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGGate12RulerSessionSubsystem>():nullptr;
    auto* Core=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
    auto* Store=Core && Core->IsCoreReady()?Core->GetWorldStore():nullptr;
    FOGCanonicalReadStamp Before,After;
    if (!Session || !Session->IsBoundToStoredRuler() || Session->BoundRulerId!=TerritoryStrategyRuler ||
        Session->CurrentDestination!=EOGRulerPrimaryDestination::Territory || !SelectedDomainConstruction.IsValid() ||
        !Store || !Store->TryGetCanonicalReadStamp(Before)) return;
    const auto Ruler=Session->BoundRulerId,SelectedCore=SelectedDomainCore;
    const auto Operation=SelectedDomainConstruction;
    FString Error;
    const bool Refreshed=Session->RefreshCanonicalProjections(Error);
    if (!IsValid(this) || !IsValid(Session) || !IsValid(Core) || !Core->IsCoreReady() || Core->GetWorldStore()!=Store ||
        !Store->TryGetCanonicalReadStamp(After) || Before.DatabaseEpoch!=After.DatabaseEpoch ||
        !Session->IsBoundToStoredRuler() || Session->BoundRulerId!=Ruler || TerritoryStrategyRuler!=Ruler ||
        Session->CurrentDestination!=EOGRulerPrimaryDestination::Territory || SelectedDomainCore!=SelectedCore ||
        SelectedDomainConstruction!=Operation) return;
    TerritoryFeedback=TEXT("The new Concept and its source history are saved. The listed costs and input changes were applied together.");
    if (!Refreshed)
    {
        FOGNativeUiStyle::ActionFailure(TEXT("strategy"),Error);
        TerritoryFeedback+=TEXT(" Refresh this view to recover the latest Domain details.");
    }
    BuildCurrentPage();
}

void UOGGate12NativeRulerWidget::HandleTerritoryStrategyAction(const FString& Action,UOGGate12RulerSessionSubsystem& Session)
{
    if (bTerritoryCommandBusy || !Session.IsBoundToStoredRuler() || TerritoryStrategyRuler!=Session.BoundRulerId ||
        Session.CurrentDestination!=EOGRulerPrimaryDestination::Territory) return;
    auto* Core=GetGameInstance()?GetGameInstance()->GetSubsystem<UOGGameCoreSubsystem>():nullptr;
    auto* Store=Core && Core->IsCoreReady()?Core->GetWorldStore():nullptr; if (!Store) return;
    auto* Host=Core->GetOptionalPackageHost(); const int64 Tick=Core->GetCanonicalWorldTick(); FString Error;
    LastUiError.Reset(); TerritoryFeedback.Reset();
    const auto Failure=[&](const FString& Diagnostic)
    { TerritoryFeedback=FOGNativeUiStyle::ActionFailure(TEXT("strategy"),Diagnostic).ToString(); };
    const auto ResetSelection=[&]()
    {
        ClearTerritoryStrategyReview(); SelectedDomainCore=SelectedDomainTarget=FOGEntityId();
        ResetTerritoryProjectOrders(); ResetGathering();
    };
    if (Action==TEXT("strategy/domain-list"))
    { bTerritoryDomainsOnly=!bTerritoryDomainsOnly; TerritoryHoldingPage=0; RebuildTerritoryHoldingRows(); return; }
    if (Action==TEXT("strategy/holdings-previous") || Action==TEXT("strategy/holdings-next"))
    { TerritoryHoldingPage=FMath::Max(0,TerritoryHoldingPage+(Action==TEXT("strategy/holdings-next")?1:-1)); RebuildTerritoryHoldingRows(); return; }
    if (Action==TEXT("strategy/search") || Action==TEXT("strategy/clear-search"))
    {
        if (bAtlasTrail || !AtlasSearchEditor) return;
        AtlasSearch=Action==TEXT("strategy/search")?AtlasSearchEditor->GetText().ToString().TrimStartAndEnd():FString();
        AtlasPage=0; BuildCurrentPage(); return;
    }
    if (Action==TEXT("strategy/back-place") && !AtlasTrail.IsEmpty())
    {
        AtlasSite=AtlasTrail.Last(); AtlasTrail.RemoveAt(AtlasTrail.Num()-1);
        AtlasSearch.Reset(); AtlasPage=0; BuildCurrentPage(); return;
    }
    if (Action==TEXT("strategy/atlas") || Action==TEXT("strategy/trail"))
    { bAtlasTrail=Action==TEXT("strategy/trail"); BuildCurrentPage(); return; }
    if (Action==TEXT("strategy/previous") || Action==TEXT("strategy/next"))
    { AtlasPage=FMath::Max(0,AtlasPage+(Action==TEXT("strategy/next")?1:-1)); BuildCurrentPage(); return; }
    if (Action==TEXT("strategy/sites") || Action==TEXT("strategy/all-realities"))
    {
        AtlasSite={}; AtlasPage=0; AtlasSearch.Reset(); AtlasTrail.Reset();
        if (Action==TEXT("strategy/all-realities")) AtlasReality={};
        BuildCurrentPage(); return;
    }
    const FString SitePrefix=TEXT("strategy/site/"),RealityPrefix=TEXT("strategy/reality/");
    if (Action.StartsWith(SitePrefix) || Action.StartsWith(RealityPrefix))
    {
        const bool bSite=Action.StartsWith(SitePrefix);
        FOGEntityId Id;
        if (!ParseEntity(Action.Mid(bSite?SitePrefix.Len():RealityPrefix.Len()),Id) ||
            !(bSite?AtlasLinks:AtlasRealities).Contains(Id)) return;
        if (bSite)
        {
            if (AtlasSite.IsValid() && AtlasSite!=Id) AtlasTrail.Add(AtlasSite);
            AtlasSite=Id;
        }
        else { AtlasReality=Id; AtlasSite={}; AtlasTrail.Reset(); }
        AtlasSearch.Reset(); AtlasPage=0; BuildCurrentPage(); return;
    }
    if (Action==TEXT("strategy/main-view"))
    {
        for (const auto& Holding:Session.TerritoryProjection.Territories)
            if (Holding.bMainTerritory && RetainsHolding(Holding.ControlState))
            { SelectedTerritoryId=Holding.TerritoryId; AtlasSite=Holding.RootLocationId; AtlasPage=0; ResetSelection(); TerritorySection=0; break; }
    }
    else if (Action.StartsWith(TEXT("strategy/holding/")))
    {
        FOGEntityId Id;
        if (!ParseEntity(Action.Mid(17),Id) || !TerritoryChoices.Contains(Id) ||
            !Session.TerritoryProjection.Territories.ContainsByPredicate([&](const auto& Holding)
                {return Holding.TerritoryId==Id && RetainsHolding(Holding.ControlState);})) return;
        SelectedTerritoryId=Id; AtlasSite=TerritoryChoices.FindChecked(Id).RootLocationId; AtlasPage=0; ResetSelection();
    }
    else if (Action.StartsWith(TEXT("strategy/section/")))
    {
        const FString Index=Action.Mid(17);
        if (Index.Len()!=1 || Index[0]<TEXT('0') || Index[0]>TEXT('6')) return;
        TerritorySection=Index[0]-TEXT('0'); ClearTerritoryStrategyReview();
        if (TerritorySection==2)
        {
            if (ProjectOrdersRulerId!=Session.BoundRulerId || ProjectOrdersTerritoryId!=SelectedTerritoryId) ResetTerritoryProjectOrders();
            ProjectOrdersRulerId=Session.BoundRulerId; ProjectOrdersTerritoryId=SelectedTerritoryId; bProjectOrdersOpen=true;
        }
        else if (TerritorySection==3)
        {
            if (GatheringRulerId!=Session.BoundRulerId || GatheringTerritoryId!=SelectedTerritoryId) ResetGathering();
            GatheringRulerId=Session.BoundRulerId; GatheringTerritoryId=SelectedTerritoryId; bGatheringOpen=true;
        }
        else if (TerritorySection==6)
        { if (DiplomacyRulerId!=Session.BoundRulerId) ResetDiplomacy(); DiplomacyRulerId=Session.BoundRulerId; bDiplomacyOpen=true; }
    }
    else if (Action.StartsWith(TEXT("strategy/core/")))
    {
        FOGEntityId Id; if (!ParseEntity(Action.Mid(14),Id)) return;
        const auto* Record=VisibleDomainCores.Find(Id); if (!Record || Record->TerritoryId!=SelectedTerritoryId) return;
        SelectedDomainCore=Id; SelectedDomainTarget=FOGEntityId(); ClearTerritoryStrategyReview();
    }
    else if (Action==TEXT("strategy/review-main"))
    {
        ClearTerritoryStrategyReview(); FOGTerritoryEffectiveControlResult Control;
        if (!TerritoryChoices.Contains(SelectedTerritoryId) || !FOGTerritoryControlService(*Store).EvaluateEffectiveControl(
            SelectedTerritoryId,Tick,Control,Error) || !Control.EffectiveRulerIds.Contains(Session.BoundRulerId))
            Failure(Error.IsEmpty()?TEXT("Main Territory selection requires current effective control."):Error);
        else { PendingTerritoryAction=TEXT("main"); PendingTerritoryRequest=FOGEntityId::NewId(); }
    }
    else if (Action.StartsWith(TEXT("strategy/operation/")))
    {
        ClearTerritoryStrategyReview(); const FOGContentId Id(Action.Mid(19));
        const auto* Selected=VisibleDomainCores.Find(SelectedDomainCore);
        if (!Id.IsValid() || !Selected || Selected->TerritoryId!=SelectedTerritoryId) return;
        if (FOGDomainManagement::ReviewOperation(*Store,Host,Session.BoundRulerId,SelectedDomainCore,Id,SelectedDomainTarget,
            Tick,PendingDomainOperation,Error))
        {
            if (PendingDomainOperation.BlockedReason==TEXT("concept_construction"))
            { SelectedDomainConstruction=Id; PendingDomainOperation={}; }
            else { PendingTerritoryAction=TEXT("operation"); PendingTerritoryRequest=FOGEntityId::NewId(); }
        }
        else Failure(Error);
    }
    else if (Action.StartsWith(TEXT("strategy/genesis/")))
    {
        ClearTerritoryStrategyReview(); const FOGContentId Id(Action.Mid(17));
        if (!Id.IsValid() || !VisibleGenesisProfiles.Contains(Id) || !TerritoryChoices.Contains(SelectedTerritoryId)) return;
        if (FOGDomainManagement::ReviewGenesis(*Store,Host,Session.BoundRulerId,SelectedTerritoryId,Id,Tick,PendingDomainGenesis,Error) &&
            PendingDomainGenesis.bAvailable)
        { PendingTerritoryAction=TEXT("genesis"); PendingTerritoryRequest=FOGEntityId::NewId(); }
        else { ClearTerritoryStrategyReview(); Failure(Error.IsEmpty()?TEXT("This Core's genesis conditions have changed."):Error); }
    }
    else if (Action==TEXT("strategy/refresh"))
    { ClearTerritoryStrategyReview(); if (!Session.RefreshCanonicalProjections(Error)) Failure(Error); }
    else if (Action==TEXT("strategy/cancel")) ClearTerritoryStrategyReview();
    else if (Action==TEXT("strategy/confirm"))
    {
        if (!PendingTerritoryRequest.IsValid() || !TerritoryChoices.Contains(SelectedTerritoryId)) return;
        FOGWorldStrategicCommand Command; Command.RequestId=PendingTerritoryRequest;
        const FName AppliedAction=PendingTerritoryAction;
        const auto ReviewedRuler=Session.BoundRulerId,ReviewedTerritory=SelectedTerritoryId;
        if (PendingTerritoryAction==TEXT("operation"))
        {
            if (PendingDomainOperation.ActorId!=Session.BoundRulerId || PendingDomainOperation.CoreId!=SelectedDomainCore ||
                PendingDomainOperation.TargetId!=SelectedDomainTarget || !PendingDomainOperation.bMayRequest) return;
            const auto* Selected=VisibleDomainCores.Find(SelectedDomainCore);
            if (!Selected || Selected->TerritoryId!=SelectedTerritoryId) return;
            FOGDomainOperationReview Current;
            if (!FOGDomainManagement::ReviewOperation(*Store,Host,Session.BoundRulerId,SelectedDomainCore,
                PendingDomainOperation.OperationId,SelectedDomainTarget,Tick,Current,Error))
            { ClearTerritoryStrategyReview(); Failure(Error); BuildCurrentPage(); return; }
            if (!Current.bMayRequest || Current.Witness!=PendingDomainOperation.Witness)
            {
                PendingDomainOperation=MoveTemp(Current); PendingTerritoryRequest=FOGEntityId::NewId();
                TerritoryFeedback=TEXT("The Domain or its resources changed. Review the current action again."); BuildCurrentPage(); return;
            }
            Command.Action=EOGWorldStrategicAction::CoreOperation; Command.SubjectId=SelectedDomainCore;
            Command.TargetId=SelectedDomainTarget; Command.DefinitionId=Current.OperationId;
            Command.PayloadJson=ReviewPayload(Current.Witness);
        }
        else if (PendingTerritoryAction==TEXT("genesis"))
        {
            if (PendingDomainGenesis.ActorId!=Session.BoundRulerId || PendingDomainGenesis.TerritoryId!=SelectedTerritoryId ||
                !VisibleGenesisProfiles.Contains(PendingDomainGenesis.ProfileId) || !PendingDomainGenesis.bAvailable) return;
            FOGDomainGenesisReview Current;
            if (!FOGDomainManagement::ReviewGenesis(*Store,Host,Session.BoundRulerId,SelectedTerritoryId,
                PendingDomainGenesis.ProfileId,Tick,Current,Error) || !Current.bAvailable)
            { ClearTerritoryStrategyReview(); Failure(Error.IsEmpty()?TEXT("Core genesis is no longer available."):Error); BuildCurrentPage(); return; }
            if (Current.Witness!=PendingDomainGenesis.Witness)
            {
                PendingDomainGenesis=MoveTemp(Current); PendingTerritoryRequest=FOGEntityId::NewId();
                TerritoryFeedback=TEXT("The Territory or Core source changed. Review the current genesis again."); BuildCurrentPage(); return;
            }
            Command.Action=EOGWorldStrategicAction::CrystallizeCore; Command.TerritoryId=SelectedTerritoryId;
            Command.DefinitionId=Current.ProfileId; Command.PayloadJson=ReviewPayload(Current.Witness);
        }
        else if (PendingTerritoryAction==TEXT("main"))
        { Command.Action=EOGWorldStrategicAction::SetMainTerritory; Command.TerritoryId=SelectedTerritoryId; }
        else return;
        ClearTerritoryStrategyReview(); FOGWorldStrategicCommandResult Result; bool Applied=false;
        {
            TGuardValue<bool> Busy(bTerritoryCommandBusy,true);
            Applied=Core->ExecuteWorldStrategicCommand(Command,Result,Error);
        }
        if (!IsValid(Core) || !Core->IsCoreReady() || Core->GetWorldStore()!=Store ||
            !Session.IsBoundToStoredRuler() || Session.BoundRulerId!=ReviewedRuler ||
            Session.CurrentDestination!=EOGRulerPrimaryDestination::Territory || SelectedTerritoryId!=ReviewedTerritory) return;
        if (!Applied) Failure(Error);
        else
        {
            TerritoryFeedback=AppliedAction==TEXT("main")?TEXT("Main Territory changed."):
                AppliedAction==TEXT("genesis")?TEXT("The Domain Core has crystallized."):TEXT("The Core action has been applied.");
            if (AppliedAction==TEXT("genesis") && Result.EntityId.IsValid()) SelectedDomainCore=Result.EntityId;
            FString RefreshError;
            if (!Session.RefreshCanonicalProjections(RefreshError))
            {
                FOGNativeUiStyle::ActionFailure(TEXT("strategy"),RefreshError);
                TerritoryFeedback+=TEXT(" The change is saved; refresh this view to recover its latest details.");
            }
        }
    }
    else return;
    BuildCurrentPage();
}
