#include "World/OGSharedWorldStateService.h"
#include "World/OGCharacterWorldStateService.h"
#include "Narrative/OGNarrativeService.h"

#include "Dom/JsonObject.h"
#include "Events/OGWorldEvent.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"

namespace
{
bool IsDiscoveryLevel(EOGLocationKnowledgeLevel Level)
{
    return Level >= EOGLocationKnowledgeLevel::Rumored &&
        Level <= EOGLocationKnowledgeLevel::Explored;
}

bool ParseDiscoveryLevel(const FOGKnowledgeFactRecord& Fact,
    EOGLocationKnowledgeLevel& Out, FString& Error)
{
    if (Fact.LearnedWorldTick < 0 || Fact.UpdatedWorldTick < Fact.LearnedWorldTick)
    {
        Error = TEXT("Location knowledge chronology is invalid.");
        return false;
    }

    TSharedPtr<FJsonObject> Json;
    const TSharedPtr<FJsonValue>* Value = nullptr;
    double Number = 0.0;
    if (FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Fact.ValueJson), Json) && Json.IsValid())
        Value = Json->Values.Find(TEXT("level"));
    if (!Value || !Value->IsValid() || (*Value)->Type != EJson::Number || !(*Value)->TryGetNumber(Number) ||
        !FMath::IsFinite(Number) || Number < static_cast<int32>(EOGLocationKnowledgeLevel::Rumored) ||
        Number > static_cast<int32>(EOGLocationKnowledgeLevel::Explored) ||
        Number != static_cast<int32>(Number))
    {
        Error = TEXT("Location knowledge level must be an exact supported integer.");
        return false;
    }
    Out = static_cast<EOGLocationKnowledgeLevel>(static_cast<int32>(Number));
    return true;
}
bool MatchesLocationDiscoveryReceipt(IOGWorldStore& Store, const FOGEntityId& ReceiptId,
    const FOGEntityId& KnowledgeOwner, const FOGEntityId& LocationId,
    EOGLocationKnowledgeLevel Level, int64 WorldTick, FString& Error)
{
    bool bFound = false;
    FOGWorldEvent Event;
    if (!Store.TryReadWorldEvent(ReceiptId, bFound, Event, Error)) return false;
    TSharedPtr<FJsonObject> Proof;
    FString Site;
    double ReportedLevel = 0;
    if (bFound && Event.EventId == ReceiptId && Event.PrimaryEntity == KnowledgeOwner &&
        Event.WorldTick == WorldTick && Event.RelatedEntities.Contains(LocationId) &&
        FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Event.PayloadJson), Proof) && Proof)
    {
        if ((Event.EventType == TEXT("dispatch.authored_resolved") || Event.EventType == TEXT("world.exploration_resolved")) &&
            Proof->TryGetStringField(TEXT("revealed_location_id"), Site) && Site == LocationId.ToString() &&
            Proof->HasTypedField<EJson::Number>(TEXT("reported_location_knowledge_level")) &&
            Proof->TryGetNumberField(TEXT("reported_location_knowledge_level"), ReportedLevel) &&
            ReportedLevel == static_cast<int32>(Level))
            return true;
        if (Event.EventType == TEXT("ecology.source_surveyed") && Level == EOGLocationKnowledgeLevel::Observed &&
            Proof->TryGetStringField(TEXT("location_id"), Site) && Site == LocationId.ToString())
            return true;
    }
    Error = TEXT("Location discovery requires the matching canonical Dispatch or physical observation evidence.");
    return false;
}
bool MatchesTypedDispatchFact(const FOGKnowledgeFactRecord& Fact, const FOGWorldEvent& Receipt)
{
    if (Receipt.EventType != TEXT("dispatch.authored_resolved")) return true;
    if (Receipt.EventId != Fact.SourceEventId || Receipt.PrimaryEntity != Fact.OwnerEntityId ||
        Receipt.WorldTick != Fact.UpdatedWorldTick || !Fact.bHasEvidenceWorldTick ||
        Fact.EvidenceWorldTick != Receipt.WorldTick) return false;

    TSharedPtr<FJsonObject> Report;
    if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Receipt.PayloadJson), Report) || !Report)
        return false;
    if (!Report->HasField(TEXT("recorded_fact")))
    {
        // Older general Dispatch outcomes did not retain the exact full
        // fingerprint, but still identify their actual granted fact key.
        FString LegacyKey;
        return Report->TryGetStringField(TEXT("recorded_fact_key"), LegacyKey) &&
            LegacyKey == Fact.FactKey.ToString();
    }

    const TSharedPtr<FJsonObject>* Evidence = nullptr;
    if (!Receipt.RelatedEntities.Contains(Fact.SubjectEntityId) ||
        !Report->TryGetObjectField(TEXT("recorded_fact"), Evidence) || !Evidence || !Evidence->IsValid())
        return false;
    const auto Matches = [&](const TCHAR* Key, const FString& Expected)
    {
        FString Value;
        return (*Evidence)->TryGetStringField(Key, Value) && Value == Expected;
    };
    double Confidence = 0;
    return Matches(TEXT("key"), Fact.FactKey.ToString()) &&
        Matches(TEXT("subject_id"), Fact.SubjectEntityId.ToString()) &&
        Matches(TEXT("source_id"), Fact.SourceEntityId.ToString()) &&
        Matches(TEXT("belief_state"), Fact.BeliefState.ToString()) &&
        Matches(TEXT("value_json"), Fact.ValueJson) &&
        (*Evidence)->HasTypedField<EJson::Number>(TEXT("confidence_bps")) &&
        (*Evidence)->TryGetNumberField(TEXT("confidence_bps"), Confidence) && Confidence == Fact.ConfidenceBps;
}
}

bool FOGSharedWorldStateService::VerifyKnowledgeEvidence(const FOGKnowledgeFactRecord& Fact,
    int64 AsOfWorldTick,bool& Visible,FString& Error) const
{
    Visible=false;
    if (Fact.LearnedWorldTick<0 || Fact.UpdatedWorldTick<Fact.LearnedWorldTick ||
        Fact.UpdatedWorldTick>AsOfWorldTick || (Fact.bHasEvidenceWorldTick &&
        (Fact.EvidenceWorldTick<0 || Fact.EvidenceWorldTick>Fact.UpdatedWorldTick)))
        return true;
    if (Fact.SourceEventId.IsValid())
    {
        bool Found=false; FOGWorldEvent Source;
        if (!Store.TryReadWorldEvent(Fact.SourceEventId,Found,Source,Error)) return false;
        if (Found && (Source.EventType==TEXT("knowledge.belief_resolved") || Source.EventType==TEXT("knowledge.assertion_resolved")))
            return FOGCharacterWorldStateService::VerifyKnowledgeReceipt(Store,Fact,AsOfWorldTick,Visible,Error);
        if (Found && Fact.FactKey!=LocationKnowledgeFactKey() &&
            (Source.EventType==TEXT("interaction.action_completed") || Source.EventType==TEXT("ecology.source_surveyed")))
        {
            TSharedPtr<FJsonObject> Proof;
            if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Source.PayloadJson),Proof) || !Proof)
            { Error=TEXT("Canonical knowledge source proof is not an object."); return false; }
            if (Proof->HasField(TEXT("knowledge_facts")))
                return FOGCharacterWorldStateService::VerifyKnowledgeReceipt(Store,Fact,AsOfWorldTick,Visible,Error);
        }
        if (Found && (Source.EventType==TEXT("noworld.narrative.command_applied") ||
            Source.EventType==TEXT("narrative.claim_disclosed")))
            return FOGNarrativeService::VerifyNarrativeKnowledgeFact(Store,Fact,AsOfWorldTick,Visible,Error);
    }
    if (Fact.FactKey==FOGSharedWorldStateService::LocationKnowledgeFactKey())
    {
        EOGLocationKnowledgeLevel Level=EOGLocationKnowledgeLevel::Unknown;
        return TryReadLocationKnowledge(Fact.OwnerEntityId,
            Fact.SubjectEntityId,Visible,Level,Error,AsOfWorldTick);
    }
    if (!Fact.SourceEventId.IsValid())
    {
        Visible=true; // Legacy/source-less belief is not a claimed event.
        return true;
    }
    bool Found=false;
    FOGWorldEvent Receipt;
    if (!Store.TryReadWorldEvent(Fact.SourceEventId,Found,Receipt,Error)) return false;
    Visible=Found && Receipt.EventId==Fact.SourceEventId && Receipt.WorldTick>=0 &&
        Receipt.WorldTick<=Fact.UpdatedWorldTick && MatchesTypedDispatchFact(Fact, Receipt);
    return true;
}

FName FOGSharedWorldStateService::LocationKnowledgeFactKey()
{
    static const FName Key(TEXT("world.location_knowledge"));
    return Key;
}

bool FOGSharedWorldStateService::RecordLocationDiscovery(
    const FOGEntityId& KnowledgeOwnerId,
    const FOGEntityId& LocationId,
    EOGLocationKnowledgeLevel Level,
    int64 WorldTick,
    FString& OutError,
    const FOGEntityId& DiscoveryReceiptId)
{
    OutError.Reset();

    if (!KnowledgeOwnerId.IsValid() || !LocationId.IsValid() ||
        WorldTick < 0 || !IsDiscoveryLevel(Level))
    {
        OutError = TEXT("Location discovery requires valid IDs, chronology and a supported discovery level.");
        return false;
    }

    if (DiscoveryReceiptId.IsValid() &&
        !MatchesLocationDiscoveryReceipt(Store, DiscoveryReceiptId, KnowledgeOwnerId, LocationId, Level, WorldTick, OutError))
        return false;

    bool bExisting = false;
    FOGKnowledgeFactRecord Existing;
    if (!Store.TryReadKnowledgeFact(
            KnowledgeOwnerId,
            LocationKnowledgeFactKey(),
            LocationId,
            bExisting,
            Existing,
            OutError))
    {
        return false;
    }

    if (bExisting)
    {
        EOGLocationKnowledgeLevel PriorLevel;
        if (!ParseDiscoveryLevel(Existing, PriorLevel, OutError)) return false;
        // A weaker or repeated observation is not new evidence of the higher
        // learned level. Preserve the prior observation and its age/source.
        if (Level <= PriorLevel) return true;
        if (WorldTick < Existing.UpdatedWorldTick)
        {
            OutError = TEXT("A location knowledge promotion cannot predate the current observation.");
            return false;
        }
    }

    TSharedRef<FJsonObject> Json =
        MakeShared<FJsonObject>();
    Json->SetNumberField(
        TEXT("level"),
        static_cast<int32>(Level));

    FString ValueJson;
    const TSharedRef<TJsonWriter<>> Writer =
        TJsonWriterFactory<>::Create(
            &ValueJson);
    FJsonSerializer::Serialize(
        Json,
        Writer);

    FOGKnowledgeFactRecord Fact;
    Fact.OwnerEntityId = KnowledgeOwnerId;
    Fact.FactKey =
        LocationKnowledgeFactKey();
    Fact.SubjectEntityId =
        LocationId;
    Fact.ValueJson =
        MoveTemp(ValueJson);
    Fact.LearnedWorldTick =
        bExisting
            ? Existing.LearnedWorldTick
            : WorldTick;
    Fact.UpdatedWorldTick =
        WorldTick;
    if (DiscoveryReceiptId.IsValid())
    {
        Fact.SourceEventId = DiscoveryReceiptId;
        Fact.bHasEvidenceWorldTick = true;
        Fact.EvidenceWorldTick = WorldTick;
    }

    return Store.UpsertKnowledgeFact(
        Fact,
        OutError);
}

bool FOGSharedWorldStateService::TryReadLocationKnowledge(
    const FOGEntityId& KnowledgeOwnerId,
    const FOGEntityId& LocationId,
    bool& bOutKnown,
    EOGLocationKnowledgeLevel& OutLevel,
    FString& OutError,
    int64 AsOfWorldTick) const
{
    bOutKnown = false;
    OutLevel =
        EOGLocationKnowledgeLevel::Rumored;
    OutError.Reset();

    if (AsOfWorldTick < 0)
    {
        OutError = TEXT("Location knowledge requires a valid observation tick.");
        return false;
    }
    FOGKnowledgeFactRecord Fact;
    if (!Store.TryReadKnowledgeFact(
            KnowledgeOwnerId,
            LocationKnowledgeFactKey(),
            LocationId,
            bOutKnown,
            Fact,
            OutError))
    {
        return false;
    }

    if (!bOutKnown)
    {
        return true;
    }

    // A latest projection cannot reconstruct an earlier discovery level.
    if (Fact.UpdatedWorldTick > AsOfWorldTick ||
        (Fact.bHasEvidenceWorldTick && Fact.EvidenceWorldTick > AsOfWorldTick))
    {
        bOutKnown = false;
        return true;
    }
    EOGLocationKnowledgeLevel Level;
    if (!ParseDiscoveryLevel(Fact, Level, OutError))
    { bOutKnown = false; return false; }
    // Manual and historical source-less observations remain valid. Once a
    // fact claims a discovery receipt, read the exact same proof as its writer.
    if (Fact.SourceEventId.IsValid())
    {
        bool Found=false; FOGWorldEvent Receipt;
        if (!Store.TryReadWorldEvent(Fact.SourceEventId,Found,Receipt,OutError)) return false;
        if (Found && (Receipt.EventType==TEXT("knowledge.belief_resolved") || Receipt.EventType==TEXT("knowledge.assertion_resolved") ||
            Receipt.EventType==TEXT("interaction.action_completed")))
        {
            if (!FOGCharacterWorldStateService::VerifyKnowledgeReceipt(Store,Fact,AsOfWorldTick,bOutKnown,OutError)) return false;
            if (bOutKnown) OutLevel=Level;
            return true;
        }
        if (!Fact.bHasEvidenceWorldTick || Fact.EvidenceWorldTick != Fact.UpdatedWorldTick)
        {
            bOutKnown = false;
            OutError = TEXT("Location report evidence does not match the retained observation tick.");
            return false;
        }
        if (!MatchesLocationDiscoveryReceipt(Store, Fact.SourceEventId, KnowledgeOwnerId,
                LocationId, Level, Fact.UpdatedWorldTick, OutError))
        { bOutKnown = false; return false; }
    }
    OutLevel = Level;
    return true;
}

bool FOGSharedWorldStateService::UpdatePhysicalPresence(
    const FOGWorldPresenceRecord& Presence,
    FString& OutError)
{
    return Store.UpsertWorldPresence(
        Presence,
        OutError);
}

bool FOGSharedWorldStateService::TryReadPhysicalPresence(
    const FOGEntityId& EntityId,
    bool& bOutFound,
    FOGWorldPresenceRecord& OutPresence,
    FString& OutError) const
{
    return Store.TryReadWorldPresence(
        EntityId,
        bOutFound,
        OutPresence,
        OutError);
}
