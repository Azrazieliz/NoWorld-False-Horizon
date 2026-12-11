#include "Combat/OGCombatLog.h"
#include "Math/OGCheckedCombatClock.h"

#include "Dom/JsonObject.h"
#include "Misc/LexFromString.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

void FOGCombatLog::Append(FOGCombatLogEvent Event)
{
    if (bSequenceFailure || !OGCheckedCombatClock::TryReserveSequence(NextSequence,Event.Sequence))
    { bSequenceFailure=true; return; }
    Events.Add(MoveTemp(Event));
}

bool FOGCombatLog::RecordDamage(const FOGEntityId& Source, const FOGLargeNumber& Actual, bool bPeriodic)
{
    if (!Actual.HasValidExactEncoding() || Actual.GetSign()<0) return false;
    if (!Source.IsValid() || Actual.IsZero()) return true;
    auto& Totals = Contributions.FindOrAdd(Source);
    auto& Damage = bPeriodic ? Totals.PeriodicDamage : Totals.DirectDamage;
    return FOGLargeNumber::TryAccumulate(Damage,Actual,Damage);
}

bool FOGCombatLog::RecordHealing(const FOGEntityId& Source, const FOGLargeNumber& Actual)
{
    if (!Actual.HasValidExactEncoding() || Actual.GetSign()<0) return false;
    if (!Source.IsValid() || Actual.IsZero()) return true;
    auto& Healing = Contributions.FindOrAdd(Source).Healing;
    return FOGLargeNumber::TryAccumulate(Healing,Actual,Healing);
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
            { if (!RecordHealing(Event.SourceUnitId,FOGLargeNumber(Significand,Exponent))) bRecapPartial=true; }
            else
                bRecapPartial = true;
        }
    }
}
