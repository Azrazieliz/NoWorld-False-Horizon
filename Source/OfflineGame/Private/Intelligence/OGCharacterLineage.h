#pragma once

#include "Content/OGDefinitionLibrary.h"
#include "Dom/JsonObject.h"

/** A statement about the *design* of two installed definitions. This cannot
 * identify a life, supply a CH link, transfer possessions or certify a past
 * World event. Source references are checked here, not forwarded to a role. */
namespace OGCharacterLineage
{
struct FDesign
{
    FString Relation;
    FString Source;
    FOGDefinitionReference Reference;
    FString ReferenceSource;
    bool IsDeclared() const { return !Relation.IsEmpty(); }
};
bool Read(const TSharedPtr<FJsonObject>& Meaning,const FOGDefinitionReference& Subject,FDesign& Out,FString& Error);
bool Resolve(const FDesign& Design,const FOGDefinitionReference& Subject,const FOGDefinitionResolver& Lookup,
    FOGContentId& Identity,FOGContentId& ReferenceIdentity,FString& Error);
}
