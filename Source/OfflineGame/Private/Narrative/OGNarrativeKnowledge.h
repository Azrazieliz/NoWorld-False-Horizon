#pragma once

#include "Narrative/OGNarrativeService.h"

namespace OGNarrative
{
bool IsNarrativeDiscoveryId(const FOGContentId& Id);
FString DiscoveryFingerprint(const FOGNarrativeDiscovery& Discovery, const FOGEntityId& Source);
bool ReadDiscoveryFact(IOGWorldStore& Store, const FOGEntityId& Ruler, const FOGContentId& Id,
    bool& bFound, FOGKnowledgeFactRecord& Out, FString& Error);
bool ReviewDiscoveryUpdate(IOGWorldStore& Store,const FOGEntityId& Ruler,const FOGNarrativeDiscovery& Discovery,
    int64 Tick,bool& bUpdate,FOGKnowledgeFactRecord& Existing,FString& Error);
bool ValidateDiscoveries(const TArray<FOGNarrativeDiscovery>& Discoveries,
    const FString& At, FString& Error);
enum class EWitnessFactAccess : uint8 { AsOfRead, CheckWrite };
bool ReadWitnessedFact(IOGWorldStore& Store, const FOGEntityId& Witness, const FOGEntityId& Counterpart,
    const FOGContentId& Id, int64 Tick, bool& bFound, FOGContentId& Value,
    FOGKnowledgeFactRecord& Out, FString& Error, EWitnessFactAccess Access = EWitnessFactAccess::AsOfRead);
bool ReviewSubjectFacts(IOGWorldStore& Store, const FOGNarrativeContext& Context,
    const TArray<FOGNarrativeSubjectFact>& Facts, int64 Tick, FString& Stamp,
    TArray<FString>* MissingRequired, FString& Error);
bool RecordWitnessedFacts(IOGWorldStore& Store, const FOGNarrativeContext& Context,
    const TArray<FOGNarrativeSubjectFact>& Facts, const FOGEntityId& Receipt, int64 Tick, FString& Error);

/** Called inside the same WorldStore transaction as the source receipt. */
bool RecordDiscoveries(IOGWorldStore& Store, const TArray<FOGNarrativeDiscovery>& Discoveries,
    const FOGEntityId& Ruler, const FOGEntityId& Source, const FOGEntityId& Receipt, int64 Tick, FString& Error);
}
