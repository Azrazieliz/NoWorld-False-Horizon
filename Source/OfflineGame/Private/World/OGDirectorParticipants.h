#pragma once

#include "World/OGWorldStrategicEventDefinition.h"

class IOGWorldStore;

// Optional live participation for an already admitted systemic Director event.
// This supplies identities to ordinary predicates and effect operand resolution;
// it does not change the actor, grant command authority or release sealed content.
namespace OGDirectorParticipants
{
struct FRole
{
    FString Name,System;
    FOGContentId Content;
    TSharedPtr<FJsonObject> Eligible;
};
struct FPlan
{
    TSharedPtr<FJsonObject> ScopeEligible;
    TArray<FRole> Roles;
};

bool ReadPlan(const UOGWorldStrategicEventDefinition& Definition,FPlan& Plan,FString& Error);
bool Select(IOGWorldStore& Store,const FPlan& Plan,int64 Seed,FOGStrategicRuleContext& Context,
    bool& Eligible,TSharedPtr<FJsonObject>& Selection,FString& Error);
bool Recheck(IOGWorldStore& Store,const TSharedPtr<FJsonObject>& Selection,bool FirstPhase,
    FOGStrategicRuleContext& Context,bool& Eligible,FString& Error);
void Project(const FOGStrategicRuleContext& Context,const TSharedPtr<FJsonObject>& Payload,TArray<FOGEntityId>* Related=nullptr);
}
