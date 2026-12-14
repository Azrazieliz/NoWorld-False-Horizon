#pragma once
#include "CoreMinimal.h"
#include "Core/OGEntityId.h"
#include "Content/OGContentId.h"
#include "OGReturnedEffectAuthority.generated.h"

class FJsonObject;

/** An ordered mechanical custody change in one accepted action. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGWorldProjectileOwnershipTransfer
{
    GENERATED_BODY()
    UPROPERTY(BlueprintReadOnly) FOGEntityId PriorOwner;
    UPROPERTY(BlueprintReadOnly) FOGEntityId NewOwner;
    UPROPERTY(BlueprintReadOnly) FOGContentId FieldDefinition;
    UPROPERTY(BlueprintReadOnly) FOGEntityId FieldInstance;
    UPROPERTY(BlueprintReadOnly) FOGEntityId FieldAction;
    UPROPERTY(BlueprintReadOnly) int64 Observation=-1;
    UPROPERTY(BlueprintReadOnly) int64 Sequence=-1;
    bool operator==(const FOGWorldProjectileOwnershipTransfer& Other) const
    {
        return PriorOwner==Other.PriorOwner && NewOwner==Other.NewOwner && FieldDefinition==Other.FieldDefinition &&
            FieldInstance==Other.FieldInstance && FieldAction==Other.FieldAction &&
            Observation==Other.Observation && Sequence==Other.Sequence;
    }
    void WriteTo(FJsonObject& Out) const;
    bool Matches(const FJsonObject& Row) const;
};

/** A surviving application or actual stack contribution may outlive the
 * spell, field, original form, and retained diagnostic log. This is custody
 * evidence, never a new skill grant or a second action. */
USTRUCT()
struct OFFLINEGAME_API FOGReturnedEffectAuthority
{
    GENERATED_BODY()
    UPROPERTY() FOGEntityId OriginalPayer;
    UPROPERTY() FOGEntityId OriginalAction;
    UPROPERTY() FOGEntityId Delivery;
    UPROPERTY() int32 StepIndex=INDEX_NONE;
    UPROPERTY() int32 DeliveryIndex=INDEX_NONE;
    UPROPERTY() int32 OperationIndex=INDEX_NONE;
    UPROPERTY() int64 LaunchSequence=-1;
    UPROPERTY() int64 ApplicationSequence=-1;
    UPROPERTY() TArray<FOGWorldProjectileOwnershipTransfer> Transfers;
    bool operator==(const FOGReturnedEffectAuthority& Other) const
    {
        return OriginalPayer==Other.OriginalPayer && OriginalAction==Other.OriginalAction && Delivery==Other.Delivery &&
            StepIndex==Other.StepIndex && DeliveryIndex==Other.DeliveryIndex && OperationIndex==Other.OperationIndex &&
            LaunchSequence==Other.LaunchSequence && ApplicationSequence==Other.ApplicationSequence && Transfers==Other.Transfers;
    }
    bool IsSet() const { return !(*this==FOGReturnedEffectAuthority()); }
    void WriteTo(FJsonObject& Out,bool bFullChain=false) const;
    bool Matches(const FJsonObject& Application) const;
    bool MatchesChain(const FJsonObject& Evidence) const;
};
