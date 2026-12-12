#include "World/OGSovereigntyDefinitions.h"
#include "World/OGStrategicRuleExecution.h"
#include "OGSovereigntyJson.h"

namespace
{
bool JsonObject(const FString& Json,FString& Error)
{
    TSharedPtr<FJsonObject> Object;
    return UOGDefinitionLibrary::ValidateUnambiguousJson(Json,Error) && OGSovereigntyJson::Read(Json,Object,Error);
}
bool Concepts(const TArray<FOGDomainConceptChange>& Changes,FString& Error)
{
    TSet<FOGContentId> Seen;
    for (const auto& Change:Changes)
    {
        if (!Change.ConceptId.IsValid() || Seen.Contains(Change.ConceptId) || Change.Grade<0 ||
            (Change.State!=TEXT("active") && Change.State!=TEXT("suppressed") &&
             Change.State!=TEXT("corrupted") && Change.State!=TEXT("lost")))
        { Error=TEXT("Domain Concepts require distinct identities, grades and explicit lifecycle states."); return false; }
        Seen.Add(Change.ConceptId);
        if (!JsonObject(Change.PropertiesJson,Error)) return false;
        for (const auto& Ability:Change.Abilities)
            if (Ability.System.IsNone() || !Ability.Id.IsValid() || Ability.MinimumVersion<=0)
            { Error=TEXT("A Concept ability requires an installed mechanical definition reference."); return false; }
    }
    return true;
}
bool ValidateCosts(const TArray<FOGProjectResourceCost>& Values,FString& Error)
{
    TSet<FOGContentId> Seen;
    for (const auto& Cost:Values)
    {
        if (!Cost.ResourceId.IsValid() || Cost.Amount<=0 || Seen.Contains(Cost.ResourceId))
        { Error=TEXT("Authored Domain costs require distinct resources and positive amounts."); return false; }
        Seen.Add(Cost.ResourceId);
    }
    return true;
}
}

bool UOGSovereigntyRuleDefinition::ValidateDefinition_Implementation(FString& Error) const
{
    if (!Super::ValidateDefinition_Implementation(Error)) return false;
    if (System!=SystemId() || OriginalSourceReference.TrimStartAndEnd().IsEmpty())
    { Error=TEXT("Sovereignty recognition requires its authored source."); return false; }
    return FOGStrategicRuleExecution::ValidatePredicate(ApplicabilityJson,Error) &&
        FOGStrategicRuleExecution::ValidatePredicate(PersonalEligibilityJson,Error) &&
        FOGStrategicRuleExecution::ValidatePredicate(SovereigntyEligibilityJson,Error);
}

bool UOGTerritorialGeographyDefinition::ValidateDefinition_Implementation(FString& Error) const
{
    if (!Super::ValidateDefinition_Implementation(Error)) return false;
    if (System!=SystemId() || OriginalSourceReference.TrimStartAndEnd().IsEmpty() || !JsonObject(GeometryJson,Error))
    { if (Error.IsEmpty()) Error=TEXT("Territorial geography requires authored provenance and geometry."); return false; }
    TSet<FOGEntityId> LocationsSeen,TerritoriesSeen;
    for (const auto& Entry:Locations)
    {
        if (!Entry.Location.LocationId.IsValid() || LocationsSeen.Contains(Entry.Location.LocationId) ||
            Entry.Location.Kind.IsNone() || !Entry.RealityId.IsValid() || !Entry.TimeDomainId.IsValid())
        { Error=TEXT("Authored Locations require unique physical identities and explicit Reality/time ownership."); return false; }
        LocationsSeen.Add(Entry.Location.LocationId);
    }
    for (const auto& Territory:Territories)
    {
        if (!Territory.TerritoryId.IsValid() || TerritoriesSeen.Contains(Territory.TerritoryId) ||
            !Territory.RootLocationId.IsValid() || Territory.Population<0 || Territory.RulerId.IsValid())
        { Error=TEXT("Geographical admission creates neutral Territories; control requires an actual resolved outcome."); return false; }
        TerritoriesSeen.Add(Territory.TerritoryId);
    }
    for (const auto& Membership:Memberships)
        if (!Membership.LocationId.IsValid() || !Membership.TerritoryId.IsValid() ||
            Membership.CoverageBps<0 || Membership.CoverageBps>10000 || Membership.RelationKind.IsNone())
        { Error=TEXT("Territorial memberships require exact coverage and a defined spatial relation."); return false; }
    return true;
}

bool UOGDomainProfileDefinition::ValidateDefinition_Implementation(FString& Error) const
{
    if (!Super::ValidateDefinition_Implementation(Error)) return false;
    if (System!=SystemId() || OriginalSourceReference.TrimStartAndEnd().IsEmpty() ||
        InitialMaximumDurability.GetSign()<=0 || !InitialMaximumDurability.HasValidExactEncoding() ||
        ReservePerInterval<0 || ReserveIntervalLocalTicks<0 ||
        (ReservePerInterval>0 && (!ReserveResourceId.IsValid() || ReserveIntervalLocalTicks<=0)))
    { Error=TEXT("Domain profiles require sourced genesis, positive durability and authored Reserve intervals."); return false; }
    if (!FOGStrategicRuleExecution::ValidatePredicate(GenesisEligibilityJson,Error) || !Concepts(InnateConcepts,Error)) return false;
    if (ReservePerInterval>0 && !FOGStrategicRuleExecution::ValidatePredicate(ReserveEligibilityJson,Error)) return false;
    if (HeartRuinEvaluationIntervalLocalTicks<0 || (!HeartRuinEligibilityJson.IsEmpty() &&
        (HeartRuinEvaluationIntervalLocalTicks<=0 || !bHasOfflineConsequencePolicy)))
    { Error=TEXT("Automatic lost-heart ruin requires its authored local recurrence and offline consequence policy."); return false; }
    if (!HeartRuinEligibilityJson.IsEmpty() && !FOGStrategicRuleExecution::ValidatePredicate(HeartRuinEligibilityJson,Error)) return false;
    if (!AuthorityAvailabilityJson.IsEmpty() && !FOGStrategicRuleExecution::ValidatePredicate(AuthorityAvailabilityJson,Error)) return false;
    if (RequestedIrreversibleLossBps<0 || RequestedIrreversibleLossBps>10000 || MaximumOfflineLossBps<0 || MaximumOfflineLossBps>10000 ||
        !FOGStrategicRuleExecution::ValidatePredicate(CausallyLockedPredicateJson,Error)) return false;
    TSet<FOGContentId> Ids;
    bool HasPowers=false;
    for (const auto& Concept:InnateConcepts) HasPowers|=!Concept.Abilities.IsEmpty();
    for (const auto& Op:Operations)
    {
        HasPowers|=!Op.Powers.IsEmpty();
        HasPowers|=Op.ConceptSynthesis.Id.IsValid();
        for (const auto& Concept:Op.Concepts) HasPowers|=!Concept.Abilities.IsEmpty();
        if (!Op.OperationId.IsValid() || Ids.Contains(Op.OperationId) || Op.ReserveCost<0 ||
            Op.LocalCooldownTicks<0 || (Op.bAutonomous && Op.LocalCooldownTicks<=0) ||
            (Op.bAutonomous && !bHasOfflineConsequencePolicy) ||
            (Op.ReserveCost>0 && !ReserveResourceId.IsValid()) || Op.OverdrawDamage.GetSign()<0 ||
            Op.NewMaximumDurability.GetSign()<0)
        { Error=TEXT("Domain operations require distinct IDs, authored costs and autonomous recurrence intervals."); return false; }
        Ids.Add(Op.OperationId);
        if (!FOGStrategicRuleExecution::ValidatePredicate(Op.EligibilityJson,Error) || !ValidateCosts(Op.ActorCosts,Error) ||
            !Concepts(Op.Concepts,Error) || !JsonObject(Op.StateChangesJson,Error) || !JsonObject(Op.OverdrawStateJson,Error)) return false;
        if (!Op.AutonomousTargetEntityKind.IsNone() &&
            !FOGStrategicRuleExecution::ValidatePredicate(Op.AutonomousTargetEligibilityJson,Error)) return false;
        if ((!Op.ConceptSynthesis.Id.IsEmpty() || !Op.ConceptSynthesis.System.IsNone()) && (Op.ConceptSynthesis.System!=TEXT("domain_concept_synthesis") ||
            !Op.ConceptSynthesis.Id.IsValid() || Op.ConceptSynthesis.MinimumVersion<=0 ||
            Op.Kind!=EOGDomainOperationKind::TransformConcept || Op.bAutonomous || !Op.Concepts.IsEmpty()))
        { Error=TEXT("A constructed Concept requires its exact source constructor, explicit selected inputs and a dedicated TransformConcept operation."); return false; }
        if (Op.bAutonomous && Op.Kind==EOGDomainOperationKind::Reconstitute && Op.AutonomousTargetEntityKind.IsNone())
        { Error=TEXT("Autonomous reconstitution must select its actual exceptional Project."); return false; }
        for (const auto& Power:Op.Powers)
            if (Power.System.IsNone() || !Power.Id.IsValid() || Power.MinimumVersion<=0)
            { Error=TEXT("Domain powers require actual shared mechanical definitions."); return false; }
    }
    if (HasPowers && AuthorityAvailabilityJson.IsEmpty())
    { Error=TEXT("A Domain with powers must author its actual local and remote Authority availability rule."); return false; }
    return true;
}

bool UOGTerritorialAcquisitionDefinition::ValidateDefinition_Implementation(FString& Error) const
{
    if (!Super::ValidateDefinition_Implementation(Error)) return false;
    if (System!=SystemId() || OriginalSourceReference.TrimStartAndEnd().IsEmpty() || Mechanism.IsNone() ||
        EstablishedControlStrengthBps<=0 || EstablishedControlStrengthBps>10000)
    { Error=TEXT("Territorial acquisition requires a sourced causal mechanism and authored effective control."); return false; }
    if (!FOGStrategicRuleExecution::ValidatePredicate(EligibilityJson,Error) || !ValidateCosts(Costs,Error)) return false;
    TSharedPtr<FJsonObject> Predicate;
    if (!OGSovereigntyJson::Read(EligibilityJson,Predicate,Error)) return false;
    if (Predicate->HasField(TEXT("constant")))
    { Error=TEXT("A territorial acquisition must evaluate actual canonical conditions, not unconditional ownership."); return false; }
    return true;
}

void UOGDomainProfileDefinition::CollectRequiredDefinitions(TArray<FOGDefinitionReference>& Out) const
{
    Super::CollectRequiredDefinitions(Out);
    for (const auto& Concept:InnateConcepts) Out.Append(Concept.Abilities);
    for (const auto& Op:Operations)
    { Out.Append(Op.Powers); if (Op.ConceptSynthesis.Id.IsValid()) Out.Add(Op.ConceptSynthesis);
        for (const auto& Concept:Op.Concepts) Out.Append(Concept.Abilities); }
}

bool UOGDomainFusionRuleDefinition::ValidateDefinition_Implementation(FString& Error) const
{
    if (!Super::ValidateDefinition_Implementation(Error)) return false;
    if (System!=SystemId() || OriginalSourceReference.TrimStartAndEnd().IsEmpty() || OutcomeKind.IsNone())
    { Error=TEXT("Core synthesis requires authored provenance and an explicit outcome."); return false; }
    for (const auto& Id:RequiredAbsorberConcepts) if (!Id.IsValid()) { Error=TEXT("Invalid absorber Concept."); return false; }
    for (const auto& Id:RequiredAbsorbedConcepts) if (!Id.IsValid()) { Error=TEXT("Invalid absorbed Concept."); return false; }
    return FOGStrategicRuleExecution::ValidatePredicate(EligibilityJson,Error) &&
        Concepts(ResultConcepts,Error) && ValidateCosts(Costs,Error) && JsonObject(InstabilityStateJson,Error);
}

void UOGDomainFusionRuleDefinition::CollectRequiredDefinitions(TArray<FOGDefinitionReference>& Out) const
{
    Super::CollectRequiredDefinitions(Out);
    for (const auto& Concept:ResultConcepts) Out.Append(Concept.Abilities);
}
