// Private to OGIntelligenceContentAdmissionService. At most one page of
// descriptor coordinates is resident; no page keeps the full source snapshot.
struct FSemanticCandidate
{
    FOGEntityId Id;
    UOGIntelligenceContentDefinition* Descriptor=nullptr;
    FString Revision,AvailabilityReceipt,FirstTick;
    TArray<TSharedPtr<FJsonValue>> Evidence;
    bool bEvidenceComplete=true;
};

bool SemanticDiscovery(IOGWorldStore& Store,const FOGEntityId& Perspective,int64 Tick,
    TArray<FSemanticCandidate>& Candidates,int32& ExtraEvidence,FString& Error)
{
    if (Candidates.IsEmpty()) return true;
    TMap<FString,int32> ByRevision;
    for (int32 Index=0;Index<Candidates.Num();++Index)
    {
        const auto& Candidate=Candidates[Index];
        if (Candidate.Descriptor->DiscoveryFactKeys.IsEmpty()) continue;
        // The digest includes the exact descriptor ID and target, so two
        // different active admissions cannot legitimately share it.
        if (ByRevision.Contains(Candidate.Revision))
        { Error=TEXT("Two semantic sources claim the same exact admitted revision."); return false; }
        ByRevision.Add(Candidate.Revision,Index);
    }
    if (ByRevision.IsEmpty()) return true;
    FOGKnowledgeFactCursor Cursor;
    do
    {
        FOGKnowledgeFactCursor Next; TArray<FOGKnowledgeFactPageEntry> Page;
        if (!Store.ListKnowledgeFactsPage(Perspective,Tick,128,Cursor,Page,Next,Error)) return false;
        for (const auto& Entry:Page)
        {
            const auto& Fact=Entry.Fact;
            if (Fact.OwnerEntityId!=Perspective || !Fact.SourceEventId.IsValid() ||
                Fact.UpdatedWorldTick>Tick || Fact.LearnedWorldTick>Tick || Fact.BeliefState==TEXT("unavailable") ||
                Fact.FactKey==FOGSharedWorldStateService::LocationKnowledgeFactKey()) continue;
            FObject Value; FString Ignored,KnownSystem,KnownId,KnownRevision;
            if (!Decode(Fact.ValueJson,Value,Ignored) || !Value->TryGetStringField(TEXT("semantic_revision"),KnownRevision)) continue;
            const auto* Index=ByRevision.Find(KnownRevision);
            if (!Index) continue;
            auto& Match=Candidates[*Index];
            const auto& Subject=Match.Descriptor->Subject;
            if (!Match.bEvidenceComplete || !Match.Descriptor->DiscoveryFactKeys.Contains(Fact.FactKey) ||
                !KnownRevision.Equals(Match.Revision,ESearchCase::CaseSensitive) ||
                !Value->TryGetStringField(TEXT("definition_system"),KnownSystem) ||
                !Value->TryGetStringField(TEXT("definition_id"),KnownId) ||
                !KnownSystem.Equals(Subject.System.ToString(),ESearchCase::CaseSensitive) ||
                !KnownId.Equals(Subject.Id.ToString(),ESearchCase::CaseSensitive)) continue;
            bool Visible=false;
            if (!FOGSharedWorldStateService(Store).VerifyKnowledgeEvidence(Fact,Tick,Visible,Error)) return false;
            if (!Visible) continue;
            // Each visible source has its own first actual witness. A heavily
            // reported one cannot spend the allowance of all later sources.
            if (!Match.Evidence.IsEmpty())
            {
                if (ExtraEvidence<=0) { Match.bEvidenceComplete=false; continue; }
                --ExtraEvidence;
            }
            auto E=MakeShared<FJsonObject>(); E->SetStringField(TEXT("fact_key"),Fact.FactKey.ToString());
            E->SetStringField(TEXT("belief"),Fact.BeliefState.ToString()); E->SetNumberField(TEXT("confidence_bps"),Fact.ConfidenceBps);
            E->SetStringField(TEXT("source_event_id"),Fact.SourceEventId.ToString());
            if (Fact.SourceEntityId.IsValid()) E->SetStringField(TEXT("source_entity_id"),Fact.SourceEntityId.ToString());
            if (Fact.SubjectEntityId.IsValid()) E->SetStringField(TEXT("subject_id"),Fact.SubjectEntityId.ToString());
            E->SetStringField(TEXT("learned_tick"),LexToString(Fact.LearnedWorldTick));
            E->SetStringField(TEXT("updated_tick"),LexToString(Fact.UpdatedWorldTick));
            Match.Evidence.Add(MakeShared<FJsonValueObject>(E));
        }
        if (Next.IsValid() && (Page.IsEmpty() || !Next.Follows(Cursor) || !(Next==Page.Last().Cursor)))
        { Error=TEXT("Discovery lost the precise continuation of the individual's Knowledge."); return false; }
        Cursor=Next;
    } while (Cursor.IsValid());
    return true;
}
