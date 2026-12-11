#pragma once

#include "World/OGGatheringDispatch.h"
#include "World/OGWorldStateRecords.h"

namespace OGDispatchAuthored
{
bool Validate(const UOGGatheringDispatchDefinition& Definition,FString& Error);
bool Prepare(IOGWorldStore& Store,const UOGGatheringDispatchDefinition& Definition,
    FOGGatheringDispatchQuote& Quote,int64 Tick,FString& Error);
bool CheckQualification(IOGWorldStore& Store,const UOGGatheringDispatchDefinition& Definition,
    const TArray<FOGEntityId>& Participants,int64 Tick,bool& Qualified,FString& Error);
bool CaptureLaunchEvidence(IOGWorldStore& Store, const UOGGatheringDispatchDefinition& Definition,
    int64 Tick, TArray<FOGEntityId>& BeforeLaunch, FString& Error);
bool Evaluate(IOGWorldStore& Store,const FOGDispatchRecord& Order,const FOGDispatchResolutionContext& Policy,
    const FOGEntityId& HoldingOrigin,const FOGEntityId& ReceiptId,int64 Tick,bool bOffline,bool bHoldingAccess,
    const TArray<FOGEntityId>& UnavailableParticipants,
    FOGDispatchResolutionResult& Result,TOptional<EOGLocationKnowledgeLevel>& OutLocationDiscovery,
    TOptional<FOGKnowledgeFactRecord>& OutKnowledgeFact,FString& Error,
    const TSet<FOGEntityId>* LaunchBaseline = nullptr);
}
