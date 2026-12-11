#include "Combat/OGNativeFieldEventEvidence.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

namespace
{
bool ExactEntity(const FString& Text,FOGEntityId& Out)
{
    FGuid Guid;
    if (!FGuid::ParseExact(Text,EGuidFormats::DigitsWithHyphensLower,Guid) || !Guid.IsValid()) return false;
    Out=FOGEntityId(Guid); return Out.ToString()==Text;
}
bool EntityCondition(FName Predicate)
{ return Predicate==TEXT("event_field_instance_is") || Predicate==TEXT("event_field_source_action_is"); }
}

bool OGNativeFieldEventEvidence::IsEvent(FName Type)
{
    return Type==TEXT("OnFieldStarted") || Type==TEXT("OnFieldEntered") ||
        Type==TEXT("OnFieldExited") || Type==TEXT("OnFieldEnded") || Type==TEXT("OnFieldPulsed") ||
        Type==TEXT("OnFieldProjectileIntercepted");
}
bool OGNativeFieldEventEvidence::IsPredicate(FName Predicate)
{
    return Predicate==TEXT("event_field_is") || EntityCondition(Predicate) ||
        Predicate==TEXT("event_field_owner_is_owner") || Predicate==TEXT("event_field_anchor_is_owner") ||
        Predicate==TEXT("event_field_participant_is_owner");
}
bool OGNativeFieldEventEvidence::ValidateCondition(const FOGConditionDefinition& Condition,FName EventType,FString& Error)
{
    FOGEntityId Entity;
    const bool Content=Condition.Predicate==TEXT("event_field_is");
    const bool ExactInstance=EntityCondition(Condition.Predicate);
    if (!IsPredicate(Condition.Predicate) || !IsEvent(EventType) || Condition.IntegerOperand!=0 ||
        (Content?!Condition.ContentOperand.IsValid():!Condition.ContentOperand.IsEmpty()) ||
        (ExactInstance?!ExactEntity(Condition.NameOperand.ToString(),Entity):!Condition.NameOperand.IsNone()))
    { Error=TEXT("A field-event predicate requires its exact retained lifecycle event and an authored identity or ownership comparison."); return false; }
    return true;
}
bool OGNativeFieldEventEvidence::Read(const FOGCombatLogEvent& Event,FName EventType,FOGNativeFieldEventEvidence& Out,FString& Error)
{
    Out={};
    const auto Expected=EventType==TEXT("OnFieldStarted")?EOGCombatLogEventType::FieldStarted:
        EventType==TEXT("OnFieldEntered")?EOGCombatLogEventType::FieldEntered:
        EventType==TEXT("OnFieldExited")?EOGCombatLogEventType::FieldExited:
        EventType==TEXT("OnFieldPulsed")?EOGCombatLogEventType::FieldPulsed:
        EventType==TEXT("OnFieldProjectileIntercepted")?EOGCombatLogEventType::FieldProjectileIntercepted:EOGCombatLogEventType::FieldEnded;
    if (!IsEvent(EventType) || Event.Type!=Expected || !Event.SourceUnitId.IsValid() ||
        !Event.TargetUnitId.IsValid() || !Event.SkillId.IsValid())
    { Error=TEXT("The queued field event does not match an actual retained lifecycle receipt."); return false; }
    TSharedPtr<FJsonObject> Data; FString Definition,Instance,Action,Owner,Anchor;
    if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Event.PayloadJson),Data) || !Data ||
        !Data->TryGetStringField(TEXT("field_id"),Definition) || !Data->TryGetStringField(TEXT("field_instance_id"),Instance) ||
        !Data->TryGetStringField(TEXT("source_action_id"),Action) || !Data->TryGetStringField(TEXT("field_owner_id"),Owner) ||
        !Data->TryGetStringField(TEXT("field_anchor_id"),Anchor) ||
        !ExactEntity(Instance,Out.InstanceId) || !ExactEntity(Action,Out.SourceActionId) ||
        !ExactEntity(Owner,Out.OwnerUnitId) || !ExactEntity(Anchor,Out.AnchorUnitId))
    { Error=TEXT("The field lifecycle receipt lost its exact instance, original action, owner or anchor."); return false; }
    Out.FieldId=FOGContentId(Definition); Out.ParticipantId=Event.TargetUnitId; Out.EventType=EventType;
    if (!Out.FieldId.IsValid() || Out.OwnerUnitId!=Event.SourceUnitId ||
        ((EventType==TEXT("OnFieldStarted") || EventType==TEXT("OnFieldEnded")) && Out.ParticipantId!=Out.AnchorUnitId))
    { Error=TEXT("The field lifecycle source or anchor contradicts its retained event participants."); return false; }
    if (EventType==TEXT("OnFieldProjectileIntercepted"))
    {
        FString Projectile,Cast;
        if (!Data->TryGetStringField(TEXT("projectile_id"),Projectile) ||
            !Data->TryGetStringField(TEXT("projectile_cast_id"),Cast) ||
            !ExactEntity(Projectile,Out.ProjectileId) || !ExactEntity(Cast,Out.ProjectileActionId))
        { Error=TEXT("Field interception lost the exact projectile and its original accepted action."); return false; }
    }
    return true;
}
bool OGNativeFieldEventEvidence::Evaluate(const FOGConditionDefinition& Condition,const FOGNativeFieldEventEvidence& Event,
    const FOGEntityId& PassiveOwner,bool& Matched,FString& Error)
{
    Matched=false;
    if (!PassiveOwner.IsValid() || !ValidateCondition(Condition,Event.EventType,Error)) return false;
    if (Condition.Predicate==TEXT("event_field_is")) Matched=Event.FieldId==Condition.ContentOperand;
    else if (EntityCondition(Condition.Predicate))
    {
        FOGEntityId Expected;
        if (!ExactEntity(Condition.NameOperand.ToString(),Expected)) return false;
        Matched=Expected==(Condition.Predicate==TEXT("event_field_instance_is")?Event.InstanceId:Event.SourceActionId);
    }
    else if (Condition.Predicate==TEXT("event_field_owner_is_owner")) Matched=Event.OwnerUnitId==PassiveOwner;
    else if (Condition.Predicate==TEXT("event_field_anchor_is_owner")) Matched=Event.AnchorUnitId==PassiveOwner;
    else Matched=Event.ParticipantId==PassiveOwner;
    return true;
}
