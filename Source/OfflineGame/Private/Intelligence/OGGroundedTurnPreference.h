#pragma once

#include "CoreMinimal.h"

class IOGWorldStore;
class FOGTurnBattle;
class FJsonObject;
struct FOGWorldEvent;
struct FOGIntelligencePreparedJob;
struct FOGCombatCandidateEvaluationResult;

// A conditional execution is not a command. An independently reviewed
// preference refers to an actual first step by inquiry/scenario/sample only.
namespace OGGroundedTurnPreference
{
bool VerifyQuestion(const FOGIntelligencePreparedJob& Job,const TSharedPtr<FJsonObject>& Current,
    const TSharedPtr<FJsonObject>& Request,FString& Error);
bool ComparePersonal(IOGWorldStore& Store,const FOGWorldEvent& Action,const TSharedPtr<FJsonObject>& Payload,
    const FOGEntityId& Participant,const FOGEntityId& Thread,const TSharedPtr<FJsonObject>& Personal,FString& Error);
bool AttachFrontier(IOGWorldStore& Store,const FOGIntelligencePreparedJob& Job,const FOGWorldEvent& Cause,
    const FOGTurnBattle& Battle,const FOGCombatCandidateEvaluationResult& Evaluation,
    const TSharedPtr<FJsonObject>& Feedback,FString& Error);
bool Bind(IOGWorldStore& Store,const FOGIntelligencePreparedJob& Job,const TSharedPtr<FJsonObject>& Current,
    const TSharedPtr<FJsonObject>& Proposal,const TSharedPtr<FJsonObject>& State,int64 Tick,FString& Error);
}
