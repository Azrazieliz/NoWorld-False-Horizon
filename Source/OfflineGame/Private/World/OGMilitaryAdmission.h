#pragma once

#include "World/OGMilitaryExecutionDefinition.h"

class IOGWorldStore;
class FJsonObject;
struct FOGWarOrderRecord;

/** Rejoin the original order at the point an existing military operation
 * can first spend or reserve. This does not grant authority or resolve an
 * already paid engagement. Denial is ordinary gameplay, not a store error. */
namespace OGMilitaryAdmission
{
    bool DecodeOrder(IOGWorldStore& Store,const FOGWarOrderRecord& Order,
        FOGMilitaryOperationRequest& Out,FString& Error);
    bool Admit(IOGWorldStore& Store,const FOGMilitaryOperationRequest& Request,
        const TArray<FOGArmyRecord>& Own,int64 At,const TSharedPtr<FJsonObject>& Enrollment,
        FString& Denied,FString& Error);
    bool Continue(IOGWorldStore& Store,const FOGEntityId& Operation,const TSharedPtr<FJsonObject>& State,
        const TArray<FOGArmyRecord>& Own,int64 At,FString& Denied,FString& Error);
    /** Scope lookup does not prove a grant; callers still verify authority. */
    bool EnrolledScope(const TSharedPtr<FJsonObject>& State,const FOGArmyRecord& Army,FOGEntityId& Out);
}
