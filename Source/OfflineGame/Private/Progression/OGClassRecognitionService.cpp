#include "Progression/OGClassRecognitionService.h"

#include "Events/OGWorldEvent.h"
#include "Progression/OGCharacterProgressionService.h"
#include "Misc/ScopeExit.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"

namespace
{
// Grand seats are current state; the existing canonical ledger survives vacancy.
// Read every page needed to locate the latest event for this exact Class.
bool CheckGrandChronology(const IOGWorldStore& Store, const FOGContentId& ClassId,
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

bool SetGrandEventPayload(FOGWorldEvent& Event,const FOGGrandClassSeatRecord* Before,
    const FOGGrandClassSeatRecord* After,FName Reason,FString& Error)
{
    const FOGGrandClassSeatRecord& Seat=After?*After:*Before;
    const TSharedRef<FJsonObject> Payload = MakeShared<FJsonObject>();
    Payload->SetStringField(TEXT("class"),Seat.ClassId.ToString());
    Payload->SetStringField(TEXT("bearer_entity_id"),Seat.BearerEntityId.ToString());
    Payload->SetStringField(TEXT("appointment_world_tick_exact"),LexToString(Seat.AppointedWorldTick));
    if (Before)
    {
        Payload->SetStringField(TEXT("previous_seat_state"),Before->SeatState.ToString());
        Payload->SetStringField(TEXT("previous_mandate_state_json"),Before->MandateStateJson);
    }
    if (After)
    {
        Payload->SetStringField(TEXT("seat_state"),After->SeatState.ToString());
        Payload->SetStringField(TEXT("mandate_state_json"),After->MandateStateJson);
    }
    if (!Reason.IsNone()) Payload->SetStringField(TEXT("reason"),Reason.ToString());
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
        if (!SetGrandEventPayload(Event,bExistingSeat?&ExistingSeat:nullptr,&Seat,NAME_None,OutError)) return false;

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

bool FOGClassRecognitionService::ReadActiveMandateAt(const IOGWorldStore& Store,
    const FOGContentId& ClassId,const FOGEntityId& Bearer,int64 Tick,bool& bMatches,FString& Error)
{
    bMatches=false;
    if (!Store.IsOpen() || !ClassId.IsValid() || !Bearer.IsValid() || Tick<0)
    { Error=TEXT("Grand mandate requires an exact Class, bearer and observation tick."); return false; }
    // Even current absence cannot establish an earlier negative condition
    // if later appointments, mandate revisions or vacancy are retained.
    if (!CheckGrandChronology(Store,ClassId,Tick,Error)) return false;
    bool Found=false; FOGGrandClassSeatRecord Seat;
    if (!Store.TryReadGrandClassSeat(ClassId,Found,Seat,Error)) return false;
    if (!Found || Seat.SeatState!=TEXT("active") || Seat.BearerEntityId!=Bearer) return true;
    if (Seat.ClassId!=ClassId || Seat.AppointedWorldTick<0 || Seat.AppointedWorldTick>Tick)
    { Error=TEXT("The current Grand mandate has no valid appointment at this tick."); return false; }

    FName Kind; FString State; int64 Revision=0;
    if (!Store.TryReadEntity(Bearer,Found,Kind,State,Revision,Error)) return false;
    if (!Found || State.Contains(TEXT("\"diagnosticFixture\"")))
    { Error=TEXT("A Grand mandate cannot supply authority without its actual canonical bearer."); return false; }
    FOGCharacterManifestationRecord Copy;
    if (!Store.TryReadCharacterManifestation(Bearer,Found,Copy,Error)) return false;
    if (Found!=(Kind==TEXT("character_manifestation")) || (Found && Copy.ManifestationId!=Bearer))
    { Error=TEXT("The Grand mandate bearer does not match its canonical entity type."); return false; }
    // A formerly active body cannot exercise a current capability. Do not
    // infer that the seat vacates, or change any other bearer's mastery.
    if (Found && !Copy.IsLiveLifecycle()) return true;
    if (Found && !FOGCharacterProgressionService::ValidateCurrentVersionAt(Store,Copy,Tick,Error)) return false;

    FOGEntityClassRecord Mastery;
    if (!Store.TryReadEntityClass(Bearer,ClassId,Found,Mastery,Error)) return false;
    if (!Found || Mastery.OwnerEntityId!=Bearer || Mastery.ClassId!=ClassId ||
        Mastery.RecognizedWorldTick<0 || Mastery.RecognizedWorldTick>Seat.AppointedWorldTick)
    { Error=TEXT("The Grand mandate has no retained underlying Class recognition."); return false; }
    // Recognition existed on appointment. Do not treat later suppression or
    // weakness as an implicit vacancy, and do not read Crown as Grand.
    FOGWorldEventCursor Before;
    for (;;)
    {
        TArray<FOGWorldEvent> Events; FOGWorldEventCursor Next;
        if (!Store.ListWorldEventsPage(Bearer,TEXT("class.grand_appointed"),false,64,
                Before,Events,Next,Error)) return false;
        for (const auto& Event:Events)
        {
            if (Event.WorldTick<Seat.AppointedWorldTick) break;
            if (Event.WorldTick!=Seat.AppointedWorldTick || Event.PrimaryEntity!=Bearer) continue;
            TSharedPtr<FJsonObject> Receipt;
            FString RecordedClass;
            if (FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Event.PayloadJson),Receipt) && Receipt &&
                Receipt->TryGetStringField(TEXT("class"),RecordedClass) && FOGContentId(RecordedClass)==ClassId)
            { bMatches=true; return true; }
        }
        if (!Next.EventId.IsValid() || Next.WorldTick<Seat.AppointedWorldTick) break;
        if (Next.EventId==Before.EventId)
        { Error=TEXT("Grand appointment evidence pagination failed to advance."); return false; }
        Before=Next;
    }
    Error=TEXT("The active Grand mandate has no matching canonical appointment receipt.");
    return false;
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
    if (!SetGrandEventPayload(Event,&Seat,nullptr,Reason,OutError)) return false;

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
