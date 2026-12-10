#include "Progression/OGClassRecognitionService.h"

#include "Events/OGWorldEvent.h"
#include "Misc/ScopeExit.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"

namespace
{
// Grand seats are current state; the existing canonical ledger survives vacancy.
// Read every page needed to locate the latest event for this exact Class.
bool CheckGrandChronology(IOGWorldStore& Store, const FOGContentId& ClassId,
    int64 Tick, FString& Error)
{
    const FName Types[] = { FName(TEXT("class.grand_appointed")),
        FName(TEXT("class.grand_vacated")), FName(TEXT("class.grand_mandate_updated")) };
    for (const FName Type : Types)
    {
        FOGWorldEventCursor Before;
        for (;;)
        {
            TArray<FOGWorldEvent> Events;
            FOGWorldEventCursor Next;
            if (!Store.ListWorldEventsPage(FOGEntityId(), Type, false, 128,
                    Before, Events, Next, Error)) return false;
            bool bMatched = false;
            for (const FOGWorldEvent& Event : Events)
            {
                TSharedPtr<FJsonObject> Payload;
                FString RecordedClass;
                if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Event.PayloadJson), Payload) ||
                    !Payload.IsValid() || !Payload->TryGetStringField(TEXT("class"), RecordedClass) ||
                    !FOGContentId(RecordedClass).IsValid())
                {
                    Error = TEXT("Malformed retained Grand chronology; historical evidence requires recovery.");
                    return false;
                }
                if (FOGContentId(RecordedClass) == ClassId)
                {
                    if (Event.WorldTick < 0 || Tick < Event.WorldTick)
                    {
                        Error = TEXT("Grand lifecycle cannot predate retained Class chronology.");
                        return false;
                    }
                    bMatched = true;
                    break;
                }
            }
            if (bMatched || !Next.EventId.IsValid()) break;
            if (Next.EventId == Before.EventId)
            {
                Error = TEXT("Grand history pagination failed to advance.");
                return false;
            }
            Before = Next;
        }
    }
    return true;
}

bool SetGrandEventPayload(FOGWorldEvent& Event, const FOGContentId& ClassId,
    FName Reason, FString& Error)
{
    const TSharedRef<FJsonObject> Payload = MakeShared<FJsonObject>();
    Payload->SetStringField(TEXT("class"), ClassId.ToString());
    if (!Reason.IsNone()) Payload->SetStringField(TEXT("reason"), Reason.ToString());
    if (!FJsonSerializer::Serialize(Payload, TJsonWriterFactory<>::Create(&Event.PayloadJson)))
    {
        Error = TEXT("Cannot serialize canonical Grand receipt.");
        return false;
    }
    return true;
}
}

bool FOGClassRecognitionService::RecognizeClass(
    const FOGEntityClassRecord& ClassState,
    FString& OutError)
{
    // Recognition inputs are resolved from actual mastery/capability elsewhere;
    // this service never grants techniques merely because a Class label exists.
    return Store.UpsertEntityClass(
        ClassState,
        OutError);
}

bool FOGClassRecognitionService::AppointGrandSeat(
    const FOGContentId& ClassId,
    const FOGEntityId& BearerEntityId,
    int64 WorldTick,
    const FString& MandateStateJson,
    FString& OutError)
{
    OutError.Reset();

    if (!ClassId.IsValid() ||
        !BearerEntityId.IsValid() ||
        WorldTick < 0)
    {
        OutError =
            TEXT("Grand appointment request is invalid.");
        return false;
    }

    // Hold canonical eligibility and current-seat reads through mutation and receipt.
    if (!Store.BeginTransaction(OutError)) return false;
    bool bCommitted = false;
    ON_SCOPE_EXIT
    {
        if (!bCommitted)
        {
            FString RollbackError;
            Store.RollbackTransaction(RollbackError);
        }
    };

    if (!CheckGrandChronology(Store, ClassId, WorldTick, OutError)) return false;

    bool bClassFound = false;
    FOGEntityClassRecord ClassState;
    if (!Store.TryReadEntityClass(
            BearerEntityId,
            ClassId,
            bClassFound,
            ClassState,
            OutError))
    {
        return false;
    }

    if (!bClassFound ||
        ClassState.AttainedTier !=
            FName(TEXT("crown")) ||
        WorldTick < ClassState.RecognizedWorldTick ||
        WorldTick < ClassState.UpdatedWorldTick)
    {
        OutError =
            TEXT("Grand appointment requires already attained Crown mastery of the canonical Class at the requested tick.");
        return false;
    }

    bool bExistingSeat = false;
    FOGGrandClassSeatRecord ExistingSeat;
    if (!Store.TryReadGrandClassSeat(
            ClassId,
            bExistingSeat,
            ExistingSeat,
            OutError))
    {
        return false;
    }

    if (bExistingSeat && WorldTick < ExistingSeat.AppointedWorldTick)
    {
        OutError = TEXT("Grand mandate cannot be revised before its appointment.");
        return false;
    }

    if (bExistingSeat &&
        ExistingSeat.BearerEntityId !=
            BearerEntityId)
    {
        OutError =
            TEXT("Canonical Class already has a Grand bearer; explicit vacancy is required.");
        return false;
    }

    FOGGrandClassSeatRecord Seat;
    Seat.ClassId = ClassId;
    Seat.BearerEntityId =
        BearerEntityId;
    Seat.AppointedWorldTick =
        bExistingSeat
            ? ExistingSeat.AppointedWorldTick
            : WorldTick;
    Seat.SeatState =
        FName(TEXT("active"));
    Seat.MandateStateJson =
        MandateStateJson.IsEmpty()
            ? TEXT("{}")
            : MandateStateJson;

    if (!Store.UpsertGrandClassSeat(
            Seat,
            OutError))
    {
        return false;
    }

    if (!bExistingSeat || ExistingSeat.SeatState != Seat.SeatState ||
        ExistingSeat.MandateStateJson != Seat.MandateStateJson)
    {
        FOGWorldEvent Event;
        Event.EventId =
            FOGEntityId::NewId();
        Event.EventType =
            bExistingSeat ? FName(TEXT("class.grand_mandate_updated")) :
                FName(TEXT("class.grand_appointed"));
        Event.WorldTick =
            WorldTick;
        Event.PrimaryEntity =
            BearerEntityId;
        Event.bChronicleEligible =
            true;
        if (!SetGrandEventPayload(Event, ClassId, NAME_None, OutError)) return false;

        if (!Store.AppendWorldEvent(
                Event,
                OutError))
        {
            return false;
        }
    }

    if (!Store.CommitTransaction(
            OutError))
    {
        return false;
    }

    bCommitted = true;
    return true;
}

bool FOGClassRecognitionService::VacateGrandSeat(
    const FOGContentId& ClassId,
    int64 WorldTick,
    FName Reason,
    FString& OutError)
{
    OutError.Reset();

    if (!ClassId.IsValid() ||
        WorldTick < 0 ||
        Reason.IsNone())
    {
        OutError =
            TEXT("Grand-seat vacancy request is invalid.");
        return false;
    }

    // Hold canonical eligibility and current-seat reads through mutation and receipt.
    if (!Store.BeginTransaction(OutError)) return false;
    bool bCommitted = false;
    ON_SCOPE_EXIT
    {
        if (!bCommitted)
        {
            FString RollbackError;
            Store.RollbackTransaction(RollbackError);
        }
    };

    if (!CheckGrandChronology(Store, ClassId, WorldTick, OutError)) return false;

    bool bFound = false;
    FOGGrandClassSeatRecord Seat;
    if (!Store.TryReadGrandClassSeat(
            ClassId,
            bFound,
            Seat,
            OutError))
    {
        return false;
    }

    if (!bFound)
    {
        OutError =
            TEXT("Cannot vacate a Grand seat that is already empty.");
        return false;
    }
    if (WorldTick < Seat.AppointedWorldTick)
    {
        OutError = TEXT("Grand vacancy cannot precede its appointment.");
        return false;
    }

    if (!Store.DeleteGrandClassSeat(
            ClassId,
            OutError))
    {
        return false;
    }

    FOGWorldEvent Event;
    Event.EventId =
        FOGEntityId::NewId();
    Event.EventType =
        FName(TEXT("class.grand_vacated"));
    Event.WorldTick =
        WorldTick;
    Event.PrimaryEntity =
        Seat.BearerEntityId;
    Event.bChronicleEligible =
        true;
    if (!SetGrandEventPayload(Event, ClassId, Reason, OutError)) return false;

    if (!Store.AppendWorldEvent(
            Event,
            OutError))
    {
        return false;
    }

    if (!Store.CommitTransaction(
            OutError))
    {
        return false;
    }

    bCommitted = true;
    return true;
}
