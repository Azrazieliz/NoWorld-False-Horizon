#include "Combat/OGNativeReactionEvidence.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

namespace
{
bool IsDamageEvent(FName Event)
{ return Event==TEXT("OnDamageDealt") || Event==TEXT("OnDamageReceived") || Event==TEXT("OnBarrierAbsorbed"); }
bool IsHealingEvent(FName Event)
{ return Event==TEXT("OnHealingApplied") || Event==TEXT("OnOverhealBarrierGranted"); }
const TCHAR* FieldFor(EOGNativeReactionMagnitude Magnitude)
{
    switch (Magnitude)
    {
    case EOGNativeReactionMagnitude::ActualHpLoss: return TEXT("actual_hp_loss_exact");
    case EOGNativeReactionMagnitude::NominalHpLoss: return TEXT("nominal_hp_loss_exact");
    case EOGNativeReactionMagnitude::OverflowHpLoss: return TEXT("overflow_hp_loss_exact");
    case EOGNativeReactionMagnitude::BarrierAbsorbed: return TEXT("barrier_absorbed_exact");
    case EOGNativeReactionMagnitude::ActualHpRestored: return TEXT("amount_exact");
    case EOGNativeReactionMagnitude::NominalHpRestored: return TEXT("nominal_hp_restored_exact");
    case EOGNativeReactionMagnitude::OverflowHpRestored: return TEXT("overflow_hp_restored_exact");
    case EOGNativeReactionMagnitude::OverhealBarrierGranted: return TEXT("overheal_barrier_granted_exact");
    case EOGNativeReactionMagnitude::RedirectedDamage: return TEXT("redirected_amount_exact");
    default: return nullptr;
    }
}
}

bool OGNativeReactionEvidence::FromName(FName Name,EOGNativeReactionMagnitude& Out)
{
    Out=EOGNativeReactionMagnitude::Unspecified;
    if (Name==TEXT("actual_hp_loss")) Out=EOGNativeReactionMagnitude::ActualHpLoss;
    else if (Name==TEXT("nominal_hp_loss")) Out=EOGNativeReactionMagnitude::NominalHpLoss;
    else if (Name==TEXT("overflow_hp_loss")) Out=EOGNativeReactionMagnitude::OverflowHpLoss;
    else if (Name==TEXT("barrier_absorbed")) Out=EOGNativeReactionMagnitude::BarrierAbsorbed;
    else if (Name==TEXT("actual_hp_restored")) Out=EOGNativeReactionMagnitude::ActualHpRestored;
    else if (Name==TEXT("nominal_hp_restored")) Out=EOGNativeReactionMagnitude::NominalHpRestored;
    else if (Name==TEXT("overflow_hp_restored")) Out=EOGNativeReactionMagnitude::OverflowHpRestored;
    else if (Name==TEXT("overheal_barrier_granted")) Out=EOGNativeReactionMagnitude::OverhealBarrierGranted;
    else if (Name==TEXT("redirected_damage")) Out=EOGNativeReactionMagnitude::RedirectedDamage;
    return Out!=EOGNativeReactionMagnitude::Unspecified;
}

bool OGNativeReactionEvidence::Supports(EOGNativeReactionMagnitude Magnitude,FName EventType)
{
    switch (Magnitude)
    {
    case EOGNativeReactionMagnitude::ActualHpLoss:
    case EOGNativeReactionMagnitude::NominalHpLoss:
    case EOGNativeReactionMagnitude::OverflowHpLoss:
    case EOGNativeReactionMagnitude::BarrierAbsorbed: return IsDamageEvent(EventType);
    case EOGNativeReactionMagnitude::ActualHpRestored:
    case EOGNativeReactionMagnitude::NominalHpRestored:
    case EOGNativeReactionMagnitude::OverflowHpRestored:
    case EOGNativeReactionMagnitude::OverhealBarrierGranted: return IsHealingEvent(EventType);
    case EOGNativeReactionMagnitude::RedirectedDamage: return EventType==TEXT("OnDamageRedirected");
    default: return false;
    }
}

bool OGNativeReactionEvidence::Read(const FOGCombatLogEvent& Event,FName EventType,
    EOGNativeReactionMagnitude Magnitude,FOGLargeNumber& Out,FString& Error)
{
    Out={};
    const TCHAR* Field=FieldFor(Magnitude);
    const auto Expected=IsDamageEvent(EventType)?EOGCombatLogEventType::DamageApplied:
        IsHealingEvent(EventType)?EOGCombatLogEventType::HealingApplied:EOGCombatLogEventType::RuleResolved;
    if (!Field || !Supports(Magnitude,EventType) || Event.Type!=Expected)
    { Error=TEXT("The authored reaction quantity is not supplied by its actual triggering event."); return false; }
    TSharedPtr<FJsonObject> Data; FString Exact;
    if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Event.PayloadJson),Data) || !Data ||
        !Data->TryGetStringField(Field,Exact) || !FOGLargeNumber::TryParseExactString(Exact,Out) ||
        !Out.HasValidExactEncoding() || Out.GetSign()<0 || Out.ToExactString()!=Exact)
    { Error=TEXT("The triggering event has no retained exact nonnegative consequence for this authored reaction."); return false; }
    return true;
}
