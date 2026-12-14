#include "OGGroundedKnowledge.h"
#include "World/OGCharacterWorldStateService.h"
#include "World/OGSharedWorldStateService.h"
#include "Narrative/OGNarrativeService.h"
#include "Narrative/OGNarrativeChronicle.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonSerializer.h"

bool OGGroundedKnowledge::Verify(IOGWorldStore& Store,const FOGKnowledgeFactRecord& Fact,
    int64 Tick,bool& Visible,FString& Error)
{
    Visible=false;
    if (Tick<0 || !Fact.OwnerEntityId.IsValid() || Fact.FactKey.IsNone() ||
        Fact.BeliefState==TEXT("unavailable") || !Fact.SourceEventId.IsValid() || Fact.LearnedWorldTick<0 ||
        Fact.LearnedWorldTick>Fact.UpdatedWorldTick || Fact.UpdatedWorldTick>Tick || !Fact.bHasEvidenceWorldTick ||
        Fact.EvidenceWorldTick<0 || Fact.EvidenceWorldTick>Fact.UpdatedWorldTick) return true;
    bool Found=false; FOGWorldEvent Receipt;
    if (!Store.TryReadWorldEvent(Fact.SourceEventId,Found,Receipt,Error)) return false;
    if (!Found || Receipt.EventId!=Fact.SourceEventId || Receipt.WorldTick!=Fact.UpdatedWorldTick) return true;
    const auto Type=Receipt.EventType;
    if (Type==TEXT("knowledge.belief_resolved") || Type==TEXT("knowledge.assertion_resolved") ||
        Type==TEXT("interaction.action_completed"))
        return FOGCharacterWorldStateService::VerifyKnowledgeReceipt(Store,Fact,Tick,Visible,Error);
    if (Type==OGNarrative::NarrativeReceiptType)
    {
        // Historical v1/v2 entries can still be displayed by their original
        // readers. They do not prove a specific witnessed or discovered value.
        TSharedPtr<FJsonObject> Command;
        FString Schema; bool Applied=false;
        if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Receipt.PayloadJson),Command) || !Command ||
            !Command->TryGetStringField(TEXT("schema"),Schema) || Schema!=OGNarrative::NarrativeCommandReceiptSchema ||
            !Command->TryGetBoolField(TEXT("effects_applied"),Applied) || !Applied) return true;
        return FOGNarrativeService::VerifyNarrativeKnowledgeFact(Store,Fact,Tick,Visible,Error);
    }
    if (Type==TEXT("narrative.claim_disclosed"))
        return FOGNarrativeService::VerifyNarrativeKnowledgeFact(Store,Fact,Tick,Visible,Error);
    if (Fact.FactKey==FOGSharedWorldStateService::LocationKnowledgeFactKey())
    {
        if (Type!=TEXT("dispatch.authored_resolved") && Type!=TEXT("world.exploration_resolved") &&
            Type!=TEXT("ecology.source_surveyed")) return true;
        FOGKnowledgeFactRecord Current;
        if (!Store.TryReadKnowledgeFact(Fact.OwnerEntityId,Fact.FactKey,Fact.SubjectEntityId,Found,Current,Error)) return false;
        if (!Found || Current.SourceEventId!=Fact.SourceEventId || Current.SourceEntityId!=Fact.SourceEntityId ||
            Current.LearnedWorldTick!=Fact.LearnedWorldTick || Current.UpdatedWorldTick!=Fact.UpdatedWorldTick ||
            Current.BeliefState!=Fact.BeliefState || Current.ConfidenceBps!=Fact.ConfidenceBps ||
            !Current.ValueJson.Equals(Fact.ValueJson,ESearchCase::CaseSensitive)) return true;
        EOGLocationKnowledgeLevel Level=EOGLocationKnowledgeLevel::Unknown;
        return FOGSharedWorldStateService(Store).TryReadLocationKnowledge(
            Fact.OwnerEntityId,Fact.SubjectEntityId,Visible,Level,Error,Tick);
    }
    if (Type==TEXT("ecology.source_surveyed"))
        return FOGCharacterWorldStateService::VerifyKnowledgeReceipt(Store,Fact,Tick,Visible,Error);
    if (Type==TEXT("dispatch.authored_resolved"))
    {
        // Old reports often identify only a key. They remain valid history
        // but cannot establish a particular concealed value for a speaker.
        TSharedPtr<FJsonObject> Report;
        if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Receipt.PayloadJson),Report) ||
            !Report || !Report->HasTypedField<EJson::Object>(TEXT("recorded_fact"))) return true;
        return FOGSharedWorldStateService(Store).VerifyKnowledgeEvidence(Fact,Tick,Visible,Error);
    }
    return true;
}
