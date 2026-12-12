#pragma once

#include "Intelligence/OGIntelligenceDefinition.h"
#include "Persistence/OGWorldStore.h"

struct FOGIntelligencePreparedJob;

/** Private durable reasoning memory, with exact causal receipts and immutable
 * revisions. Interpretations never write character knowledge, hidden truth,
 * relationships, objectives or narrative outcomes into other canonical systems. */
class OFFLINEGAME_API FOGIntelligenceContinuityService
{
public:
    explicit FOGIntelligenceContinuityService(IOGWorldStore& InStore):Store(InStore) {}
    bool Project(const UOGIntelligenceDefinition& Definition,const FString& SourceFingerprint,
        const FOGEntityId& Thread,const FOGStrategicRuleContext& Context,TSharedPtr<FJsonObject>& Out,FString& Error) const;
    bool Apply(const FOGIntelligencePreparedJob& Prepared,const TSharedPtr<FJsonObject>& Proposal,
        const FOGStrategicRuleContext& Context,const TMap<FString,FOGEntityId>& AppliedNodes,FString& Error);
private:
    IOGWorldStore& Store;
};

