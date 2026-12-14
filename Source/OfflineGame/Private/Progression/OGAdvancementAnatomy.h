#pragma once

#include "Core/OGEntityId.h"
#include "Dom/JsonObject.h"

class IOGWorldStore;
struct FOGCommittedCharacterConstitution;
struct FOGWorldEvent;

// A receipt projection on the existing advancement path. No new progression
// state or command authority: the current body always comes from its own rules.
namespace OGAdvancementAnatomy
{
bool HasProjection(IOGWorldStore& Store,const FOGEntityId& Subject,bool& Declared,FString& Error);
bool Changed(const FOGCommittedCharacterConstitution& Before,const FOGCommittedCharacterConstitution& After);
bool Describe(IOGWorldStore& Store,const FOGEntityId& Subject,int64 Tick,
    const FOGCommittedCharacterConstitution& State,FJsonObject& Out,bool& Supported,FString& Error);
bool ReadInjury(const IOGWorldStore& Store,const FOGEntityId& Subject,int64 Tick,FJsonObject& Out,FString& Error);
bool Link(IOGWorldStore& Store,const FOGEntityId& Subject,const FOGEntityId& Transition,
    int64 Tick,FJsonObject& Admission,FString& Error);
bool VerifyReceipt(const IOGWorldStore& Store,const FOGWorldEvent& Receipt,
    const TSharedPtr<FJsonObject>& Payload,FString& Error);
bool VerifyRetained(const IOGWorldStore& Store,const FOGEntityId& Subject,const FString& State,int64 Tick,
    FOGEntityId& Transition,FString& Error);
}
