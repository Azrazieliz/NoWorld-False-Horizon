#include "Progression/OGFactorService.h"
#include "OGCharacterAdvancementInternal.h"

using namespace OGAdvancement;

bool FOGFactorService::ApplyQualifiedDevelopment(const FOGFactorInstanceRecord& Factor,
    const TArray<FOGFactorLineageRecord>& Parents,const FOGEntityId& Qualification,
    const FOGEntityId& ReceiptId,int64 Tick,FString& Error)
{
    if (!Store.IsWriteTransactionActive() || !Qualification.IsValid() || !ReceiptId.IsValid())
    { Error=TEXT("Factor development must share its resolved canonical qualification transaction."); return false; }
    bool Found=false; FOGWorldEvent Proof;
    if (!Store.TryReadWorldEvent(Qualification,Found,Proof,Error)) return false;
    if (!Found || Proof.EventType!=TEXT("character.advancement_qualified") ||
        Proof.PrimaryEntity!=Factor.OwnerEntityId || Proof.WorldTick!=Tick)
    { Error=TEXT("Factor development has no exact qualification for this individual and chronology."); return false; }
    TSharedPtr<FJsonObject> ProofPayload,NextState;
    const TSharedPtr<FJsonObject>* Evidence=nullptr; const TArray<TSharedPtr<FJsonValue>>* QualifiedSources=nullptr;
    if (!Read(Proof.PayloadJson,ProofPayload,Error) || !ProofPayload->TryGetObjectField(TEXT("qualification"),Evidence) ||
        !DevelopmentObject(Factor.StateJson,NextState,Error)) return false;
    (*Evidence)->TryGetArrayField(TEXT("factor_sources"),QualifiedSources);
    FOGFactorInstanceRecord Previous;
    if (!Store.TryReadFactorInstance(Factor.FactorInstanceId,Found,Previous,Error)) return false;
    if (Found && (Previous.OwnerEntityId!=Factor.OwnerEntityId || Previous.FactorId!=Factor.FactorId ||
        Previous.AcquiredWorldTick!=Factor.AcquiredWorldTick || Previous.SourceEntityId!=Factor.SourceEntityId))
    { Error=TEXT("Factor development cannot replace constituent identity, ownership or original acquisition."); return false; }
    if (Found)
    {
        TSharedPtr<FJsonObject> State; int64 Observed=Previous.AcquiredWorldTick;
        if (!DevelopmentObject(Previous.StateJson,State,Error) ||
            !Integer(State,TEXT("development_observed_world_tick_exact"),Observed,Previous.AcquiredWorldTick)) return false;
        if (Observed>Tick) { Error=TEXT("Factor development cannot run before its retained state."); return false; }
    }
    TSet<FOGEntityId> Unique;
    for (const auto& Parent:Parents)
    {
        bool ParentFound=false; FOGFactorInstanceRecord Source;
        if (!Store.TryReadFactorInstance(Parent.ParentFactorInstanceId,ParentFound,Source,Error)) return false;
        if (!ParentFound || Source.AcquiredWorldTick>Tick ||
            Source.FactorInstanceId==Factor.FactorInstanceId || Unique.Contains(Source.FactorInstanceId) ||
            Parent.ChildFactorInstanceId!=Factor.FactorInstanceId || Parent.RelationKind.IsNone())
        { Error=TEXT("Factor synthesis requires distinct actual retained constituent sources at the integration chronology."); return false; }
        TSharedPtr<FJsonObject> SourceState; int64 Observed=Source.AcquiredWorldTick;
        if (!DevelopmentObject(Source.StateJson,SourceState,Error) ||
            !Integer(SourceState,TEXT("development_observed_world_tick_exact"),Observed,Source.AcquiredWorldTick)) return false;
        if (Observed>Tick) { Error=TEXT("Factor incorporation cannot borrow a later source development."); return false; }
        if (Source.OwnerEntityId!=Factor.OwnerEntityId)
        {
            bool Qualified=false; FString Substance; NextState->TryGetStringField(TEXT("substance_id"),Substance);
            if (QualifiedSources)
                for (const auto& Value:*QualifiedSources)
                {
                    auto Input=Value && Value->Type==EJson::Object?Value->AsObject():nullptr;
                    FOGEntityId Instance,Owner; FString Result,ResultSubstance,Relation;
                    if (Input && Id(Input,TEXT("parent_factor_instance_id"),Instance) && Instance==Source.FactorInstanceId &&
                        Id(Input,TEXT("parent_owner_id"),Owner) && Owner==Source.OwnerEntityId &&
                        Input->TryGetStringField(TEXT("result_factor_id"),Result) && FOGContentId(Result)==Factor.FactorId &&
                        Input->TryGetStringField(TEXT("result_substance_id"),ResultSubstance) && ResultSubstance==Substance &&
                        Input->TryGetStringField(TEXT("relation_kind"),Relation) && FName(*Relation)==Parent.RelationKind)
                    { Qualified=true; break; }
                }
            if (!Qualified) { Error=TEXT("A foreign constituent must be named by the actual accepted acquisition source and immutable qualification."); return false; }
        }
        Unique.Add(Source.FactorInstanceId);
        // Ancestry remains acyclic. Later incorporation is a dated event, so it
        // does not falsify ancestry even when material once derived from the
        // continuing constituent eventually returns to it.
        TArray<FOGEntityId> Pending; if (!Found) Pending.Add(Source.FactorInstanceId); TSet<FOGEntityId> Seen;
        while (!Pending.IsEmpty())
        {
            const auto Node=Pending.Pop(EAllowShrinking::No);
            if (Node==Factor.FactorInstanceId) { Error=TEXT("Factor integration would create a lineage cycle."); return false; }
            if (Seen.Contains(Node)) continue;
            Seen.Add(Node); TArray<FOGFactorLineageRecord> Edges;
            if (!Store.ListFactorLineageForChild(Node,Edges,Error)) return false;
            for (const auto& Edge:Edges) Pending.Add(Edge.ParentFactorInstanceId);
        }
    }
    FTransaction Mutation(Store,Error); if (!Mutation) return false;
    if (!Found)
    {
        if (!AcquireFactor(Factor,Parents,Error)) return false;
    }
    else
    {
        if (!Store.UpsertFactorInstance(Factor,Tick,Error)) return false;
        // The child's original formation and ancestry remain immutable. The
        // same constituent receives later source contributions in its attested
        // developmental history, exposed by ReadCausalLineage below.
    }
    auto Payload=MakeShared<FJsonObject>(); Payload->SetStringField(TEXT("factor_id"),Factor.FactorId.ToString());
    Payload->SetStringField(TEXT("factor_instance_id"),Factor.FactorInstanceId.ToString());
    Payload->SetStringField(TEXT("source_event_id"),Qualification.ToString());
    Payload->SetNumberField(TEXT("previous_purity_bps"),Previous.PurityBps);
    Payload->SetNumberField(TEXT("purity_bps"),Factor.PurityBps); Payload->SetNumberField(TEXT("maturity_bps"),Factor.MaturityBps);
    Payload->SetNumberField(TEXT("completeness_bps"),Factor.CompletenessBps); Payload->SetNumberField(TEXT("expression_weight_bps"),Factor.ExpressionWeightBps);
    Payload->SetStringField(TEXT("state_json"),Factor.StateJson);
    if (!Emit(Store,ReceiptId,Found?FName(TEXT("factor.developed")):FName(TEXT("factor.incorporated")),
        Factor.OwnerEntityId,Tick,Payload,{Qualification,Factor.FactorInstanceId},Error)) return false;
    return Mutation.Commit();
}

// Called only by the advancement resolver after the recipient's canonical
// operation is recorded. Keep the donor mutation and its receipt inseparable.
bool FOGFactorService::CommitQualifiedContribution(const FOGCharacterAdvancementRequest& Request,
    const OGAdvancement::FResolvedFactorSource& Donor,const FOGEntityId& QualificationId,
    const FOGEntityId& OperationReceipt,const FOGEntityId& Recipient,int64 Tick,FString& Error)
{
    if (!Store.IsWriteTransactionActive() || Tick<0 || !QualificationId.IsValid() ||
        !OperationReceipt.IsValid() || !Recipient.IsValid() || !Donor.DispositionReceipt.IsValid() ||
        Donor.Factor.FactorInstanceId==Recipient || !Donor.Evidence)
    { Error=TEXT("A donor debit requires its exact qualified recipient transaction."); return false; }
    bool Found=false;
    FOGWorldEvent Proof,Operation,Existing;
    if (!Store.TryReadWorldEvent(QualificationId,Found,Proof,Error)) return false;
    if (!Found || Proof.EventType!=TEXT("character.advancement_qualified") ||
        Proof.PrimaryEntity!=Request.SubjectId || Proof.WorldTick!=Tick ||
        !Proof.RelatedEntities.Contains(Request.SourceEventId))
    { Error=TEXT("The donor debit lost its original canonical qualification."); return false; }
    if (!Store.TryReadWorldEvent(OperationReceipt,Found,Operation,Error)) return false;
    if (!Found || (Operation.EventType!=TEXT("factor.developed") && Operation.EventType!=TEXT("factor.incorporated")) ||
        Operation.PrimaryEntity!=Request.SubjectId || Operation.WorldTick!=Tick ||
        !Operation.RelatedEntities.Contains(QualificationId) || !Operation.RelatedEntities.Contains(Recipient))
    { Error=TEXT("The donor debit has no matching recipient operation."); return false; }
    if (!Store.TryReadWorldEvent(Donor.DispositionReceipt,Found,Existing,Error)) return false;
    if (Found)
    { Error=TEXT("This constituent contribution has already been spent."); return false; }
    TSharedPtr<FJsonObject> ProofPayload;
    const TSharedPtr<FJsonObject>* Evidence=nullptr;
    if (!Read(Proof.PayloadJson,ProofPayload,Error) ||
        !ProofPayload->TryGetObjectField(TEXT("qualification"),Evidence) || !Evidence || !*Evidence)
    { if (Error.IsEmpty()) Error=TEXT("The committed qualification has no donor evidence."); return false; }
    FTransaction Mutation(Store,Error); if (!Mutation) return false;
    // This cost is an explicit consequence on a different physical
    // constituent. Retain acquisition and ancestry even at zero.
    const TArray<TSharedPtr<FJsonValue>>* Approved=nullptr;
    if (!(*Evidence)->TryGetArrayField(TEXT("factor_sources"),Approved) ||
        !Approved->ContainsByPredicate([&](const auto& Value)
            {return Value && Value->Type==EJson::Object && Write(Value->AsObject())==Write(Donor.Evidence);}))
    { Error=TEXT("The donor disposition no longer matches its qualified source snapshot."); return false; }
    bool Present=false; FOGFactorInstanceRecord Remaining;
    if (!Store.TryReadFactorInstance(Donor.Factor.FactorInstanceId,Present,Remaining,Error)) return false;
    if (!Present || !FOGFactorInstanceRecord::StaticStruct()->CompareScriptStruct(&Donor.Factor,&Remaining,0) ||
        Remaining.CompletenessBps<Donor.DonorCompletenessCostBps || Donor.DonorCompletenessCostBps<=0)
    { Error=TEXT("The qualified donor contribution changed before settlement."); return false; }
    FOGCharacterAdvancementRequest DonorRequest=Request; DonorRequest.SubjectId=Remaining.OwnerEntityId;
    FName DonorKind;
    if (!CurrentIndividual(Store,DonorRequest,Tick,DonorKind,Error) ||
        (Remaining.OwnerEntityId!=Request.SubjectId &&
            !FOGCombatVitalityService(Store).RequireOutsideCommittedEncounter(Remaining.OwnerEntityId,Error))) return false;
    Remaining.CompletenessBps-=Donor.DonorCompletenessCostBps;
    TSharedPtr<FJsonObject> DonorState;
    if (!DevelopmentObject(Remaining.StateJson,DonorState,Error)) return false;
    PutInteger(DonorState,TEXT("development_observed_world_tick_exact"),Tick);
    DonorState->SetStringField(TEXT("development_receipt_id"),Donor.DispositionReceipt.ToString());
    Remaining.StateJson=Write(DonorState);
    if (!Store.UpsertFactorInstance(Remaining,Tick,Error)) return false;
    auto Debit=MakeShared<FJsonObject>();
    Debit->SetStringField(TEXT("source_event_id"),OperationReceipt.ToString());
    Debit->SetStringField(TEXT("recipient_instance_id"),Recipient.ToString());
    Debit->SetStringField(TEXT("qualification_receipt_id"),QualificationId.ToString());
    Debit->SetObjectField(TEXT("source_snapshot"),Donor.Evidence);
    if (!Emit(Store,Donor.DispositionReceipt,TEXT("factor.contribution_spent"),Remaining.OwnerEntityId,Tick,Debit,
        {OperationReceipt,QualificationId,Request.SourceEventId,Remaining.FactorInstanceId,Recipient,Request.SubjectId},Error)) return false;
    return Mutation.Commit();
}
