// Private continuity is the existing durable home for prospective intentions.
// It holds no command payloads. A later proposal must bind a fresh operation,
// using the regular authority, before a stage can ever acquire a receipt.
namespace Course
{
using FRows=TArray<TSharedPtr<FJsonValue>>;
struct FStage
{
    FObject Shape,Progress;
    FString Id,Meaning,Operation,Gate,Node;
    TArray<FString> After,Shortfall;
    FOGEntityId Job,Receipt;
    bool Met=false,Missed=false,Ready=false;
};
struct FPlan
{
    FString Goal,Disposition;
    TMap<FString,FStage> Stages;
    TArray<FString> Order;
};
bool Reason(FString& Error,const TCHAR* Value)
{ if (Error.IsEmpty()) Error=Value; return false; }
bool Parents(const FObject& O,const TCHAR* Name,TArray<FString>& Out,TSet<FString>& All)
{
    const FRows* Values=nullptr;
    if (!O->TryGetArrayField(Name,Values) || !Values) return false;
    for (const auto& Item:*Values)
    {
        FString Parent;
        if (!Item || !Item->TryGetString(Parent) || !Token(Parent) || All.Contains(Parent)) return false;
        All.Add(Parent); Out.Add(Parent);
    }
    return true;
}
bool ReadPlan(const FObject& Input,const UOGIntelligenceDefinition& D,bool Saved,FPlan& Plan,FString& Error)
{
    FString Schema; const FRows* Items=nullptr;
    if (!Input || !Keys(Input,{TEXT("schema"),TEXT("goal"),TEXT("disposition"),TEXT("stages")},Error) ||
        !Input->TryGetStringField(TEXT("schema"),Schema) || Schema!=TEXT("noworld.causal-course.v1") ||
        !Input->TryGetStringField(TEXT("goal"),Plan.Goal) || Plan.Goal.TrimStartAndEnd().IsEmpty() ||
        !Input->TryGetStringField(TEXT("disposition"),Plan.Disposition) ||
        (Plan.Disposition!=TEXT("active") && Plan.Disposition!=TEXT("released")) ||
        !Input->TryGetArrayField(TEXT("stages"),Items) || !Items || Items->IsEmpty() || Items->Num()>D.MaximumPlanNodes)
        return Reason(Error,TEXT("A prospective course requires its actual goal, disposition and bounded dependency graph."));
    for (const auto& Row:*Items)
    {
        FStage S; TSet<FString> All;
        if (!Row || Row->Type!=EJson::Object) return Reason(Error,TEXT("A course stage must be an object."));
        const auto O=Row->AsObject();
        if (!Keys(O,{TEXT("id"),TEXT("meaning"),TEXT("operator"),TEXT("gate"),TEXT("after"),TEXT("after_shortfall"),
                TEXT("commit_node"),TEXT("origin_job_id"),TEXT("node_receipt_id")},Error) ||
            !O->TryGetStringField(TEXT("id"),S.Id) || !Token(S.Id) || Plan.Stages.Contains(S.Id) ||
            !O->TryGetStringField(TEXT("meaning"),S.Meaning) || S.Meaning.TrimStartAndEnd().IsEmpty() ||
            !O->TryGetStringField(TEXT("operator"),S.Operation) ||
            !D.Operators.ContainsByPredicate([&](const auto& Op){return Op.OperatorId.ToString()==S.Operation;}) ||
            !O->TryGetStringField(TEXT("gate"),S.Gate) ||
            (S.Gate!=TEXT("accepted") && S.Gate!=TEXT("terminal") && S.Gate!=TEXT("fully_succeeded")) ||
            !Parents(O,TEXT("after"),S.After,All) || !Parents(O,TEXT("after_shortfall"),S.Shortfall,All) ||
            All.Contains(S.Id))
            return Reason(Error,TEXT("A stage needs distinct prerequisites, a meaningful intent and an installed operation."));
        if (O->HasField(TEXT("origin_job_id")) || O->HasField(TEXT("node_receipt_id")))
        {
            S.Job=Id(O,TEXT("origin_job_id")); S.Receipt=Id(O,TEXT("node_receipt_id"));
            if (!Saved || !S.Job.IsValid() || !S.Receipt.IsValid())
                return Reason(Error,TEXT("A proposal cannot supply its own stage history."));
        }
        if (O->HasField(TEXT("commit_node")) && (Saved || Plan.Disposition!=TEXT("active") ||
            !O->TryGetStringField(TEXT("commit_node"),S.Node) || !Token(S.Node)))
            return Reason(Error,TEXT("Only an active course can refer to an operation being committed now."));
        S.Shape=MakeShared<FJsonObject>(); S.Shape->Values=O->Values; S.Shape->RemoveField(TEXT("commit_node"));
        const FString Key=S.Id; Plan.Order.Add(Key); Plan.Stages.Add(Key,MoveTemp(S));
    }
    TSet<FString> Sorted;
    while (Sorted.Num()<Plan.Order.Num())
    {
        const int32 Count=Sorted.Num();
        for (const auto& Key:Plan.Order)
        {
            const auto& S=Plan.Stages.FindChecked(Key);
            if (Sorted.Contains(Key) || S.After.ContainsByPredicate([&](const auto& Parent){return !Sorted.Contains(Parent);}) ||
                S.Shortfall.ContainsByPredicate([&](const auto& Parent){return !Sorted.Contains(Parent);})) continue;
            for (const auto& Parent:S.Shortfall)
                if (Plan.Stages.FindChecked(Parent).Gate!=TEXT("fully_succeeded"))
                    return Reason(Error,TEXT("A shortfall branch needs a prior stage requiring a fully evidenced result."));
            Sorted.Add(Key);
        }
        if (Sorted.Num()==Count) return Reason(Error,TEXT("Course dependencies contain a cycle or a missing prior stage."));
    }
    return true;
}

bool Ground(IOGWorldStore& Store,const UOGIntelligenceDefinition& D,const FOGEntityId& Thread,
    const FOGEntityId& Actor,int64 Tick,FStage& S,FString& Error)
{
    if (!S.Receipt.IsValid()) return true;
    const auto* Operation=D.Operators.FindByPredicate([&](const auto& Op){return Op.OperatorId.ToString()==S.Operation;});
    if (!Operation) return false;
    int32 Budget=Operation->Effects.Num();
    if (!FOGIntelligenceOutcomeFeedback::ProjectNode(Store,S.Receipt,S.Job,Thread,Actor,Tick,
            D.Perspective==EOGIntelligencePerspective::WorldAuthor,Budget,nullptr,S.Progress,Error) ||
        S.Progress->GetStringField(TEXT("operator_id"))!=S.Operation ||
        !S.Progress->GetBoolField(TEXT("effect_coverage_complete")) || Budget!=0)
        return Reason(Error,TEXT("A committed stage no longer has the exact effect lineage for its authored operator."));
    const auto& Effects=S.Progress->GetArrayField(TEXT("effects"));
    bool Terminal=!Effects.IsEmpty(),All=!Effects.IsEmpty();
    for (const auto& Effect:Effects)
    {
        const auto Row=Effect->AsObject(); const FObject* Result=nullptr; FString Execution; bool Success=false;
        if (Row->TryGetObjectField(TEXT("realized_result"),Result) && Result)
        {
            if (!(*Result)->TryGetBoolField(TEXT("fully_succeeded"),Success)) return false;
            All&=Success;
        }
        // An executor may have completed the act of issuing an order.
        // Do not mistake that local completion for delivery at destination.
        else if (const FString Kind=Row->GetStringField(TEXT("effect_kind"));
            Kind==TEXT("dispatch") || Kind==TEXT("shipment") || Kind==TEXT("project") ||
            !Row->TryGetStringField(TEXT("execution_state_at_receipt"),Execution) || Execution!=TEXT("completed"))
        { Terminal=false; All=false; }
    }
    S.Met=S.Gate==TEXT("accepted") || (Terminal && (S.Gate==TEXT("terminal") || All));
    S.Missed=S.Gate==TEXT("fully_succeeded") && Terminal && !All;
    return true;
}

bool Refresh(IOGWorldStore& Store,const UOGIntelligenceDefinition& D,const FOGEntityId& Thread,
    const FOGEntityId& Actor,int64 Tick,FPlan& Plan,FString& Error)
{
    for (auto& Pair:Plan.Stages)
        if (!Ground(Store,D,Thread,Actor,Tick,Pair.Value,Error)) return false;
    for (auto& Pair:Plan.Stages)
    {
        auto& S=Pair.Value;
        S.Ready=Plan.Disposition==TEXT("active") && !S.Receipt.IsValid() &&
            !S.After.ContainsByPredicate([&](const auto& Parent){return !Plan.Stages.FindChecked(Parent).Met;}) &&
            !S.Shortfall.ContainsByPredicate([&](const auto& Parent){return !Plan.Stages.FindChecked(Parent).Missed;});
    }
    return true;
}

bool Project(IOGWorldStore& Store,const UOGIntelligenceDefinition& D,const FObject& Note,
    const FOGEntityId& Thread,const FOGEntityId& Actor,int64 Tick,const FObject& Item,FString& Error)
{
    const FObject* Stored=nullptr;
    if (!Note->HasField(TEXT("course"))) return true;
    FPlan Plan;
    if (!Note->TryGetObjectField(TEXT("course"),Stored) || !Stored ||
        !ReadPlan(*Stored,D,true,Plan,Error) || !Refresh(Store,D,Thread,Actor,Tick,Plan,Error)) return false;
    auto Current=MakeShared<FJsonObject>(); Current->Values=(*Stored)->Values;
    FRows Rows;
    for (const auto& Key:Plan.Order)
    {
        const auto& Stage=Plan.Stages.FindChecked(Key);
        auto Value=MakeShared<FJsonObject>(); Value->Values=Stage.Shape->Values;
        if (Stage.Progress) Value->SetObjectField(TEXT("evidence"),Stage.Progress);
        Value->SetBoolField(TEXT("eligible_to_propose"),Stage.Ready);
        Value->SetBoolField(TEXT("gate_met"),Stage.Met);
        Value->SetBoolField(TEXT("observed_shortfall"),Stage.Missed);
        Rows.Add(MakeShared<FJsonValueObject>(Value));
    }
    Current->SetArrayField(TEXT("stages"),Rows);
    Item->SetObjectField(TEXT("course"),Current);
    return true;
}

bool Apply(IOGWorldStore& Store,const FOGIntelligencePreparedJob& P,const FObject& Entry,
    const FOGIntelligenceContinuityRule& Rule,const TMap<FString,FOGEntityId>& AppliedNodes,
    const TSet<FString>& SeenEvidence,TSet<FString>& ClaimedNodes,int64 Tick,FObject& State,FString& Error)
{
    const bool Existing=State->HasField(TEXT("course"));
    if (!Existing && !Entry->HasField(TEXT("course")) && Rule.Kind!=TEXT("causal_course")) return true;
    const FObject* Input=nullptr; const FObject* Prior=nullptr;
    FPlan Next;
    if (Rule.Kind!=TEXT("causal_course") || !Entry->TryGetObjectField(TEXT("course"),Input) || !Input ||
        !ReadPlan(*Input,*P.Definition,false,Next,Error))
        return Reason(Error,TEXT("A stage graph must belong to a dedicated installed continuity rule."));
    if (Existing)
    {
        FPlan Before;
        if (!State->TryGetObjectField(TEXT("course"),Prior) || !Prior ||
            State->GetStringField(TEXT("definition_fingerprint"))!=P.DefinitionFingerprint ||
            State->GetStringField(TEXT("rule_id"))!=Rule.RuleId.ToString() ||
            !ReadPlan(*Prior,*P.Definition,true,Before,Error) || Before.Disposition!=TEXT("active") || Before.Goal!=Next.Goal)
            return Reason(Error,TEXT("A changed goal needs a new linked interpretation; a released course cannot be revived."));
        for (const auto& Pair:Before.Stages)
        {
            const auto& Was=Pair.Value;
            if (!Was.Receipt.IsValid()) continue;
            auto* Now=Next.Stages.Find(Pair.Key);
            if (!Now || !Now->Node.IsEmpty() || Now->Meaning!=Was.Meaning || Now->Operation!=Was.Operation ||
                Now->Gate!=Was.Gate || Now->After!=Was.After || Now->Shortfall!=Was.Shortfall)
                return Reason(Error,TEXT("An executed stage cannot be changed, erased, reassigned or replayed."));
            Now->Job=Was.Job; Now->Receipt=Was.Receipt; Now->Shape=Was.Shape;
        }
    }
    else if (Next.Disposition!=TEXT("active") || State->HasField(TEXT("revision_id")))
        return Reason(Error,TEXT("A new prospective commitment needs a distinct active identity."));
    // Freeze predecessor evidence before newly committed operations are
    // associated. Same-transaction dependencies belong to the native plan
    // DAG, never to imaginary future steps executed in the same decision.
    if (!Refresh(Store,*P.Definition,P.ThreadId,P.PerspectiveId,Tick,Next,Error)) return false;
    FRows Rows;
    for (const auto& Name:Next.Order)
    {
        auto& S=Next.Stages.FindChecked(Name);
        if (!S.Node.IsEmpty())
        {
            const auto* Receipt=AppliedNodes.Find(S.Node);
            if (!S.Ready || !Receipt || !Receipt->IsValid() || !SeenEvidence.Contains(Receipt->ToString()) ||
                ClaimedNodes.Contains(S.Node))
                return Reason(Error,TEXT("A course advanced without an eligible, distinct, actually applied operation."));
            ClaimedNodes.Add(S.Node); S.Receipt=*Receipt; S.Job=P.JobId;
            if (!Ground(Store,*P.Definition,P.ThreadId,P.PerspectiveId,Tick,S,Error)) return false;
            S.Shape->SetStringField(TEXT("origin_job_id"),P.JobId.ToString());
            S.Shape->SetStringField(TEXT("node_receipt_id"),Receipt->ToString());
        }
        Rows.Add(MakeShared<FJsonValueObject>(S.Shape));
    }
    auto Stored=MakeShared<FJsonObject>(); Stored->Values=(*Input)->Values; Stored->SetArrayField(TEXT("stages"),Rows);
    State->SetObjectField(TEXT("course"),Stored);
    return true;
}
}
