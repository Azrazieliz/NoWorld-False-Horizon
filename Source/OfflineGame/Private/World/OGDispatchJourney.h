#pragma once
#include "World/OGDispatchJourneyDefinition.h"

class FJsonObject;
class UOGWorldExplorationDefinition;
struct FOGDispatchNavigation;

/** Private, synchronous permit: never accepted on the public exploration
 * request, never reconstructed from user-provided flags. */
struct FOGDispatchPassage
{
    FOGEntityId DispatchId;
    FString Fingerprint;
    bool bReturning=false;
    FString Blocked;
};

class FOGDispatchJourney
{
public:
    static bool Quote(IOGWorldStore&,const UOGDispatchJourneyDefinition&,FOGGatheringDispatchQuote&,
        int64 At,const TSharedPtr<FJsonObject>& Plan,FString& Error);
    static bool Depart(IOGWorldStore&,const FOGEntityId& OrderId,const FOGEntityId& Issuance,
        int64 At,FString& Error);
    static bool AtObjective(IOGWorldStore&,const FOGDispatchRecord&,const TSharedPtr<FJsonObject>& Plan,
        int64 At,bool& Present,TArray<FOGEntityId>& Arrivals,FString& Error);
    static bool VerifyMilestones(IOGWorldStore&,const FOGDispatchRecord&,const TSharedRef<FJsonObject>& Verified,
        int64 At,FString& Error);
    static bool InvalidateReview(IOGWorldStore&,const FOGEntityId& Order,const FOGEntityId& Operation,
        int64 At,FString& Error);
    static bool Withdraw(IOGWorldStore&,const FOGDispatchRecord&,const FOGEntityId& Cause,
        int64 At,FString& Error);
    static bool Close(IOGWorldStore&,const FOGDispatchRecord&,int64 At,bool Recalled,
        FOGDispatchResolutionResult&,FString& Error);
    static bool Review(IOGWorldStore&,const FOGDispatchRecord&,int64 At,FOGDispatchReview&,FString& Error);
    static bool CheckOperation(IOGWorldStore&,const TSharedPtr<FJsonObject>& State,const FOGEntityId& Operation,
        int64 At,bool& Current,FString& Error);
    static bool ReadNavigation(IOGWorldStore&,const FOGWorldPresenceRecord&,int64 At,
        FOGDispatchNavigation& Out,FString& Error);
private:
    static bool Board(IOGWorldStore&,const FOGDispatchRecord&,const TSharedPtr<FJsonObject>& Seat,
        const FOGEntityId& Cause,int64 At,bool Returning,FString& Blocked,FString& Error);
};
