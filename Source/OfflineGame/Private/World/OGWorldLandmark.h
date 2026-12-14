#pragma once

#include "World/OGWorldExplorationFocus.h"
#include "World/OGWorldExplorationService.h"
#include "World/OGWorldConstruction.h"

namespace OGWorldLandmark
{
    bool Fingerprint(const UOGWorldExplorationDefinition& Definition,FString& Out,FString& Error);
    bool Validate(const FOGWorldConstructionArchetype& Archetype,const FOGDefinitionResolver& Resolve,FString& Error);
    bool Capture(const UOGWorldConstructionDefinition& Definition,
        TMap<FName,TSharedPtr<FJsonObject>>& Actions,FString& Error);
    void Retain(const TMap<FName,TSharedPtr<FJsonObject>>& Actions,const FOGConstructedWorldNode& Node,
        const FOGEntityId& Anchor,const TSharedPtr<FJsonObject>& Site);
    bool ReadBinding(IOGWorldStore& Store,const UOGWorldLandmarkDefinition& Definition,
        const FOGEntityId& Site,int64 Tick,FOGLandmarkBinding& Out,FString& Error);
    bool Same(const FOGLandmarkBinding& A,const FOGLandmarkBinding& B);
    void Attach(const FOGLandmarkBinding& Binding,const TSharedPtr<FJsonObject>& State);
    bool Matches(const FOGLandmarkBinding& Binding,const TSharedPtr<FJsonObject>& State);
}
