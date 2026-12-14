// Included with the canonical plan reader. Only a live creative decision
// can spend resources on a discovered mechanical construction. A detached
// inquiry already proved the ordered candidate, but not its paid effects.
bool ReviewedInvention(IOGWorldStore& Store,const FOGIntelligencePreparedJob& P,int64 Tick,
    const FObject& Proposal,const FObject& Current,const TArray<FPlanNode>& Nodes,bool Deterministic,
    FOGEntityId& Inquiry,FString& Error)
{
    Inquiry={};
    const auto Reject=[&]()
    {
        if (Error.IsEmpty()) Error=TEXT("An invention requires the exact actor, independently reviewed selection and current native qualification.");
        return false;
    };
    if (!Nodes.ContainsByPredicate([](const auto& N){return N.Invention.Specialized.IsValid();}))
        return !Proposal->HasField(TEXT("construction_review")) || Reject();
    const FObject* Review=nullptr;
    if (Nodes.Num()!=1 || Deterministic || !Nodes[0].After.IsEmpty() || Proposal->HasField(TEXT("formal_evidence")) ||
        Proposal->HasField(TEXT("authorship")) || !Proposal->TryGetObjectField(TEXT("construction_review"),Review) ||
        !Review || !*Review || (*Review)->Values.Num()!=6) return Reject();
    const auto Get=[](const FObject& Data,const TCHAR* Field)
    { FString Text; if (Data) Data->TryGetStringField(Field,Text); return Text; };
    const FString Stamp=Get(*Review,TEXT("inquiry_stamp")),Index=Get(*Review,TEXT("inquiry_index_exact"));
    if (Stamp.IsEmpty() || Index.IsEmpty() || Get(*Review,TEXT("schema"))!=TEXT("noworld.construction-review.v1") ||
        Get(*Review,TEXT("candidate_id"))!=Nodes[0].Id || Get(*Review,TEXT("proposal_digest")).IsEmpty() ||
        Get(*Review,TEXT("critic_digest")).IsEmpty()) return Reject();
    const FString Kind=Nodes[0].Invention.IsConcept()?TEXT("domain"):TEXT("development");
    const auto IdOfReceipt=Stable(P.JobId.ToString()+TEXT(":")+Kind+TEXT("-inquiry:")+Stamp);
    FOGWorldEvent Receipt; bool Found=false;
    if (!Store.TryReadWorldEvent(IdOfReceipt,Found,Receipt,Error)) return false;
    FObject Body;
    if (!Found || Receipt.EventId!=IdOfReceipt || Receipt.EventType!=FName(*(TEXT("intelligence.")+Kind+TEXT("_inquired"))) ||
        Receipt.PrimaryEntity!=P.PerspectiveId || Receipt.bChronicleEligible || Receipt.WorldTick<0 || Receipt.WorldTick>Tick ||
        !Receipt.RelatedEntities.Contains(P.JobId) || !Receipt.RelatedEntities.Contains(P.ThreadId) ||
        !Receipt.RelatedEntities.Contains(P.SourceEventId) || !Parse(Receipt.PayloadJson,Body,Error)) return Reject();
    const TArray<TSharedPtr<FJsonValue>> *History=nullptr,*Requests=nullptr,*Results=nullptr;
    const FObject *Request=nullptr,*Evidence=nullptr;
    bool Applied=true,Grant=true;
    if (Id(Body,TEXT("job_id"))!=P.JobId || Get(Body,TEXT("grounding_stamp"))!=P.GroundingStamp ||
        Get(Body,TEXT("schema"))!=TEXT("noworld.intelligence-")+Kind+TEXT("-feedback.v1") ||
        Get(Body,TEXT("context_stamp"))!=Stamp || Get(Body,TEXT("inquiry_index_exact"))!=Index ||
        Get(Body,TEXT("world_tick_exact"))!=LexToString(Receipt.WorldTick) ||
        Get(Body,TEXT("source_revision"))!=P.Invocation.Source.Revision ||
        !Body->TryGetBoolField(TEXT("gameplay_applied"),Applied) || Applied ||
        !Body->TryGetObjectField(TEXT("request"),Request) || Id(*Request,TEXT("job_id"))!=P.JobId ||
        Get(*Request,TEXT("context_stamp"))!=Stamp || !(*Request)->TryGetArrayField(TEXT("candidates"),Requests) ||
        !Body->TryGetObjectField(TEXT("construction_evidence"),Evidence) ||
        !(*Evidence)->TryGetBoolField(TEXT("acquisition_granted"),Grant) || Grant ||
        !(*Evidence)->TryGetArrayField(TEXT("candidates"),Results) ||
        !Current->TryGetArrayField(TEXT("inquiry_evidence"),History)) return Reject();
    const auto Saved=Canonical(Body);
    if (!History->ContainsByPredicate([&](const auto& V)
        { return V && V->Type==EJson::Object && Canonical(V->AsObject())==Saved; })) return Reject();
    bool Comparable=false,Earlier=false;
    if (!Store.WasEventAppendedBefore(P.SourceEventId,IdOfReceipt,Comparable,Earlier,Error) || !Comparable || !Earlier) return Reject();
    const auto Node=Proposal->GetArrayField(TEXT("nodes"))[0]->AsObject();
    int32 Matches=0;
    for (const auto& V:*Requests)
    {
        if (!V || V->Type!=EJson::Object) return Reject();
        const auto Candidate=V->AsObject();
        if (Get(Candidate,TEXT("id"))!=Nodes[0].Id) continue;
        auto Expected=MakeShared<FJsonObject>(); Expected->Values=Candidate->Values; Expected->SetArrayField(TEXT("after"),{});
        if (++Matches!=1 || Canonical(Expected)!=Canonical(Node)) return Reject();
    }
    if (Matches!=1) return Reject();
    Matches=0;
    for (const auto& V:*Results)
    {
        if (!V || V->Type!=EJson::Object) return Reject();
        const auto Actual=V->AsObject();
        if (Get(Actual,TEXT("id"))!=Nodes[0].Id) continue;
        bool Qualified=false;
        if (++Matches!=1 || Get(Actual,TEXT("operator"))!=Nodes[0].Operator->OperatorId.ToString() ||
            !Actual->TryGetBoolField(TEXT("qualified_now"),Qualified) || !Qualified) return Reject();
    }
    if (Matches!=1) return Reject();
    Inquiry=IdOfReceipt;
    return true;
}
