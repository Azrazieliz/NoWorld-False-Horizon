#include "World/OGEquipmentBehaviorDefinition.h"
#include "World/OGStrategicRuleExecution.h"
#include "Combat/OGNativeCombatAbility.h"
#include "Combat/OGNativeCombatPassive.h"
#include "Combat/OGCombatResourceDefinition.h"

namespace
{
bool GradesValid(const TArray<FOGObjectPracticeGrade>& Grades,FString& Error)
{
    int64 Last=-1; TSet<FOGContentId> Seen;
    for (const auto& Grade:Grades)
    {
        if (!Grade.GradeId.IsValid() || Grade.MinimumValue<0 || Grade.MinimumValue<=Last || Seen.Contains(Grade.GradeId))
        { Error=TEXT("Equipment grades need distinct authored stages and increasing exact thresholds."); return false; }
        Last=Grade.MinimumValue; Seen.Add(Grade.GradeId);
    }
    return true;
}
}
bool UOGEquipmentBehaviorDefinition::ValidateDefinition_Implementation(FString& Error) const
{
    if (!Super::ValidateDefinition_Implementation(Error)) return false;
    if (System!=TEXT("equipment_behavior") || !ObjectId.IsValid() || OriginalSourceReference.TrimStartAndEnd().IsEmpty() ||
        (Functions.IsEmpty() && PracticeRules.IsEmpty() && AttachmentRequirementsJson.IsEmpty() && ContinuingUseRequirementsJson.IsEmpty()))
    { Error=TEXT("Equipment behavior requires a sourced physical object and executable functions or practice."); return false; }
    TSet<FName> FunctionIds,RuleIds;
    if ((!AttachmentRequirementsJson.IsEmpty() && !FOGStrategicRuleExecution::ValidatePredicate(AttachmentRequirementsJson,Error)) ||
        (!ContinuingUseRequirementsJson.IsEmpty() && !FOGStrategicRuleExecution::ValidatePredicate(ContinuingUseRequirementsJson,Error))) return false;
    for (const auto& Function:Functions)
    {
        const FName Expected=Function.Role==EOGEquipmentSkillRole::Passive?FName(TEXT("passive")):FName(TEXT("ability"));
        if (Function.FunctionId.IsNone() || FunctionIds.Contains(Function.FunctionId) || !Function.Skill.Id.IsValid() ||
            Function.Skill.System!=Expected || Function.Skill.MinimumVersion<1 || Function.MinimumAffinity<0 ||
            Function.MinimumProficiency<0 ||
            ((!Function.RequiredProficiencyGradeId.IsEmpty() || Function.MinimumProficiency>0) && !Function.ProficiencyId.IsValid()))
        { Error=TEXT("Equipment function requires an exact compatible native skill and authored affinity/proficiency requirements."); return false; }
        FunctionIds.Add(Function.FunctionId);
        if (!FOGStrategicRuleExecution::ValidatePredicate(Function.RequirementsJson,Error)) return false;
        TSet<FOGContentId> Resources;
        for (const auto& Resource:Function.Resources)
        {
            if (Resource.System!=TEXT("combat_resource") || !Resource.Id.IsValid() || Resource.MinimumVersion<1 || Resources.Contains(Resource.Id))
            { Error=TEXT("Equipment resources must name distinct installed combat resource definitions."); return false; }
            Resources.Add(Resource.Id);
        }
    }
    for (const auto& Rule:PracticeRules)
    {
        if (Rule.RuleId.IsNone() || RuleIds.Contains(Rule.RuleId) || Rule.SourceEventTypes.IsEmpty() ||
            (Rule.SourceSkillIds.IsEmpty() && !Rule.bAnyCompletedSkill) || Rule.AffinityGain<0 || Rule.ProficiencyGain<0 ||
            (Rule.AffinityGain==0 && Rule.ProficiencyGain==0) || (Rule.ProficiencyGain>0 && !Rule.ProficiencyId.IsValid()))
        { Error=TEXT("Equipment practice needs an authored completed-action trigger and nonnegative exact progression."); return false; }
        RuleIds.Add(Rule.RuleId);
        for (FName Type:Rule.SourceEventTypes)
            if (Type!=TEXT("combat.turn_action_resolved") && Type!=TEXT("combat.world_impact_resolved") &&
                Type!=TEXT("combat.world_projectile_contact"))
            { Error=TEXT("Combat equipment practice requires an actual resolved Turn action, World impact or explicitly authored independent-projectile contact."); return false; }
        if (!GradesValid(Rule.AffinityMilestones,Error) || !GradesValid(Rule.ProficiencyGrades,Error) ||
            !FOGStrategicRuleExecution::ValidatePredicate(Rule.RequirementsJson,Error)) return false;
    }
    return true;
}
void UOGEquipmentBehaviorDefinition::CollectRequiredDefinitions(TArray<FOGDefinitionReference>& Out) const
{
    Super::CollectRequiredDefinitions(Out);
    for (const auto& Function:Functions) { Out.Add(Function.Skill); Out.Append(Function.Resources); }
}
bool UOGEquipmentBehaviorDefinition::ValidateResolvedReferences(const FOGDefinitionResolver& Resolve,FString& Error) const
{
    for (const auto& Function:Functions)
    {
        auto* Skill=Resolve(Function.Skill.System,Function.Skill.Id);
        if (Function.Role==EOGEquipmentSkillRole::Passive ? !Cast<UOGNativeCombatPassive>(Skill) : !Cast<UOGNativeCombatAbility>(Skill))
        { Error=TEXT("Equipment function is missing its native executable skill."); return false; }
        for (const auto& Resource:Function.Resources)
            if (!Cast<UOGCombatResourceDefinition>(Resolve(Resource.System,Resource.Id)))
            { Error=TEXT("Equipment function is missing its native resource."); return false; }
    }
    return true;
}
