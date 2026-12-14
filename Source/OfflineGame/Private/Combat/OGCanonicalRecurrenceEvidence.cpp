#include "Combat/OGCanonicalRecurrenceEvidence.h"
#include "Combat/OGCombatHistory.h"
#include "Combat/OGCombatActionJournal.h"
#include "Characters/OGCharacterGameplayDefinition.h"
#include "World/OGCharacterWorldStateService.h"
#include "World/OGWorldIndividualDefinitions.h"
#include "World/OGStrategicRuleExecution.h"
#include "World/OGSovereigntyJson.h"

using namespace OGSovereigntyJson;

void UOGCanonicalRematchDefinition::CollectRequiredDefinitions(TArray<FOGDefinitionReference>& Out) const
{
    Super::CollectRequiredDefinitions(Out);
    for (const auto& Entry:Requirements)
    {
        Out.Add(Entry.SourceRule);
        if (Entry.Mechanism==EOGRecurrenceSource::GeneratedIndividual)
        {
            FOGDefinitionReference Character; Character.System=TEXT("character"); Character.Id=Entry.GeneratedVersion;
            Out.Add(Character);
        }
    }
}

bool UOGCanonicalRematchDefinition::ValidateResolvedReferences(const FOGDefinitionResolver& Resolve,FString& Error) const
{
    for (const auto& Entry:Requirements)
    {
        const auto& Ref=Entry.SourceRule;
        auto* Source=Resolve(Ref.System,Ref.Id);
        if (Entry.Mechanism==EOGRecurrenceSource::GeneratedIndividual)
        {
            const auto* Origin=Cast<UOGWorldIndividualOriginDefinition>(Source);
            const auto* Kit=Cast<UOGCharacterGameplayDefinition>(Resolve(TEXT("character"),Entry.GeneratedVersion));
            if (!Origin || Origin->DefinitionId!=Ref.Id || !Origin->ValidateDefinition(Error) ||
                !Kit || Kit->DefinitionId!=Entry.GeneratedVersion || Kit->IdentityId!=Entry.GeneratedIdentity ||
                !Kit->ValidateDefinition(Error))
            { if (Error.IsEmpty()) Error=TEXT("A reconstruction requires an admitted World origin."); return false; }
        }
        else
        {
            const auto* Life=Cast<UOGIndividualLifecycleRuleDefinition>(Source);
            if (!Life || Life->DefinitionId!=Ref.Id || !Life->ValidateDefinition(Error) ||
                Life->Transition!=EOGIndividualLifeTransition::Regress || !Life->ContinuityLaw.Id.IsValid() ||
                !Life->ContinuityRouteId.IsValid())
            { if (Error.IsEmpty()) Error=TEXT("A temporal recurrence requires an actual Regression law and route."); return false; }
        }
    }
    return true;
}

namespace OGCanonicalRecurrence
{
FOGEntityId AdmissionId(const FOGEntityId& Battle)
{ return StableId(TEXT("canonical_rematch_admission"),Battle.ToString()); }

static FOGEntityId UseId(const FOGEntityId& Receipt)
{ return StableId(TEXT("canonical_rematch_occurrence"),Receipt.ToString()); }

static bool MatchesText(const TSharedPtr<FJsonObject>& Object,const TCHAR* Key,const FString& Wanted)
{
    FString Text;
    return Object && Object->TryGetStringField(Key,Text) && Text.Equals(Wanted,ESearchCase::CaseSensitive);
}

static bool SameId(const TSharedPtr<FJsonObject>& Object,const TCHAR* Key,const FOGEntityId& Expected)
{
    FOGEntityId Actual;
    return Object && Id(Object,Key,Actual) && Actual==Expected;
}

static bool HasRoot(const FOGWorldEvent& Event,const TSharedPtr<FJsonObject>& Payload,const FOGEntityId& Completion)
{
    return Event.RelatedEntities.Contains(Completion) && SameId(Payload,TEXT("root_cause_event_id"),Completion);
}

// Reopen the generating operand, not just an NPC with a matching identity.
// Loading a historical exercise or preview never calls GenerateIndividual.
static bool GeneratedOrigin(const FOGCanonicalRecurrenceRequirement& Requirement,const FOGWorldEvent& Event,
    const TSharedPtr<FJsonObject>& Payload,const FOGWorldEvent& Cause,const TSharedPtr<FJsonObject>& CausePayload)
{
    const FOGEntityId Request=StableId(TEXT("individual_origin_receipt"),Cause.EventId.ToString()+TEXT(":")+
        LexToString(Requirement.OriginOrdinal));
    if (Event.EventId!=Request || Event.PrimaryEntity!=StableId(TEXT("world_individual"),Request.ToString())) return false;
    const TArray<TSharedPtr<FJsonValue>>* Origins=nullptr;
    if (!CausePayload->TryGetArrayField(TEXT("individual_origins"),Origins) || !Origins ||
        !Origins->IsValidIndex(Requirement.OriginOrdinal)) return false;
    const auto& Value=(*Origins)[Requirement.OriginOrdinal];
    const auto Source=Value && Value->Type==EJson::Object?Value->AsObject():TSharedPtr<FJsonObject>();
    if (!Source || !MatchesText(Source,TEXT("definition_id"),Requirement.SourceRule.Id.ToString())) return false;
    for (const TCHAR* Key:{TEXT("actor_id"),TEXT("location_id"),TEXT("movement_context"),TEXT("seed_exact")})
    {
        FString Exact;
        if (!Source->TryGetStringField(Key,Exact) || !MatchesText(Payload,Key,Exact)) return false;
    }
    return true;
}

static bool IncarnationHistory(IOGWorldStore& Store,const FOGWorldEvent& Event,const TSharedPtr<FJsonObject>& Payload,
    const FOGEntityId& Cause,FOGEntityId& Current,FString& Error)
{
    FOGEntityId Prior;
    if (!Id(Payload,TEXT("incarnation_before"),Prior) || !Id(Payload,TEXT("incarnation_after"),Current) ||
        Current!=StableId(TEXT("individual_incarnation"),Event.EventId.ToString()) || Current==Prior ||
        !SameId(Payload,TEXT("entity_id"),Event.PrimaryEntity)) return false;
    const auto ArchiveId=StableId(TEXT("individual_incarnation_history"),Event.PrimaryEntity.ToString()+TEXT(":")+Prior.ToString());
    TSharedPtr<FJsonObject> Archive; bool Found=false; int64 Tick=-1;
    return Load(Store,ArchiveId,TEXT("individual_incarnation_history"),Found,Archive,Error) && Found &&
        SameId(Archive,TEXT("entity_id"),Event.PrimaryEntity) && SameId(Archive,TEXT("incarnation_id"),Prior) &&
        SameId(Archive,TEXT("next_incarnation_id"),Current) && SameId(Archive,TEXT("transition_receipt_id"),Event.EventId) &&
        SameId(Archive,TEXT("source_event_id"),Cause) && Integer(Archive,TEXT("ended_world_tick"),Tick,-1) && Tick==Event.WorldTick;
}

// The original encounter's terminal receipt is the authority root. Neither
// a similarly named narrative entry nor an older incidence can take its place.
static bool ResolveOccurrence(IOGWorldStore& Store,const FOGCombatHistoryView& History,int64 Tick,
    FOGOptionalPackageHost* Host,FOGRecurrenceMember& Member,FString& Unavailable,FString& Error)
{
    const auto& Requirement=*Member.Requirement;
    const bool Generated=Requirement.Mechanism==EOGRecurrenceSource::GeneratedIndividual;
    const FName Type=Generated?FName(TEXT("individual.generated")):FName(TEXT("individual.regressed"));
    auto* Library=UOGDefinitionLibrary::Get(); const auto& Ref=Requirement.SourceRule;
    auto* Definition=Library?Cast<UOGReusableDefinition>(Library->Resolve(Ref.System,Ref.Id)):nullptr;
    TSharedPtr<FJsonObject> Provenance;
    if (!Definition || !FOGStrategicRuleExecution::CaptureDefinitionProvenance(Store,*Definition,Host,Provenance,Error)) return false;
    const auto* Origin=Cast<UOGWorldIndividualOriginDefinition>(Definition);
    const auto* Life=Cast<UOGIndividualLifecycleRuleDefinition>(Definition);
    if ((Generated && !Origin) || (!Generated && !Life)) return false;
    FOGWorldEventCursor Cursor;
    do
    {
        TArray<FOGWorldEvent> Page; FOGWorldEventCursor Next;
        if (!Store.ListWorldEventsPage(History.CompletionReceipt,Type,false,64,Cursor,Page,Next,Error)) return false;
        for (const FOGWorldEvent& Event:Page)
        {
            if (Event.EventType!=Type || Event.WorldTick<History.EndedWorldTick || Event.WorldTick>Tick ||
                !Event.EventId.IsValid() || !Event.PrimaryEntity.IsValid() ||
                (!Generated && Event.PrimaryEntity!=Member.Original)) continue;
            TSharedPtr<FJsonObject> Payload;
            if (!Read(Event.PayloadJson,Payload,Error)) return false;
            if (!HasRoot(Event,Payload,History.CompletionReceipt) ||
                !MatchesText(Payload,Generated?TEXT("definition_id"):TEXT("rule_id"),Ref.Id.ToString())) continue;
            const TSharedPtr<FJsonObject>* OldProvenance=nullptr;
            if (!Payload->TryGetObjectField(TEXT("definition_provenance"),OldProvenance) || !OldProvenance || !*OldProvenance ||
                !Write(*OldProvenance).Equals(Write(Provenance),ESearchCase::CaseSensitive)) continue;
            FOGEntityId SourceId;
            if (!Id(Payload,TEXT("source_event_id"),SourceId) || !Event.RelatedEntities.Contains(SourceId)) continue;
            bool Found=false; FOGWorldEvent Source;
            if (!Store.TryReadWorldEvent(SourceId,Found,Source,Error)) return false;
            if (!Found || Source.EventId!=SourceId || Source.WorldTick<History.EndedWorldTick ||
                Source.WorldTick>Event.WorldTick || Source.EventId==Event.EventId) continue;
            TSharedPtr<FJsonObject> SourcePayload;
            if (!Read(Source.PayloadJson,SourcePayload,Error)) return false;
            if (SourceId!=History.CompletionReceipt && !HasRoot(Source,SourcePayload,History.CompletionReceipt)) continue;
            FOGEntityId Incarnation;
            if (Generated)
            {
                if (!Origin->AcceptedSourceEventTypes.Contains(Source.EventType) ||
                    !GeneratedOrigin(Requirement,Event,Payload,Source,SourcePayload)) continue;
            }
            else
            {
                if (!Life->AcceptedSourceEventTypes.Contains(Source.EventType) ||
                    !MatchesText(Payload,TEXT("continuity_route_id"),Life->ContinuityRouteId.ToString())) continue;
                if (!IncarnationHistory(Store,Event,Payload,SourceId,Incarnation,Error))
                { if (Error.IsEmpty()) Error=TEXT("The temporal occurrence lost its prior incarnation history."); return false; }
            }
            FOGWorldIndividualView Individual;
            if (!FOGCharacterWorldStateService(Store).ReadIndividual(Event.PrimaryEntity,Tick,Individual,Error)) return false;
            if (!Individual.bAvailable) continue;
            if (Generated)
            {
                if (!Individual.bUniqueWorldIndividual || Individual.OriginDefinitionId!=Ref.Id ||
                    Event.PrimaryEntity==Member.Original || Event.PrimaryEntity==History.RulerId) continue;
            }
            else
            {
                TSharedPtr<FJsonObject> Current;
                if (!Read(Individual.LifecycleJson,Current,Error)) return false;
                if (!SameId(Current,TEXT("incarnation_id"),Incarnation)) continue;
            }
            const auto Used=UseId(Event.EventId); FOGWorldEvent Existing;
            if (!Store.TryReadWorldEvent(Used,Found,Existing,Error)) return false;
            if (Found) continue;
            if (Member.Occurrence.IsValid())
            { Unavailable=TEXT("More than one World occurrence fits this role. A unique source is required."); return true; }
            Member.Occurrence=Event.EventId; Member.Actual=Event.PrimaryEntity; Member.Cause=SourceId;
            if (Requirement.Use==EOGRecurrenceUse::OncePerOccurrence) Member.Consumption=Used;
        }
        if (Next.EventId.IsValid() && Cursor.EventId.IsValid() &&
            (Next.WorldTick>Cursor.WorldTick || (Next.WorldTick==Cursor.WorldTick && Next.EventId.ToString()>=Cursor.EventId.ToString())))
        { Error=TEXT("The World occurrence history did not advance."); return false; }
        Cursor=Next;
    } while (Cursor.EventId.IsValid());
    if (!Member.Occurrence.IsValid())
        Unavailable=TEXT("The required World occurrence and its continuing participant are not currently available.");
    return true;
}

bool Resolve(IOGWorldStore& Store,const UOGCanonicalRematchDefinition& Rule,
    const FOGCombatHistoryView& Previous,const FOGTurnBattleState& Initial,int64 Tick,FOGOptionalPackageHost* Host,
    FOGRecurrenceAdmission& Out,FString& Unavailable,FString& Error)
{
    Out={}; Unavailable.Reset(); Out.HistoricalCompletion=Previous.CompletionReceipt;
    TSet<FOGEntityId> OriginalIds,PresentIds,Receipts;
    TMap<FName,int32> Ordinals;
    for (const auto& Old:Initial.Units)
    {
        const auto* Role=Initial.ParticipantRoles.Find(Old.UnitEntityId);
        if (!Role || Role->IsNone() || !Old.UnitEntityId.IsValid() || OriginalIds.Contains(Old.UnitEntityId))
        { Error=TEXT("The recorded native opening lacks a distinct original participant and role."); return false; }
        OriginalIds.Add(Old.UnitEntityId);
    }
    int32 Resolved=0;
    for (const auto& Old:Initial.Units)
    {
        FOGRecurrenceMember Member;
        Member.Original=Member.Actual=Old.UnitEntityId;
        Member.OriginalIdentity=Old.IdentityId; Member.OriginalVersion=Old.SkillSet.CurrentForm;
        Member.Role=Initial.ParticipantRoles.FindRef(Old.UnitEntityId); Member.Team=Old.TeamIndex;
        const int32 Ordinal=Ordinals.FindOrAdd(Member.Role)++;
        Member.Requirement=Rule.Requirements.FindByPredicate([&](const auto& Entry)
        { return Entry.Role==Member.Role && Entry.RoleOrdinal==Ordinal; });
        if (Member.Requirement)
        {
            ++Resolved;
            if (Member.Requirement->HistoricalIdentity!=Old.IdentityId ||
                Member.Requirement->HistoricalVersion!=Old.SkillSet.CurrentForm ||
                (Member.Requirement->Mechanism==EOGRecurrenceSource::GeneratedIndividual && Member.Original==Previous.RulerId))
            { Unavailable=TEXT("The recorded role does not meet the original recurrence terms."); return true; }
            if (!ResolveOccurrence(Store,Previous,Tick,Host,Member,Unavailable,Error)) return false;
            if (!Unavailable.IsEmpty()) return true;
            if (Receipts.Contains(Member.Occurrence) || (Member.Actual!=Member.Original && OriginalIds.Contains(Member.Actual)))
            { Error=TEXT("A World occurrence or original participant cannot stand in for two different roles."); return false; }
            Receipts.Add(Member.Occurrence);
        }
        if (PresentIds.Contains(Member.Actual))
        { Error=TEXT("A real encounter requires each current participant exactly once."); return false; }
        PresentIds.Add(Member.Actual); Out.Members.Add(MoveTemp(Member));
    }
    if (Resolved!=Rule.Requirements.Num()) Unavailable=TEXT("This historical team lacks a required role.");
    return true;
}

TSharedPtr<FJsonObject> MemberEvidence(const FOGRecurrenceMember& Member)
{
    auto Row=MakeShared<FJsonObject>();
    Row->SetStringField(TEXT("original_id"),Member.Original.ToString());
    Row->SetStringField(TEXT("original_identity"),Member.OriginalIdentity.ToString());
    Row->SetStringField(TEXT("original_version"),Member.OriginalVersion.ToString());
    Row->SetStringField(TEXT("entity_id"),Member.Actual.ToString());
    Row->SetStringField(TEXT("role"),Member.Role.ToString());
    PutInteger(Row,TEXT("team"),Member.Team);
    Row->SetStringField(TEXT("identity_id"),Member.Identity.ToString());
    Row->SetStringField(TEXT("version_id"),Member.Version.ToString());
    Row->SetStringField(TEXT("life_id"),Member.CurrentLife.ToString());
    if (Member.Requirement)
    {
        const bool Generated=Member.Requirement->Mechanism==EOGRecurrenceSource::GeneratedIndividual;
        Row->SetStringField(TEXT("mechanism"),Generated?TEXT("generated"):TEXT("regressed"));
        Row->SetStringField(TEXT("occurrence_id"),Member.Occurrence.ToString());
        Row->SetStringField(TEXT("cause_id"),Member.Cause.ToString());
        Row->SetStringField(TEXT("source_rule_id"),Member.Requirement->SourceRule.Id.ToString());
        PutInteger(Row,TEXT("origin_ordinal"),Member.Requirement->OriginOrdinal);
        Row->SetBoolField(TEXT("consumable"),Member.Consumption.IsValid());
        if (Member.Consumption.IsValid()) Row->SetStringField(TEXT("consumption_id"),Member.Consumption.ToString());
    }
    return Row;
}

bool Consume(IOGWorldStore& Store,const FOGRecurrenceMember& Member,const FOGEntityId& Ruler,
    const FOGEntityId& Battle,const FOGEntityId& History,int64 Tick,FString& Error)
{
    if (!Member.Consumption.IsValid()) return true;
    bool Found=false; FOGWorldEvent Existing;
    if (!Store.TryReadWorldEvent(Member.Consumption,Found,Existing,Error)) return false;
    if (Found) { Error=TEXT("The source occurrence has already admitted a real encounter."); return false; }
    auto Row=MemberEvidence(Member);
    Row->SetStringField(TEXT("historical_battle_id"),History.ToString());
    Row->SetStringField(TEXT("battle_id"),Battle.ToString());
    Row->SetStringField(TEXT("admission_id"),AdmissionId(Battle).ToString());
    return Emit(Store,Member.Consumption,TEXT("rematch.occurrence_used"),Ruler,Tick,Row,
        {Battle,History,Member.Occurrence,Member.Actual,AdmissionId(Battle)},Error);
}
}

namespace OGCanonicalRecurrence
{
static FString AdmissionDigest(const FString& Text)
{
    const FTCHARToUTF8 Bytes(*Text); FSHAHash Digest;
    FSHA1::HashBuffer(Bytes.Get(),Bytes.Length(),Digest.Hash);
    return Digest.ToString();
}

static bool RetainedOccurrence(IOGWorldStore& Store,const TSharedPtr<FJsonObject>& Row,
    const FOGWorldEvent& Admission,const FOGEntityId& Battle,const FOGEntityId& History,
    const FOGWorldEvent& Terminal,const FOGEntityId& Original,const FOGEntityId& Actual,FString& Error)
{
    FString Kind;
    if (!Row->HasField(TEXT("mechanism")))
        return Original==Actual && !Row->HasField(TEXT("occurrence_id")) && !Row->HasField(TEXT("consumption_id"));
    FOGEntityId Occurrence,Cause; FString Rule; bool Consumable=false,Found=false;
    FOGWorldEvent Event,Source; TSharedPtr<FJsonObject> Payload,SourcePayload;
    if (!Row->TryGetStringField(TEXT("mechanism"),Kind) || !Row->TryGetBoolField(TEXT("consumable"),Consumable) ||
        !Id(Row,TEXT("occurrence_id"),Occurrence) || !Id(Row,TEXT("cause_id"),Cause) ||
        !Row->TryGetStringField(TEXT("source_rule_id"),Rule) || !FOGContentId(Rule).IsValid() ||
        !Admission.RelatedEntities.Contains(Occurrence) ||
        !Store.TryReadWorldEvent(Occurrence,Found,Event,Error) || !Found || Event.EventId!=Occurrence ||
        Event.PrimaryEntity!=Actual || Event.WorldTick<Terminal.WorldTick || Event.WorldTick>Admission.WorldTick ||
        !Event.RelatedEntities.Contains(Cause) || !Read(Event.PayloadJson,Payload,Error) ||
        !SameId(Payload,TEXT("source_event_id"),Cause) || !HasRoot(Event,Payload,Terminal.EventId) ||
        !Store.TryReadWorldEvent(Cause,Found,Source,Error) || !Found || Source.EventId!=Cause ||
        Source.WorldTick<Terminal.WorldTick || Source.WorldTick>Event.WorldTick ||
        !Read(Source.PayloadJson,SourcePayload,Error) ||
        (Cause!=Terminal.EventId && !HasRoot(Source,SourcePayload,Terminal.EventId))) return false;
    if (Kind==TEXT("generated"))
    {
        int64 Ordinal=-1; FOGCanonicalRecurrenceRequirement Entry;
        if (Original==Actual || Event.EventType!=TEXT("individual.generated") ||
            !MatchesText(Payload,TEXT("definition_id"),Rule) || !Integer(Row,TEXT("origin_ordinal"),Ordinal,-1) ||
            Ordinal<0 || Ordinal>MAX_int32) return false;
        Entry.OriginOrdinal=static_cast<int32>(Ordinal); Entry.SourceRule.Id=FOGContentId(Rule);
        if (!GeneratedOrigin(Entry,Event,Payload,Source,SourcePayload)) return false;
    }
    else
    {
        FOGEntityId Current;
        if (Kind!=TEXT("regressed") || Original!=Actual || Event.EventType!=TEXT("individual.regressed") ||
            !MatchesText(Payload,TEXT("rule_id"),Rule) || !IncarnationHistory(Store,Event,Payload,Cause,Current,Error)) return false;
    }
    if (!Consumable) return !Row->HasField(TEXT("consumption_id"));
    const auto Consumption=UseId(Occurrence); FOGWorldEvent Use; TSharedPtr<FJsonObject> Consumed;
    return SameId(Row,TEXT("consumption_id"),Consumption) && Admission.RelatedEntities.Contains(Consumption) &&
        Store.TryReadWorldEvent(Consumption,Found,Use,Error) && Found && Use.EventId==Consumption &&
        Use.EventType==TEXT("rematch.occurrence_used") && Use.WorldTick==Admission.WorldTick &&
        Use.PrimaryEntity==Admission.PrimaryEntity && Use.RelatedEntities.Contains(Admission.EventId) &&
        Use.RelatedEntities.Contains(Occurrence) && Use.RelatedEntities.Contains(Battle) &&
        Read(Use.PayloadJson,Consumed,Error) && SameId(Consumed,TEXT("battle_id"),Battle) &&
        SameId(Consumed,TEXT("historical_battle_id"),History) && SameId(Consumed,TEXT("occurrence_id"),Occurrence) &&
        SameId(Consumed,TEXT("entity_id"),Actual) && SameId(Consumed,TEXT("admission_id"),Admission.EventId);
}

static bool OpeningRoster(const TSharedPtr<FJsonObject>& Payload,TMap<FOGEntityId,TPair<FString,FString>>& Out)
{
    const TArray<TSharedPtr<FJsonValue>>* Rows=nullptr;
    if (!Payload->TryGetArrayField(TEXT("opening_units"),Rows) || !Rows || Rows->IsEmpty()) return false;
    for (const auto& Value:*Rows)
    {
        auto Row=Value && Value->Type==EJson::Object?Value->AsObject():TSharedPtr<FJsonObject>();
        FOGEntityId Entity; FString Identity,Version;
        if (!Row || !Id(Row,TEXT("unit_id"),Entity) || Out.Contains(Entity) ||
            !Row->TryGetStringField(TEXT("identity_id"),Identity) || !FOGContentId(Identity).IsValid() ||
            !Row->TryGetStringField(Row->HasField(TEXT("version_before"))?TEXT("version_before"):TEXT("version_id"),Version) ||
            !FOGContentId(Version).IsValid()) return false;
        Out.Add(Entity,TPair<FString,FString>(Identity,Version));
    }
    return true;
}

bool VerifyOpening(IOGWorldStore& Store,const FOGWorldEvent& Opening,
    const TSharedPtr<FJsonObject>& Payload,const FOGEntityId& Battle,FString& Error)
{
    if (!Payload) return false;
    if (!Payload->HasField(TEXT("canonical_recurrence"))) return true; // legacy or ordinary opening
    const auto Fail=[&](){ if (Error.IsEmpty()) Error=TEXT("The saved rematch does not match its original encounter or admitted recurrence."); return false; };
    const TSharedPtr<FJsonObject>* Marker=nullptr;
    const auto ReceiptId=AdmissionId(Battle);
    FOGEntityId History,Completion; bool Found=false,Canonical=false;
    FOGWorldEvent Admission,Terminal,OriginalOpening; TSharedPtr<FJsonObject> Proof,Outcome,Initial;
    FString Encounter,TerminalProof;
    if (Opening.EventId!=FOGCombatActionJournal::EncounterOpeningReceiptId(Battle) ||
        Opening.EventType!=TEXT("combat.encounter_started") || !Opening.RelatedEntities.Contains(ReceiptId) ||
        !SameId(Payload,TEXT("battle_id"),Battle) || !Payload->TryGetStringField(TEXT("encounter_definition_id"),Encounter) ||
        !Payload->TryGetObjectField(TEXT("canonical_recurrence"),Marker) || !Marker || !*Marker ||
        !SameId(*Marker,TEXT("admission_id"),ReceiptId) || !Id(*Marker,TEXT("historical_battle_id"),History) || History==Battle ||
        !Store.TryReadWorldEvent(ReceiptId,Found,Admission,Error) || !Found || Admission.EventId!=ReceiptId ||
        Admission.EventType!=TEXT("combat.canonical_rematch_admitted") || Admission.PrimaryEntity!=Opening.PrimaryEntity ||
        Admission.WorldTick!=Opening.WorldTick || !Admission.RelatedEntities.Contains(History) ||
        !Admission.RelatedEntities.Contains(Battle) || !Admission.RelatedEntities.Contains(Opening.EventId) ||
        !MatchesText(*Marker,TEXT("admission_hash"),AdmissionDigest(Admission.PayloadJson)) || !Read(Admission.PayloadJson,Proof,Error) ||
        !MatchesText(Proof,TEXT("schema"),TEXT("noworld.canonical_recurrence.v2")) || !Proof->TryGetBoolField(TEXT("canonical"),Canonical) ||
        !Canonical || !SameId(Proof,TEXT("battle_id"),Battle) || !SameId(Proof,TEXT("opening_id"),Opening.EventId) ||
        !SameId(Proof,TEXT("historical_battle_id"),History) || !MatchesText(Proof,TEXT("encounter_id"),Encounter) ||
        !Id(Proof,TEXT("historical_completion_id"),Completion) || !Admission.RelatedEntities.Contains(Completion) ||
        !Store.TryReadWorldEvent(Completion,Found,Terminal,Error) || !Found || Terminal.EventId!=Completion ||
        Terminal.PrimaryEntity!=Opening.PrimaryEntity || Terminal.WorldTick>Opening.WorldTick ||
        !Terminal.RelatedEntities.Contains(History) || !Read(Terminal.PayloadJson,Outcome,Error) ||
        !SameId(Outcome,TEXT("battle_id"),History) ||
        !Outcome->TryGetStringField(TEXT("terminal_reward_roster_proof"),TerminalProof) || TerminalProof.IsEmpty()) return Fail();
    const auto HistoricOpeningId=FOGCombatActionJournal::EncounterOpeningReceiptId(History);
    if (!Store.TryReadWorldEvent(HistoricOpeningId,Found,OriginalOpening,Error) || !Found ||
        OriginalOpening.EventId!=HistoricOpeningId || OriginalOpening.EventType!=TEXT("combat.encounter_started") ||
        OriginalOpening.PrimaryEntity!=Opening.PrimaryEntity || OriginalOpening.WorldTick>Terminal.WorldTick ||
        !Read(OriginalOpening.PayloadJson,Initial,Error) || !SameId(Initial,TEXT("battle_id"),History) ||
        !MatchesText(Initial,TEXT("encounter_definition_id"),Encounter)) return Fail();
    TMap<FOGEntityId,TPair<FString,FString>> OriginalUnits,ActualUnits;
    const TArray<TSharedPtr<FJsonValue>>* Members=nullptr;
    if (!OpeningRoster(Initial,OriginalUnits) || !OpeningRoster(Payload,ActualUnits) ||
        !Proof->TryGetArrayField(TEXT("participants"),Members) || !Members ||
        Members->Num()!=OriginalUnits.Num() || Members->Num()!=ActualUnits.Num()) return Fail();
    for (const auto& Value:*Members)
    {
        const auto Row=Value && Value->Type==EJson::Object?Value->AsObject():TSharedPtr<FJsonObject>();
        FOGEntityId Original,Actual,Life; TPair<FString,FString> Before,Now;
        if (!Row || !Id(Row,TEXT("original_id"),Original) || !Id(Row,TEXT("entity_id"),Actual) || !Id(Row,TEXT("life_id"),Life) ||
            !OriginalUnits.RemoveAndCopyValue(Original,Before) || !ActualUnits.RemoveAndCopyValue(Actual,Now) ||
            !Admission.RelatedEntities.Contains(Actual) || !Admission.RelatedEntities.Contains(Original) ||
            !MatchesText(Row,TEXT("original_identity"),Before.Key) || !MatchesText(Row,TEXT("original_version"),Before.Value) ||
            !MatchesText(Row,TEXT("identity_id"),Now.Key) || !MatchesText(Row,TEXT("version_id"),Now.Value) ||
            !RetainedOccurrence(Store,Row,Admission,Battle,History,Terminal,Original,Actual,Error)) return Fail();
    }
    const TArray<TSharedPtr<FJsonValue>>* Costs=nullptr; TSet<FOGContentId> Debits;
    if (!Proof->TryGetArrayField(TEXT("consumed_resources"),Costs) || !Costs) return Fail();
    for (const auto& Value:*Costs)
    {
        const auto Row=Value && Value->Type==EJson::Object?Value->AsObject():TSharedPtr<FJsonObject>();
        FString IdText; int64 Amount=0,Before=0,After=0;
        if (!Row || !Row->TryGetStringField(TEXT("resource_id"),IdText) || !FOGContentId(IdText).IsValid() ||
            Debits.Contains(FOGContentId(IdText)) || !Integer(Row,TEXT("amount"),Amount,-1) ||
            !Integer(Row,TEXT("balance_before"),Before,-1) || !Integer(Row,TEXT("balance_after"),After,-1) ||
            Amount<0 || Before<Amount || After!=Before-Amount) return Fail();
        Debits.Add(FOGContentId(IdText));
    }
    return true;
}

bool MarkOpening(IOGWorldStore& Store,FOGWorldEvent& Opening,const FOGEntityId& History,FString& Error)
{
    bool Found=false; FOGWorldEvent Admission; FOGEntityId Battle; TSharedPtr<FJsonObject> Payload;
    if (!Store.IsWriteTransactionActive() || !Read(Opening.PayloadJson,Payload,Error) ||
        Payload->HasField(TEXT("canonical_recurrence")) || !Id(Payload,TEXT("battle_id"),Battle) ||
        !Store.TryReadWorldEvent(AdmissionId(Battle),Found,Admission,Error) || !Found)
    { if (Error.IsEmpty()) Error=TEXT("A real rematch must retain its matching admission in the opening."); return false; }
    auto Marker=MakeShared<FJsonObject>();
    Marker->SetStringField(TEXT("admission_id"),Admission.EventId.ToString());
    Marker->SetStringField(TEXT("historical_battle_id"),History.ToString());
    Marker->SetStringField(TEXT("admission_hash"),AdmissionDigest(Admission.PayloadJson));
    Payload->SetObjectField(TEXT("canonical_recurrence"),Marker);
    Opening.RelatedEntities.AddUnique(Admission.EventId);
    if (!VerifyOpening(Store,Opening,Payload,Battle,Error)) return false;
    Opening.PayloadJson=Write(Payload); return true;
}
}
