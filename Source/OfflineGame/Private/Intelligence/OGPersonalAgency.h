#pragma once

#include "CoreMinimal.h"
#include "Core/OGEntityId.h"

class FJsonObject;
class IOGWorldStore;
class FOGOptionalPackageHost;
class UOGIndividualAutonomyDefinition;
class UOGIntelligenceDefinition;
struct FOGIntelligencePreparedJob;
struct FOGStrategicRuleContext;
struct FOGWorldEvent;
struct FOGIndividualActionChoice;
namespace OGIndividualDecision { struct FPolicy; }

// An approved psychological intention can break a tie in the individual's
// existing decision. It never schedules a command, selects a player body,
// grants access to a person or authorizes a gameplay effect.
namespace OGPersonalAgency
{
using FDocument=TSharedPtr<FJsonObject>;
struct FConsideration
{
    FOGEntityId Actor,Receipt;
    FDocument Candidate;
    int64 SettledTick=-1;
};

bool Enrollment(IOGWorldStore& Store,const UOGIntelligenceDefinition& Definition,const FOGWorldEvent& Event,
    int64 Tick,FOGEntityId& Actor,FString& Error);
bool OpenProfile(IOGWorldStore& Store,const UOGIntelligenceDefinition& Psychology,const FOGEntityId& Actor,
    int64 Tick,FOGOptionalPackageHost* Host,UOGIndividualAutonomyDefinition*& Definition,
    FDocument& State,FOGStrategicRuleContext& Context,FString& Error);
bool CurrentSource(const FDocument& Settlement,FOGOptionalPackageHost* Host,bool& Current,FString& Error);
bool Project(IOGWorldStore& Store,const UOGIntelligenceDefinition& Psychology,const FOGEntityId& Actor,
    int64 Tick,FOGOptionalPackageHost* Host,const FDocument& Snapshot,FString& Error);
bool Bind(IOGWorldStore& Store,const FOGIntelligencePreparedJob& Job,const FDocument& Current,
    const FDocument& Proposal,const FDocument& State,int64 Tick,FString& Error);
bool ReadPreference(IOGWorldStore& Store,const FDocument& Profile,const FOGStrategicRuleContext& Context,
    FConsideration& Out,FString& Error);
bool Matches(IOGWorldStore& Store,const FConsideration& Preference,const FOGIndividualActionChoice& Action,
    const OGIndividualDecision::FPolicy& Policy,const FOGStrategicRuleContext& Context,bool& Preferred,FString& Error);
bool Consume(IOGWorldStore& Store,const FConsideration& Preference,int64 Tick,
    const FOGWorldEvent* ChosenStart,FString& Error);
bool Compare(IOGWorldStore& Store,const FOGWorldEvent& Action,const FOGEntityId& Actor,
    const FOGEntityId& Thread,int64 Tick,const FDocument& Feedback,FString& Error);
}
