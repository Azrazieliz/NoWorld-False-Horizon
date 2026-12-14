#include "Progression/OGClassRecognitionService.h"

#include "Events/OGWorldEvent.h"
#include "Progression/OGCharacterProgressionService.h"
#include "World/OGCharacterWorldStateService.h"
#include "Misc/ScopeExit.h"
#include "Misc/LexFromString.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"

namespace
{
// The normalized seat is a projection of this append-only office history.
// A random event GUID is a paging cursor, not causal order within one tick.
// Older, uniquely dated receipts remain readable; a same-tick ambiguity in
// legacy history cannot be manufactured into a positive mandate.
struct FGrandChronology
{
    FOGWorldEvent Latest;
    TSharedPtr<FJsonObject> LatestPayload;
    int64 LatestOrdinal=0;
    bool bAmbiguousLatest=false;
};

bool CheckGrandChronology(const IOGWorldStore& Store, const FOGContentId& ClassId,
    int64 Tick, FString& Error,FGrandChronology* Out=nullptr)
{
    FGrandChronology History;
    struct FOfficeEdge { int64 Tick=0; FOGEntityId Receipt,Previous; bool bLinked=false; };
    TMap<int64,FOfficeEdge> Edges;
    int64 LatestLegacyTick=-1; FOGEntityId LegacyHead; bool LegacyTie=false;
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
            for (const FOGWorldEvent& Event : Events)
            {
                TSharedPtr<FJsonObject> Payload;
                FString RecordedClass;
                if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Event.PayloadJson), Payload) ||
                    !Payload.IsValid() || !Payload->HasTypedField<EJson::String>(TEXT("class")) ||
                    !Payload->TryGetStringField(TEXT("class"), RecordedClass) ||
                    !FOGContentId(RecordedClass).IsValid())
                {
                    Error = TEXT("Malformed retained Grand chronology; historical evidence requires recovery.");
                    return false;
                }
                if (FOGContentId(RecordedClass)!=ClassId) continue;
                if (!Event.EventId.IsValid() || Event.EventType!=Type || !Event.PrimaryEntity.IsValid() ||
                    Event.WorldTick < 0 || Tick < Event.WorldTick)
                {
                    Error = TEXT("Grand lifecycle cannot predate or contradict retained Class chronology.");
                    return false;
                }
                int64 Ordinal=0;
                if (Payload->HasField(TEXT("grand_transition_ordinal_exact")))
                {
                    FString Exact;
                    if (!Payload->HasTypedField<EJson::String>(TEXT("grand_transition_ordinal_exact")) ||
                        !Payload->TryGetStringField(TEXT("grand_transition_ordinal_exact"),Exact) ||
                        !LexTryParseString(Ordinal,*Exact) || Ordinal<=0 || Exact!=LexToString(Ordinal) ||
                        Edges.Contains(Ordinal))
                    { Error=TEXT("Grand transition ordering is malformed or duplicated."); return false; }
                    FOfficeEdge Edge; Edge.Tick=Event.WorldTick; Edge.Receipt=Event.EventId;
                    if (Payload->HasField(TEXT("previous_grand_transition_id")))
                    {
                        FString Prior;
                        if (!Payload->HasTypedField<EJson::String>(TEXT("previous_grand_transition_id")) ||
                            !Payload->TryGetStringField(TEXT("previous_grand_transition_id"),Prior) ||
                            (!Prior.IsEmpty() && (!FGuid::Parse(Prior,Edge.Previous.Value) || !Edge.Previous.IsValid() ||
                                Edge.Previous==Edge.Receipt || Edge.Previous.ToString()!=Prior)))
                        { Error=TEXT("Grand transition has invalid predecessor evidence."); return false; }
                        Edge.bLinked=true;
                    }
                    Edges.Add(Ordinal,MoveTemp(Edge));
                }
                else
                {
                    if (Payload->HasField(TEXT("previous_grand_transition_id")))
                    { Error=TEXT("A linked Grand transition is missing its exact ordinal."); return false; }
                    if (Event.WorldTick>LatestLegacyTick)
                    { LatestLegacyTick=Event.WorldTick; LegacyHead=Event.EventId; LegacyTie=false; }
                    else if (Event.WorldTick==LatestLegacyTick) LegacyTie=true;
                }
                if (!History.Latest.EventId.IsValid() || Event.WorldTick>History.Latest.WorldTick ||
                    (Event.WorldTick==History.Latest.WorldTick && Ordinal>History.LatestOrdinal))
                {
                    History.Latest=Event; History.LatestPayload=Payload; History.LatestOrdinal=Ordinal;
                    History.bAmbiguousLatest=false;
                }
                else if (Event.WorldTick==History.Latest.WorldTick && Ordinal==0 && History.LatestOrdinal==0)
                    History.bAmbiguousLatest=true;
            }
            if (!Next.EventId.IsValid()) break;
            if (Before.EventId.IsValid() && (Next.WorldTick>Before.WorldTick ||
                (Next.WorldTick==Before.WorldTick && Next.EventId.ToString()>=Before.EventId.ToString())))
            {
                Error = TEXT("Grand history pagination failed to advance.");
                return false;
            }
            Before = Next;
        }
    }
    TArray<int64> Ordinals;
    Edges.GenerateKeyArray(Ordinals); Ordinals.Sort();
    int64 PreviousOrdinal=0,PreviousTick=LatestLegacyTick;
    FOGEntityId PreviousReceipt=LegacyHead; bool Linked=false;
    for (const int64 Ordinal:Ordinals)
    {
        const auto& Edge=Edges.FindChecked(Ordinal);
        if (PreviousOrdinal==MAX_int64 || Ordinal!=PreviousOrdinal+1 || Edge.Tick<PreviousTick ||
            (Linked && !Edge.bLinked) ||
            (Edge.bLinked && (Edge.Previous!=PreviousReceipt || (!PreviousOrdinal && LegacyTie))))
        { Error=TEXT("Grand transition history has a gap or reversed causal order."); return false; }
        PreviousOrdinal=Ordinal; PreviousTick=Edge.Tick; PreviousReceipt=Edge.Receipt; Linked=Edge.bLinked;
    }
    if (History.bAmbiguousLatest)
    { Error=TEXT("Legacy Grand transitions at the same tick do not prove a unique current office."); return false; }
    if (Out) *Out=MoveTemp(History);
    return true;
}

bool MatchesGrandSeatReceipt(const FGrandChronology& History,const FOGGrandClassSeatRecord& Seat)
{
    if (!History.Latest.EventId.IsValid() || !History.LatestPayload ||
        (History.Latest.EventType!=TEXT("class.grand_appointed") &&
         History.Latest.EventType!=TEXT("class.grand_mandate_updated")) ||
        History.Latest.PrimaryEntity!=Seat.BearerEntityId || History.Latest.WorldTick<Seat.AppointedWorldTick)
        return false;
    const auto& Receipt=*History.LatestPayload;
    FString Bearer,Appointment,State,Mandate;
    return Receipt.HasTypedField<EJson::String>(TEXT("bearer_entity_id")) &&
        Receipt.TryGetStringField(TEXT("bearer_entity_id"),Bearer) && Bearer==Seat.BearerEntityId.ToString() &&
        Receipt.HasTypedField<EJson::String>(TEXT("appointment_world_tick_exact")) &&
        Receipt.TryGetStringField(TEXT("appointment_world_tick_exact"),Appointment) && Appointment==LexToString(Seat.AppointedWorldTick) &&
        Receipt.HasTypedField<EJson::String>(TEXT("seat_state")) &&
        Receipt.TryGetStringField(TEXT("seat_state"),State) && State==Seat.SeatState.ToString() &&
        Receipt.HasTypedField<EJson::String>(TEXT("mandate_state_json")) &&
        Receipt.TryGetStringField(TEXT("mandate_state_json"),Mandate) &&
        Mandate.Equals(Seat.MandateStateJson,ESearchCase::CaseSensitive) &&
        (History.Latest.EventType!=TEXT("class.grand_appointed") || History.Latest.WorldTick==Seat.AppointedWorldTick);
}

bool SetGrandEventPayload(FOGWorldEvent& Event,const FOGGrandClassSeatRecord* Before,
    const FOGGrandClassSeatRecord* After,FName Reason,int64 Ordinal,const FOGEntityId& Previous,FString& Error)
{
    if (Ordinal<=0)
    { Error=TEXT("Grand transition requires a positive exact causal ordinal."); return false; }
    const FOGGrandClassSeatRecord& Seat=After?*After:*Before;
    const TSharedRef<FJsonObject> Payload = MakeShared<FJsonObject>();
    Payload->SetStringField(TEXT("class"),Seat.ClassId.ToString());
    Payload->SetStringField(TEXT("grand_transition_ordinal_exact"),LexToString(Ordinal));
    Payload->SetStringField(TEXT("previous_grand_transition_id"),Previous.IsValid()?Previous.ToString():FString());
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

    FGrandChronology History;
    if (!CheckGrandChronology(Store, ClassId, WorldTick, OutError,&History)) return false;
    if (History.LatestOrdinal==MAX_int64)
    { OutError=TEXT("Grand transition ordinal exceeds its persisted exact representation."); return false; }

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

    if (!bClassFound || ClassState.OwnerEntityId!=BearerEntityId || ClassState.ClassId!=ClassId ||
        ClassState.RecognizedWorldTick<0 || ClassState.UpdatedWorldTick<ClassState.RecognizedWorldTick ||
        ClassState.AttainedTier !=
            FName(TEXT("crown")) ||
        WorldTick < ClassState.RecognizedWorldTick ||
        WorldTick < ClassState.UpdatedWorldTick)
    {
        OutError =
            TEXT("Grand appointment requires already attained Crown mastery of the canonical Class at the requested tick.");
        return false;
    }

    FOGWorldIndividualView Person;
    if (!FOGCharacterWorldStateService::ReadIndividualAt(Store,BearerEntityId,WorldTick,Person,OutError)) return false;
    if (Person.LifeState!=TEXT("alive"))
    { OutError=TEXT("A Grand appointment requires the actual continuing individual."); return false; }
    if (Person.EntityKind==TEXT("character_manifestation"))
    {
        FOGCharacterManifestationRecord Copy; bool HasCopy=false;
        if (!Store.TryReadCharacterManifestation(BearerEntityId,HasCopy,Copy,OutError)) return false;
        if (!HasCopy || !Copy.IsLiveLifecycle() || !FOGCharacterProgressionService::ValidateCurrentVersionAt(Store,Copy,WorldTick,OutError))
        { if (OutError.IsEmpty()) OutError=TEXT("The proposed Grand bearer is not a current Manifestation."); return false; }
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

    if (bExistingSeat && !MatchesGrandSeatReceipt(History,ExistingSeat))
    { OutError=TEXT("Existing Grand mandate is not the latest attested office state."); return false; }
    if (!bExistingSeat && History.Latest.EventId.IsValid() && History.Latest.EventType!=TEXT("class.grand_vacated"))
    { OutError=TEXT("Grand appointment cannot replace missing but still attested office state."); return false; }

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
        !ExistingSeat.MandateStateJson.Equals(Seat.MandateStateJson,ESearchCase::CaseSensitive))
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
        if (!SetGrandEventPayload(Event,bExistingSeat?&ExistingSeat:nullptr,&Seat,NAME_None,History.LatestOrdinal+1,History.Latest.EventId,OutError)) return false;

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

bool FOGClassRecognitionService::ReadGrandOfficeAt(const IOGWorldStore& Store,const FOGContentId& ClassId,
    int64 Tick,bool& bFound,FOGGrandClassSeatRecord& Seat,FOGEntityId& Transition,int64& TransitionTick,FString& Error)
{
    bFound=false; Seat={}; Transition={}; TransitionTick=-1;
    if (!Store.IsOpen() || !ClassId.IsValid() || Tick<0)
    { Error=TEXT("Grand office requires an exact Class and observation tick."); return false; }
    FGrandChronology History;
    if (!CheckGrandChronology(Store,ClassId,Tick,Error,&History) ||
        !Store.TryReadGrandClassSeat(ClassId,bFound,Seat,Error)) return false;
    if (bFound)
    {
        if (Seat.ClassId!=ClassId || Seat.AppointedWorldTick<0 || Seat.AppointedWorldTick>Tick ||
            !MatchesGrandSeatReceipt(History,Seat))
        { Error=TEXT("The current Grand office differs from its latest canonical transition."); return false; }
    }
    else if (History.Latest.EventId.IsValid() && History.Latest.EventType!=TEXT("class.grand_vacated"))
    { Error=TEXT("Grand office is absent despite its attested retained bearer."); return false; }
    if (History.Latest.EventId.IsValid())
    {
        Transition=History.Latest.EventId;
        TransitionTick=History.Latest.WorldTick;
    }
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
    FGrandChronology History;
    if (!CheckGrandChronology(Store,ClassId,Tick,Error,&History)) return false;
    bool Found=false; FOGGrandClassSeatRecord Seat;
    if (!Store.TryReadGrandClassSeat(ClassId,Found,Seat,Error)) return false;
    if (!Found)
    {
        if (!History.Latest.EventId.IsValid() || History.Latest.EventType==TEXT("class.grand_vacated")) return true;
        Error=TEXT("Grand office state is missing despite an attested retained bearer."); return false;
    }
    if (!MatchesGrandSeatReceipt(History,Seat))
    { Error=TEXT("Grand office state differs from its latest canonical transition receipt."); return false; }
    if (Seat.SeatState!=TEXT("active") || Seat.BearerEntityId!=Bearer) return true;
    if (Seat.ClassId!=ClassId || Seat.AppointedWorldTick<0 || Seat.AppointedWorldTick>Tick)
    { Error=TEXT("The current Grand mandate has no valid appointment at this tick."); return false; }

    FOGWorldIndividualView Person;
    if (!FOGCharacterWorldStateService::ReadIndividualAt(Store,Bearer,Tick,Person,Error)) return false;
    // Neither 0 HP, captivity nor ordinary incapacity is evidence of death or
    // loss of office. A real inactive life cannot wield the mandate, however.
    if (Person.LifeState!=TEXT("alive")) return true;
    FOGCharacterManifestationRecord Copy;
    if (!Store.TryReadCharacterManifestation(Bearer,Found,Copy,Error)) return false;
    if (Found!=(Person.EntityKind==TEXT("character_manifestation")) || (Found && Copy.ManifestationId!=Bearer))
    { Error=TEXT("The Grand mandate bearer does not match its canonical entity type."); return false; }
    // A formerly active body cannot exercise a current capability. Do not
    // infer that the seat vacates, or change any other bearer's mastery.
    if (Found && !Copy.IsLiveLifecycle()) return true;
    if (Found && !FOGCharacterProgressionService::ValidateCurrentVersionAt(Store,Copy,Tick,Error)) return false;

    FOGEntityClassRecord Mastery;
    if (!Store.TryReadEntityClass(Bearer,ClassId,Found,Mastery,Error)) return false;
    if (!Found || Mastery.OwnerEntityId!=Bearer || Mastery.ClassId!=ClassId ||
        Mastery.RecognizedWorldTick<0 || Mastery.RecognizedWorldTick>Seat.AppointedWorldTick ||
        Mastery.UpdatedWorldTick<Mastery.RecognizedWorldTick || Mastery.UpdatedWorldTick>Tick)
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
            FString RecordedClass,RecordedBearer,Appointment,State,Mandate;
            if (FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Event.PayloadJson),Receipt) && Receipt &&
                Receipt->HasTypedField<EJson::String>(TEXT("class")) &&
                Receipt->TryGetStringField(TEXT("class"),RecordedClass) && FOGContentId(RecordedClass)==ClassId &&
                Receipt->HasTypedField<EJson::String>(TEXT("bearer_entity_id")) &&
                Receipt->TryGetStringField(TEXT("bearer_entity_id"),RecordedBearer) && RecordedBearer==Bearer.ToString() &&
                Receipt->HasTypedField<EJson::String>(TEXT("appointment_world_tick_exact")) &&
                Receipt->TryGetStringField(TEXT("appointment_world_tick_exact"),Appointment) && Appointment==LexToString(Seat.AppointedWorldTick) &&
                Receipt->HasTypedField<EJson::String>(TEXT("seat_state")) &&
                Receipt->TryGetStringField(TEXT("seat_state"),State) && State==TEXT("active") &&
                Receipt->HasTypedField<EJson::String>(TEXT("mandate_state_json")) &&
                Receipt->TryGetStringField(TEXT("mandate_state_json"),Mandate))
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

    FGrandChronology History;
    if (!CheckGrandChronology(Store, ClassId, WorldTick, OutError,&History)) return false;
    if (History.LatestOrdinal==MAX_int64)
    { OutError=TEXT("Grand transition ordinal exceeds its persisted exact representation."); return false; }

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
    if (!MatchesGrandSeatReceipt(History,Seat))
    { OutError=TEXT("Grand vacancy requires its latest attested office state."); return false; }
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
    if (!SetGrandEventPayload(Event,&Seat,nullptr,Reason,History.LatestOrdinal+1,History.Latest.EventId,OutError)) return false;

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

bool FOGClassRecognitionService::SettleQualifiedSuccession(const FOGContentId& ClassId,const FOGEntityId& Successor,
    const FOGEntityId& Incumbent,const FOGEntityId& ExpectedMandate,const FOGEntityId& SourceEvent,
    const FOGEntityId& Qualification,FName Reason,int64 Tick,const FString& MandateJson,
    FOGEntityId& Vacancy,FOGEntityId& Appointment,FString& Error)
{
    Vacancy={}; Appointment={};
    if (!Store.IsWriteTransactionActive() || !ClassId.IsValid() || !Successor.IsValid() || !Incumbent.IsValid() ||
        Successor==Incumbent || !ExpectedMandate.IsValid() || !SourceEvent.IsValid() || !Qualification.IsValid() ||
        Reason.IsNone() || Tick<0)
    { Error=TEXT("Grand succession requires the actual qualified owner transaction and exact predecessor."); return false; }
    bool Found=false;
    FOGWorldEvent Cause,Proof;
    const auto Mentions=[](const FOGWorldEvent& Event,const FOGEntityId& Entity)
    { return Event.PrimaryEntity==Entity || Event.RelatedEntities.Contains(Entity); };
    if (!Store.TryReadWorldEvent(SourceEvent,Found,Cause,Error) || !Found ||
        !Mentions(Cause,Successor) || !Mentions(Cause,Incumbent) || Cause.WorldTick<0 || Cause.WorldTick>Tick ||
        !Store.TryReadWorldEvent(Qualification,Found,Proof,Error) || !Found ||
        Proof.EventType!=TEXT("character.advancement_qualified") || Proof.PrimaryEntity!=Successor ||
        Proof.WorldTick!=Tick || !Proof.RelatedEntities.Contains(SourceEvent))
    { if (Error.IsEmpty()) Error=TEXT("Grand succession lacks its retained qualification and causal participants."); return false; }
    if (!Store.BeginTransaction(Error)) return false;
    bool Committed=false;
    ON_SCOPE_EXIT
    {
        if (!Committed) { FString RollbackError; Store.RollbackTransaction(RollbackError); }
    };
    FGrandChronology History;
    FOGGrandClassSeatRecord Seat;
    if (!CheckGrandChronology(Store,ClassId,Tick,Error,&History) ||
        !Store.TryReadGrandClassSeat(ClassId,Found,Seat,Error) || !Found ||
        !MatchesGrandSeatReceipt(History,Seat) || Seat.BearerEntityId!=Incumbent ||
        History.Latest.EventId!=ExpectedMandate || Cause.WorldTick<History.Latest.WorldTick)
    { if (Error.IsEmpty()) Error=TEXT("The cited predecessor is not the latest attested Grand office."); return false; }
    TSharedPtr<FJsonObject> Mandate;
    if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(MandateJson),Mandate) || !Mandate)
    { Error=TEXT("The qualified Grand succession mandate is malformed."); return false; }
    if (!VacateGrandSeat(ClassId,Tick,Reason,Error)) return false;
    FGrandChronology Vacated;
    if (!CheckGrandChronology(Store,ClassId,Tick,Error,&Vacated) ||
        Vacated.Latest.EventType!=TEXT("class.grand_vacated") || Vacated.Latest.PrimaryEntity!=Incumbent ||
        Vacated.Latest.WorldTick!=Tick || Vacated.LatestOrdinal!=History.LatestOrdinal+1)
    { if (Error.IsEmpty()) Error=TEXT("Grand succession lost its exact vacancy receipt."); return false; }
    Mandate->SetStringField(TEXT("grand_succession_source_event_id"),SourceEvent.ToString());
    Mandate->SetStringField(TEXT("grand_succession_previous_bearer_id"),Incumbent.ToString());
    Mandate->SetStringField(TEXT("grand_succession_previous_mandate_receipt_id"),ExpectedMandate.ToString());
    Mandate->SetStringField(TEXT("grand_succession_vacancy_receipt_id"),Vacated.Latest.EventId.ToString());
    FString Serialized;
    if (!FJsonSerializer::Serialize(Mandate.ToSharedRef(),TJsonWriterFactory<>::Create(&Serialized)))
    { Error=TEXT("Cannot retain the exact Grand succession proof."); return false; }
    // Ordinary appointment still enforces the successor's actual Crown
    // mastery. Failure rolls back the vacancy and every outer paid operation.
    if (!AppointGrandSeat(ClassId,Successor,Tick,Serialized,Error)) return false;
    FGrandChronology Appointed;
    if (!CheckGrandChronology(Store,ClassId,Tick,Error,&Appointed) ||
        Appointed.Latest.EventType!=TEXT("class.grand_appointed") || Appointed.Latest.PrimaryEntity!=Successor ||
        Appointed.Latest.WorldTick!=Tick || Appointed.LatestOrdinal!=Vacated.LatestOrdinal+1 ||
        !Store.TryReadGrandClassSeat(ClassId,Found,Seat,Error) || !Found ||
        !MatchesGrandSeatReceipt(Appointed,Seat) || Seat.MandateStateJson!=Serialized)
    { if (Error.IsEmpty()) Error=TEXT("Grand succession lost its attested new office."); return false; }
    if (!Store.CommitTransaction(Error)) return false;
    Committed=true; Vacancy=Vacated.Latest.EventId; Appointment=Appointed.Latest.EventId;
    return true;
}
