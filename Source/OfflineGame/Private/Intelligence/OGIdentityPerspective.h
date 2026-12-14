#pragma once

#include "Intelligence/OGCanonicalIdentityLink.h"
#include "OGCharacterLineage.h"

/** A scoped author-side join over already admitted records. No extra reads
 * for a subjective character; the result never grants an operator or reveal. */
class FOGIdentityPerspective
{
public:
    FOGIdentityPerspective(IOGWorldStore& InStore,FOGOptionalPackageHost* Host,int64 InTick)
        : Store(InStore), Links(InStore,Host), Tick(InTick) {}
    using FItem=TSharedPtr<FJsonObject>;
    bool ForParticipant(const FOGEntityId& Id,FName Kind,const FItem& Entry,FString& Error);
    bool ForDefinition(FName System,const FOGContentId& Id,const FItem& Entry,FString& Error);
    bool ForDesign(const FOGDefinitionReference& Subject,const OGCharacterLineage::FDesign& Design,
        const FItem& Entry,FString& Error);
    bool ForLinkedEvent(const FOGWorldEvent& Event,const FItem& Cause,FString& Error);
private:
    bool Attach(const FOGContentId& Identity,const FItem& Coordinates,FString& Error);
    IOGWorldStore& Store;
    FOGCanonicalIdentityLinkService Links;
    int64 Tick;
    TMap<FOGContentId,FItem> Authorities;
};
