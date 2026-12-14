#pragma once

#include "Progression/OGCharacterAdvancementService.h"
#include "Events/OGWorldEvent.h"

struct FOGDirectedOffer
{
    FOGContentId Id;
    FString Title,Outcome,Warning;
    TArray<FName> SourceTypes;
    bool bOncePerCause=false;
};

/** Only the selected individual's already visible facts cross this boundary.
 * The source payload, predicate evidence and other roles stay in progression. */
struct FOGDirectedExperience
{
    FOGEntityId Event;
    FName Type;
    int64 WorldTick=0;
    bool bPersonalCombat=false;
    FOGLargeNumber Direct,Periodic,Healing;
};

struct FOGDirectedCost
{
    FOGContentId ResourceId;
    int64 Required=0,Available=0;
};

struct FOGDirectedCandidate
{
    FOGContentId Id;
    FOGEntityId Constituent;
    int32 Purity=0,Maturity=0,Completeness=0;
    int64 Acquired=0;
};

struct FOGDirectedRole
{
    enum class EKind : uint8 { Constituent, Learned, Primitive };
    EKind Kind=EKind::Constituent;
    FName Slot;
    FOGContentId Factor;
    int32 Minimum=1,Maximum=1;
    bool bAllowRepeat=false;
    TArray<FOGDirectedCandidate> Candidates;
    TArray<int32> Selected;
};

struct FOGDirectedReview
{
    enum class EStatus : uint8 { Inputs, AlreadyApplied, Requirements, Cost, Encounter, Ready };
    EStatus Status=EStatus::Requirements;
    FOGDirectedOffer Offer;
    FOGDirectedExperience Experience;
    FOGCharacterAdvancementRequest Request;
    TArray<FOGDirectedCost> Costs;
    TArray<FOGDirectedRole> Roles;
    TArray<int32> DonorLossBps;
    int32 RequestedLossBps=0;
    bool bInBattle=false;
    /** Opaque stale-choice guard only. Never a source of execution authority. */
    FString Witness;
};

/** Read-only player projection over the normal advancement engine. No
 * provisional execution, synthetic source receipt, second learner or XP. */
class FOGDirectedAdvancement
{
public:
    static bool ListOffers(IOGWorldStore& Store,const FOGEntityId& Owner,const FOGEntityId& Copy,int64 Tick,
        TArray<FOGDirectedOffer>& Out,FString& Error);
    static bool ReadExperiencePage(IOGWorldStore& Store,const FOGEntityId& Owner,const FOGEntityId& Copy,
        const FOGContentId& Definition,FName Type,int64 Tick,const FOGWorldEventCursor& Before,int32 Limit,
        TArray<FOGDirectedExperience>& Out,FOGWorldEventCursor& Next,FString& Error);
    static bool Review(IOGWorldStore& Store,FOGOptionalPackageHost* Host,const FOGCharacterAdvancementRequest& Request,
        int64 Tick,FOGDirectedReview& Out,FString& Error);
    static FString CommandPayload(const FOGDirectedReview& Review);
    static bool CheckCommand(IOGWorldStore& Store,FOGOptionalPackageHost* Host,const FOGCharacterAdvancementRequest& Request,
        int64 Tick,const FString& Raw,const TSharedPtr<FJsonObject>& Payload,bool& Reviewed,FString& Error);
    static bool ReadOutcome(IOGWorldStore& Store,const FOGDirectedReview& Review,const FOGEntityId& CommandReceipt,
        int64 Tick,FString& Error);
private:
    static bool CollectInputs(IOGWorldStore& Store,const UOGCharacterAdvancementDefinition& Rule,
        const FOGCharacterAdvancementRequest& Request,int64 Tick,TArray<FOGDirectedRole>& Out,
        bool& Complete,FJsonObject& Evidence,FString& Error);
};
