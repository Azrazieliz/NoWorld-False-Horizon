#include "Progression/OGCharacterVersionTransitionDefinition.h"
#include "Characters/OGCharacterGameplayDefinition.h"
#include "Combat/OGCombatResourceDefinition.h"

UOGCharacterVersionTransitionDefinition::UOGCharacterVersionTransitionDefinition()
{ System=TEXT("character_version_transition"); }

bool UOGCharacterVersionTransitionDefinition::ValidateDefinition_Implementation(FString& Error) const
{
    if (!Super::ValidateDefinition_Implementation(Error)) return false;
    if (System!=TEXT("character_version_transition") || !IdentityId.IsValid() ||
        !FromVersionId.IsValid() || !ToVersionId.IsValid() || FromVersionId==ToVersionId ||
        !RequiredFormId.IsValid() || OriginalSourceReference.TrimStartAndEnd().IsEmpty())
    { Error=TEXT("A Version transition requires its exact Identity, distinct Versions, acquired form and source."); return false; }
    TSet<EOGCombatExecutionMode> Modes;
    for (const auto& Terms:SettledEncounterTerms)
    {
        if ((Terms.Mode!=EOGCombatExecutionMode::Turn && Terms.Mode!=EOGCombatExecutionMode::World) || Modes.Contains(Terms.Mode))
        { Error=TEXT("A Version needs one explicit settlement rule per supported encounter mode."); return false; }
        Modes.Add(Terms.Mode);
        TSet<FOGContentId> Charged;
        for (const auto& Cost:Terms.Costs)
        {
            if (!Cost.ResourceId.IsValid() || Cost.Amount<=0 || Charged.Contains(Cost.ResourceId))
            { Error=TEXT("A Version cost must spend a positive amount once per existing battle resource."); return false; }
            Charged.Add(Cost.ResourceId);
        }
    }
    TMap<FOGContentId,TSet<FOGContentId>> Moves;
    for (const auto& Move:EquipmentRelocations)
    {
        if (!Move.FromSlot.IsValid() || !Move.ToSlot.IsValid() || Move.FromSlot==Move.ToSlot ||
            !Move.ItemDefinition.IsValid() || Moves.FindOrAdd(Move.FromSlot).Contains(Move.ItemDefinition))
        { Error=TEXT("Each Version equipment move must name an exact item definition and one distinct destination."); return false; }
        Moves.FindOrAdd(Move.FromSlot).Add(Move.ItemDefinition);
    }
    return true;
}
void UOGCharacterVersionTransitionDefinition::CollectRequiredDefinitions(TArray<FOGDefinitionReference>& Out) const
{
    Super::CollectRequiredDefinitions(Out);
    for (const auto& Terms:SettledEncounterTerms)
        for (const auto& Cost:Terms.Costs)
            if (!Out.ContainsByPredicate([&](const auto& R){return R.System==TEXT("combat_resource") && R.Id==Cost.ResourceId;}))
            {
                FOGDefinitionReference Ref; Ref.System=TEXT("combat_resource"); Ref.Id=Cost.ResourceId; Out.Add(Ref);
            }
    for (const auto& Id:{FromVersionId,ToVersionId})
        if (!Out.ContainsByPredicate([&](const auto& R){return R.System==TEXT("character") && R.Id==Id;}))
        {
            FOGDefinitionReference Ref; Ref.System=TEXT("character"); Ref.Id=Id; Out.Add(Ref);
        }
}
bool UOGCharacterVersionTransitionDefinition::ValidateResolvedReferences(const FOGDefinitionResolver& Resolve,FString& Error) const
{
    if (!ValidateDefinition(Error)) return false;
    for (const auto& Terms:SettledEncounterTerms)
        for (const auto& Cost:Terms.Costs)
        {
            const auto* Resource=Cast<UOGCombatResourceDefinition>(Resolve(TEXT("combat_resource"),Cost.ResourceId));
            if (!Resource || Resource->Specification.ResourceId!=Cost.ResourceId ||
                !Resource->ValidateDefinition(Error) || Cost.Amount>Resource->Specification.Maximum)
            { Error=TEXT("The declared form cost requires its exact installed battle resource and capacity."); return false; }
        }
    for (const auto& Id:{FromVersionId,ToVersionId})
    {
        const auto* V=Cast<UOGCharacterGameplayDefinition>(Resolve(TEXT("character"),Id));
        if (!V || V->IdentityId!=IdentityId || V->DefinitionId!=Id)
        { Error=TEXT("Version transition references an unavailable or different Identity."); return false; }
    }
    return true;
}
