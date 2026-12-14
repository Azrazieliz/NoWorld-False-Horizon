#include "Narrative/OGNarrativeKnowledge.h"
#include "Intelligence/OGNarrativeAuthorshipService.h"

#include "Engine/GameInstance.h"
#include "Narrative/OGNarrativeFingerprint.h"
#include "Narrative/OGNarrativeChronicle.h"
#include "Narrative/OGNarrativeJson.h"
#include "Narrative/OGNarrativeSessionSubsystem.h"
#include "Runtime/OGGameCoreSubsystem.h"
#include "Runtime/OGGate12RulerSessionSubsystem.h"
#include "UI/OGUiViewModelService.h"

namespace
{
const TCHAR* DiscoveryKeyPrefix = TEXT("noworld.narrative.codex.");
const TCHAR* DiscoverySchema = TEXT("noworld.narrative_discovery.v1");
const TCHAR* WitnessSchema = TEXT("noworld.narrative_witness.v1");

FName WitnessKey(const FOGContentId& Id)
{
    return FName(*(FString(TEXT("noworld.narrative.witness.")) + Id.Value));
}

FName DiscoveryKey(const FOGContentId& EntryId)
{
    return FName(*(FString(DiscoveryKeyPrefix) + EntryId.Value));
}

bool HasNarrativeReceipt(IOGWorldStore& Store, const FOGKnowledgeFactRecord& Fact,
    const FOGEntityId& Ruler, const FOGEntityId& Witness, const FOGEntityId& Counterpart,
    bool& bVerified, FString& Error, const FOGContentId* FactId=nullptr, const FOGContentId* ValueId=nullptr, const FString* DiscoveryProof=nullptr)
{
    using namespace OGNarrative;
    bVerified = false;
    if (!Fact.SourceEventId.IsValid() || Fact.LearnedWorldTick < 0 ||
        Fact.UpdatedWorldTick < Fact.LearnedWorldTick ||
        (Fact.bHasEvidenceWorldTick && Fact.EvidenceWorldTick != Fact.UpdatedWorldTick)) return true;

    FOGWorldEvent Event;
    bool bFound = false;
    if (!Store.TryReadWorldEvent(Fact.SourceEventId,bFound,Event,Error)) return false;
    if (!bFound || Event.EventId != Fact.SourceEventId || Event.EventType != NarrativeReceiptType ||
        !Event.PrimaryEntity.IsValid() || (Ruler.IsValid() && Event.PrimaryEntity != Ruler) ||
        Event.WorldTick != Fact.UpdatedWorldTick ||
        (Witness.IsValid() && !Event.RelatedEntities.Contains(Witness)) ||
        (Counterpart.IsValid() && Counterpart != Event.PrimaryEntity &&
            !Event.RelatedEntities.Contains(Counterpart))) return true;

    FObject Receipt;
    FString ParseError, Schema, CommandHash, ConfirmationToken;
    bVerified = ReadObject(Event.PayloadJson,Receipt,ParseError) &&
        Receipt->TryGetStringField(TEXT("schema"),Schema) &&
        IsNarrativeReceiptSchema(Schema) &&
        Receipt->TryGetStringField(TEXT("command_hash"),CommandHash) && !CommandHash.IsEmpty() &&
        Receipt->TryGetStringField(TEXT("confirmation_token"),ConfirmationToken) && !ConfirmationToken.IsEmpty();
    if (!bVerified) return true;
    if (DiscoveryProof && Schema == NarrativeCommandReceiptSchema)
    {
        bVerified = false;
        const FArray* Proofs = nullptr;
        if (!Receipt->TryGetArrayField(TEXT("discovery_fingerprints"),Proofs) || !Proofs) return true;
        int32 Matches = 0;
        for (const auto& Proof : *Proofs)
        {
            FString Fingerprint;
            if (!Proof.IsValid() || Proof->Type != EJson::String || !Proof->TryGetString(Fingerprint)) return true;
            if (Fingerprint.Equals(*DiscoveryProof,ESearchCase::CaseSensitive)) ++Matches;
        }
        bVerified = Matches == 1;
        return true;
    }
    if (!FactId || Schema == NarrativeReceiptSchema) return true;
    // v1 predates the exact effect list. Keep its verified historical participant
    // and outcome evidence, but never let a v2 receipt stand in for another effect.
    bVerified = false;
    const FArray* Effects = nullptr;
    if (!ValueId || !Receipt->TryGetArrayField(TEXT("witnessed_facts"),Effects) || !Effects) return true;
    for (const auto& Effect : *Effects)
    {
        FObject Witnessed;
        FString Id, Value;
        if (!Object(Effect,Witnessed,TEXT("witnessed fact"),ParseError) ||
            !Witnessed->TryGetStringField(TEXT("fact_id"),Id) ||
            !Witnessed->TryGetStringField(TEXT("value_id"),Value)) { bVerified = false; return true; }
        if (Id.Equals(FactId->Value,ESearchCase::CaseSensitive))
        {
            bool bRolesMatch=true;
            // v3 always stores the ordered participants. Merely appearing in
            // the enclosing event is not proof of who learned about whom.
            if (Schema == NarrativeCommandReceiptSchema || Witnessed->HasField(TEXT("witness_id")) ||
                Witnessed->HasField(TEXT("counterpart_id")))
            {
                FString SourceWitness, SourceCounterpart;
                bRolesMatch=Witnessed->TryGetStringField(TEXT("witness_id"),SourceWitness) &&
                    Witnessed->TryGetStringField(TEXT("counterpart_id"),SourceCounterpart) &&
                    SourceWitness == Witness.ToString() && SourceCounterpart == Counterpart.ToString();
            }
            if (bVerified || !bRolesMatch || !Value.Equals(ValueId->Value,ESearchCase::CaseSensitive))
            {
                bVerified = false;
                return true;
            }
            bVerified = true;
        }
    }
    return true;
}

bool IsCodexCategory(FName Category)
{
    static const TArray<FName> Categories = FOGUiViewModelService::BuildCodex({},FString(),NAME_None).Categories;
    return Categories.Contains(Category);
}

bool ReadDiscoveryPayload(const FOGKnowledgeFactRecord& Fact, const FOGEntityId& Ruler,
    FOGNarrativeDiscovery& Discovery)
{
    using namespace OGNarrative;
    if (Fact.OwnerEntityId != Ruler || Fact.SubjectEntityId.IsValid()) return false;
    FObject Value;
    FString ParseError, Schema, Category;
    if (!ReadObject(Fact.ValueJson,Value,ParseError) ||
        !Value->TryGetStringField(TEXT("schema"),Schema) || Schema != DiscoverySchema ||
        !Value->TryGetStringField(TEXT("entry_id"),Discovery.EntryId.Value) ||
        !Value->TryGetStringField(TEXT("category"),Category) ||
        !Value->TryGetStringField(TEXT("display_name"),Discovery.DisplayName) ||
        !Value->TryGetStringField(TEXT("summary"),Discovery.Summary) ||
        !IsNarrativeDiscoveryId(Discovery.EntryId) || Fact.FactKey != DiscoveryKey(Discovery.EntryId)) return false;
    Discovery.Category = FName(*Category);
    Discovery.BeliefState = Fact.BeliefState;
    Discovery.ConfidenceBps = Fact.ConfidenceBps;
    return IsCodexCategory(Discovery.Category) && !Discovery.DisplayName.TrimStartAndEnd().IsEmpty() &&
        !Discovery.Summary.TrimStartAndEnd().IsEmpty() &&
        (Discovery.BeliefState == TEXT("confirmed") || Discovery.BeliefState == TEXT("estimated") ||
            Discovery.BeliefState == TEXT("rumor")) && Discovery.ConfidenceBps >= 0 && Discovery.ConfidenceBps <= 10000;
}
}

bool FOGNarrativeService::VerifyNarrativeKnowledgeFact(IOGWorldStore& Store,const FOGKnowledgeFactRecord& Fact,
    int64 Tick,bool& Visible,FString& Error)
{
    using namespace OGNarrative;
    Visible=false;
    if (Tick<0 || !Fact.OwnerEntityId.IsValid() || !Fact.SourceEventId.IsValid() ||
        Fact.LearnedWorldTick<0 || Fact.UpdatedWorldTick<Fact.LearnedWorldTick || Fact.UpdatedWorldTick>Tick ||
        !Fact.LanguageContextId.IsEmpty()) return true;
    const FString Key=Fact.FactKey.ToString();
    if (Key==TEXT("narrative.assertion") || Key==TEXT("narrative.testimony"))
        return FOGNarrativeAuthorshipService::VerifyKnowledgeFact(Store,Fact,Tick,Visible,Error);
    if (Key.StartsWith(DiscoveryKeyPrefix))
    {
        FOGNarrativeDiscovery Discovery;
        if (!ReadDiscoveryPayload(Fact,Fact.OwnerEntityId,Discovery)) return true;
        const FString Proof=DiscoveryFingerprint(Discovery,Fact.SourceEntityId);
        return HasNarrativeReceipt(Store,Fact,Fact.OwnerEntityId,{}, {},Visible,Error,nullptr,nullptr,&Proof);
    }
    const FString WitnessPrefix=TEXT("noworld.narrative.witness.");
    if (!Key.StartsWith(WitnessPrefix)) return true;
    const FOGContentId Id(Key.Mid(WitnessPrefix.Len()));
    if (!Id.IsValid() || Fact.SourceEntityId!=Fact.SubjectEntityId || !Fact.SubjectEntityId.IsValid() ||
        Fact.BeliefState!=TEXT("confirmed") || Fact.ConfidenceBps!=10000) return true;
    FObject Payload; FString Schema; FOGContentId Value;
    if (!ReadObject(Fact.ValueJson,Payload,Error)) return false;
    if (!Payload->TryGetStringField(TEXT("schema"),Schema) || Schema!=WitnessSchema ||
        !Payload->TryGetStringField(TEXT("value_id"),Value.Value) || !Value.IsValid()) return true;
    return HasNarrativeReceipt(Store,Fact,{},Fact.OwnerEntityId,Fact.SubjectEntityId,Visible,Error,&Id,&Value);
}

namespace OGNarrative
{
bool ReadWitnessedFact(IOGWorldStore& Store, const FOGEntityId& Witness, const FOGEntityId& Counterpart,
    const FOGContentId& Id, int64 Tick, bool& bFound, FOGContentId& Value,
    FOGKnowledgeFactRecord& Out, FString& Error, EWitnessFactAccess Access)
{
    Value = FOGContentId();
    const FName Key = WitnessKey(Id);
    if (!Store.TryReadKnowledgeFact(Witness,Key,Counterpart,bFound,Out,Error)) return false;
    if (!bFound) return true;
    FObject Json;
    FString Schema;
    if (Out.OwnerEntityId != Witness || Out.SubjectEntityId != Counterpart || Out.FactKey != Key ||
        Out.SourceEntityId != Counterpart ||
        !Out.SourceEventId.IsValid() || Out.BeliefState != TEXT("confirmed") ||
        Out.LearnedWorldTick < 0 || Out.UpdatedWorldTick < Out.LearnedWorldTick ||
        !ReadObject(Out.ValueJson,Json,Error) || !Json->TryGetStringField(TEXT("schema"),Schema) ||
        Schema != WitnessSchema || !Json->TryGetStringField(TEXT("value_id"),Value.Value) || !Value.IsValid())
        return Fail(Error,TEXT("resident knowledge"),TEXT("invalid saved observation or command tick"));
    if (Out.UpdatedWorldTick > Tick)
    {
        if (Access == EWitnessFactAccess::CheckWrite)
            return Fail(Error,TEXT("resident knowledge"),TEXT("an earlier observation cannot replace later retained knowledge"));
        // This is the latest retained projection, not an earlier value.
        // Unavailability as of this tick must neither reveal it nor break the read.
        bFound = false;
        Value = FOGContentId();
        Out = FOGKnowledgeFactRecord();
        return true;
    }
    bool bVerified = false;
    if (!HasNarrativeReceipt(Store,Out,FOGEntityId(),Witness,Counterpart,bVerified,Error,&Id,&Value)) return false;
    if (!bVerified)
        return Fail(Error,TEXT("resident knowledge"),TEXT("the claimed witness source is not its canonical narrative outcome"));
    return true;
}

bool ReviewSubjectFacts(IOGWorldStore& Store, const FOGNarrativeContext& Context,
    const TArray<FOGNarrativeSubjectFact>& Facts, int64 Tick, FString& Stamp,
    TArray<FString>* MissingRequired, FString& Error)
{
    // Earlier subject/presence checks already make a missing subject ineligible.
    if (!Context.SubjectId.IsValid()) return true;
    const auto& Counterpart = Context.InteractorEntityId.IsValid() ? Context.InteractorEntityId : Context.RulerId;
    for (const auto& Fact : Facts)
    {
        FOGKnowledgeFactRecord Row;
        FOGContentId Value;
        bool bFound = false;
        if (!ReadWitnessedFact(Store,Context.SubjectId,Counterpart,Fact.FactId,Tick,bFound,Value,Row,Error,
                MissingRequired ? EWitnessFactAccess::AsOfRead : EWitnessFactAccess::CheckWrite))
            return false;
        Part(Stamp,Fact.FactId.Value);
        Part(Stamp,Value.Value);
        if (bFound)
        {
            Part(Stamp,Row.SourceEventId.ToString());
            Part(Stamp,LexToString(Row.UpdatedWorldTick));
        }
        if (MissingRequired && (!bFound || Value != Fact.ValueId))
            MissingRequired->AddUnique(TEXT("This contact has a different history with the current character."));
    }
    return true;
}

bool RecordWitnessedFacts(IOGWorldStore& Store, const FOGNarrativeContext& Context,
    const TArray<FOGNarrativeSubjectFact>& Facts, const FOGEntityId& Receipt, int64 Tick, FString& Error)
{
    const auto& Counterpart = Context.InteractorEntityId.IsValid() ? Context.InteractorEntityId : Context.RulerId;
    for (const auto& Fact : Facts)
    {
        FOGKnowledgeFactRecord Row;
        FOGContentId OldValue;
        bool bFound = false;
        if (!ReadWitnessedFact(Store,Context.SubjectId,Counterpart,Fact.FactId,Tick,bFound,OldValue,Row,Error,EWitnessFactAccess::CheckWrite))
            return false;
        if (bFound && OldValue == Fact.ValueId) continue;

        auto Json = MakeShared<FJsonObject>();
        Json->SetStringField(TEXT("schema"),WitnessSchema);
        Json->SetStringField(TEXT("value_id"),Fact.ValueId.Value);
        Row.OwnerEntityId = Context.SubjectId;
        Row.SubjectEntityId = Counterpart;
        Row.FactKey = WitnessKey(Fact.FactId);
        Row.ValueJson = Write(Json);
        if (!bFound) Row.LearnedWorldTick = Tick;
        Row.UpdatedWorldTick = Tick;
        Row.SourceEntityId = Counterpart;
        Row.SourceEventId = Receipt;
        Row.bHasEvidenceWorldTick = true;
        Row.EvidenceWorldTick = Tick;
        Row.BeliefState = TEXT("confirmed");
        Row.ConfidenceBps = 10000;
        if (!Store.UpsertKnowledgeFact(Row,Error)) return false;
    }
    return true;
}

bool IsNarrativeDiscoveryId(const FOGContentId& Id)
{
    return Id.IsValid() && Id.Value.Len() <= 256 && !Id.Value.StartsWith(TEXT("diagnostic:"));
}

FString DiscoveryFingerprint(const FOGNarrativeDiscovery& Discovery, const FOGEntityId& Source)
{
    FString Input;
    for (const auto& Field : {Discovery.EntryId.Value, Discovery.Category.ToString(), Discovery.DisplayName,
        Discovery.Summary, Discovery.BeliefState.ToString(), LexToString(Discovery.ConfidenceBps),
        Source.IsValid() ? Source.ToString() : FString()})
        Part(Input,Field);
    return Digest(Input);
}

bool ReadDiscoveryFact(IOGWorldStore& Store, const FOGEntityId& Ruler, const FOGContentId& Id,
    bool& bFound, FOGKnowledgeFactRecord& Out, FString& Error)
{
    if (!Store.TryReadKnowledgeFact(Ruler,DiscoveryKey(Id),FOGEntityId(),bFound,Out,Error)) return false;
    if (!bFound) return true;
    FOGNarrativeDiscovery Discovery;
    if (!ReadDiscoveryPayload(Out,Ruler,Discovery) || Discovery.EntryId != Id)
        return Fail(Error,TEXT("Codex"),TEXT("invalid saved discovery payload or identity"));
    const FString Proof = DiscoveryFingerprint(Discovery,Out.SourceEntityId);
    bool bVerified = false;
    if (!HasNarrativeReceipt(Store,Out,Ruler,FOGEntityId(),FOGEntityId(),bVerified,Error,nullptr,nullptr,&Proof))
        return false;
    if (!bVerified) return Fail(Error,TEXT("Codex"),TEXT("the claimed discovery source is not its canonical narrative outcome"));
    return true;
}

bool ReviewDiscoveryUpdate(IOGWorldStore& Store,const FOGEntityId& Ruler,const FOGNarrativeDiscovery& Discovery,
    int64 Tick,bool& bUpdate,FOGKnowledgeFactRecord& Fact,FString& Error)
{
    bUpdate=false;
    bool Found=false;
    if (!ReadDiscoveryFact(Store,Ruler,Discovery.EntryId,Found,Fact,Error)) return false;
    if (!Found)
    {
        bUpdate=true;
        Fact.LearnedWorldTick=Tick;
        return true;
    }
    const auto Strength=[](FName Belief)
    {
        return Belief==TEXT("confirmed") ? 3 : Belief==TEXT("estimated") ? 2 : Belief==TEXT("rumor") ? 1 : 0;
    };
    FOGNarrativeDiscovery Existing;
    if (!ReadDiscoveryPayload(Fact,Ruler,Existing)) return false;
    // The first discovery remains known, while a later actual stronger
    // authored observation may refine the entry. Repeats and weaker reports
    // do not rewrite words, confidence, or the effective evidence.
    bUpdate=Tick>=Fact.UpdatedWorldTick && Existing.Category==Discovery.Category &&
        Strength(Discovery.BeliefState)>Strength(Fact.BeliefState);
    return true;
}

bool ValidateDiscoveries(const TArray<FOGNarrativeDiscovery>& Discoveries, const FString& At, FString& Error)
{
    if (Discoveries.Num() > 64) return Fail(Error,At,TEXT("too many discoveries"));
    TSet<FOGContentId> Seen;
    for (const FOGNarrativeDiscovery& Discovery : Discoveries)
    {
        if (!IsNarrativeDiscoveryId(Discovery.EntryId) || Seen.Contains(Discovery.EntryId) ||
            !IsCodexCategory(Discovery.Category) || Discovery.DisplayName.TrimStartAndEnd().IsEmpty() ||
            Discovery.Summary.TrimStartAndEnd().IsEmpty() ||
            (Discovery.BeliefState != TEXT("confirmed") && Discovery.BeliefState != TEXT("estimated") &&
                Discovery.BeliefState != TEXT("rumor")) ||
            Discovery.ConfidenceBps < 0 || Discovery.ConfidenceBps > 10000)
            return Fail(Error,At,TEXT("invalid or duplicate Codex discovery"));
        Seen.Add(Discovery.EntryId);
    }
    return true;
}

bool RecordDiscoveries(IOGWorldStore& Store, const TArray<FOGNarrativeDiscovery>& Discoveries,
    const FOGEntityId& Ruler, const FOGEntityId& Source, const FOGEntityId& Receipt, int64 Tick, FString& Error)
{
    for (const FOGNarrativeDiscovery& Discovery : Discoveries)
    {
        FOGKnowledgeFactRecord Fact;
        bool bUpdate=false;
        if (!ReviewDiscoveryUpdate(Store,Ruler,Discovery,Tick,bUpdate,Fact,Error)) return false;
        if (!bUpdate) continue;
        const int64 Learned=Fact.LearnedWorldTick;

        FObject Value = MakeShared<FJsonObject>();
        Value->SetStringField(TEXT("schema"),DiscoverySchema);
        Value->SetStringField(TEXT("entry_id"),Discovery.EntryId.Value);
        Value->SetStringField(TEXT("category"),Discovery.Category.ToString());
        Value->SetStringField(TEXT("display_name"),Discovery.DisplayName);
        Value->SetStringField(TEXT("summary"),Discovery.Summary);

        Fact = FOGKnowledgeFactRecord();
        Fact.OwnerEntityId = Ruler;
        Fact.FactKey = DiscoveryKey(Discovery.EntryId);
        Fact.ValueJson = Write(Value);
        Fact.LearnedWorldTick = Learned;
        Fact.UpdatedWorldTick = Tick;
        Fact.BeliefState = Discovery.BeliefState;
        Fact.ConfidenceBps = Discovery.ConfidenceBps;
        Fact.SourceEntityId = Source;
        Fact.SourceEventId = Receipt;
        Fact.bHasEvidenceWorldTick = true;
        Fact.EvidenceWorldTick = Tick;
        if (!Store.UpsertKnowledgeFact(Fact,Error)) return false;
    }
    return true;
}
}

bool UOGNarrativeSessionSubsystem::ReadCodexDiscoveries(const FString& SearchText, FName CategoryFilter,
    TArray<FOGNarrativeCodexEntry>& Out, FString& Error) const
{
    using namespace OGNarrative;
    Out.Reset();
    Error.Reset();
    const UGameInstance* Game = GetGameInstance();
    const UOGGameCoreSubsystem* Core = BoundCore.Get();
    const auto* Ruler = Game ? Game->GetSubsystem<UOGGate12RulerSessionSubsystem>() : nullptr;
    IOGWorldStore* Store = Core ? Core->GetWorldStore() : nullptr;
    if (!Core || !Core->IsCoreReady() || !Store || !Store->IsOpen() || Store->IsWriteTransactionActive() ||
        !Ruler || !Ruler->IsBoundToStoredRuler())
        return Fail(Error,TEXT("Codex"),TEXT("canonical Ruler knowledge is unavailable"));

    TArray<FOGKnowledgeFactRecord> Facts;
    if (!Store->ListKnowledgeFactsByOwner(Ruler->BoundRulerId,Facts,Error)) return false;

    const int64 Now = Core->GetCanonicalWorldTick();
    TArray<FOGCodexEntryViewModel> KnownEntries;
    TMap<FOGContentId,FString> KnownSummaries;
    TMap<FOGContentId,FOGEntityId> KnownSources;
    TMap<FOGContentId,int32> KnownConfidence;
    for (const FOGKnowledgeFactRecord& Fact : Facts)
    {
        if (!Fact.FactKey.ToString().StartsWith(DiscoveryKeyPrefix) || Fact.SubjectEntityId.IsValid() ||
            !Fact.SourceEventId.IsValid() || Fact.LearnedWorldTick > Now || Fact.UpdatedWorldTick > Now)
            continue;

        FOGNarrativeDiscovery Discovery;
        if (!ReadDiscoveryPayload(Fact,Ruler->BoundRulerId,Discovery)) continue;
        const FString Proof = DiscoveryFingerprint(Discovery,Fact.SourceEntityId);
        bool bVerified = false;
        if (!HasNarrativeReceipt(*Store,Fact,Ruler->BoundRulerId,FOGEntityId(),FOGEntityId(),bVerified,Error,
            nullptr,nullptr,&Proof)) return false;
        if (!bVerified) continue;

        FOGCodexEntryViewModel Entry;
        Entry.EntryId = Discovery.EntryId;
        Entry.Category = Discovery.Category;
        Entry.DisplayNameKey = Discovery.DisplayName;
        const FOGKnowledgeFactViewModel Knowledge = FOGUiViewModelService::ProjectKnowledgeFact(&Fact,false);
        Entry.KnowledgeState = Knowledge.KnowledgeState;
        if (Knowledge.bExactValueVisible) KnownSummaries.Add(Entry.EntryId,MoveTemp(Discovery.Summary));
        KnownSources.Add(Entry.EntryId,Fact.SourceEventId);
        KnownConfidence.Add(Entry.EntryId,FMath::Clamp(Fact.ConfidenceBps,0,10000));
        KnownEntries.Add(MoveTemp(Entry));
    }

    // Search only player-readable names and authorized summaries. A hidden
    // summary or internal content ID must not become a discovery oracle.
    const FString Query=SearchText.TrimStartAndEnd();
    FOGCodexViewModel Codex = FOGUiViewModelService::BuildCodex(KnownEntries,FString(),CategoryFilter);
    Codex.VisibleEntries.RemoveAll([&](const auto& Entry)
    { return !Query.IsEmpty() && !Entry.DisplayNameKey.Contains(Query,ESearchCase::IgnoreCase)
        && !KnownSummaries.FindRef(Entry.EntryId).Contains(Query,ESearchCase::IgnoreCase); });
    Codex.VisibleEntries.Sort([](const auto& A,const auto& B)
    { const int32 Order=A.DisplayNameKey.Compare(B.DisplayNameKey,ESearchCase::IgnoreCase);
        return Order==0?A.EntryId.ToString()<B.EntryId.ToString():Order<0; });
    for (FOGCodexEntryViewModel& Entry : Codex.VisibleEntries)
    {
        FOGNarrativeCodexEntry& View = Out.AddDefaulted_GetRef();
        View.Summary = KnownSummaries.FindRef(Entry.EntryId);
        View.SourceEventId=KnownSources.FindRef(Entry.EntryId);
        View.ConfidenceBps=KnownConfidence.FindRef(Entry.EntryId);
        View.Entry = MoveTemp(Entry);
    }
    return true;
}
