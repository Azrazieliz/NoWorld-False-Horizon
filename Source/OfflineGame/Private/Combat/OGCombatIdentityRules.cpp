#include "Combat/OGCombatIdentityRules.h"

bool ValidateLocalIdentityExclusivity(
    const TArray<FOGCombatUnitState>& Units,
    const FOGIdentityExclusivityContext& Context,
    FString& OutError)
{
    OutError.Reset();

    TSet<FOGEntityId> SeenEntities;
    TMap<FOGContentId, TArray<const FOGCombatUnitState*>> ByIdentity;
    for (const FOGCombatUnitState& Unit : Units)
    {
        if (!Unit.UnitEntityId.IsValid() || !Unit.IdentityId.IsValid() ||
            SeenEntities.Contains(Unit.UnitEntityId))
        {
            OutError = TEXT("Identity-exclusivity validation requires distinct valid unit entities and valid identities.");
            return false;
        }
        SeenEntities.Add(Unit.UnitEntityId);

        auto& SameIdentity = ByIdentity.FindOrAdd(Unit.IdentityId);
        for (const FOGCombatUnitState* Existing : SameIdentity)
        {
            // A lore exception permits alternate Versions only. Require proof
            // of distinct Versions before allowing the callback to adjudicate.
            if (!Existing->SkillSet.CurrentForm.IsValid() || !Unit.SkillSet.CurrentForm.IsValid() ||
                Existing->SkillSet.CurrentForm == Unit.SkillSet.CurrentForm)
            {
                OutError = TEXT("Repeated Identity requires distinct canonical Versions.");
                return false;
            }
            if (!Context.Override ||
                Context.Override(*Existing, Unit) != EOGIdentityExclusivityOverrideDecision::AllowDuplicate)
            {
                OutError = FString::Printf(
                    TEXT("Local encounter violates Character Identity exclusivity for '%s'."),
                    *Unit.IdentityId.ToString());
                return false;
            }
        }
        SameIdentity.Add(&Unit);
    }
    return true;
}
