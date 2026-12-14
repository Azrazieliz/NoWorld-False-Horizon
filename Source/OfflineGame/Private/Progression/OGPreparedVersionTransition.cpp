#include "OGPreparedVersionTransition.h"
#include "Characters/OGCharacterGameplayDefinition.h"
#include "Combat/OGCombatActionJournal.h"
#include "Combat/OGCanonicalCombatActorBindingComponent.h"
#include "GameFramework/Actor.h"
#include "Combat/OGCombatVitalityService.h"
#include "Combat/OGNativeBattlefieldSubsystem.h"
#include "Combat/OGNativeCombatMechanism.h"
#include "Combat/OGTurnContactActionComponent.h"
#include "Dom/JsonObject.h"
#include "Engine/World.h"
#include "Progression/OGCharacterAdvancementService.h"
#include "Progression/OGCharacterDevelopmentService.h"
#include "Progression/OGCharacterVersionTransitionDefinition.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "World/OGOwnedEquipmentService.h"

namespace OGVersionBoundary
{
bool IsOwnedLife(const FOGStoredCombatVitality& Prior,const FOGCombatUnitState& Unit,
    const FOGEntityId& Battle,const FOGVersionMechanicsReview& Seen,int64 Tick)
{
    return Prior.EntityId==Unit.UnitEntityId && Prior.BattleId==Battle && Prior.ReceiptId.IsValid() &&
        Prior.LifeId.IsValid() && Prior.LifeId==Seen.Life && Prior.ReceiptId==Seen.VitalityReceipt &&
        Prior.WorldTick>=0 && Prior.WorldTick<=Tick && Prior.IdentityId==Unit.IdentityId &&
        Prior.VersionId==Unit.SkillSet.CurrentForm && Prior.CurrentHp==Unit.CurrentHp &&
        Prior.MaximumHpAtCommit==Unit.Stats.MaxHp && Unit.IsAlive();
}

bool HasLinkedAuthority(IOGWorldStore& Store,const FOGEntityId& Ruler,const FOGEntityId& Battle,
    const FOGEntityId& Prior,int64 Tick,FString& Error)
{
    const auto Opening=FOGCombatActionJournal::EncounterOpeningReceiptId(Battle);
    for (const auto& Id:{Opening,Prior})
    {
        bool Found=false; FOGWorldEvent Event;
        if (!Store.TryReadWorldEvent(Id,Found,Event,Error)) return false;
        TSharedPtr<FJsonObject> Root; FString Seen; double Version=0;
        if (!Found || Event.EventId!=Id || Event.PrimaryEntity!=Ruler || !Event.RelatedEntities.Contains(Battle) ||
            Event.WorldTick<0 || Event.WorldTick>Tick || (Id==Opening && Event.EventType!=TEXT("combat.encounter_started")) ||
            !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Event.PayloadJson),Root) || !Root ||
            !Root->TryGetStringField(TEXT("battle_id"),Seen) || Seen!=Battle.ToString() ||
            !Root->TryGetNumberField(TEXT("combat_receipt_chain_version"),Version) || Version!=1)
        { Error=TEXT("This encounter lacks the continuous receipt history required for a permanent form change."); return false; }
    }
    return true;
}
}

bool FOGPreparedVersionTransition::Review(UOGGameCoreSubsystem& Core,const FOGCharacterManifestationRecord& Copy,
    const UOGCharacterVersionTransitionDefinition& Rule,const FOGStoredCombatVitality& Prior,
    const FOGEquipmentCatalog& Catalog,int64 Tick,FOGVersionMechanicsReview& Out,FString& Error)
{
    Out.ReasonKey=TEXT("InEncounter");
    auto* Store=Core.GetWorldStore(); const auto* Battle=Core.GetOwnedNativeEncounter();
    if (!IsInGameThread() || !Store || Store->IsWriteTransactionActive() || !Battle || !Core.bActiveNativeRecovery ||
        Core.ActiveCombatRulerId!=Copy.OwningRulerId || !Core.LastNativeBattleReceipt.IsValid() ||
        Battle->GetState().Status!=EOGTurnBattleStatus::Running) return false;
    const auto& State=Battle->GetState();
    const auto* Terms=Rule.SettledEncounterTerms.FindByPredicate([&](const auto& Row){return Row.Mode==State.ExecutionMode;});
    if (!Terms) return false;
    Out.ReasonKey=TEXT("Busy");
    bool Owned=false;
    if (Core.bReleasingCanonicalRuntime || Core.bNativeRecoveryAwaitingWorld || Core.PendingNativeRecoveryRetry.Ruler.IsValid() ||
        Core.bSubmittingNativeAction || Core.bEvaluatingCanonicalCombatTransaction ||
        Core.IsNativeCombatHandoffPending() || Core.PendingAuthoredPhaseRequest.IsSet() ||
        !Core.IsOwnedKitBoundarySettled(Copy.ManifestationId,Error) ||
        !Core.TryIsPlayerBattleParticipant(Copy.ManifestationId,Owned,Error) || !Owned) return false;
    const auto* Unit=Battle->FindUnit(Copy.ManifestationId);
    if (!Unit || Unit->IdentityId!=Copy.IdentityId || Unit->SkillSet.CurrentForm!=Copy.ActiveVersionId ||
        Unit->EffectiveKitAuthorityJson.IsEmpty() || !OGVersionBoundary::IsOwnedLife(Prior,*Unit,State.BattleId,Out,Tick))
    { Error=TEXT("The current participant must match the retained life, health and form before it can change."); return false; }
    // A contact still waiting on another body also owns its target context.
    // Do not turn a reviewed action into an action against a different form.
    if (Core.IsRulerTurnCommandStaged()) return false;
    if (auto* World=Core.GetWorld())
    {
        for (const auto& Other:State.Units)
            if (const auto* Body=UOGCanonicalCombatActorBindingComponent::FindActualWorldActor(
                    World,State.BattleId,Other.UnitEntityId))
            {
                TArray<UOGTurnContactActionComponent*> Contacts;
                Body->GetComponents<UOGTurnContactActionComponent>(Contacts);
                for (const auto* Contact:Contacts)
                    if (Contact && Contact->IsAwaitingAuthoredContact()) return false;
            }
        TArray<FOGNativeFieldInstance> Fields; Battle->GetNativeFields(Fields);
        if (!Fields.IsEmpty())
        {
            bool Changed=false;
            auto* Runtime=World->GetSubsystem<UOGNativeBattlefieldSubsystem>();
            if (!Runtime || !Runtime->HasPendingObservations(*Battle,Changed,Error) || Changed) return false;
        }
    }
    TArray<FOGWorldProjectileView> Deliveries; Battle->GetWorldProjectiles(Deliveries);
    if (Deliveries.ContainsByPredicate([&](const auto& P)
        { return P.SourceUnitId==Copy.ManifestationId || P.GetControllingOwner()==Copy.ManifestationId; })) return false;

    Out.ReasonKey=TEXT("Unavailable");
    const auto* Old=FOGNativeCombatMechanisms::Find(*Unit);
    const auto* Target=FOGNativeCombatMechanisms::Find(Copy.IdentityId,Rule.ToVersionId);
    if ((Old?Old->AuthorityId:NAME_None)!=(Target?Target->AuthorityId:NAME_None)) return false;
    if (!OGVersionBoundary::HasLinkedAuthority(*Store,Copy.OwningRulerId,State.BattleId,Core.LastNativeBattleReceipt,Tick,Error))
        return false;
    for (const auto& Cost:Terms->Costs)
    {
        const auto* Meter=Unit->BattleResources.FindByPredicate([&](const auto& Value){return Value.ResourceId==Cost.ResourceId;});
        if (!Meter || !Battle->ValidateNativeResource(*Unit,*Meter,Error) || Meter->Value<Cost.Amount)
        { Error=TEXT("This form needs more of its existing battle resource: ")+Cost.ResourceId.ToString(); return false; }
        auto& Row=Out.Costs.AddDefaulted_GetRef(); Row.ResourceId=Cost.ResourceId;
        Row.DisplayName=Meter->DisplayName.ToString(); Row.Amount=Cost.Amount; Row.Before=Meter->Value;
    }

    const auto* Definition=UOGCharacterGameplayDefinition::Find(Copy.IdentityId,Rule.ToVersionId,Error);
    if (!Definition || Definition->EncounterActionDelay<=0) return false;
    FOGCombatUnitState Preview; Preview.UnitEntityId=Copy.ManifestationId; Preview.IdentityId=Copy.IdentityId;
    Preview.SkillSet.CurrentForm=Rule.ToVersionId;
    if (!UOGCharacterGameplayDefinition::ResolveInstalledBaseStats(Copy.IdentityId,Rule.ToVersionId,Preview.Stats,Error) ||
        (!Out.Equipment.IsEmpty() && !FOGOwnedEquipmentService(*Store).ProjectCombatUnitImpl(Preview,Catalog,nullptr,Error,&Out)) ||
        !FOGCharacterDevelopmentService(*Store).ApplyEarnedStats(Copy.ManifestationId,Preview.Stats,Error,TOptional<int64>(Tick)) ||
        Preview.Stats.Speed<=0 || !Preview.Stats.MaxHp.HasValidExactEncoding() || Preview.Stats.MaxHp.GetSign()<=0) return false;
    Out.Battle=State.BattleId; Out.PriorReceipt=Core.LastNativeBattleReceipt;
    Out.Sequence=Battle->GetLog().GetNextSequence(); Out.AbilityRevision=Battle->GetNativeAbilityRevision();
    Out.CurrentHp=Unit->CurrentHp; Out.PreviousMaximum=Unit->Stats.MaxHp; Out.NextMaximum=Preview.Stats.MaxHp;
    Out.ReasonKey=NAME_None;
    return Matches(Core,Copy.ManifestationId,Out);
}

bool FOGPreparedVersionTransition::Matches(const UOGGameCoreSubsystem& Core,const FOGEntityId& Copy,
    const FOGVersionMechanicsReview& Review)
{
    const auto* Battle=Core.GetOwnedNativeEncounter();
    if (!IsInGameThread() || !Core.IsCoreReady() || !Battle || Core.bReleasingCanonicalRuntime ||
        Core.bNativeRecoveryAwaitingWorld || Core.PendingNativeRecoveryRetry.Ruler.IsValid() || !Core.bActiveNativeRecovery ||
        Core.IsNativeCombatHandoffPending() || Core.PendingAuthoredPhaseRequest.IsSet() || Core.bEvaluatingCanonicalCombatTransaction ||
        Battle->GetState().Status!=EOGTurnBattleStatus::Running || Battle->GetState().BattleId!=Review.Battle ||
        Core.LastNativeBattleReceipt!=Review.PriorReceipt || Battle->GetLog().GetNextSequence()!=Review.Sequence ||
        Battle->GetNativeAbilityRevision()!=Review.AbilityRevision) return false;
    const auto* Unit=Battle->FindUnit(Copy);
    return Unit && Unit->CurrentHp==Review.CurrentHp && Unit->Stats.MaxHp==Review.PreviousMaximum;
}

FOGPreparedVersionTransition::FOGPreparedVersionTransition(UOGGameCoreSubsystem& InCore)
    : Core(InCore),Origin(Core.GetWorldStore()),Original(Core.GetOwnedNativeEncounter()) {}

FOGPreparedVersionTransition::~FOGPreparedVersionTransition()
{
    if (bGuarded) Core.bSubmittingNativeAction=false;
}

bool FOGPreparedVersionTransition::Capture(const FOGCharacterManifestationRecord& Copy,
    const UOGCharacterVersionTransitionDefinition& Rule,const FOGVersionMechanicsReview& Reviewed,
    const FOGEquipmentCatalog& Catalog,int64 Tick,FString& Error)
{
    Seen=Reviewed; Owner=Copy.OwningRulerId; Subject=Copy.ManifestationId; WorldTick=Tick;
    auto* Registry=UOGDefinitionLibrary::Get();
    if (!Registry || !Origin || !Original || Original!=Core.GetOwnedNativeEncounter() || Origin!=Core.GetWorldStore() ||
        !Origin->TryGetActiveTransactionFrame(Frame) || Frame.Depth!=1 || !Matches(Core,Subject,Seen) ||
        Core.ActiveCombatRulerId!=Owner || Core.bSubmittingNativeAction ||
        Registry->Resolve(TEXT("character_version_transition"),Rule.DefinitionId)!=&Rule)
    { Error=TEXT("The continuing form no longer owns its original encounter and transaction."); return false; }
    DefinitionRevision=Registry->GetRevision();
    FOGCharacterKitBoundaryReadiness Boundary;
    if (!Core.MakeCharacterKitMutationBoundary()(Subject,Tick,Boundary,Error)) return false;
    if (!Boundary.bAvailable || Boundary.BattleId!=Seen.Battle || Boundary.CombatReceiptId!=Seen.PriorReceipt ||
        Core.bSubmittingNativeAction)
    { Error=Boundary.Reason.IsEmpty()?TEXT("The original encounter no longer owns this body."):Boundary.Reason; return false; }
    Core.bSubmittingNativeAction=true; bGuarded=true;
    if (!Intact(Error) || !CaptureBody(Error)) return false;
    Candidate=MakeUnique<FOGTurnBattle>(*Original);
    if (!Core.ReconcileOwnedActionBaseline(*Candidate,Error)) return false;
    Before=Candidate->GetState();
    const auto* Unit=Candidate->FindUnit(Subject);
    bool Found=false; FOGStoredCombatVitality Prior;
    if (!Unit || !FOGCombatVitalityService(*Origin).Read(Subject,Found,Prior,Error) || !Found ||
        Unit->IdentityId!=Rule.IdentityId || Unit->SkillSet.CurrentForm!=Rule.FromVersionId ||
        !OGVersionBoundary::IsOwnedLife(Prior,*Unit,Seen.Battle,Seen,Tick) ||
        Unit->CurrentHp!=Seen.CurrentHp || Unit->Stats.MaxHp!=Seen.PreviousMaximum ||
        !OGVersionBoundary::HasLinkedAuthority(*Origin,Owner,Seen.Battle,Seen.PriorReceipt,Tick,Error))
    { if (Error.IsEmpty()) Error=TEXT("The participant changed after reviewing this form."); return false; }
    // Do not use a form change to launder an obsolete development projection.
    FOGCombatUnitState Baseline; Baseline.UnitEntityId=Subject; Baseline.IdentityId=Rule.IdentityId;
    Baseline.SkillSet.CurrentForm=Rule.FromVersionId;
    if (!UOGCharacterGameplayDefinition::ResolveInstalledBaseStats(Rule.IdentityId,Rule.FromVersionId,Baseline.Stats,Error) ||
        (!Seen.Equipment.IsEmpty() && !FOGOwnedEquipmentService(*Origin).ProjectCombatUnit(Baseline,Catalog,Error)) ||
        !FOGCharacterDevelopmentService(*Origin).ProjectCombatUnit(Baseline,Error,TOptional<int64>(Tick)) ||
        !FOGCombatStats::StaticStruct()->CompareScriptStruct(&Baseline.Stats,&Unit->Stats,0))
    { if (Error.IsEmpty()) Error=TEXT("Refresh the participant's canonical statistics before changing form."); return false; }
    return Intact(Error);
}

bool FOGPreparedVersionTransition::Intact(FString& Error) const
{
    const auto* Registry=UOGDefinitionLibrary::Get(); FOGCanonicalTransactionFrame Current;
    if (!bGuarded || !Core.bSubmittingNativeAction || Core.GetWorldStore()!=Origin || Core.GetOwnedNativeEncounter()!=Original ||
        !Origin->TryGetActiveTransactionFrame(Current) || Current!=Frame || Core.GetCanonicalWorldTick()!=WorldTick ||
        Core.ActiveCombatRulerId!=Owner || !Matches(Core,Subject,Seen) || !Registry || Registry->GetRevision()!=DefinitionRevision)
    { Error=TEXT("The reviewed encounter, published definitions or progression transaction changed."); return false; }
    return true;
}
