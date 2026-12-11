#include "Combat/OGNativeCombatField.h"
#include "Effects/OGNativeCombatEffect.h"

bool FOGNativeCombatFieldSpecification::Validate(FString& Error) const
{
    if (!FieldId.IsValid() || OriginalSourceReference.TrimStartAndEnd().IsEmpty() || PresentationClass.IsNull() ||
        GeometryComponentName.IsNone() || RelativeTransform.ContainsNaN() ||
        (TurnOwnerActions!=-1 && TurnOwnerActions<=0) ||
        (WorldDurationMilliseconds!=-1 && WorldDurationMilliseconds<=0) ||
        TurnPulseIntervalOwnerActions<0 || WorldPulseIntervalMilliseconds<0 ||
        static_cast<uint8>(Recipients)>static_cast<uint8>(EOGNativeFieldRecipients::Owner) ||
        ConflictGroup.IsNone() || (OverlapPolicy!=TEXT("exclusive") && OverlapPolicy!=TEXT("additive")) ||
        !Priority.SourceRuleId.IsValid() || (bLifecycleOnly?(!StatEffects.IsEmpty() || !RuleEffects.IsEmpty()):(StatEffects.IsEmpty() && RuleEffects.IsEmpty())))
    { Error=TEXT("A field requires its real authored actor/volume, explicit clocks, recipients, mechanics and overlap authority."); return false; }
    if (!RecipientCondition.Validate(Error)) return false;
    if (RecipientCondition.ContainsEffectiveFieldMembership())
    { Error=TEXT("Field recipient eligibility cannot depend on effective field membership that the same projection is resolving."); return false; }
    TSet<FOGContentId> Seen;
    for (const auto* References:{&StatEffects,&RuleEffects}) for (const auto& Ref:*References)
    {
        if (Ref.System!=TEXT("effect") || !Ref.Id.IsValid() || Seen.Contains(Ref.Id))
        { Error=TEXT("Field mechanics require distinct exact shared effect sources."); return false; }
        Seen.Add(Ref.Id);
    }
    return true;
}
void FOGNativeCombatFieldSpecification::CollectFieldReferences(TArray<FOGContentId>& Out) const
{ RecipientCondition.CollectFieldReferences(Out); }
bool FOGNativeCombatFieldSpecification::operator==(const FOGNativeCombatFieldSpecification& Other) const
{ return StaticStruct()->CompareScriptStruct(this,&Other,0); }
bool UOGNativeCombatFieldDefinition::ValidateDefinition_Implementation(FString& Error) const
{
    if (!Super::ValidateDefinition_Implementation(Error) || System!=SystemId() || DefinitionId!=Specification.FieldId)
    { if (Error.IsEmpty()) Error=TEXT("A field's installed identity must match its canonical specification."); return false; }
    return Specification.Validate(Error);
}
void UOGNativeCombatFieldDefinition::CollectRequiredDefinitions(TArray<FOGDefinitionReference>& Out) const
{
    Super::CollectRequiredDefinitions(Out); Out.Append(Specification.StatEffects); Out.Append(Specification.RuleEffects);
    TArray<FOGContentId> Conditions; Specification.RecipientCondition.CollectEffectReferences(Conditions);
    for (const auto& Id:Conditions) { FOGDefinitionReference Ref; Ref.System=TEXT("effect"); Ref.Id=Id; Out.Add(Ref); }
    TArray<FOGContentId> Fields; Specification.CollectFieldReferences(Fields);
    for (const auto& Id:Fields) { FOGDefinitionReference Ref; Ref.System=SystemId(); Ref.Id=Id; Out.Add(Ref); }
}
bool UOGNativeCombatFieldDefinition::ValidateResolvedReferences(const FOGDefinitionResolver& Resolve,FString& Error) const
{
    if (!Resolve || !ValidateDefinition(Error)) return false;
    TArray<FOGContentId> Fields; Specification.CollectFieldReferences(Fields);
    for (const auto& Id:Fields)
    {
        const auto* Field=Cast<UOGNativeCombatFieldDefinition>(Resolve(SystemId(),Id));
        if (!Field || Field->Specification.FieldId!=Id || !Field->ValidateDefinition(Error))
        { if (Error.IsEmpty()) Error=TEXT("A geometric field-membership dependency requires its actual installed field definition."); return false; }
    }
    for (const auto& Ref:Specification.StatEffects)
    {
        const auto* Effect=Cast<UOGNativeCombatEffect>(Resolve(Ref.System,Ref.Id));
        if (!Effect || !Effect->ValidateDefinition(Error) || Effect->Specification.Mechanic!=EOGNativeEffectMechanic::StatModifier)
        { if (Error.IsEmpty()) Error=TEXT("Field stat sources require the existing shared stat modifier executor."); return false; }
    }
    for (const auto& Ref:Specification.RuleEffects)
    {
        const auto* Effect=Cast<UOGNativeCombatEffect>(Resolve(Ref.System,Ref.Id));
        if (!Effect || !Effect->ValidateDefinition(Error) || !Effect->ValidateResolvedReferences(Resolve,Error) ||
            Effect->Specification.Mechanic!=EOGNativeEffectMechanic::RuleModifier ||
            !Effect->Specification.FreezeOtherTurnEffectIds.IsEmpty())
        { if (Error.IsEmpty()) Error=TEXT("A contextual field rule requires exact Authority clauses without a second status lifetime."); return false; }
    }
    return true;
}
