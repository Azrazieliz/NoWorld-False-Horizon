#include "Combat/OGTurnBattle.h"

FOGNativeCombatExtensionState* FOGTurnBattle::FindMechanismState(FName Id)
{
    auto* Slot=MechanismStates.Find(Id); return Slot?Slot->Value.Get():nullptr;
}
const FOGNativeCombatExtensionState* FOGTurnBattle::FindMechanismState(FName Id) const
{
    const auto* Slot=MechanismStates.Find(Id); return Slot?Slot->Value.Get():nullptr;
}
FOGNativeCombatExtensionState* FOGTurnBattle::EnsureMechanismState(FName Id,FString& Error)
{
    const auto* Authority=FOGNativeCombatMechanisms::FindAuthority(Id);
    const auto Admitted=FOGNativeCombatMechanisms::ActiveAuthorities(State.Units);
    if (!Authority || !Authority->CreateState || !Admitted.Contains(Authority))
    { Error=TEXT("Mechanism state is not admitted for this encounter: ")+Id.ToString(); return nullptr; }
    auto& Slot=MechanismStates.FindOrAdd(Id);
    if (!Slot.Value) Slot.Value=Authority->CreateState();
    if (!Slot.Value) Error=TEXT("Installed mechanism state factory failed: ")+Id.ToString();
    return Slot.Value.Get();
}
bool FOGTurnBattle::InitializeMechanismStates(FString& Error)
{
    for (const auto* Authority:FOGNativeCombatMechanisms::ActiveAuthorities(State.Units))
        if (Authority->CreateState && !EnsureMechanismState(Authority->Id,Error)) return false;
    return true;
}
bool FOGTurnBattle::ValidateMechanismStateClosure(FString& Error) const
{
    TSet<FName> Expected;
    for (const auto* Authority:FOGNativeCombatMechanisms::ActiveAuthorities(State.Units))
        if (Authority->CreateState)
        {
            Expected.Add(Authority->Id);
            if (!FindMechanismState(Authority->Id))
            { Error=TEXT("Required encounter mechanism state is absent: ")+Authority->Id.ToString(); return false; }
        }
    for (const auto& Pair:MechanismStates)
        if (!Expected.Contains(Pair.Key) || !Pair.Value.Value)
        { Error=TEXT("Unexpected encounter mechanism state: ")+Pair.Key.ToString(); return false; }
    return true;
}
