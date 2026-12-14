#pragma once

#include "Persistence/OGWorldStore.h"

namespace OGGroundedKnowledge
{
/** Stronger than compatibility visibility: a retained belief may still exist
 * without being admissible evidence for an author, planner or disclosure. */
bool Verify(IOGWorldStore& Store,const FOGKnowledgeFactRecord& Fact,int64 Tick,bool& Visible,FString& Error);
}
