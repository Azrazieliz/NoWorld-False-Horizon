#include "Combat/OGCombatLog.h"

#include "Dom/JsonObject.h"
#include "Misc/LexFromString.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

void FOGCombatLog::Append(FOGCombatLogEvent Event)
{
    Event.Sequence = NextSequence++;
    Events.Add(MoveTemp(Event));
}

void FOGCombatLog::RecordDamage(const FOGEntityId& Source, const FOGLargeNumber& Actual, bool bPeriodic)
{
    if (!Source.IsValid() || Actual.GetSign() <= 0) return;
    auto& Totals = Contributions.FindOrAdd(Source);
    auto& Damage = bPeriodic ? Totals.PeriodicDamage : Totals.DirectDamage;
    Damage = FOGLargeNumber::Add(Damage, Actual);
}

void FOGCombatLog::RecordHealing(const FOGEntityId& Source, const FOGLargeNumber& Actual)
{
    if (!Source.IsValid() || Actual.GetSign() <= 0) return;
    auto& Healing = Contributions.FindOrAdd(Source).Healing;
    Healing = FOGLargeNumber::Add(Healing, Actual);
}

void FOGCombatLog::RecoverLegacyContributions()
{
    Contributions.Reset();
    bRecapPartial = NextSequence != Events.Num();
    for (const FOGCombatLogEvent& Event : Events)
    {
        if (Event.Type == EOGCombatLogEventType::DamageApplied)
        {
            // The old displayed amount could include overkill. It cannot establish actual HP loss.
            bRecapPartial = true;
        }
        else if (Event.Type == EOGCombatLogEventType::HealingApplied)
        {
            TSharedPtr<FJsonObject> Payload;
            FString Amount, Digits, Power;
            int64 Significand;
            int32 Exponent;
            if (FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Event.PayloadJson), Payload) &&
                Payload && Payload->TryGetStringField(TEXT("amount"), Amount) &&
                Amount.Split(TEXT("e"), &Digits, &Power) && LexTryParseString(Significand, *Digits) &&
                LexTryParseString(Exponent, *Power) && Significand >= 0 && Significand <= FOGLargeNumber::MaxSignificand)
                RecordHealing(Event.SourceUnitId, FOGLargeNumber(Significand, Exponent));
            else
                bRecapPartial = true;
        }
    }
}
