#pragma once

#include "CoreMinimal.h"
#include "Core/OGEntityId.h"
#include "Content/OGContentId.h"

class IOGWorldStore;
class FOGOptionalPackageHost;
struct FOGStrategicRuleContext;

struct OFFLINEGAME_API FOGDispatchCandidate
{
    FName Id;
    FOGEntityId ContentAdmissionId;
    FOGEntityId TerritoryId;
    TArray<FOGEntityId> Participants;
};

struct OFFLINEGAME_API FOGDispatchInquiryGrant
{
    int32 MaximumCandidates=32;
    int32 MaximumParticipantSelections=256;
    int32 MaximumEvidenceBytes=1048576;
};

/** Projects the existing owner's actual Dispatch command authority. This is
 * present launch admission, not a simulator or prediction of mission success.
 * Source choices and participant identities come from the already revalidated
 * intelligence context, never a global hidden roster or arbitrary definition. */
class OFFLINEGAME_API FOGDispatchCandidateEvaluation
{
public:
    static bool Evaluate(IOGWorldStore& Store,FOGOptionalPackageHost* Host,
        const FOGStrategicRuleContext& Perspective,const TSharedPtr<FJsonObject>& RetainedContext,
        const TArray<FOGDispatchCandidate>& Candidates,const FOGDispatchInquiryGrant& Grant,
        TSharedPtr<FJsonObject>& Out,FString& Error);
    /** Existing owned order receipts/report summaries, without RNG seed,
     * hidden resolver payload, or a fabricated objective completion. */
    static bool ProjectOwnedOrders(IOGWorldStore& Store,const FOGEntityId& Owner,int64 Tick,
        int32 MaximumOrders,TSharedPtr<FJsonObject>& Out,FString& Error);
    static bool ProjectOwnedParticipants(IOGWorldStore& Store,const FOGEntityId& Owner,int64 Tick,
        int32 MaximumParticipants,TSharedPtr<FJsonObject>& Out,FString& Error);
};
