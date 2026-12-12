#pragma once

#include "CoreMinimal.h"
#include "Persistence/OGWorldStore.h"
#include "Progression/OGProgressionRecords.h"

struct FOGCharacterAdvancementRequest;
namespace OGAdvancement { struct FResolvedFactorSource; }

/** Read-only causal projection. An ancestral constituent predates formation;
 * later incorporation contributes at its own exact receipt-backed chronology. */
struct OFFLINEGAME_API FOGFactorCausalContribution
{
    FOGEntityId ParentFactorInstanceId,ParentOwnerEntityId;
    FOGContentId ParentFactorId;
    FName RelationKind;
    bool bAncestral=false;
    bool bHasCommittedObservation=false;
    int64 IntegrationWorldTick=0;
    FOGEntityId SourceEventId,QualificationReceiptId,ReceiptId;
    FString SourceSnapshotJson=TEXT("{}");
};

/**
 * Factor persistence/orchestration.
 *
 * No Factor is equipped/unequipped. Expression weight is an emphasis signal
 * only; ListOwnedFactors always returns every causal Factor instance.
 */
class OFFLINEGAME_API FOGFactorService
{
public:
    explicit FOGFactorService(IOGWorldStore& InStore)
        : Store(InStore)
    {
    }

    bool AcquireFactor(
        FOGFactorInstanceRecord Factor,
        const TArray<FOGFactorLineageRecord>& ParentLineage,
        FString& OutError);

    bool SetExpressionWeight(
        const FOGEntityId& FactorInstanceId,
        int32 ExpressionWeightBps,
        int64 WorldTick,
        FString& OutError);

    bool ListOwnedFactors(
        const FOGEntityId& OwnerEntityId,
        TArray<FOGFactorInstanceRecord>& OutFactors,
        FString& OutError) const;

    /** Complete retained causal inputs, including later sources that cannot
     * truthfully be inserted as ancestors of an already existing constituent. */
    bool ReadCausalLineage(const FOGEntityId& FactorInstanceId,int64 WorldTick,
        TArray<FOGFactorCausalContribution>& Out,FString& OutError) const;

private:
    friend class FOGCharacterAdvancementService;
    // Only the canonical qualification resolver may evolve/integrate existing
    // substance. It supplies its exact retained proof inside the same action.
    bool ApplyQualifiedDevelopment(const FOGFactorInstanceRecord& Factor,
        const TArray<FOGFactorLineageRecord>& Parents,const FOGEntityId& Qualification,
        const FOGEntityId& ReceiptId,int64 WorldTick,FString& Error);
    // Spend only the exact qualified donor contribution inside its recipient operation.
    // The raw persistence writer stays private to this service.
    bool CommitQualifiedContribution(const FOGCharacterAdvancementRequest& Request,
        const OGAdvancement::FResolvedFactorSource& Donor,const FOGEntityId& QualificationId,
        const FOGEntityId& OperationReceipt,const FOGEntityId& Recipient,int64 Tick,FString& Error);
    IOGWorldStore& Store;
};
