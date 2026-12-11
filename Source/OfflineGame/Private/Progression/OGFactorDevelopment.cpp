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
    TArray<FOGFactorLineageRecord> Existing;
    if (Found && !Store.ListFactorLineageForChild(Factor.FactorInstanceId,Existing,Error)) return false;
    TSet<FOGEntityId> Unique;
    for (const auto& Parent:Parents)
    {
        bool ParentFound=false; FOGFactorInstanceRecord Source;
        if (!Store.TryReadFactorInstance(Parent.ParentFactorInstanceId,ParentFound,Source,Error)) return false;
        if (!ParentFound || Source.OwnerEntityId!=Factor.OwnerEntityId || Source.AcquiredWorldTick>Tick ||
            Source.FactorInstanceId==Factor.FactorInstanceId || Unique.Contains(Source.FactorInstanceId) ||
            Parent.ChildFactorInstanceId!=Factor.FactorInstanceId || Parent.RelationKind.IsNone())
        { Error=TEXT("Factor synthesis requires distinct actually retained constituent parents belonging to this individual."); return false; }
        Unique.Add(Source.FactorInstanceId);
        // A later integration cannot close a cycle in the retained ancestry.
        TArray<FOGEntityId> Pending; Pending.Add(Source.FactorInstanceId); TSet<FOGEntityId> Seen;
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
        int32 Ordinal=0;
        for (const auto& Edge:Existing)
        {
            if (Edge.Ordinal==MAX_int32) { Error=TEXT("Factor ancestry has exhausted its exact ordinal representation."); return false; }
            Ordinal=FMath::Max(Ordinal,Edge.Ordinal+1);
        }
        for (auto Parent:Parents)
        {
            const auto* Retained=Existing.FindByPredicate([&](const auto& E){return E.ParentFactorInstanceId==Parent.ParentFactorInstanceId;});
            if (Retained)
            {
                if (Retained->RelationKind!=Parent.RelationKind)
                { Error=TEXT("Factor integration cannot rewrite a retained ancestral relationship."); return false; }
                continue;
            }
            if (Ordinal==MAX_int32) { Error=TEXT("Factor ancestry has exhausted its exact ordinal representation."); return false; }
            Parent.Ordinal=Ordinal++;
            if (!Store.UpsertFactorLineage(Parent,Error)) return false;
        }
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
