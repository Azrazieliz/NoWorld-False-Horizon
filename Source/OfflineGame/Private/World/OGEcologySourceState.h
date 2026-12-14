#pragma once

#include "Content/OGContentId.h"
#include "Core/OGEntityId.h"

class FJsonObject;
class IOGWorldStore;
class UOGEcologyHarvestDefinition;
struct FOGWorldEvent;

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
    /** Zero Capacity is the original one-slot contract, including empty
     * legacy sites. Never infer a population from an old removed flag. */
    int64 Count=0,Capacity=0,Energy=0,EnergyCapacity=0,OccupationEpoch=0;
    FOGEntityId PopulationParent,NetworkRoot;
    /** A vacant site is not necessarily a site on which anything has ever
     * lived. A vacancy proof dies with this exact unoccupied generation. */
    FOGEntityId VacancyReceipt,ResponseReceipt;
    bool VerifyVacancy(IOGWorldStore& Store,int64 At,bool& Proven,FString& Error) const;
    bool IsQuantified() const { return Capacity>0; }

    static bool IsQualifiedSource(const FString& OriginalId);
    static FOGEntityId SourceId(const FString& OriginalId);
    bool Read(IOGWorldStore& Store, const FString& OriginalId, FString& Error);
    bool RequirePopulationStateAt(int64 Tick, FString& Error) const;
    /** One admitted member per physical harvest or directed restoration.
     * Surveying an occupied source never adds a member. */
    bool Write(IOGWorldStore& Store, bool bRemove, int64 Tick, FString& Error);
    bool SetPopulation(IOGWorldStore& Store,int64 Members,int64 Reserve,int64 Tick,FString& Error);
    /** Whole-member reserve moved out with the selected units. */
    int64 CarriedEnergy(int64 Units) const;
    void DescribeChange(const TSharedPtr<FJsonObject>& Receipt,int64 Before,int64 PriorEnergy) const;
    /** Move between exact existing sites under the caller's transaction.
     * Knowledge stays with the sites; no stock or new population is created. */
    static bool TransferOccupancy(IOGWorldStore&,FOGEcologySourceState& Origin,FOGEcologySourceState& Destination,
        int64 Tick,FString& Error);
    bool IsKnownTo(IOGWorldStore& Store, const FOGEntityId& Ruler, int64 AsOfWorldTick, bool& bKnown, FString& Error) const;
private:
    friend class UOGEcologyHarvestComponent;
    friend class FOGWorldExplorationService;
    friend class FOGWorldConstructionService;
    friend struct FOGEcologyResponse;
    bool RetainVacancy(IOGWorldStore& Store,const FOGWorldEvent& Receipt,FString& Error);
    bool Persist(IOGWorldStore& Store,bool bRemove,int64 Members,int64 Reserve,int64 Tick,FString& Error,
        const FOGEntityId* NewResponse=nullptr);
    static bool WriteInitialPopulation(IOGWorldStore&,const FString& OriginalId,const FOGEntityId& Location,
        const FOGContentId& Rule,bool Occupied,const FOGEntityId& Cause,int64 Tick,
        FOGEcologySourceState& Out,bool& Created,FString& Error,const TSharedPtr<FJsonObject>& Profile=nullptr);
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
