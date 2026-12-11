#include "World/OGEquipmentDevelopmentDefinition.h"
#include "World/OGEquipmentBehaviorDefinition.h"
#include "World/OGStrategicRuleExecution.h"
#include "Objects/OGObjectActionDefinition.h"

bool UOGEquipmentDevelopmentDefinition::ValidateDefinition_Implementation(FString& Error) const
{
    if (!Super::ValidateDefinition_Implementation(Error)) return false;
    if (System!=SystemId() || OriginalSourceReference.TrimStartAndEnd().IsEmpty() || !ObjectId.IsValid() ||
        (!ResultObjectId.IsEmpty() && (!ResultObjectId.IsValid() || ResultObjectId==ObjectId)) ||
        (!RequiredStageId.IsEmpty() && !RequiredStageId.IsValid()) || !ResultStageId.IsValid() ||
        static_cast<uint8>(Kind)>static_cast<uint8>(EOGEquipmentDevelopmentKind::Recognition) ||
        static_cast<uint8>(SourceWitness)>static_cast<uint8>(EOGEquipmentDevelopmentWitness::Owner) ||
        static_cast<uint8>(AffinityWith)>static_cast<uint8>(EOGEquipmentDevelopmentWitness::Owner) ||
        MinimumAffinity<0 || (!RequiredAffinityMilestoneId.IsEmpty() && !RequiredAffinityMilestoneId.IsValid()) ||
        ((MinimumAffinity>0 || !RequiredAffinityMilestoneId.IsEmpty()) && AffinityWith==EOGEquipmentDevelopmentWitness::Item) ||
        (ResultObjectId.IsEmpty() && RequiredStageId==ResultStageId && AddBehaviors.IsEmpty() && RemoveBehaviors.IsEmpty() && BestowedName.IsEmpty()))
    { Error=TEXT("Equipment evolution needs a sourced physical identity and an actual authored stage, function or recognition change."); return false; }
    if (!FOGStrategicRuleExecution::ValidatePredicate(RequirementsJson,Error)) return false;
    TSet<int32> Inputs;
    for (const auto& Input:Constituents)
    {
        if (Input.RecipeInputIndex<0 || Inputs.Contains(Input.RecipeInputIndex) || Input.RelationKind.IsNone() ||
            !FOGStrategicRuleExecution::ValidatePredicate(Input.RequirementsJson,Error))
        { if (Error.IsEmpty()) Error=TEXT("Item development constituents require distinct actual recipe rows and explicit lineage relations."); return false; }
        Inputs.Add(Input.RecipeInputIndex);
    }
    if ((Kind==EOGEquipmentDevelopmentKind::Absorption || Kind==EOGEquipmentDevelopmentKind::Fusion) && Constituents.IsEmpty())
    { Error=TEXT("Absorption and fusion require actual participating recipe inputs."); return false; }
    if (Kind==EOGEquipmentDevelopmentKind::Imprinting && RequiredSkills.IsEmpty())
    { Error=TEXT("Skill imprinting requires the performer's actual learned technique."); return false; }
    TSet<FOGContentId> Skills,Added,Removed;
    for (const auto& Skill:RequiredSkills)
    {
        if (!Skill.SkillId.IsValid() || Skill.LearnedState.IsNone() || Skills.Contains(Skill.SkillId))
        { Error=TEXT("An imprinted technique needs its exact learned identity and state."); return false; }
        Skills.Add(Skill.SkillId);
    }
    for (const auto& Behavior:AddBehaviors)
    {
        if (Behavior.System!=TEXT("equipment_behavior") || !Behavior.Id.IsValid() || Behavior.MinimumVersion<1 || Added.Contains(Behavior.Id))
        { Error=TEXT("Earned item functions must name distinct installed equipment behavior profiles."); return false; }
        Added.Add(Behavior.Id);
    }
    for (const auto& Behavior:RemoveBehaviors)
    {
        if (!Behavior.IsValid() || Removed.Contains(Behavior) || Added.Contains(Behavior))
        { Error=TEXT("Evolution must explicitly identify distinct prior functions it replaces or suppresses."); return false; }
        Removed.Add(Behavior);
    }
    TSet<FName> Sources;
    for (const auto& Source:AcceptedSourceEventTypes)
    {
        if (Source.IsNone() || Sources.Contains(Source))
        { Error=TEXT("Equipment evolution source receipts need distinct canonical event types."); return false; }
        Sources.Add(Source);
    }
    return true;
}
void UOGEquipmentDevelopmentDefinition::CollectRequiredDefinitions(TArray<FOGDefinitionReference>& Out) const
{
    Super::CollectRequiredDefinitions(Out);
    FOGDefinitionReference Object; Object.System=TEXT("object"); Object.Id=ObjectId; Out.Add(Object);
    if (ResultObjectId.IsValid()) { Object.Id=ResultObjectId; Out.Add(Object); }
    Out.Append(AddBehaviors);
    for (const auto& Id:RemoveBehaviors)
    { FOGDefinitionReference Ref; Ref.System=TEXT("equipment_behavior"); Ref.Id=Id; Out.Add(Ref); }
}
bool UOGEquipmentDevelopmentDefinition::ValidateResolvedReferences(const FOGDefinitionResolver& Resolve,FString& Error) const
{
    if (!Cast<UOGObjectDefinition>(Resolve(TEXT("object"),ObjectId)) ||
        !Cast<UOGObjectDefinition>(Resolve(TEXT("object"),ResultModel())))
    { Error=TEXT("Item evolution requires both actual installed physical object models."); return false; }
    for (const auto& Ref:AddBehaviors)
    {
        const auto* Behavior=Cast<UOGEquipmentBehaviorDefinition>(Resolve(TEXT("equipment_behavior"),Ref.Id));
        if (!Behavior || Behavior->ObjectId!=ResultModel() || !Behavior->bRequiresDevelopmentGrant)
        { Error=TEXT("An earned function must be an individually activated behavior for the exact resulting object model."); return false; }
    }
    for (const auto& Id:RemoveBehaviors)
    {
        const auto* Behavior=Cast<UOGEquipmentBehaviorDefinition>(Resolve(TEXT("equipment_behavior"),Id));
        if (!Behavior || Behavior->ObjectId!=ObjectId || !Behavior->bRequiresDevelopmentGrant)
        { Error=TEXT("A removed function must belong to the actual prior object model and require its earned activation."); return false; }
    }
    return true;
}
