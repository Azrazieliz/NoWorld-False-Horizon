#include "Progression/OGSkillSynthesisDefinition.h"
#include "World/OGStrategicRuleExecution.h"

namespace
{
bool Reference(const FOGDefinitionReference& Ref,FName System)
{ return Ref.Id.IsValid() && Ref.System==System && Ref.MinimumVersion>0; }
}
bool UOGSkillSynthesisDefinition::ValidateDefinition_Implementation(FString& Error) const
{
    if (!Super::ValidateDefinition_Implementation(Error)) return false;
    const bool Passive=NativeRole==TEXT("passive");
    const auto& Envelope=Passive?EnvelopePassive:EnvelopeAbility;
    const auto& UnusedEnvelope=Passive?EnvelopeAbility:EnvelopePassive;
    if (System!=SystemId() || OriginalSourceReference.TrimStartAndEnd().IsEmpty() || DisplayName.IsEmpty() || Slots.IsEmpty() ||
        (NativeRole!=TEXT("active") && NativeRole!=TEXT("ultimate") && !Passive) ||
        (EnvelopeInputSlot.IsNone()==Envelope.Id.IsEmpty()) || !UnusedEnvelope.Id.IsEmpty() ||
        (!Envelope.Id.IsEmpty() && !Reference(Envelope,Passive?TEXT("passive"):TEXT("ability"))) ||
        (Passive && bHasWorldAbility) || (!Passive && !ReactionBindings.IsEmpty()) ||
        (!OutputIdentityId.IsEmpty() && !OutputIdentityId.IsValid()) || (!OutputVersionId.IsEmpty() && !OutputVersionId.IsValid()) ||
        (!ReplacesSkillId.IsEmpty() && !ReplacesSkillId.IsValid()))
    { Error=TEXT("Skill invention requires a sourced finite grammar and one envelope of its exact active, ultimate or passive role."); return false; }
    TSet<FName> Names; bool Composes=false;
    for (const auto& Slot:Slots)
    {
        if (Slot.SlotId.IsNone() || Names.Contains(Slot.SlotId) || !FOGStrategicRuleExecution::ValidatePredicate(Slot.QualificationJson,Error))
        { if (Error.IsEmpty()) Error=TEXT("Synthesis slots require unique names and actual individual qualification."); return false; }
        Names.Add(Slot.SlotId);
        if (static_cast<uint8>(Slot.Source)>static_cast<uint8>(EOGSkillSynthesisInput::InstalledPrimitive) ||
            static_cast<uint8>(Slot.NativeKind)>static_cast<uint8>(EOGSkillSynthesisNativeKind::Passive) ||
            (!Passive && Slot.NativeKind!=EOGSkillSynthesisNativeKind::Ability) ||
            (Slot.Source==EOGSkillSynthesisInput::InstalledPrimitive && Slot.PrimitiveChoices.IsEmpty()) ||
            (Slot.Source==EOGSkillSynthesisInput::LearnedTechnique && !Slot.PrimitiveChoices.IsEmpty()))
        { Error=TEXT("A synthesis input must select real learned techniques or its explicit installed primitive choices."); return false; }
        TSet<FOGContentId> Choices;
        for (const auto& Choice:Slot.PrimitiveChoices)
        {
            if (!Reference(Choice,Slot.NativeKind==EOGSkillSynthesisNativeKind::Passive?TEXT("passive"):TEXT("ability")) || Choices.Contains(Choice.Id))
            { Error=TEXT("Synthesis primitives require distinct installed sources of their declared native kind."); return false; }
            Choices.Add(Choice.Id);
        }
        Choices.Reset();
        for (const auto& Skill:Slot.AllowedLearnedSkills)
        {
            if (!Skill.IsValid() || Choices.Contains(Skill)) { Error=TEXT("A synthesis technique selector requires distinct actual skill identities."); return false; }
            Choices.Add(Skill);
        }
        TSet<int32> Packets;
        for (int32 Index:Slot.PacketIndices)
        {
            if (Index<0 || Packets.Contains(Index)) { Error=TEXT("A synthesis slot requires distinct explicit packet indices."); return false; }
            Packets.Add(Index);
        }
        TSet<int32> Triggers;
        for (int32 Index:Slot.TriggerIndices)
        {
            if (Index<0 || Triggers.Contains(Index)) { Error=TEXT("A passive synthesis slot requires distinct explicit trigger indices."); return false; }
            Triggers.Add(Index);
        }
        if ((Passive && (!Slot.PacketIndices.IsEmpty() || Slot.bIncludeEffects)) ||
            (Slot.NativeKind==EOGSkillSynthesisNativeKind::Ability && !Slot.TriggerIndices.IsEmpty()))
        { Error=TEXT("Passive synthesis copies complete trigger rules and binds whole abilities; action synthesis copies only action mechanics."); return false; }
        if (Slot.SlotId==EnvelopeInputSlot &&
            (!Slot.PacketIndices.IsEmpty() || Slot.bIncludeEffects || !Slot.TriggerIndices.IsEmpty() ||
                (Slot.NativeKind==EOGSkillSynthesisNativeKind::Passive)!=Passive))
        { Error=TEXT("The envelope already includes its own complete mechanics; its input slot cannot duplicate them."); return false; }
        Composes|=!Slot.PacketIndices.IsEmpty() || Slot.bIncludeEffects || !Slot.TriggerIndices.IsEmpty();
    }
    TSet<FString> BoundActions;
    for (const auto& Binding:ReactionBindings)
    {
        const auto* Input=Slots.FindByPredicate([&](const auto& Slot){return Slot.SlotId==Binding.AbilityInputSlot;});
        const FString Key=LexToString(Binding.TriggerIndex)+TEXT("|")+LexToString(Binding.ActionIndex);
        if (Binding.TriggerIndex<0 || Binding.ActionIndex<0 || !Input || Input->NativeKind!=EOGSkillSynthesisNativeKind::Ability ||
            BoundActions.Contains(Key))
        { Error=TEXT("Passive reaction composition needs one exact trigger/action position and an admitted ability input per binding."); return false; }
        BoundActions.Add(Key); Composes=true;
    }
    if ((!EnvelopeInputSlot.IsNone() && !Names.Contains(EnvelopeInputSlot)) || !Composes)
    { Error=TEXT("Original invention requires actual mechanical composition and a resolvable envelope slot."); return false; }
    for (const auto& Resource:Resources)
        if (!Reference(Resource,TEXT("combat_resource")))
        { Error=TEXT("Synthesized resources require exact installed native definitions."); return false; }
    if (bHasWorldAbility)
    {
        auto World=WorldAbility; World.SkillId=DefinitionId; World.IdentityId=OutputIdentityId; World.VersionId=OutputVersionId;
        World.OriginalSourceReference=OriginalSourceReference;
        if (!World.Validate(Error)) return false;
    }
    return true;
}
void UOGSkillSynthesisDefinition::CollectRequiredDefinitions(TArray<FOGDefinitionReference>& Out) const
{
    Super::CollectRequiredDefinitions(Out);
    if (EnvelopeAbility.Id.IsValid()) Out.Add(EnvelopeAbility);
    if (EnvelopePassive.Id.IsValid()) Out.Add(EnvelopePassive);
    for (const auto& Slot:Slots) Out.Append(Slot.PrimitiveChoices);
    Out.Append(Resources);
}
