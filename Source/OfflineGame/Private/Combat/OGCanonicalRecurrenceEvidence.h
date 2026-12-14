#pragma once

#include "Combat/OGCanonicalRematch.h"

class FJsonObject;
struct FOGCombatHistoryView;

/** Transaction-local proof, never supplied by a caller or populated from UI. */
struct FOGRecurrenceMember
{
    FOGEntityId Original,Actual,Occurrence,Cause,Consumption,CurrentLife;
    FOGContentId Identity,Version,OriginalIdentity,OriginalVersion;
    FName Role;
    int32 Team=INDEX_NONE;
    const FOGCanonicalRecurrenceRequirement* Requirement=nullptr;
};
struct FOGRecurrenceAdmission
{
    FOGEntityId HistoricalCompletion;
    TArray<FOGRecurrenceMember> Members;
    TSharedPtr<FJsonObject> Source,EncounterSource,Evidence;
};

namespace OGCanonicalRecurrence
{
FOGEntityId AdmissionId(const FOGEntityId& Battle);
bool Resolve(IOGWorldStore& Store,const UOGCanonicalRematchDefinition& Rule,
    const FOGCombatHistoryView& Previous,const FOGTurnBattleState& Initial,int64 Tick,FOGOptionalPackageHost* Host,
    FOGRecurrenceAdmission& Out,FString& Unavailable,FString& Error);
TSharedPtr<FJsonObject> MemberEvidence(const FOGRecurrenceMember& Member);
bool Consume(IOGWorldStore& Store,const FOGRecurrenceMember& Member,const FOGEntityId& Ruler,
    const FOGEntityId& Battle,const FOGEntityId& History,int64 Tick,FString& Error);
bool MarkOpening(IOGWorldStore& Store,FOGWorldEvent& Opening,const FOGEntityId& History,FString& Error);
bool VerifyOpening(IOGWorldStore& Store,const FOGWorldEvent& Opening,
    const TSharedPtr<FJsonObject>& Payload,const FOGEntityId& Battle,FString& Error);
}
