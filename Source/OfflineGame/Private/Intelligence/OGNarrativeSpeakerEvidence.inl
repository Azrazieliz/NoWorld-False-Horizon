// Private to OGNarrativeAuthorshipService. Address only the claimed witness;
// never enumerate a speaker's other (potentially concealed) knowledge.
bool ReadSpeakerClaim(IOGWorldStore& Store,const FOGEntityId& Speaker,FName Key,const FOGEntityId& Subject,
    const FOGEntityId& Claim,const FObject& Statement,int64 Tick,FOGKnowledgeFactRecord& Fact,
    bool& Known,bool& FirstHand,FString& Error)
{
    Known=false; FirstHand=false; bool Found=false;
    if (!Speaker.IsValid() || !Claim.IsValid() || Key.IsNone()) return true;
    if (!Store.TryReadKnowledgeFact(Speaker,Key,Subject,Found,Fact,Error)) return false;
    if (!Found || !Fact.SourceEventId.IsValid() || Fact.FactKey!=Key || Fact.SubjectEntityId!=Subject ||
        Fact.OwnerEntityId!=Speaker || Fact.BeliefState==TEXT("unavailable") || Fact.UpdatedWorldTick>Tick) return true;
    bool Verified=false;
    if (!FOGSharedWorldStateService(Store).VerifyKnowledgeEvidence(Fact,Tick,Verified,Error)) return false;
    if (!Verified) return true;
    FObject Assertion;
    if (!Parse(Fact.ValueJson,Assertion,Error)) return false;
    if (Id(Assertion,TEXT("claim_id"))!=Claim ||
        !Equal(Assertion->TryGetField(TEXT("value")),Statement->TryGetField(TEXT("value")))) return true;
    if (OGNarrativeBelief::Statement(Key))
    {
        FString Predicate;
        if (Subject!=Claim || Id(Assertion,TEXT("subject_id"))!=Id(Statement,TEXT("subject_id")) ||
            !Assertion->TryGetStringField(TEXT("predicate"),Predicate) ||
            !Predicate.Equals(Statement->GetStringField(TEXT("predicate")),ESearchCase::CaseSensitive)) return true;
    }
    Known=true;
    if (Fact.FactKey==TEXT("narrative.assertion") && Fact.BeliefState==TEXT("confirmed") &&
        !FOGNarrativeAuthorshipService::VerifyKnowledgeFact(Store,Fact,Tick,FirstHand,Error)) return false;
    return true;
}

using FPresentedAddresses=TMap<FOGEntityId,TMap<FName,FOGEntityId>>;
bool ObservedBy(IOGWorldStore& Store,const FPresentedAddresses& Addresses,const FOGEntityId& Person,
    const FOGEntityId& Claim,const FOGEntityId& RequiredDocument,int64 Tick,
    bool& Seen,FOGKnowledgeFactRecord& Fact,FString& Error)
{
    Seen=false;
    const auto* KeysForClaim=Addresses.Find(Claim);
    if (!KeysForClaim) return true;
    for (const FName Key:{FName(TEXT("narrative.assertion")),FName(TEXT("narrative.testimony"))})
    {
        const auto* Expected=KeysForClaim->Find(Key);
        if (!Expected || !Expected->IsValid()) continue;
        bool Found=false;
        if (!Store.TryReadKnowledgeFact(Person,Key,Claim,Found,Fact,Error)) return false;
        if (!Found || Fact.FactKey!=Key || *Expected!=Fact.SourceEventId || Fact.OwnerEntityId!=Person ||
            Fact.SubjectEntityId!=Claim || (RequiredDocument.IsValid() && Fact.SourceEntityId!=RequiredDocument)) continue;
        if (!FOGNarrativeAuthorshipService::VerifyKnowledgeFact(Store,Fact,Tick,Seen,Error)) return false;
        if (Seen) return true;
    }
    return true;
}

bool RoutePerson(IOGWorldStore& Store,const FOGEntityId& Id,int64 Tick,FOGWorldIndividualView& Person,FString& Error)
{
    Person={}; bool Found=false; FName Kind; FString Raw; int64 Revision=0;
    if (!Id.IsValid()) return true;
    if (!Store.TryReadEntity(Id,Found,Kind,Raw,Revision,Error)) return false;
    if (!Found || (Kind!=TEXT("npc") && Kind!=TEXT("ruler") && Kind!=TEXT("character_manifestation"))) return true;
    return FOGCharacterWorldStateService::ReadIndividualAt(Store,Id,Tick,Person,Error);
}
