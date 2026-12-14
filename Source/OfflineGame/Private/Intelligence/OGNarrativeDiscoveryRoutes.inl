// Private to OGNarrativeAuthorshipService. These are openings for further
// authorship, not disclosures. No claim value or codex content is copied to
// a character, the player, or an automatic quest/reward.
bool RetainedStatement(IOGWorldStore& Store,const FOGEntityId& Claim,int64 Tick,FObject& Statement,FString& Error)
{
    bool Found=false; int64 Created=0; FOGWorldEvent Actual; FObject Body;
    if (!Claim.IsValid() || !Read(Store,Claim,TEXT("narrative_assertion"),Statement,Found,Error,&Created)) return false;
    if (!Found || Created>Tick) { Statement.Reset(); return true; }
    if (!Event(Store,Id(Statement,TEXT("receipt_id")),Tick,Actual,Error) ||
        Actual.EventType!=TEXT("narrative.assertion_established") || Actual.WorldTick!=Created ||
        Actual.PrimaryEntity!=Id(Statement,TEXT("perspective_id")) || !Actual.RelatedEntities.Contains(Claim) ||
        !Parse(Actual.PayloadJson,Body,Error) ||
        !Equal(MakeShared<FJsonValueObject>(Body),MakeShared<FJsonValueObject>(Statement)))
    { if (Error.IsEmpty()) Error=TEXT("A narrative lead lost its originating assertion."); return false; }
    return true;
}

bool HasReference(const FObject& Statement,const TCHAR* Key,const FOGEntityId& Ref)
{
    const FValues* Values=nullptr;
    return Ref.IsValid() && Statement->TryGetArrayField(Key,Values) &&
        Values->ContainsByPredicate([&](const auto& Value)
        { FString Text; return Value && Value->TryGetString(Text) && Text==Ref.ToString(); });
}

// Address one independent source only. The site may have been learned by a
// report; physical presence now is required separately. Testimony about a
// premise is not an assertion of that premise or of its conclusion.
bool CurrentTrace(IOGWorldStore& Store,const FOGEntityId& Claim,const FObject& Statement,
    const FOGEntityId& Viewer,const FString& Mode,FName Key,const FOGEntityId& Focus,
    int64 Tick,FObject& Out,FString& Error)
{
    Out.Reset();
    if (!Statement || !Viewer.IsValid() || Key.IsNone()) return true;
    FOGKnowledgeFactRecord Fact; bool Found=false,Known=false;
    if (!Store.TryReadKnowledgeFact(Viewer,Key,Focus,Found,Fact,Error)) return false;
    if (!Found || Fact.FactKey!=Key || Fact.SubjectEntityId!=Focus || Fact.OwnerEntityId!=Viewer ||
        Fact.UpdatedWorldTick>Tick || Fact.BeliefState==TEXT("unavailable")) return true;
    if (Mode==TEXT("recalled_premise"))
    {
        if (!OGNarrativeBelief::Presented(Key) || Focus==Claim || !HasReference(Statement,TEXT("premises"),Focus)) return true;
        FObject Premise;
        if (!RetainedStatement(Store,Focus,Tick,Premise,Error)) return false;
        if (!Premise || Premise->GetStringField(TEXT("scope"))!=Statement->GetStringField(TEXT("scope"))) return true;
        if (!FOGNarrativeAuthorshipService::VerifyKnowledgeFact(Store,Fact,Tick,Known,Error)) return false;
        if (!Known) return true;
    }
    else if (Mode==TEXT("site_record"))
    {
        if (Key!=FOGSharedWorldStateService::LocationKnowledgeFactKey() || !Focus.IsValid() ||
            Focus!=Id(Statement,TEXT("subject_id"))) return true;
        FOGWorldPresenceRecord Presence;
        if (!Store.TryReadWorldPresence(Viewer,Found,Presence,Error)) return false;
        if (!Found || Presence.EntityId!=Viewer || Presence.LocationId!=Focus ||
            Presence.UpdatedWorldTick<0 || Presence.UpdatedWorldTick>Tick) return true;
        EOGLocationKnowledgeLevel Level=EOGLocationKnowledgeLevel::Unknown;
        if (!FOGSharedWorldStateService(Store).TryReadLocationKnowledge(Viewer,Focus,Known,Level,Error,Tick)) return false;
        if (!Known || Level<EOGLocationKnowledgeLevel::Observed) return true;
    }
    else if (Mode==TEXT("retained_record"))
    {
        if (Focus.IsValid() || !Key.ToString().StartsWith(TEXT("noworld.narrative.codex."),ESearchCase::CaseSensitive) ||
            !HasReference(Statement,TEXT("evidence_event_ids"),Fact.SourceEventId)) return true;
        FOGWorldEvent Receipt; FObject Body; FString Schema;
        if (!Event(Store,Fact.SourceEventId,Tick,Receipt,Error)) return false;
        if (Receipt.EventType!=OGNarrative::NarrativeReceiptType || Receipt.PrimaryEntity!=Viewer) return true;
        if (!Parse(Receipt.PayloadJson,Body,Error)) return false;
        if (!Body->TryGetStringField(TEXT("schema"),Schema) || Schema!=OGNarrative::NarrativeCommandReceiptSchema) return true;
        // Only v3 records contain the exact independently reopened discovery
        // fingerprint. Older receipts remain readable in their original UI.
    }
    else return true;
    if (!OGGroundedKnowledge::Verify(Store,Fact,Tick,Known,Error)) return false;
    if (!Known) return true;
    FOGKnowledgeFactRecord Prior;
    if (!Store.TryReadKnowledgeFact(Viewer,TEXT("narrative.assertion"),Claim,Found,Prior,Error)) return false;
    if (Found)
    {
        if (!FOGNarrativeAuthorshipService::VerifyKnowledgeFact(Store,Prior,Tick,Known,Error)) return false;
        if (Known) return true;
    }
    FOGWorldIndividualView Life;
    if (!RoutePerson(Store,Viewer,Tick,Life,Error)) return false;
    if (!Life.bAvailable || !Life.LifeId.IsValid()) return true;
    Out=MakeShared<FJsonObject>();
    Out->SetStringField(TEXT("schema"),TEXT("noworld.personal-lead.v1"));
    Out->SetStringField(TEXT("mode"),Mode);
    Out->SetStringField(TEXT("viewer_id"),Viewer.ToString());
    Out->SetStringField(TEXT("viewer_life_id"),Life.LifeId.ToString());
    Out->SetStringField(TEXT("claim_id"),Claim.ToString());
    Out->SetStringField(TEXT("claim_receipt_id"),Id(Statement,TEXT("receipt_id")).ToString());
    if (Focus.IsValid()) Out->SetStringField(TEXT("basis_id"),Focus.ToString());
    Out->SetStringField(TEXT("fact_key"),Fact.FactKey.ToString());
    Out->SetStringField(TEXT("observation_receipt_id"),Fact.SourceEventId.ToString());
    Out->SetStringField(TEXT("observed_tick"),LexToString(Fact.UpdatedWorldTick));
    Out->SetStringField(TEXT("belief"),Fact.BeliefState.ToString());
    return true;
}

bool ReopenTrace(IOGWorldStore& Store,const FOGEntityId& Claim,const FOGEntityId& Viewer,
    const FObject& Expected,int64 Tick,bool& Available,FString& Error)
{
    Available=false; FString Mode,Key;
    if (!Expected || Id(Expected,TEXT("viewer_id"))!=Viewer || Id(Expected,TEXT("claim_id"))!=Claim ||
        !Expected->TryGetStringField(TEXT("mode"),Mode) || !Expected->TryGetStringField(TEXT("fact_key"),Key)) return true;
    FObject Statement,Actual;
    if (!RetainedStatement(Store,Claim,Tick,Statement,Error) ||
        !CurrentTrace(Store,Claim,Statement,Viewer,Mode,FName(*Key),Id(Expected,TEXT("basis_id")),Tick,Actual,Error)) return false;
    Available=Actual && Equal(MakeShared<FJsonValueObject>(Expected),MakeShared<FJsonValueObject>(Actual));
    return true;
}

// Being elsewhere, being off screen, or the absence of a witness in a page
// does not prove a lost opportunity. Require the precise former route, life,
// intervening death, and subsequent observation in canonical append order.
bool LostWitness(IOGWorldStore& Store,const FObject& Mystery,const FObject& Path,
    const FObject& Proof,int64 Tick,FObject& Loss,FString& Error)
{
    Loss.Reset(); const FObject* Old=nullptr;
    if (!Path->TryGetObjectField(TEXT("witness_route"),Old) ||
        Id(*Old,TEXT("viewer_id"))!=Id(Proof,TEXT("viewer_id")) ||
        Id(*Old,TEXT("viewer_life_id"))!=Id(Proof,TEXT("viewer_life_id"))) return true;
    const auto Witness=Id(Path,TEXT("subject_id"));
    FOGWorldIndividualView Life;
    if (!RoutePerson(Store,Witness,Tick,Life,Error)) return false;
    if (Life.bAvailable || Life.LifeState!=TEXT("dead") || !Life.DeathEventId.IsValid() ||
        !Life.LifeId.IsValid() || Life.LifeId!=Id(*Old,TEXT("witness_life_id"))) return true;
    const auto Prior=Id(Mystery,TEXT("receipt_id")),Later=Id(Proof,TEXT("observation_receipt_id"));
    FOGWorldEvent Original,Death,Observation;
    if (!Event(Store,Prior,Tick,Original,Error) || !Event(Store,Life.DeathEventId,Tick,Death,Error) ||
        !Event(Store,Later,Tick,Observation,Error)) return false;
    if (Death.PrimaryEntity!=Witness || Death.EventType!=TEXT("individual.died") ||
        Original.WorldTick>Death.WorldTick || Death.WorldTick>Observation.WorldTick ||
        Original.EventType!=TEXT("narrative.mystery_constructed") ||
        !Original.RelatedEntities.Contains(Id(Mystery,TEXT("id")))) return true;
    bool Comparable=false,Before=false;
    if (!Store.WasEventAppendedBefore(Prior,Life.DeathEventId,Comparable,Before,Error)) return false;
    if (!Comparable || !Before) return true;
    if (!Store.WasEventAppendedBefore(Life.DeathEventId,Later,Comparable,Before,Error)) return false;
    if (!Comparable || !Before) return true;
    Loss=MakeShared<FJsonObject>();
    Loss->SetStringField(TEXT("prior_mystery_id"),Id(Mystery,TEXT("id")).ToString());
    Loss->SetStringField(TEXT("prior_mystery_receipt_id"),Prior.ToString());
    Loss->SetStringField(TEXT("prior_path_key"),Path->GetStringField(TEXT("key")));
    Loss->SetStringField(TEXT("lost_witness_id"),Witness.ToString());
    Loss->SetStringField(TEXT("lost_witness_life_id"),Life.LifeId.ToString());
    Loss->SetStringField(TEXT("loss_receipt_id"),Death.EventId.ToString());
    Loss->SetStringField(TEXT("new_receipt_id"),Later.ToString());
    return true;
}

using FRelevantRecords=TMap<FOGEntityId,TArray<FName>>;

// Search current addresses once, not once per mystery. Carry only the key
// and receipt for records in this exact bounded author projection. The
// underlying personal entries and all unrelated records stay private.
bool ScopedRecords(IOGWorldStore& Store,const UOGIntelligenceDefinition& D,
    const FOGEntityId& Viewer,int64 Tick,const FValues& Claims,const TSet<FOGEntityId>& Targets,
    FRelevantRecords& Records,bool& Complete,FString& Error)
{
    TSet<FOGEntityId> Commands;
    for (const auto& Entry:Claims)
    {
        const auto Claim=Entry->AsObject();
        if (!Targets.Contains(Id(Claim,TEXT("id")))) continue;
        for (const auto& Value:Claim->GetArrayField(TEXT("evidence_event_ids")))
        {
            FGuid G; FOGWorldEvent Receipt;
            if (!FGuid::Parse(Value->AsString(),G) || !Event(Store,FOGEntityId(G),Tick,Receipt,Error)) return false;
            if (Receipt.PrimaryEntity==Viewer && Receipt.EventType==OGNarrative::NarrativeReceiptType)
                Commands.Add(Receipt.EventId);
        }
    }
    if (Commands.IsEmpty()) return true;
    FOGKnowledgeFactCursor Cursor; int32 Retained=0;
    do
    {
        TArray<FOGKnowledgeFactPageEntry> Page; FOGKnowledgeFactCursor Next;
        if (!Store.ListKnowledgeFactsPage(Viewer,Tick,128,Cursor,Page,Next,Error)) return false;
        for (const auto& Entry:Page)
        {
            const auto& Fact=Entry.Fact;
            if (Fact.SubjectEntityId.IsValid() || Fact.OwnerEntityId!=Viewer ||
                !Commands.Contains(Fact.SourceEventId) || !Fact.FactKey.ToString().StartsWith(
                    TEXT("noworld.narrative.codex."),ESearchCase::CaseSensitive)) continue;
            if (Retained>=D.MaximumContextFacts) { Complete=false; return true; }
            Records.FindOrAdd(Fact.SourceEventId).Add(Fact.FactKey);
            ++Retained;
        }
        if (Next.IsValid() && (!Next.Follows(Cursor) || (!Page.IsEmpty() && !(Next==Page.Last().Cursor))))
        { Error=TEXT("Personal discovery lost its exact Knowledge continuation."); return false; }
        Cursor=Next;
    } while (Cursor.IsValid());
    return true;
}

FString LeadKey(const FObject& Proof)
{
    // Do not fingerprint the JSON map's iteration order. The evidence
    // identity is independent of which later inquiry happened to find it.
    FString Address=TEXT("noworld:personal-lead:v1");
    for (const TCHAR* Field:{TEXT("claim_id"),TEXT("viewer_id"),TEXT("viewer_life_id"),TEXT("mode"),
        TEXT("basis_id"),TEXT("fact_key"),TEXT("observation_receipt_id")})
    {
        FString Value; Proof->TryGetStringField(Field,Value);
        Address+=TEXT(":")+LexToString(Value.Len())+TEXT(":")+Value;
    }
    return TEXT("trace:")+Stable(Address).ToString();
}

bool ProjectEvidencePaths(IOGWorldStore& Store,const UOGIntelligenceDefinition& D,const FOGStrategicRuleContext& C,
    const FOGEntityId& Viewer,const FValues& Participants,const FValues& Claims,
    FValues& Mysteries,int32& Count,int64& Bytes,bool& Complete,FString& Error)
{
    const auto Cause=Id(C.Facts,TEXT("source_event_id"));
    if (!Viewer.IsValid() || !Cause.IsValid()) return true;
    const auto* Person=Participants.FindByPredicate([&](const auto& Entry){return Id(Entry->AsObject(),TEXT("id"))==Viewer;});
    if (!Person) return true;
    const FName PersonKind(*(*Person)->AsObject()->GetStringField(TEXT("kind")));
    if (PersonKind!=TEXT("npc") && PersonKind!=TEXT("ruler") && PersonKind!=TEXT("character_manifestation")) return true;
    TMap<FOGEntityId,FObject> Statements;
    for (const auto& Row:Claims) Statements.Add(Id(Row->AsObject(),TEXT("id")),Row->AsObject());
    TSet<FString> Offered; TSet<FOGEntityId> Targets;
    TMap<FOGEntityId,TArray<FObject>> Prior;
    for (const auto& Value:Mysteries)
    {
        const auto M=Value->AsObject(); const auto Claim=Id(M,TEXT("claim_ref"));
        for (const auto& Entry:M->GetArrayField(TEXT("paths")))
            Offered.Add(Entry->AsObject()->GetStringField(TEXT("key")));
        if (!Statements.Contains(Claim) || M->GetStringField(TEXT("definition_id"))!=D.DefinitionId.ToString() ||
            M->GetStringField(TEXT("source_revision"))!=D.AsterionSource.Revision) continue;
        const auto* R=Rule(D,M);
        if (!R || !R->bAllowMysteries || (!R->SubjectKinds.IsEmpty() && !R->SubjectKinds.Contains(PersonKind))) continue;
        Prior.FindOrAdd(Claim).Add(M); Targets.Add(Claim);
    }
    if (Targets.IsEmpty()) return true;
    FRelevantRecords Records;
    if (!ScopedRecords(Store,D,Viewer,C.WorldTick,Claims,Targets,Records,Complete,Error)) return false;
    for (const auto& Value:Claims)
    {
        const auto Statement=Value->AsObject(); const auto Claim=Id(Statement,TEXT("id"));
        const auto* Sources=Prior.Find(Claim); if (!Sources) continue;
        auto Offer=[&](const FString& Mode,FName Key,const FOGEntityId& Focus)
        {
            if (Count>=D.MaximumAuthorshipRecords || Bytes>=D.MaximumAuthorshipBytes) { Complete=false; return true; }
            FObject Proof;
            if (!CurrentTrace(Store,Claim,Statement,Viewer,Mode,Key,Focus,C.WorldTick,Proof,Error)) return false;
            if (!Proof) return true;
            const auto Address=LeadKey(Proof);
            if (Offered.Contains(Address)) return true;
            FObject Loss,Source;
            // A lost witness belongs to the exact prior hypothesis/answer, not
            // merely another question with a similar subject or an absent NPC.
            for (const auto& M:*Sources)
            {
                for (const auto& Entry:M->GetArrayField(TEXT("paths")))
                {
                    const auto Path=Entry->AsObject();
                    if (Path->GetBoolField(TEXT("currently_available"))) continue;
                    if (!LostWitness(Store,M,Path,Proof,C.WorldTick,Loss,Error)) return false;
                    if (Loss) break;
                }
                if (Loss) { Source=M; break; }
            }
            if (!Source) Source=(*Sources)[0];
            const auto* R=Rule(D,Source); if (!R) return false;
            auto Path=MakeShared<FJsonObject>();
            Path->SetStringField(TEXT("key"),Address);
            Path->SetStringField(TEXT("subject_id"),Viewer.ToString());
            Path->SetStringField(TEXT("rule_id"),R->RuleId.ToString());
            FValues Cited{MakeShared<FJsonValueString>(Cause.ToString())};
            const auto Previous=Id(Source,TEXT("receipt_id"));
            if (Previous!=Cause) Cited.Add(MakeShared<FJsonValueString>(Previous.ToString()));
            Path->SetArrayField(TEXT("evidence_event_ids"),Cited);
            auto PC=CandidateContext(C,Path,Viewer,Viewer); bool Approved=false;
            if (!FOGStrategicRuleExecution::Evaluate(Store,R->AdmissionJson,PC,Approved,Error)) return false;
            if (!Approved) return true;
            Path->SetObjectField(TEXT("trace_route"),Proof);
            if (Loss) Path->SetObjectField(TEXT("replacement_for"),Loss);
            Path->SetBoolField(TEXT("candidate_only"),true);
            Path->SetBoolField(TEXT("currently_available"),true);
            const int64 Size=FTCHARToUTF8(*Encode(Path)).Length()+1;
            if (Size>D.MaximumAuthorshipBytes-Bytes) { Complete=false; return true; }
            FValues Paths=Source->GetArrayField(TEXT("paths"));
            Paths.Add(MakeShared<FJsonValueObject>(Path)); Source->SetArrayField(TEXT("paths"),Paths);
            ++Count; Bytes+=Size; Offered.Add(Address);
            return true;
        };
        for (const auto& Premise:Statement->GetArrayField(TEXT("premises")))
        {
            FGuid G; if (!FGuid::Parse(Premise->AsString(),G)) return false;
            for (FName Key:{FName(TEXT("narrative.assertion")),FName(TEXT("narrative.testimony"))})
                if (!Offer(TEXT("recalled_premise"),Key,FOGEntityId(G))) return false;
        }
        if (!Offer(TEXT("site_record"),FOGSharedWorldStateService::LocationKnowledgeFactKey(),Id(Statement,TEXT("subject_id")))) return false;
        for (const auto& ValueRef:Statement->GetArrayField(TEXT("evidence_event_ids")))
        {
            FGuid G; if (!FGuid::Parse(ValueRef->AsString(),G)) return false;
            if (const auto* Names=Records.Find(FOGEntityId(G)))
                for (FName Key:*Names) if (!Offer(TEXT("retained_record"),Key,{})) return false;
        }
    }
    return true;
}

// Reopen the accepted path after the operator graph has committed its
// mechanical nodes but before this transaction publishes any new question.
// A producer cannot add, replace, or reorder proof operands.
bool MatchProjectedTrace(IOGWorldStore& Store,const FObject& Memory,const FObject& Output,
    const FOGEntityId& Claim,const FOGEntityId& Viewer,const FString& Mode,int64 Tick,FString& Error)
{
    if (!Memory || Id(Output,TEXT("subject_id"))!=Viewer) return false;
    const FString Address=Output->GetStringField(TEXT("key"));
    for (const auto& Source:Memory->GetArrayField(TEXT("mysteries")))
    {
        const auto M=Source->AsObject();
        if (Id(M,TEXT("claim_ref"))!=Claim || M->GetStringField(TEXT("mode"))!=Mode) continue;
        for (const auto& Entry:M->GetArrayField(TEXT("paths")))
        {
            const auto Offer=Entry->AsObject(); const FObject* Proof=nullptr; bool Candidate=false;
            if (!Offer->TryGetBoolField(TEXT("candidate_only"),Candidate) || !Candidate ||
                !Offer->TryGetObjectField(TEXT("trace_route"),Proof) || Id(Offer,TEXT("subject_id"))!=Viewer ||
                Offer->GetStringField(TEXT("key"))!=Address || LeadKey(*Proof)!=Address ||
                Offer->GetStringField(TEXT("rule_id"))!=Output->GetStringField(TEXT("rule_id")) ||
                !Equal(Offer->TryGetField(TEXT("evidence_event_ids")),Output->TryGetField(TEXT("evidence_event_ids")))) continue;
            bool Available=false;
            if (!ReopenTrace(Store,Claim,Viewer,*Proof,Tick,Available,Error) || !Available) return false;
            const FObject* Loss=nullptr;
            if (Offer->TryGetObjectField(TEXT("replacement_for"),Loss))
            {
                FObject Current;
                for (const auto& Old:M->GetArrayField(TEXT("paths")))
                {
                    const auto Path=Old->AsObject();
                    if (Path->GetStringField(TEXT("key"))!=(*Loss)->GetStringField(TEXT("prior_path_key"))) continue;
                    if (!LostWitness(Store,M,Path,*Proof,Tick,Current,Error)) return false;
                    break;
                }
                if (!Current || !Equal(MakeShared<FJsonValueObject>(Current),MakeShared<FJsonValueObject>(*Loss))) return false;
                Output->SetObjectField(TEXT("replacement_for"),Current);
            }
            Output->SetObjectField(TEXT("trace_route"),*Proof);
            return true;
        }
    }
    return false;
}
