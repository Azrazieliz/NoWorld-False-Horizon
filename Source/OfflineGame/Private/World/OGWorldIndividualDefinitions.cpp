#include "World/OGWorldIndividualDefinitions.h"
#include "World/OGHeroicPatternDefinition.h"
#include "World/OGExistentialContinuity.h"
#include "OGSovereigntyJson.h"

namespace
{
bool Object(const FString& Json,FString& Error)
{
    TSharedPtr<FJsonObject> Value;
    return UOGDefinitionLibrary::ValidateUnambiguousJson(Json,Error) && OGSovereigntyJson::Read(Json,Value,Error);
}
bool Sources(const TArray<FName>& Types,FString& Error)
{
    if (Types.IsEmpty()) { Error=TEXT("Individual rules require exact canonical source event types."); return false; }
    TSet<FName> Seen;
    for (FName Type:Types)
    {
        if (Type.IsNone() || Type.ToString().Contains(TEXT("*")) || Seen.Contains(Type))
        { Error=TEXT("Individual source events must be distinct exact receipt types."); return false; }
        Seen.Add(Type);
    }
    return true;
}
bool Binding(const FString& Value)
{ return Value==TEXT("source_primary") || Value==TEXT("subject") || (Value.StartsWith(TEXT("payload.")) && Value.Len()>8); }
void Add(TArray<FOGDefinitionReference>& Out,FName System,const FOGContentId& Id)
{ if (Id.IsValid()) { FOGDefinitionReference Ref; Ref.System=System; Ref.Id=Id; Out.Add(Ref); } }
bool ValidateEffects(const TArray<FOGWorldStrategicEventEffect>& Values,FString& Error)
{
    for (const auto& Effect:Values)
        if (Effect.Kind.IsNone() || !Object(Effect.PayloadJson,Error))
        { if (Error.IsEmpty()) Error=TEXT("Individual consequences require an actual canonical executor and operands."); return false; }
    return true;
}
bool ValidateCosts(const TArray<FOGProjectResourceCost>& Values,FString& Error)
{
    TMap<FOGContentId,int64> Totals;
    for (const auto& Cost:Values)
    {
        if (!Cost.ResourceId.IsValid() || Cost.Amount<0 || Totals.FindRef(Cost.ResourceId)>MAX_int64-Cost.Amount)
        { Error=TEXT("Individual consequences require exact authored resource costs."); return false; }
        Totals.FindOrAdd(Cost.ResourceId)+=Cost.Amount;
    }
    return true;
}
}

bool UOGWorldIndividualOriginDefinition::ValidateDefinition_Implementation(FString& Error) const
{
    if (!Super::ValidateDefinition_Implementation(Error)) return false;
    if (System!=SystemId() || OriginalSourceReference.TrimStartAndEnd().IsEmpty() ||
        !Sources(AcceptedSourceEventTypes,Error) || !FOGStrategicRuleExecution::ValidatePredicate(EligibilityJson,Error) || !Object(InitialStateJson,Error)) return false;
    if (!SystemBindingId.IsValid() && CompositionSlot.IsNone())
    { Error=TEXT("Generated individuals require an installed shared physical/mechanical composition."); return false; }
    TSet<FName> Names;
    for (const auto& Slot:Slots)
    {
        if (Slot.Slot.IsNone() || Names.Contains(Slot.Slot) || Slot.Choices.IsEmpty())
        { Error=TEXT("Individual assembly slots require distinct identities and authored choices."); return false; }
        Names.Add(Slot.Slot); TSet<FOGContentId> Choices;
        for (const auto& Choice:Slot.Choices)
        {
            if (!Choice.ChoiceId.IsValid() || Choice.Weight<=0 || Choices.Contains(Choice.ChoiceId) ||
                (Slot.Slot==CompositionSlot && !Choice.SystemBindingId.IsValid()))
            { Error=TEXT("Individual assembly choices require positive authored weights and exact composition identities."); return false; }
            Choices.Add(Choice.ChoiceId);
            if (!FOGStrategicRuleExecution::ValidatePredicate(Choice.EligibilityJson,Error) || !Object(Choice.PropertiesJson,Error)) return false;
            TSet<FName> BoundSlots;
            for (const auto& Binding:Choice.ComponentBindings)
            {
                if (Binding.BindingSlot.IsNone() || BoundSlots.Contains(Binding.BindingSlot) || Binding.Definition.System.IsNone() ||
                    !Binding.Definition.Id.IsValid() || Binding.Definition.MinimumVersion<1)
                { Error=TEXT("Generated mechanical components require distinct existing native binding slots."); return false; }
                BoundSlots.Add(Binding.BindingSlot);
            }
        }
    }
    if (!CompositionSlot.IsNone() && !Names.Contains(CompositionSlot))
    { Error=TEXT("The designated individual composition slot does not exist."); return false; }
    return true;
}
void UOGWorldIndividualOriginDefinition::CollectRequiredDefinitions(TArray<FOGDefinitionReference>& Out) const
{
    Super::CollectRequiredDefinitions(Out); Add(Out,TEXT("binding"),SystemBindingId);
    for (const auto& Slot:Slots) for (const auto& Choice:Slot.Choices)
    {
        Out.Append(Choice.Components); Add(Out,TEXT("binding"),Choice.SystemBindingId);
        for (const auto& Binding:Choice.ComponentBindings) Out.Add(Binding.Definition);
    }
}

bool UOGIndividualLifecycleRuleDefinition::ValidateDefinition_Implementation(FString& Error) const
{
    if (!Super::ValidateDefinition_Implementation(Error)) return false;
    if (System!=SystemId() || OriginalSourceReference.TrimStartAndEnd().IsEmpty() || SubjectKinds.IsEmpty() || !Binding(ActorBinding) ||
        !Sources(AcceptedSourceEventTypes,Error) || !FOGStrategicRuleExecution::ValidatePredicate(EligibilityJson,Error) ||
        !Object(ConditionChangesJson,Error) || !Object(BiographyFactJson,Error) || !Object(PresentationPackageStateJson,Error) ||
        !ValidateEffects(Effects,Error) || !ValidateCosts(Costs,Error)) return false;
    for (FName Kind:SubjectKinds) if (Kind!=TEXT("npc") && Kind!=TEXT("character_manifestation") && Kind!=TEXT("ruler"))
    { Error=TEXT("Individual lifecycle rules must target canonical characters, NPCs or Rulers."); return false; }
    const bool Exceptional=Transition==EOGIndividualLifeTransition::ExistentialDestroy || Transition==EOGIndividualLifeTransition::Regress ||
        Transition==EOGIndividualLifeTransition::Reincarnate || Transition==EOGIndividualLifeTransition::Terminate;
    if (static_cast<uint8>(Transition)>static_cast<uint8>(EOGIndividualLifeTransition::Terminate) ||
        (Exceptional && !ContinuityLaw.Id.IsValid()) || (!ContinuityLaw.Id.IsEmpty() &&
        (!ContinuityLaw.Id.IsValid() || ContinuityLaw.System!=UOGExistentialContinuityDefinition::SystemId() || ContinuityLaw.MinimumVersion<1)))
    { Error=TEXT("Exceptional life transitions require their installed existential continuity law."); return false; }
    if (!ContinuityRouteId.IsEmpty() && !ContinuityRouteId.IsValid())
    { Error=TEXT("A continuation route needs an exact authored identity."); return false; }
    if (!ContinuityMechanismBinding.IsEmpty() || !ContinuityCompanionBindings.IsEmpty())
    {
        const auto Causal=[](const FString& Path)
        {
            if (!Binding(Path)) return false;
            if (!Path.StartsWith(TEXT("payload."),ESearchCase::CaseSensitive)) return Path==TEXT("subject") || Path==TEXT("source_primary");
            TArray<FString> Parts; Path.Mid(8).ParseIntoArray(Parts,TEXT("."),false);
            return !Parts.IsEmpty() && !Parts.ContainsByPredicate([](const auto& Part)
                {return Part.IsEmpty() || Part!=Part.TrimStartAndEnd();});
        };
        const bool Recovery=Transition==EOGIndividualLifeTransition::Recover || Transition==EOGIndividualLifeTransition::Resurrect ||
            Transition==EOGIndividualLifeTransition::Regress || Transition==EOGIndividualLifeTransition::Reincarnate;
        if (!Recovery || !ContinuityRouteId.IsValid() ||
            (!ContinuityMechanismBinding.IsEmpty() && !Causal(ContinuityMechanismBinding)))
        { Error=TEXT("A directed continuation requires an actual recovery route and causal entity binding."); return false; }
        for (const auto& Entry:ContinuityCompanionBindings)
        {
            const auto Alias=Entry.Key.ToString();
            if (!Alias.StartsWith(TEXT("continuity_"),ESearchCase::CaseSensitive) ||
                Alias.Len()<=11 || Alias!=Alias.TrimStartAndEnd() || !Causal(Entry.Value))
            { Error=TEXT("A directed companion requires an exact continuity role and source participant."); return false; }
        }
    }
    if ((Transition==EOGIndividualLifeTransition::Regress || Transition==EOGIndividualLifeTransition::Reincarnate) &&
        (!ContinuityRouteId.IsValid() || Effects.IsEmpty()))
    { Error=TEXT("A new incarnation requires its exact surviving route and executable inheritance/reconstitution effects."); return false; }
    if (Transition==EOGIndividualLifeTransition::Promote && !SimulationTierId.IsValid())
    { Error=TEXT("Named promotion requires an authored persistent simulation tier."); return false; }
    if (Transition==EOGIndividualLifeTransition::Heroify && (!HeroicIdentityId.IsValid() || !HeroicPatternId.IsValid() || HeroicAccessState.IsNone()))
    { Error=TEXT("Heroification requires its actual authored Identity Pattern and access state."); return false; }
    if (FollowupDelayLocalTicks<0 || RetryDelayLocalTicks<0 || (FollowupRuleId.IsValid() && FollowupDelayLocalTicks<=0) ||
        RequestedIrreversibleLossBps<0 || RequestedIrreversibleLossBps>10000 || MaximumOfflineLossBps<0 || MaximumOfflineLossBps>10000)
    { Error=TEXT("Individual recovery requires authored local deadlines and canonical consequence policy."); return false; }
    return FOGStrategicRuleExecution::ValidatePredicate(CausallyLockedPredicateJson,Error);
}
void UOGIndividualLifecycleRuleDefinition::CollectRequiredDefinitions(TArray<FOGDefinitionReference>& Out) const
{
    Super::CollectRequiredDefinitions(Out); Out.Append(PromotionDefinitions);
    if (ContinuityLaw.Id.IsValid()) Out.Add(ContinuityLaw);
    Add(Out,TEXT("binding"),SystemBindingId); Add(Out,SystemId(),FollowupRuleId);
    if (Transition==EOGIndividualLifeTransition::Heroify)
    { Add(Out,TEXT("character_identity"),HeroicIdentityId); Add(Out,UOGHeroicPatternDefinition::SystemId(),HeroicPatternId); }
}

bool UOGIndividualRelationshipRuleDefinition::ValidateDefinition_Implementation(FString& Error) const
{
    if (!Super::ValidateDefinition_Implementation(Error)) return false;
    if (System!=SystemId() || OriginalSourceReference.TrimStartAndEnd().IsEmpty() || !RelationshipTypeId.IsValid() ||
        !Binding(FirstParticipantBinding) || !Binding(SecondParticipantBinding) ||
        !Sources(AcceptedSourceEventTypes,Error) || !FOGStrategicRuleExecution::ValidatePredicate(EligibilityJson,Error) ||
        !ValidateEffects(Effects,Error) || !ValidateCosts(Costs,Error)) return false;
    if (RequestedIrreversibleLossBps<0 || RequestedIrreversibleLossBps>10000 || MaximumOfflineLossBps<0 || MaximumOfflineLossBps>10000)
    { Error=TEXT("Relationship consequences require an authored canonical loss policy."); return false; }
    if (!FOGStrategicRuleExecution::ValidatePredicate(CausallyLockedPredicateJson,Error)) return false;
    TSet<FOGContentId> Seen;
    for (const auto& Fact:Facts)
    {
        if (!Fact.FactId.IsValid() || Fact.State.IsNone() || Seen.Contains(Fact.FactId) || !Object(Fact.PropertiesJson,Error))
        { if (Error.IsEmpty()) Error=TEXT("Relationships require distinct authored facts with causal states, never aggregate scores."); return false; }
        Seen.Add(Fact.FactId);
    }
    return true;
}
void UOGIndividualRelationshipRuleDefinition::CollectRequiredDefinitions(TArray<FOGDefinitionReference>& Out) const
{ Super::CollectRequiredDefinitions(Out); Out.Append(MechanicalDefinitions); }
