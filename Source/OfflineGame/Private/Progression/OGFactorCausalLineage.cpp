#include "Progression/OGFactorService.h"
#include "OGCharacterAdvancementInternal.h"

using namespace OGAdvancement;

bool FOGFactorService::ReadCausalLineage(const FOGEntityId& Instance,int64 Tick,
    TArray<FOGFactorCausalContribution>& Out,FString& Error) const
{
    Out.Reset(); Error.Reset(); bool Found=false; FOGFactorInstanceRecord Child;
    if (!Instance.IsValid() || Tick<0 || !Store.TryReadFactorInstance(Instance,Found,Child,Error)) return false;
    if (!Found) { Error=TEXT("Causal Factor lineage requires the actual retained constituent."); return false; }
    if (Child.AcquiredWorldTick>Tick) return true;
    TArray<FOGFactorLineageRecord> Ancestry;
    if (!Store.ListFactorLineageForChild(Instance,Ancestry,Error)) return false;
    for (const auto& Edge:Ancestry)
    {
        FOGFactorInstanceRecord Parent;
        if (!Store.TryReadFactorInstance(Edge.ParentFactorInstanceId,Found,Parent,Error)) return false;
        if (!Found || Parent.AcquiredWorldTick>Child.AcquiredWorldTick || Edge.ChildFactorInstanceId!=Instance)
        { Error=TEXT("A retained ancestral Factor must actually precede the constituent's original formation."); return false; }
        FOGFactorCausalContribution Entry; Entry.ParentFactorInstanceId=Parent.FactorInstanceId;
        Entry.ParentOwnerEntityId=Parent.OwnerEntityId; Entry.ParentFactorId=Parent.FactorId;
        Entry.RelationKind=Edge.RelationKind; Entry.bAncestral=true; Entry.IntegrationWorldTick=Child.AcquiredWorldTick;
        Out.Add(MoveTemp(Entry));
    }
    TSharedPtr<FJsonObject> State;
    if (!DevelopmentObject(Child.StateJson,State,Error)) return false;
    const TArray<TSharedPtr<FJsonValue>>* Contributions=nullptr;
    if (!State->TryGetArrayField(TEXT("factor_lineage_contributions"),Contributions))
    {
        if (!State->HasField(TEXT("factor_lineage_contributions"))) return true;
        Error=TEXT("Retained Factor integrations are not a canonical contribution array."); return false;
    }
    TSet<FString> Seen;
    for (const auto& Value:*Contributions)
    {
        auto Record=Value && Value->Type==EJson::Object?Value->AsObject():nullptr;
        FOGFactorCausalContribution Entry; FString ParentFactor,Relation;
        const TSharedPtr<FJsonObject>* Snapshot=nullptr;
        if (!Record || !Id(Record,TEXT("parent_factor_instance_id"),Entry.ParentFactorInstanceId) ||
            !Id(Record,TEXT("parent_owner_id"),Entry.ParentOwnerEntityId) || !Id(Record,TEXT("receipt_id"),Entry.ReceiptId) ||
            !Id(Record,TEXT("qualification_receipt_id"),Entry.QualificationReceiptId) || !Id(Record,TEXT("source_event_id"),Entry.SourceEventId) ||
            !Record->TryGetStringField(TEXT("parent_factor_id"),ParentFactor) || !FOGContentId(ParentFactor).IsValid() ||
            !Record->TryGetStringField(TEXT("relation_kind"),Relation) || FName(*Relation).IsNone() ||
            !Record->TryGetBoolField(TEXT("ancestral"),Entry.bAncestral) ||
            !Integer(Record,TEXT("integration_world_tick"),Entry.IntegrationWorldTick,-1) || Entry.IntegrationWorldTick<Child.AcquiredWorldTick ||
            !Record->TryGetObjectField(TEXT("source_snapshot"),Snapshot))
        { Error=TEXT("Factor integration has lost its exact source, relationship or chronology."); return false; }
        Entry.ParentFactorId=FOGContentId(ParentFactor); Entry.RelationKind=FName(*Relation);
        Entry.SourceSnapshotJson=Write(*Snapshot); Entry.bHasCommittedObservation=true;
        const FString Key=Entry.ReceiptId.ToString()+TEXT(":")+Entry.ParentFactorInstanceId.ToString();
        if (Seen.Contains(Key)) { Error=TEXT("A Factor integration cannot count the same original constituent twice."); return false; }
        Seen.Add(Key);
        if (Entry.IntegrationWorldTick>Tick) continue;
        FOGFactorInstanceRecord Parent;
        if (!Store.TryReadFactorInstance(Entry.ParentFactorInstanceId,Found,Parent,Error)) return false;
        if (!Found || Parent.FactorInstanceId==Instance || Parent.OwnerEntityId!=Entry.ParentOwnerEntityId ||
            Parent.FactorId!=Entry.ParentFactorId || Parent.AcquiredWorldTick>Entry.IntegrationWorldTick)
        { Error=TEXT("The Factor contribution no longer identifies its actual retained source constituent."); return false; }
        if (Entry.bAncestral && (Entry.IntegrationWorldTick!=Child.AcquiredWorldTick ||
            !Ancestry.ContainsByPredicate([&](const auto& Edge)
                {return Edge.ParentFactorInstanceId==Entry.ParentFactorInstanceId && Edge.RelationKind==Entry.RelationKind;})))
        { Error=TEXT("Later incorporation cannot masquerade as an ancestor of the original Factor."); return false; }
        FOGWorldEvent Receipt,Qualification,Source;
        if (!Store.TryReadWorldEvent(Entry.ReceiptId,Found,Receipt,Error)) return false;
        TSharedPtr<FJsonObject> Payload,CommittedState; FString ChildId,CommittedJson;
        const TArray<TSharedPtr<FJsonValue>>* CommittedContributions=nullptr;
        if (!Found || (Receipt.EventType!=TEXT("factor.developed") && Receipt.EventType!=TEXT("factor.incorporated")) ||
            Receipt.PrimaryEntity!=Child.OwnerEntityId || Receipt.WorldTick!=Entry.IntegrationWorldTick ||
            !Receipt.RelatedEntities.Contains(Instance) || !Receipt.RelatedEntities.Contains(Entry.QualificationReceiptId) ||
            !Read(Receipt.PayloadJson,Payload,Error) || !Payload->TryGetStringField(TEXT("factor_instance_id"),ChildId) || ChildId!=Instance.ToString() ||
            !Payload->TryGetStringField(TEXT("state_json"),CommittedJson) || !DevelopmentObject(CommittedJson,CommittedState,Error) ||
            !CommittedState->TryGetArrayField(TEXT("factor_lineage_contributions"),CommittedContributions))
        { Error=TEXT("The Factor contribution has no actual immutable development receipt."); return false; }
        const bool Recorded=CommittedContributions->ContainsByPredicate([&](const auto& V)
            {return V && V->Type==EJson::Object && Write(V->AsObject())==Write(Record);});
        if (!Recorded) { Error=TEXT("The retained Factor contribution differs from the original committed integration."); return false; }
        if (!Store.TryReadWorldEvent(Entry.QualificationReceiptId,Found,Qualification,Error)) return false;
        if (!Found || Qualification.EventType!=TEXT("character.advancement_qualified") ||
            Qualification.PrimaryEntity!=Child.OwnerEntityId || Qualification.WorldTick!=Entry.IntegrationWorldTick)
        { Error=TEXT("Factor integration has lost the actual qualification of its receiving individual."); return false; }
        if (!Store.TryReadWorldEvent(Entry.SourceEventId,Found,Source,Error)) return false;
        if (!Found || Source.WorldTick>Entry.IntegrationWorldTick || !Mentions(Source,Child.OwnerEntityId) ||
            (Parent.OwnerEntityId!=Child.OwnerEntityId && !Mentions(Source,Parent.OwnerEntityId)))
        { Error=TEXT("The Factor source is not an actual accepted activity involving its receiving individual and donor."); return false; }
        if (Entry.bAncestral)
            Out.RemoveAll([&](const auto& Previous)
                {return Previous.bAncestral && !Previous.bHasCommittedObservation && Previous.ParentFactorInstanceId==Entry.ParentFactorInstanceId;});
        Out.Add(MoveTemp(Entry));
    }
    Out.Sort([](const auto& A,const auto& B)
    {
        if (A.IntegrationWorldTick!=B.IntegrationWorldTick) return A.IntegrationWorldTick<B.IntegrationWorldTick;
        if (A.bAncestral!=B.bAncestral) return A.bAncestral;
        if (A.ParentFactorInstanceId!=B.ParentFactorInstanceId) return A.ParentFactorInstanceId.ToString()<B.ParentFactorInstanceId.ToString();
        return A.ReceiptId.ToString()<B.ReceiptId.ToString();
    });
    return true;
}
