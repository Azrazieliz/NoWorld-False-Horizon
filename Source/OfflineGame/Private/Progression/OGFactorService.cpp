#include "Progression/OGFactorService.h"

#include "Dom/JsonObject.h"
#include "Serialization/JsonSerializer.h"
#include "Events/OGWorldEvent.h"
#include "Misc/ScopeExit.h"

namespace
{
bool CheckFactorOwnerLifecycle(IOGWorldStore& Store, const FOGEntityId& OwnerId,
    int64 WorldTick, FString& Error)
{
    if (!OwnerId.IsValid() || WorldTick < 0)
    {
        Error = TEXT("Factor changes require a canonical owner and a nonnegative World tick.");
        return false;
    }
    bool bHasManifestation = false;
    FOGCharacterManifestationRecord Manifestation;
    if (!Store.TryReadCharacterManifestation(OwnerId, bHasManifestation, Manifestation, Error))
        return false;
    if (bHasManifestation &&
        (!Manifestation.IsLiveLifecycle() || Manifestation.AcquisitionWorldTick > WorldTick))
    {
        Error = TEXT("Factor changes cannot modify a retired or not-yet-acquired Manifestation.");
        return false;
    }
    return true;
}
}

bool FOGFactorService::AcquireFactor(
    FOGFactorInstanceRecord Factor,
    const TArray<FOGFactorLineageRecord>& ParentLineage,
    FString& OutError)
{
    OutError.Reset();

    if (!Factor.FactorInstanceId.IsValid())
    {
        Factor.FactorInstanceId =
            FOGEntityId::NewId();
    }

    TSet<FOGEntityId> Parents;
    for (const FOGFactorLineageRecord& Edge :
         ParentLineage)
    {
        if (Edge.ChildFactorInstanceId.IsValid() &&
            Edge.ChildFactorInstanceId !=
                Factor.FactorInstanceId)
        {
            OutError =
                TEXT("Factor lineage child does not match the acquired Factor.");
            return false;
        }

        if (!Edge.ParentFactorInstanceId.IsValid() ||
            Parents.Contains(
                Edge.ParentFactorInstanceId))
        {
            OutError =
                TEXT("Factor acquisition contains invalid or duplicate parent lineage.");
            return false;
        }

        Parents.Add(
            Edge.ParentFactorInstanceId);
    }

    if (!Store.BeginTransaction(
            OutError))
    {
        return false;
    }

    // Acquisition creates a new canonical instance, not a mutable replay of
    // a previous receipt. Check inside the same transaction as the event.
    bool bExisting = false;
    FOGFactorInstanceRecord Existing;
    if (!Store.TryReadFactorInstance(
            Factor.FactorInstanceId,
            bExisting,
            Existing,
            OutError) ||
        bExisting)
    {
        if (bExisting)
        {
            OutError = TEXT("Factor instance has already been acquired.");
        }
        FString RollbackError;
        Store.RollbackTransaction(RollbackError);
        return false;
    }

    if (!CheckFactorOwnerLifecycle(Store, Factor.OwnerEntityId, Factor.AcquiredWorldTick, OutError) ||
        !Store.UpsertFactorInstance(
            Factor,
            Factor.AcquiredWorldTick,
            OutError))
    {
        FString RollbackError;
        Store.RollbackTransaction(
            RollbackError);
        return false;
    }

    for (int32 Index = 0;
         Index < ParentLineage.Num();
         ++Index)
    {
        FOGFactorLineageRecord Edge =
            ParentLineage[Index];
        Edge.ChildFactorInstanceId =
            Factor.FactorInstanceId;

        if (!Store.UpsertFactorLineage(
                Edge,
                OutError))
        {
            FString RollbackError;
            Store.RollbackTransaction(
                RollbackError);
            return false;
        }
    }

    FOGWorldEvent Event;
    Event.EventId =
        FOGEntityId::NewId();
    Event.EventType =
        FName(TEXT("factor.acquired"));
    Event.WorldTick =
        Factor.AcquiredWorldTick;
    Event.PrimaryEntity =
        Factor.OwnerEntityId;
    Event.RelatedEntities.Add(
        Factor.FactorInstanceId);
    Event.bChronicleEligible =
        true;
    const TSharedRef<FJsonObject> Receipt = MakeShared<FJsonObject>();
    Receipt->SetStringField(TEXT("factor"), Factor.FactorId.ToString());
    Receipt->SetStringField(TEXT("factor_instance_id"), Factor.FactorInstanceId.ToString());
    if (Factor.SourceEntityId.IsValid())
        Receipt->SetStringField(TEXT("source_entity_id"), Factor.SourceEntityId.ToString());
    const TSharedRef<FJsonObject> InitialQuality = MakeShared<FJsonObject>();
    InitialQuality->SetNumberField(TEXT("purity_bps"), Factor.PurityBps);
    InitialQuality->SetNumberField(TEXT("maturity_bps"), Factor.MaturityBps);
    InitialQuality->SetNumberField(TEXT("completeness_bps"), Factor.CompletenessBps);
    InitialQuality->SetNumberField(TEXT("expression_weight_bps"), Factor.ExpressionWeightBps);
    Receipt->SetObjectField(TEXT("initial_quality"), InitialQuality);
    TArray<TSharedPtr<FJsonValue>> ParentsAtAcquisition;
    for (const FOGFactorLineageRecord& Edge : ParentLineage)
    {
        const TSharedRef<FJsonObject> Parent = MakeShared<FJsonObject>();
        Parent->SetStringField(TEXT("parent_factor_instance_id"), Edge.ParentFactorInstanceId.ToString());
        Parent->SetStringField(TEXT("relation_kind"), Edge.RelationKind.ToString());
        Parent->SetNumberField(TEXT("ordinal"), Edge.Ordinal);
        ParentsAtAcquisition.Add(MakeShared<FJsonValueObject>(Parent));
    }
    Receipt->SetNumberField(TEXT("lineage_count"), ParentsAtAcquisition.Num());
    Receipt->SetArrayField(TEXT("parents"), ParentsAtAcquisition);
    if (!FJsonSerializer::Serialize(Receipt, TJsonWriterFactory<>::Create(&Event.PayloadJson)))
    {
        OutError = TEXT("Cannot record the canonical Factor acquisition.");
        FString RollbackError;
        Store.RollbackTransaction(RollbackError);
        return false;
    }

    if (!Store.AppendWorldEvent(
            Event,
            OutError))
    {
        FString RollbackError;
        Store.RollbackTransaction(
            RollbackError);
        return false;
    }

    if (!Store.CommitTransaction(
            OutError))
    {
        FString RollbackError;
        Store.RollbackTransaction(
            RollbackError);
        return false;
    }

    return true;
}

bool FOGFactorService::SetExpressionWeight(
    const FOGEntityId& FactorInstanceId,
    int32 ExpressionWeightBps,
    int64 WorldTick,
    FString& OutError)
{
    OutError.Reset();

    if (ExpressionWeightBps < 0 ||
        ExpressionWeightBps > 10000 ||
        WorldTick < 0)
    {
        OutError =
            TEXT("Factor expression-weight update is invalid.");
        return false;
    }

    if (!Store.BeginTransaction(OutError)) return false;
    bool bCommitted = false;
    ON_SCOPE_EXIT
    {
        if (!bCommitted)
        {
            FString RollbackError;
            Store.RollbackTransaction(RollbackError);
        }
    };

    bool bFound = false;
    FOGFactorInstanceRecord Factor;
    if (!Store.TryReadFactorInstance(
            FactorInstanceId,
            bFound,
            Factor,
            OutError))
    {
        return false;
    }

    if (!bFound)
    {
        OutError =
            TEXT("Cannot update expression weight for an unknown Factor.");
        return false;
    }

    if (!CheckFactorOwnerLifecycle(Store, Factor.OwnerEntityId, WorldTick, OutError))
        return false;

    // The append-only ledger is the chronology of expression changes. Legacy
    // Factors without a recorded change retain their acquisition as the floor.
    TArray<FOGWorldEvent> Previous;
    if (!Store.ListWorldEvents(FactorInstanceId,
            FName(TEXT("factor.expression_changed")), false, 1, Previous, OutError))
        return false;
    if (WorldTick < Factor.AcquiredWorldTick ||
        (!Previous.IsEmpty() && WorldTick < Previous[0].WorldTick))
    {
        OutError = TEXT("Factor expression cannot be changed retroactively.");
        return false;
    }
    if (Factor.ExpressionWeightBps != ExpressionWeightBps)
    {
        const int32 OldWeight = Factor.ExpressionWeightBps;
        Factor.ExpressionWeightBps = ExpressionWeightBps;
        if (!Store.UpsertFactorInstance(Factor, Factor.AcquiredWorldTick, OutError))
            return false;
        FOGWorldEvent Event;
        Event.EventId = FOGEntityId::NewId();
        Event.EventType = FName(TEXT("factor.expression_changed"));
        Event.PrimaryEntity = FactorInstanceId;
        Event.RelatedEntities.Add(Factor.OwnerEntityId);
        Event.WorldTick = WorldTick;
        Event.PayloadJson = FString::Printf(
            TEXT("{\"previous_weight_bps\":%d,\"weight_bps\":%d}"), OldWeight, ExpressionWeightBps);
        if (!Store.AppendWorldEvent(Event, OutError)) return false;
    }
    if (!Store.CommitTransaction(OutError)) return false;
    bCommitted = true;
    return true;
}

bool FOGFactorService::ListOwnedFactors(
    const FOGEntityId& OwnerEntityId,
    TArray<FOGFactorInstanceRecord>& OutFactors,
    FString& OutError) const
{
    return Store.ListFactorInstancesByOwner(
        OwnerEntityId,
        OutFactors,
        OutError);
}
