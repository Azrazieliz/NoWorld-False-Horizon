#include "UI/OGNativeRecordsPresentation.h"

#include "Dom/JsonObject.h"
#include "Misc/SecureHash.h"
#include "Narrative/OGNarrativeChronicle.h"
#include "Persistence/OGWorldStore.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "UI/OGNativeUiContent.h"
#include "UI/OGReportPresentation.h"
#include "UI/OGUiViewModelService.h"

namespace
{
bool Begin(IOGWorldStore& Store,const FOGEntityId& Ruler,int64 Tick,FOGCanonicalReadStamp& Stamp,FString& Error)
{
    Error.Reset();
    if (!IsInGameThread() || !Ruler.IsValid() || Tick<0 || !Store.IsOpen() || Store.IsWriteTransactionActive() ||
        !Store.TryGetCanonicalReadStamp(Stamp))
    { Error=TEXT("Records require stable current owner-scoped canonical state."); return false; }
    return true;
}
bool Finish(IOGWorldStore& Store,const FOGCanonicalReadStamp& Before,FString& Error)
{
    FOGCanonicalReadStamp After;
    if (!Store.TryGetCanonicalReadStamp(After) || Before!=After)
    { Error=TEXT("The World changed during Records projection."); return false; }
    return true;
}
FString PlainText(const FString& Value)
{
    const FString Text=Value.TrimStartAndEnd(); FGuid Guid;
    // Machine identities are not player-facing fallback prose.
    return Text.IsEmpty() || FGuid::Parse(Text,Guid) || FOGContentId(Text).IsValid()?FString():Text;
}
FString Field(const TSharedPtr<FJsonObject>& Object,const TCHAR* Key)
{ FString Text; return Object && Object->TryGetStringField(Key,Text)?PlainText(Text):FString(); }
FString FactText(const FString& Json)
{
    return FOGReportPresentation::KnowledgeText(Json);
}
FName CategoryFor(FName Key)
{
    FString Name=Key.ToString().ToLower(); Name.RemoveFromStart(TEXT("noworld."));
    Name.ReplaceInline(TEXT("_"),TEXT("."));
    const auto Has=[&](const TCHAR* Prefix){return Name.StartsWith(Prefix);};
    if (Has(TEXT("territory.")) || Has(TEXT("domain.")) || Has(TEXT("domain_core.")) || Has(TEXT("sovereignty.")) || Has(TEXT("grand.")) || Has(TEXT("class.grand."))) return TEXT("sovereignty");
    if (Has(TEXT("project.")) || Has(TEXT("facility.")) || Has(TEXT("civilization.")) || Has(TEXT("settlement."))) return TEXT("projects");
    if (Has(TEXT("dispatch.")) || Has(TEXT("gathering.")) || Has(TEXT("ecology."))) return TEXT("dispatch");
    if (Has(TEXT("army.")) || Has(TEXT("war.")) || Has(TEXT("military.")) || Has(TEXT("battle.")) || Has(TEXT("combat."))) return TEXT("conflict");
    if (Has(TEXT("shipment.")) || Has(TEXT("logistics.")) || Has(TEXT("transport."))) return TEXT("logistics");
    if (Has(TEXT("narrative.")) || Has(TEXT("quest.")) || Has(TEXT("dialogue.")) || Has(TEXT("memory."))) return TEXT("story");
    if (Has(TEXT("gacha.")) || Has(TEXT("acquisition."))) return TEXT("acquisition");
    if (Has(TEXT("inventory.")) || Has(TEXT("item.")) || Has(TEXT("equipment.")) || Has(TEXT("object."))) return TEXT("possessions");
    if (Has(TEXT("character.")) || Has(TEXT("manifestation.")) || Has(TEXT("individual.")) || Has(TEXT("class.")) || Has(TEXT("skill.")) || Has(TEXT("advancement.")) || Has(TEXT("world.fantasm."))) return TEXT("characters");
    if (Has(TEXT("faction.")) || Has(TEXT("diplomacy.")) || Has(TEXT("treaty.")) || Has(TEXT("relationship."))) return TEXT("relations");
    if (Has(TEXT("location.")) || Has(TEXT("world.")) || Has(TEXT("exploration.")) || Has(TEXT("reality."))) return TEXT("journey");
    return TEXT("other");
}
FString PublishedLabel(FName Kind,FName Key,const TCHAR* Namespace,const FString& Fallback)
{
    const FString Raw=Key.ToString(); const FOGContentId Id(FOGContentId(Raw).IsValid()?Raw:FString(Namespace)+TEXT(":")+Raw);
    return Id.IsValid()?UOGNativeUiContentDefinition::LabelOr(Kind,Id,FText::FromString(Fallback)).ToString():Fallback;
}
FString EventTitle(FName Type,FName Category)
{
    FString Fallback;
    if (Type==TEXT("territory.displaced")) Fallback=TEXT("Control of a Territory was displaced");
    else if (Type==TEXT("territory.reclaimed")) Fallback=TEXT("A Territory was reclaimed");
    else if (Type==TEXT("territory.lost")) Fallback=TEXT("A territorial claim ended");
    else if (Type==TEXT("project.started")) Fallback=TEXT("A Project began");
    else if (Type==TEXT("project.completed")) Fallback=TEXT("A Project was completed");
    else if (Type==TEXT("project.phase_resolved")) Fallback=TEXT("A Project phase was resolved");
    else if (Type==TEXT("domain.heart_activated")) Fallback=TEXT("A Domain heart awakened");
    else if (Type==TEXT("domain.heart_lost")) Fallback=TEXT("A Domain lost its heart");
    else if (Type==TEXT("domain.heart_reconstitution_started")) Fallback=TEXT("A lost heart's reconstitution began");
    else if (Type==TEXT("domain.heart_reconstituted")) Fallback=TEXT("A Domain heart was reconstituted");
    else if (Type==TEXT("domain_core.broken")) Fallback=TEXT("A Core was broken");
    else if (Type==TEXT("domain_core.captured")) Fallback=TEXT("An intact Core was captured");
    else if (Type==TEXT("domain_core.fused")) Fallback=TEXT("Cores were fused");
    else if (Type==TEXT("dispatch.gathering_started") || Type==TEXT("dispatch.authored_started")) Fallback=TEXT("A Dispatch set out");
    else if (Type==TEXT("dispatch.return_ordered")) Fallback=TEXT("A Dispatch party was called back");
    else if (Type==TEXT("dispatch.participants_recovered")) Fallback=TEXT("A Dispatch recovery interval ended");
    else if (Type==TEXT("dispatch.gathering_resolved") || Type==TEXT("dispatch.authored_resolved")) Fallback=TEXT("A Dispatch was resolved");
    else if (Type==TEXT("character.version_transition")) Fallback=TEXT("A Manifestation changed form");
    else if (Type==TEXT("class.grand_competition_opened")) Fallback=TEXT("A Grand contest began");
    else if (Type==TEXT("class.grand_competition_resolved")) Fallback=TEXT("A Grand contest concluded");
    else if (Type==TEXT("class.grand_appointed")) Fallback=TEXT("A Grand bearer was appointed");
    else if (Type==TEXT("class.grand_vacated")) Fallback=TEXT("A Grand seat became vacant");
    else if (Type==TEXT("class.grand_mandate_updated")) Fallback=TEXT("A Grand mandate changed");
    else Fallback=FOGNativeRecordsPresentation::CategoryTitle(Category)+TEXT(" · Recorded event");
    return PublishedLabel(TEXT("event_type"),Type,TEXT("event"),Fallback);
}
bool EventVisible(const FOGWorldEvent& Event,const FOGEntityId& Ruler,int64 Tick)
{
    return Event.EventId.IsValid() && Event.bChronicleEligible && Event.WorldTick>=0 && Event.WorldTick<=Tick &&
        (Event.PrimaryEntity==Ruler || Event.RelatedEntities.Contains(Ruler));
}
bool Matches(const FOGNativeRecordRow& Row,const FOGNativeRecordsQuery& Query)
{
    if (!Query.Category.IsNone() && Query.Category!=Row.Category) return false;
    if (Query.KnowledgeState>0 && static_cast<int32>(Row.KnowledgeState)!=Query.KnowledgeState) return false;
    const FString Search=Query.Search.TrimStartAndEnd();
    return Search.IsEmpty() || Row.Title.Contains(Search,ESearchCase::IgnoreCase) || Row.Body.Contains(Search,ESearchCase::IgnoreCase) ||
        Row.Subject.Contains(Search,ESearchCase::IgnoreCase) || Row.Source.Contains(Search,ESearchCase::IgnoreCase) ||
        FOGNativeRecordsPresentation::CategoryTitle(Row.Category).Contains(Search,ESearchCase::IgnoreCase) ||
        FOGReportPresentation::KnowledgeStateLabel(Row.KnowledgeState).Contains(Search,ESearchCase::IgnoreCase);
}
FString KnowledgeRowKey(const FOGEntityId& Owner,const FOGKnowledgeFactCursor& Cursor)
{
    const FString Identity=Owner.ToString()+TEXT("|")+LexToString(Cursor.StorageFactKey.Len())+TEXT("|")+
        Cursor.StorageFactKey+TEXT("|")+Cursor.SubjectEntityId.ToString();
    const FTCHARToUTF8 Bytes(*Identity);
    FMD5 Hash; Hash.Update(reinterpret_cast<const uint8*>(Bytes.Get()),Bytes.Length());
    uint8 Digest[16]; Hash.Final(Digest); return BytesToHex(Digest,16).ToLower();
}
bool ReadKnownName(IOGWorldStore& Store,const FOGEntityId& Ruler,const FOGEntityId& Subject,int64 Tick,
    TMap<FOGEntityId,FString>& Names,FString& Error)
{
    if (!Subject.IsValid() || Names.Contains(Subject)) return true;
    if (Subject==Ruler) { Names.Add(Subject,TEXT("Your Ruler")); return true; }
    FString Name; int64 Newest=-1; FString SelectedKey;
    for (const TCHAR* Spelling:{TEXT("name"),TEXT("display_name"),TEXT("identity.name"),TEXT("entity.name"),TEXT("location.name")})
    {
        bool Found=false,Visible=false; FOGKnowledgeFactRecord Fact;
        if (!Store.TryReadKnowledgeFact(Ruler,FName(Spelling),Subject,Found,Fact,Error)) return false;
        if (!Found || Fact.OwnerEntityId!=Ruler || Fact.SubjectEntityId!=Subject || Fact.FactKey!=FName(Spelling) ||
            Fact.BeliefState!=TEXT("confirmed") || Fact.UpdatedWorldTick>Tick || Fact.LearnedWorldTick>Tick) continue;
        if (!FOGUiViewModelService::VerifyProjectedKnowledgeFact(Store,Fact,Tick,Visible,Error)) return false;
        if (!Visible) continue;
        const FString Candidate=FactText(Fact.ValueJson);
        if (!Candidate.IsEmpty() && (Fact.UpdatedWorldTick>Newest ||
            (Fact.UpdatedWorldTick==Newest && FString(Spelling)<SelectedKey)))
        { Name=Candidate; Newest=Fact.UpdatedWorldTick; SelectedKey=Spelling; }
    }
    Names.Add(Subject,MoveTemp(Name));
    return true;
}
FOGNativeRecordRow ProjectEvent(const FOGWorldEvent& Event,const FOGEntityId& Ruler,
    const TMap<FOGEntityId,FString>& Names)
{
    FOGNativeRecordRow Row; Row.Key=Event.EventId.ToString(); Row.EventId=Event.EventId;
    Row.SubjectId=Event.PrimaryEntity; Row.WorldTick=Event.WorldTick; Row.Category=CategoryFor(Event.EventType);
    Row.Title=EventTitle(Event.EventType,Row.Category); Row.Subject=Names.FindRef(Event.PrimaryEntity);
    TSharedPtr<FJsonObject> Payload;
    if (FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Event.PayloadJson),Payload) && Payload)
    {
        const FString Importance=Field(Payload,TEXT("importance"));
        if (Importance==TEXT("critical") || Importance==TEXT("major") || Importance==TEXT("significant")) Row.Importance=FName(*Importance);
        // An event's related-entity list is not permission to dump another
        // participant's details. Only personal Chronicle receipts contribute
        // their deliberately written summary fields to this general adapter.
        if (Event.PrimaryEntity==Ruler)
        {
            Row.Body=Field(Payload,TEXT("player_summary"));
            if (Row.Body.IsEmpty()) Row.Body=Field(Payload,TEXT("summary"));
            if (Row.Body.IsEmpty()) Row.Body=Field(Payload,TEXT("outcome_summary"));
            FString Memory;
            if (Event.EventType==OGNarrative::NarrativeReceiptType && OGNarrative::DescribeMemoryReceipt(Payload,Memory))
            { Row.Title=Memory; Row.Body.Reset(); }
        }
    }
    Row.Source=TEXT("Your Chronicle"); return Row;
}
}

TArray<TPair<FName,FString>> FOGNativeRecordsPresentation::Categories()
{
    return {{NAME_None,TEXT("All subjects")},{TEXT("journey"),TEXT("Journey and discovery")},
        {TEXT("characters"),TEXT("Characters and skills")},{TEXT("sovereignty"),TEXT("Sovereignty and Domains")},
        {TEXT("projects"),TEXT("Projects and settlements")},{TEXT("dispatch"),TEXT("Dispatch and gathering")},
        {TEXT("conflict"),TEXT("War and combat")},{TEXT("logistics"),TEXT("Logistics")},{TEXT("story"),TEXT("Story and memory")},
        {TEXT("acquisition"),TEXT("Acquisition")},{TEXT("possessions"),TEXT("Items and equipment")},
        {TEXT("relations"),TEXT("Relations")},{TEXT("other"),TEXT("Other records")}};
}
FName FOGNativeRecordsPresentation::Classify(FName SourceKey) { return CategoryFor(SourceKey); }
FString FOGNativeRecordsPresentation::CategoryTitle(FName Category)
{ for (const auto& Pair:Categories()) if (Pair.Key==Category) return Pair.Value; return TEXT("Recorded knowledge"); }

bool FOGNativeRecordsPresentation::ReadChroniclePage(IOGWorldStore& Store,const FOGEntityId& Ruler,int64 Tick,
    const FOGWorldEventCursor& Before,const FOGNativeRecordsQuery& Query,
    TArray<FOGNativeRecordRow>& Out,FOGWorldEventCursor& Next,FString& Error)
{
    Out.Reset(); Next=FOGWorldEventCursor(); FOGCanonicalReadStamp Stamp;
    if (!Begin(Store,Ruler,Tick,Stamp,Error)) return false;
    TMap<FOGEntityId,FString> Names;
    // This is a per-interaction work budget, never a history horizon. Empty
    // filtered batches retain continuation so older matching history is reachable.
    constexpr int32 ReadBatch=128,VisibleBatch=24;
    TArray<FOGWorldEvent> Events; FOGWorldEventCursor BackendNext,LastShown;
    if (!Store.ListWorldEventsPage(Ruler,NAME_None,true,ReadBatch,Before,Events,BackendNext,Error)) return false;
    TArray<FOGNativeRecordRow> Candidate;
    for (const auto& Event:Events)
    {
        if (!EventVisible(Event,Ruler,Tick)) continue;
        if (!ReadKnownName(Store,Ruler,Event.PrimaryEntity,Tick,Names,Error)) return false;
        auto Row=ProjectEvent(Event,Ruler,Names); if (!Matches(Row,Query)) continue;
        if (Candidate.Num()==VisibleBatch) { Next=LastShown; break; }
        LastShown={Event.WorldTick,Event.EventId}; Candidate.Add(MoveTemp(Row));
    }
    if (!Next.EventId.IsValid()) Next=BackendNext;
    if (Before.EventId.IsValid() && Next.EventId.IsValid() && (Next.WorldTick>Before.WorldTick ||
        (Next.WorldTick==Before.WorldTick && Next.EventId.ToString()>=Before.EventId.ToString())))
    { Next=FOGWorldEventCursor(); Error=TEXT("Chronicle continuation did not advance."); return false; }
    if (!Finish(Store,Stamp,Error)) { Next=FOGWorldEventCursor(); return false; }
    Out=MoveTemp(Candidate); return true;
}

bool FOGNativeRecordsPresentation::ReadIntelligencePage(IOGWorldStore& Store,const FOGEntityId& Ruler,int64 Tick,
    const FOGKnowledgeFactCursor& Before,const FOGNativeRecordsQuery& Query,
    TArray<FOGNativeRecordRow>& Out,FOGKnowledgeFactCursor& Next,FString& Error)
{
    Out.Reset(); Next={}; FOGCanonicalReadStamp Stamp; if (!Begin(Store,Ruler,Tick,Stamp,Error)) return false;
    constexpr int32 ReadBatch=128,VisibleBatch=24;
    TMap<FOGEntityId,FString> Names; TArray<FOGKnowledgeFactPageEntry> Facts;
    FOGKnowledgeFactCursor BackendNext,LastShown;
    if (!Store.ListKnowledgeFactsPage(Ruler,Tick,ReadBatch,Before,Facts,BackendNext,Error)) return false;
    TArray<FOGNativeRecordRow> Candidate;
    for (const auto& Entry:Facts)
    {
        const auto& Fact=Entry.Fact;
        if (Fact.OwnerEntityId!=Ruler || Fact.UpdatedWorldTick>Tick || Fact.LearnedWorldTick>Tick) continue;
        bool Visible=false;
        if (!FOGUiViewModelService::VerifyProjectedKnowledgeFact(Store,Fact,Tick,Visible,Error)) return false;
        if (!Visible) continue;
        const auto Knowledge=FOGUiViewModelService::ProjectKnowledgeFact(&Fact,Fact.BeliefState==TEXT("outdated"));
        if (Knowledge.KnowledgeState==EOGUiKnowledgeState::Unknown) continue;
        if (!ReadKnownName(Store,Ruler,Fact.SubjectEntityId,Tick,Names,Error) ||
            !ReadKnownName(Store,Ruler,Knowledge.SourceEntityId,Tick,Names,Error)) return false;
        FOGNativeRecordRow Row; Row.Key=KnowledgeRowKey(Ruler,Entry.Cursor);
        Row.SubjectId=Fact.SubjectEntityId; Row.SourceEventId=Knowledge.SourceEventId; Row.WorldTick=Fact.UpdatedWorldTick;
        Row.Category=CategoryFor(Fact.FactKey); Row.KnowledgeState=Knowledge.KnowledgeState;
        Row.ConfidenceBps=FMath::Clamp(Knowledge.ConfidenceBps,0,10000);
        Row.Title=PublishedLabel(TEXT("knowledge_fact"),Fact.FactKey,TEXT("knowledge"),CategoryTitle(Row.Category));
        Row.Body=FactText(Knowledge.ValueJson); Row.Subject=Names.FindRef(Fact.SubjectEntityId);
        Row.Source=Names.FindRef(Knowledge.SourceEntityId);
        if (Row.SourceEventId.IsValid())
        {
            bool Found=false; FOGWorldEvent Source;
            if (!Store.TryReadWorldEvent(Row.SourceEventId,Found,Source,Error)) return false;
            Row.bHasAccessibleSource=Found && Source.WorldTick<=Fact.UpdatedWorldTick && EventVisible(Source,Ruler,Tick);
            if (Row.Source.IsEmpty() && Row.bHasAccessibleSource) Row.Source=EventTitle(Source.EventType,CategoryFor(Source.EventType));
        }
        if (Row.Source.IsEmpty()) Row.Source=TEXT("Source identity not known");
        if (!Matches(Row,Query)) continue;
        if (Candidate.Num()==VisibleBatch) { Next=LastShown; break; }
        LastShown=Entry.Cursor; Candidate.Add(MoveTemp(Row));
    }
    if (!Next.IsValid()) Next=BackendNext;
    if (Next.IsValid() && !Next.Follows(Before))
    { Next={}; Error=TEXT("Knowledge continuation did not advance."); return false; }
    if (!Finish(Store,Stamp,Error)) { Next={}; return false; }
    Out=MoveTemp(Candidate); return true;
}

bool FOGNativeRecordsPresentation::ReadEvent(IOGWorldStore& Store,const FOGEntityId& Ruler,int64 Tick,
    const FOGEntityId& EventId,bool& Visible,FOGNativeRecordRow& Out,FString& Error)
{
    Out=FOGNativeRecordRow(); Visible=false; FOGCanonicalReadStamp Stamp;
    if (!EventId.IsValid() || !Begin(Store,Ruler,Tick,Stamp,Error)) return false;
    bool Found=false; FOGWorldEvent Event;
    if (!Store.TryReadWorldEvent(EventId,Found,Event,Error)) return false;
    if (!Found || !EventVisible(Event,Ruler,Tick)) return Finish(Store,Stamp,Error);
    TMap<FOGEntityId,FString> Names; if (!ReadKnownName(Store,Ruler,Event.PrimaryEntity,Tick,Names,Error)) return false;
    auto Candidate=ProjectEvent(Event,Ruler,Names);
    if (!Finish(Store,Stamp,Error)) return false;
    Out=MoveTemp(Candidate); Visible=true; return true;
}
