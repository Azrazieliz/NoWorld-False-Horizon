#pragma once

#include "Content/OGContentId.h"
#include "Core/OGEntityId.h"

class FJsonObject;
class IOGWorldStore;
class UOGEcologyHarvestDefinition;

/** WorldStore state for one exact authored population member. Legacy source IDs keep their original UUID mapping. */
struct FOGEcologySourceState
{
    FOGEntityId Id, Location;
    FOGContentId HarvestRule;
    TSharedPtr<FJsonObject> Payload;
    int64 ReadRevision = 0;
    bool bReadFound = false;
    TOptional<int64> LastPopulationMutationTick;
    int64 PopulationRevision=0;
    bool bRemoved = false;
    FName RecordKind;

    static bool IsQualifiedSource(const FString& OriginalId);
    static FOGEntityId SourceId(const FString& OriginalId);
    bool Read(IOGWorldStore& Store, const FString& OriginalId, FString& Error);
    bool RequirePopulationStateAt(int64 Tick, FString& Error) const;
    bool Write(IOGWorldStore& Store, bool bRemove, int64 Tick, FString& Error);
    /** Move between exact existing sites under the caller's transaction.
     * Knowledge stays with the sites; no stock or new population is created. */
    static bool TransferOccupancy(IOGWorldStore&,FOGEcologySourceState& Origin,FOGEcologySourceState& Destination,
        int64 Tick,FString& Error);
    bool IsKnownTo(IOGWorldStore& Store, const FOGEntityId& Ruler, int64 AsOfWorldTick, bool& bKnown, FString& Error) const;
private:
    friend class UOGEcologyHarvestComponent;
    friend class FOGWorldExplorationService;
    friend class FOGWorldConstructionService;
    static bool WriteInitialPopulation(IOGWorldStore&,const FString& OriginalId,const FOGEntityId& Location,
        const FOGContentId& Rule,bool Occupied,const FOGEntityId& Cause,int64 Tick,
        FOGEcologySourceState& Out,bool& Created,FString& Error);
#if WITH_DEV_AUTOMATION_TESTS
    friend class FOGEcologySourceTransactionTest;
#endif
    static bool Survey(IOGWorldStore& Store, const FString& OriginalId,
        const UOGEcologyHarvestDefinition& Definition, const FOGEntityId& Ruler,
        const FOGEntityId& Observer, int64 Tick, FString& Error);
    static bool WriteObservedSurvey(IOGWorldStore& Store, const FString& OriginalId, const FOGEntityId& Location,
        const FOGContentId& Rule, const FOGEntityId& Ruler, const FOGEntityId& Observer,
        int64 Tick, FString& Error);
};
