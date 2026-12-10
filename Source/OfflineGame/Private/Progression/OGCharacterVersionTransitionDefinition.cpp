#include "Progression/OGCharacterVersionTransitionDefinition.h"
#include "Characters/OGCharacterGameplayDefinition.h"

UOGCharacterVersionTransitionDefinition::UOGCharacterVersionTransitionDefinition()
{ System=TEXT("character_version_transition"); }

bool UOGCharacterVersionTransitionDefinition::ValidateDefinition_Implementation(FString& Error) const
{
    if (!Super::ValidateDefinition_Implementation(Error)) return false;
    if (System!=TEXT("character_version_transition") || !IdentityId.IsValid() ||
        !FromVersionId.IsValid() || !ToVersionId.IsValid() || FromVersionId==ToVersionId ||
        !RequiredFormId.IsValid() || OriginalSourceReference.TrimStartAndEnd().IsEmpty())
    { Error=TEXT("A Version transition requires its exact Identity, distinct Versions, acquired form and source."); return false; }
    return true;
}
void UOGCharacterVersionTransitionDefinition::CollectRequiredDefinitions(TArray<FOGDefinitionReference>& Out) const
{
    Super::CollectRequiredDefinitions(Out);
    for (const auto& Id:{FromVersionId,ToVersionId})
        if (!Out.ContainsByPredicate([&](const auto& R){return R.System==TEXT("character") && R.Id==Id;}))
        {
            FOGDefinitionReference Ref; Ref.System=TEXT("character"); Ref.Id=Id; Out.Add(Ref);
        }
}
bool UOGCharacterVersionTransitionDefinition::ValidateResolvedReferences(const FOGDefinitionResolver& Resolve,FString& Error) const
{
    if (!ValidateDefinition(Error)) return false;
    for (const auto& Id:{FromVersionId,ToVersionId})
    {
        const auto* V=Cast<UOGCharacterGameplayDefinition>(Resolve(TEXT("character"),Id));
        if (!V || V->IdentityId!=IdentityId || V->DefinitionId!=Id)
        { Error=TEXT("Version transition references an unavailable or different Identity."); return false; }
    }
    return true;
}
