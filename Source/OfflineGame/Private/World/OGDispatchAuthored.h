#pragma once

#include "World/OGGatheringDispatch.h"
#include "World/OGWorldStateRecords.h"

struct FOGStrategicRuleContext;
class FJsonObject;

namespace OGDispatchAuthored
{
/** Only explicit participant_N operands are roles. A text value, objective
 * identifier or predicate path that happens to contain that spelling is not. */
struct FPartyShape
{
    int32 Minimum=1;
    TArray<int32> QualificationSlots;
    TSet<FOGContentId> LinkedObjectives;
};
bool DescribePartyShape(const UOGGatheringDispatchDefinition& Definition,FPartyShape& Out,FString& Error);
bool SelectOrderedParty(IOGWorldStore& Store,const UOGGatheringDispatchDefinition& Definition,
    const FOGEntityId& Ruler,const FOGEntityId& Territory,int64 Tick,const TArray<FOGEntityId>& Available,
    TArray<FOGEntityId>& Selected,FString& Error);
bool Validate(const UOGGatheringDispatchDefinition& Definition,FString& Error);
bool Prepare(IOGWorldStore& Store,const UOGGatheringDispatchDefinition& Definition,
    FOGGatheringDispatchQuote& Quote,int64 Tick,FString& Error);
/** The issuer, location and ordered participants must resolve identically in a
 * review, an autonomous milestone and the final objective evaluation. The
 * dispatch subject itself only exists once the order has been issued. */
bool BuildContext(IOGWorldStore& Store,const FOGEntityId& Issuer,const FOGEntityId& Territory,
    const FOGEntityId& Origin,const FOGEntityId& Target,const TArray<FOGEntityId>& Participants,
    int64 Tick,FOGStrategicRuleContext& Context,FString& Error);
bool ReadIssuance(IOGWorldStore& Store,const FOGDispatchRecord& Order,
    FOGWorldDirectorScheduleRecord& Schedule,FString& Error,FOGWorldEvent* Issuance=nullptr);
bool ReadRecall(IOGWorldStore& Store,const FOGDispatchRecord& Order,const FOGEntityId& ScheduleId,
    int64 Tick,FOGWorldEvent& Recall,int64& ReviewedRevision,FString& Error);
bool SettleRecall(IOGWorldStore& Store,const FOGDispatchRecord& Order,const FOGDispatchResolutionContext& Policy,
    const FOGWorldEvent& Recall,bool bOffline,FOGDispatchResolutionResult& Result,FString& Error);
bool ReadAuthority(IOGWorldStore& Store,const FOGDispatchRecord& Order,const FOGEntityId& Territory,
    const FOGEntityId& Origin,int64 Tick,bool& Access,TArray<FOGEntityId>& Unavailable,FString& Error);
/** Resolve only the milestones actually committed for this issued mission.
 * Nonterminal reads may see unexecuted milestones at the current boundary. */
bool BindMissionEvidence(IOGWorldStore& Store,const FOGDispatchRecord& Order,const FJsonObject& Plan,
    const TSharedPtr<FJsonObject>& Mission,int64 Tick,FString& Error);
bool ReadIssuedQualification(IOGWorldStore& Store,const FOGDispatchRecord& Order,
    const FJsonObject& Plan,const TArray<FOGEntityId>& Unavailable,int64 Tick,
    bool& Qualified,TArray<FOGEntityId>& Skilled,FString& Error);
bool CheckQualification(IOGWorldStore& Store,const UOGGatheringDispatchDefinition& Definition,
    const FOGGatheringDispatchQuote& Quote,int64 Tick,bool& Qualified,FString& Error,FString* Missing=nullptr);
bool CaptureLaunchEvidence(IOGWorldStore& Store, const UOGGatheringDispatchDefinition& Definition,
    int64 Tick, TArray<FOGEntityId>& BeforeLaunch, FString& Error);
bool Evaluate(IOGWorldStore& Store,const FOGDispatchRecord& Order,const FOGDispatchResolutionContext& Policy,
    const FOGEntityId& HoldingOrigin,const FOGEntityId& ReceiptId,int64 Tick,bool bOffline,bool bHoldingAccess,
    const TArray<FOGEntityId>& UnavailableParticipants,
    FOGDispatchResolutionResult& Result,TOptional<EOGLocationKnowledgeLevel>& OutLocationDiscovery,
    TOptional<FOGKnowledgeFactRecord>& OutKnowledgeFact,FString& Error,
    const TSet<FOGEntityId>* LaunchBaseline = nullptr);
}
