#include "World/OGEcologySourceState.h"

#include "Dom/JsonObject.h"
#include "Misc/SecureHash.h"
#include "Persistence/OGWorldStore.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

namespace
{
const FName LegacyEcologyKind(TEXT("gate02_r1_ecology_v1"));
const FName QualifiedEcologyKind(TEXT("noworld_ecology_source_v1"));
const FName SurveyFact(TEXT("ecology.source_surveyed"));

bool Decode(const FString& Text, TSharedPtr<FJsonObject>& Object)
{
    return FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), Object) && Object.IsValid();
}

bool Encode(const TSharedRef<FJsonObject>& Object, FString& Text)
{
    return FJsonSerializer::Serialize(Object, TJsonWriterFactory<>::Create(&Text));
}
}

bool FOGEcologySourceState::IsQualifiedSource(const FString& OriginalId)
{
    return OriginalId.StartsWith(TEXT("ecology:"),ESearchCase::CaseSensitive) && FOGContentId(OriginalId).IsValid();
}

FOGEntityId FOGEcologySourceState::SourceId(const FString& OriginalId)
{
    if (OriginalId.IsEmpty() || (OriginalId.StartsWith(TEXT("ecology:"),ESearchCase::IgnoreCase) && !IsQualifiedSource(OriginalId))) return FOGEntityId();
    const FString Key = (IsQualifiedSource(OriginalId) ? TEXT("noworld.ecology.source:") : TEXT("gate02.r1.scatter:")) + OriginalId;
    FGuid Guid;
    if (!FGuid::ParseExact(FMD5::HashAnsiString(*Key), EGuidFormats::Digits, Guid)) return FOGEntityId();
    return FOGEntityId(Guid);
}

bool FOGEcologySourceState::Read(IOGWorldStore& Store, const FString& OriginalId, FString& Error)
{
    *this = FOGEcologySourceState();
    Id = SourceId(OriginalId);
    RecordKind = IsQualifiedSource(OriginalId) ? QualifiedEcologyKind : LegacyEcologyKind;
    if (!Id.IsValid())
    {
        Error = TEXT("An original ecology source identity is required.");
        return false;
    }
    bool bFound = false;
    FName Kind;
    FString Text;
    if (!Store.TryReadEntity(Id, bFound, Kind, Text, CreatedAt, Error)) return false;
    if (!bFound) return true;

    if (Kind != RecordKind || !Decode(Text, Payload) || !Payload->TryGetBoolField(TEXT("removed"), bRemoved))
    {
        Error = TEXT("The saved record does not belong to this ecology source.");
        return false;
    }
    if (RecordKind == LegacyEcologyKind && !Payload->HasField(TEXT("survey_location_id")) &&
        !Payload->HasField(TEXT("harvest_rule_id"))) return true;
    FString SavedLocation, SavedSource;
    FGuid LocationGuid;
    if (!Payload->TryGetStringField(TEXT("survey_location_id"), SavedLocation) ||
        !FGuid::Parse(SavedLocation, LocationGuid) || !LocationGuid.IsValid() ||
        !Payload->TryGetStringField(TEXT("harvest_rule_id"), HarvestRule.Value) || !HarvestRule.IsValid() ||
        !Payload->TryGetStringField(TEXT("original_source_id"), SavedSource) || SavedSource != OriginalId)
    {
        Error = TEXT("The saved ecology source binding is incomplete.");
        return false;
    }
    Location = FOGEntityId(LocationGuid);
    return true;
}

bool FOGEcologySourceState::Write(IOGWorldStore& Store, bool bRemove, FString& Error)
{
    if (!Store.IsWriteTransactionActive() || !Id.IsValid() || !Payload ||
        (RecordKind != LegacyEcologyKind && RecordKind != QualifiedEcologyKind) ||
        (RecordKind == QualifiedEcologyKind && (!Location.IsValid() || !HarvestRule.IsValid())))
    {
        Error = TEXT("Ecology changes require the exact source and its current World transaction.");
        return false;
    }
    Payload->SetBoolField(TEXT("removed"), bRemove);
    FString Json;
    if (!Encode(Payload.ToSharedRef(), Json))
    {
        Error = TEXT("Could not save the current ecology source.");
        return false;
    }
    return Store.UpsertEntity(Id, RecordKind, CreatedAt, Json, Error);
}

bool FOGEcologySourceState::IsKnownTo(IOGWorldStore& Store, const FOGEntityId& Ruler, int64 AsOfWorldTick, bool& bKnown, FString& Error) const
{
    bKnown = false;
    if (!Location.IsValid() || !HarvestRule.IsValid()) return true;
    FOGKnowledgeFactRecord Fact;
    bool bFound = false;
    if (!Store.TryReadKnowledgeFact(Ruler, SurveyFact, Id, bFound, Fact, Error)) return false;
    if (!bFound) return true;

    TSharedPtr<FJsonObject> Value;
    FString RecordedLocation, RecordedRule;
    if (Fact.OwnerEntityId != Ruler || Fact.SubjectEntityId != Id || !Fact.SourceEventId.IsValid() ||
        !Fact.SourceEntityId.IsValid() || Fact.BeliefState != TEXT("confirmed") ||
        !Decode(Fact.ValueJson, Value) ||
        !Value->TryGetStringField(TEXT("location_id"), RecordedLocation) || RecordedLocation != Location.ToString() ||
        !Value->TryGetStringField(TEXT("harvest_rule_id"), RecordedRule) || RecordedRule != HarvestRule.ToString())
        return true;

    FOGWorldEvent Receipt;
    if (!Store.TryReadWorldEvent(Fact.SourceEventId, bFound, Receipt, Error)) return false;
    TSharedPtr<FJsonObject> ReceiptValue;
    FString WitnessedLocation, WitnessedRule;
    bKnown = bFound && Receipt.EventType == SurveyFact && Receipt.PrimaryEntity == Ruler &&
        Receipt.RelatedEntities.Contains(Id) && Receipt.RelatedEntities.Contains(Location) &&
        Receipt.RelatedEntities.Contains(Fact.SourceEntityId) && Receipt.WorldTick >= 0 && Receipt.WorldTick <= AsOfWorldTick &&
        Receipt.WorldTick == Fact.UpdatedWorldTick &&
        (!Fact.bHasEvidenceWorldTick || Receipt.WorldTick == Fact.EvidenceWorldTick) &&
        Decode(Receipt.PayloadJson, ReceiptValue) &&
        ReceiptValue->TryGetStringField(TEXT("location_id"), WitnessedLocation) && WitnessedLocation == RecordedLocation &&
        ReceiptValue->TryGetStringField(TEXT("harvest_rule_id"), WitnessedRule) && WitnessedRule == RecordedRule;
    return true;
}

bool FOGEcologySourceState::Survey(IOGWorldStore& Store, const FString& OriginalId, const FOGEntityId& Location,
    const FOGContentId& Rule, const FOGEntityId& Ruler, const FOGEntityId& Observer,
    int64 Tick, FString& Error)
{
    if (!Location.IsValid() || !Rule.IsValid() || !Ruler.IsValid() || !Observer.IsValid() || Tick < 0 ||
        Store.IsWriteTransactionActive())
    {
        Error = TEXT("Surveying requires a reachable source and its current World location.");
        return false;
    }
    if (!Store.BeginTransaction(Error)) return false;
    const auto Rollback = [&]() { FString Ignored; Store.RollbackTransaction(Ignored); return false; };

    bool bFound = false;
    FOGLocationRecord Place;
    FOGEcologySourceState Source;
    if (!Store.TryReadLocation(Location, bFound, Place, Error) || !Source.Read(Store, OriginalId, Error))
        return Rollback();
    if (!bFound || Source.bRemoved || (Source.Location.IsValid() && (Source.Location != Location || Source.HarvestRule != Rule)))
    {
        Error = TEXT("The source is depleted or its location cannot be established.");
        return Rollback();
    }
    bool bKnown = false;
    if (!Source.IsKnownTo(Store, Ruler, Tick, bKnown, Error)) return Rollback();
    if (bKnown)
    {
        if (!Store.CommitTransaction(Error)) return Rollback();
        return true;
    }

    FOGKnowledgeFactRecord Prior;
    bool bHasPrior = false;
    if (!Store.TryReadKnowledgeFact(Ruler, SurveyFact, Source.Id, bHasPrior, Prior, Error)) return Rollback();
    if (bHasPrior && Prior.UpdatedWorldTick > Tick)
    {
        Error = TEXT("Survey cannot precede this observer's retained source history.");
        return Rollback();
    }

    if (!Source.Payload)
    {
        Source.Payload = MakeShared<FJsonObject>();
        Source.CreatedAt = Tick;
    }
    Source.Location=Location;
    Source.HarvestRule=Rule;
    Source.Payload->SetStringField(TEXT("original_source_id"), OriginalId);
    Source.Payload->SetStringField(TEXT("survey_location_id"), Location.ToString());
    Source.Payload->SetStringField(TEXT("harvest_rule_id"), Rule.ToString());
    if (!Source.Write(Store, false, Error)) return Rollback();

    auto Value = MakeShared<FJsonObject>();
    Value->SetStringField(TEXT("location_id"), Location.ToString());
    Value->SetStringField(TEXT("harvest_rule_id"), Rule.ToString());
    FOGWorldEvent Event;
    Event.EventId = FOGEntityId::NewId();
    Event.EventType = SurveyFact;
    Event.PrimaryEntity = Ruler;
    Event.RelatedEntities = {Source.Id, Location};
    Event.RelatedEntities.AddUnique(Observer);
    Event.WorldTick = Tick;
    Event.bChronicleEligible = true;
    if (!Encode(Value, Event.PayloadJson))
    {
        Error = TEXT("Could not record the source observation.");
        return Rollback();
    }
    FOGKnowledgeFactRecord Fact;
    Fact.OwnerEntityId = Ruler;
    Fact.FactKey = SurveyFact;
    Fact.SubjectEntityId = Source.Id;
    Fact.ValueJson = Event.PayloadJson;
    Fact.LearnedWorldTick = Tick;
    Fact.UpdatedWorldTick = Tick;
    Fact.SourceEntityId = Observer;
    Fact.SourceEventId = Event.EventId;
    Fact.BeliefState = TEXT("confirmed");
    Fact.bHasEvidenceWorldTick = true;
    Fact.EvidenceWorldTick = Tick;
    if (!Store.AppendWorldEvent(Event, Error) || !Store.UpsertKnowledgeFact(Fact, Error) ||
        !Store.CommitTransaction(Error)) return Rollback();
    return true;
}
