#pragma once

#include "CoreMinimal.h"
#include "Persistence/OGWorldStore.h"
#include "Progression/OGProgressionRecords.h"

/**
 * Class recognition is downstream of actual mastery supplied by validated
 * capability/content logic. Multiple Classes and multiple Crown bearers may
 * coexist. Grand remains a unique metaphysical seat per canonical Class.
 */
class OFFLINEGAME_API FOGClassRecognitionService
{
public:
    explicit FOGClassRecognitionService(IOGWorldStore& InStore)
        : Store(InStore)
    {
    }

    bool RecognizeClass(
        const FOGEntityClassRecord& ClassState,
        FString& OutError);

    bool AppointGrandSeat(
        const FOGContentId& ClassId,
        const FOGEntityId& BearerEntityId,
        int64 WorldTick,
        const FString& MandateStateJson,
        FString& OutError);

    /** Read actual currently granted office authority, not Crown mastery.
     * This observes a seat without vacating, transferring or appointing it. */
    static bool ReadActiveMandateAt(const IOGWorldStore& Store,const FOGContentId& ClassId,
        const FOGEntityId& Bearer,int64 Tick,bool& bMatches,FString& Error);

    /** Read the exact current office revision, including an attested vacancy.
     * An empty transition is possible only when the Class has no office history. */
    static bool ReadGrandOfficeAt(const IOGWorldStore& Store,const FOGContentId& ClassId,int64 Tick,
        bool& bFound,FOGGrandClassSeatRecord& Seat,FOGEntityId& Transition,int64& TransitionTick,FString& Error);

    bool VacateGrandSeat(
        const FOGContentId& ClassId,
        int64 WorldTick,
        FName Reason,
        FString& OutError);

private:
    friend class FOGCharacterAdvancementService;
    /** A paid, qualified advancement may transfer an occupied seat by
     * vacating and appointing inside one transaction. A stale mandate cannot
     * displace an intervening bearer or updated office. */
    bool SettleQualifiedSuccession(const FOGContentId& ClassId,const FOGEntityId& Successor,
        const FOGEntityId& Incumbent,const FOGEntityId& ExpectedMandate,const FOGEntityId& SourceEvent,
        const FOGEntityId& Qualification,FName Reason,int64 Tick,const FString& MandateJson,
        FOGEntityId& Vacancy,FOGEntityId& Appointment,FString& Error);
    IOGWorldStore& Store;
};
