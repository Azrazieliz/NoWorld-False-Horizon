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
    if (System!=SystemId() || OriginalSourceReference.TrimStartAndEnd().IsEmpty() || DisplayName.IsEmpty() || Slots.IsEmpty() ||
        (NativeRole!=TEXT("active") && NativeRole!=TEXT("ultimate")) ||
        (EnvelopeInputSlot.IsNone()==EnvelopeAbility.Id.IsEmpty()) ||
        (!EnvelopeAbility.Id.IsEmpty() && !Reference(EnvelopeAbility,TEXT("ability"))) ||
        (!OutputIdentityId.IsEmpty() && !OutputIdentityId.IsValid()) || (!OutputVersionId.IsEmpty() && !OutputVersionId.IsValid()) ||
        (!ReplacesSkillId.IsEmpty() && !ReplacesSkillId.IsValid()))
    { Error=TEXT("Skill invention requires a sourced finite grammar, one exact envelope and an active/ultimate native role."); return false; }
    TSet<FName> Names; bool Composes=false;
    for (const auto& Slot:Slots)
    {
        if (Slot.SlotId.IsNone() || Names.Contains(Slot.SlotId) || !FOGStrategicRuleExecution::ValidatePredicate(Slot.QualificationJson,Error))
        { if (Error.IsEmpty()) Error=TEXT("Synthesis slots require unique names and actual individual qualification."); return false; }
        Names.Add(Slot.SlotId);
        if (static_cast<uint8>(Slot.Source)>static_cast<uint8>(EOGSkillSynthesisInput::InstalledPrimitive) ||
            (Slot.Source==EOGSkillSynthesisInput::InstalledPrimitive && Slot.PrimitiveChoices.IsEmpty()) ||
            (Slot.Source==EOGSkillSynthesisInput::LearnedTechnique && !Slot.PrimitiveChoices.IsEmpty()))
        { Error=TEXT("A synthesis input must select real learned techniques or its explicit installed primitive choices."); return false; }
        TSet<FOGContentId> Choices;
        for (const auto& Choice:Slot.PrimitiveChoices)
        {
            if (!Reference(Choice,TEXT("ability")) || Choices.Contains(Choice.Id))
            { Error=TEXT("Synthesis primitives require distinct installed native ability sources."); return false; }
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
        if (Slot.SlotId==EnvelopeInputSlot && (!Slot.PacketIndices.IsEmpty() || Slot.bIncludeEffects))
        { Error=TEXT("The envelope already includes its own complete mechanics; its input slot cannot duplicate them."); return false; }
        Composes|=!Slot.PacketIndices.IsEmpty() || Slot.bIncludeEffects;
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
    for (const auto& Slot:Slots) Out.Append(Slot.PrimitiveChoices);
    Out.Append(Resources);
}
