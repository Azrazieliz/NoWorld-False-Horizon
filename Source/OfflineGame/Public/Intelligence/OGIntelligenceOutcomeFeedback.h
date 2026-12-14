#pragma once

#include "CoreMinimal.h"
#include "Core/OGEntityId.h"

class IOGWorldStore;
class FJsonObject;
struct FOGWorldEvent;

// Read-only evidence projection over the existing canonical effect ledger.
// No simulation, learning weights, new state authority or inferred success.
class OFFLINEGAME_API FOGIntelligenceOutcomeFeedback
{
public:
    /** Empty unless the source proves the exact sponsoring actor and
     * production object, including non-owner-addressed shipment receipts. */
    static bool ReadIssuedOutcome(IOGWorldStore& Store,const FOGWorldEvent& Cause,int64 Tick,
        FOGEntityId& Sponsor,TSharedPtr<FJsonObject>& Result,FString& Error);
    static bool AddressIssuedOutcome(IOGWorldStore& Store,const FOGWorldEvent& Cause,int64 Tick,
        FOGEntityId& Sponsor,FString& Error);
    static bool RecallIssuedOutcome(IOGWorldStore& Store,const FOGEntityId& Sponsor,const FString& EffectKind,
        const FOGEntityId& Issued,int64 IssuedTick,int64 Tick,TSharedPtr<FJsonObject>& Result,FString& Error);
    static bool ProjectNode(IOGWorldStore& Store,const FOGEntityId& Node,const FOGEntityId& Job,
        const FOGEntityId& Thread,const FOGEntityId& Perspective,int64 Tick,bool bWorldAuthor,
        int32& RemainingEffects,const FOGWorldEvent* CurrentCause,TSharedPtr<FJsonObject>& Out,FString& Error);
};
