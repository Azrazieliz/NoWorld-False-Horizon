#pragma once

#include "CoreMinimal.h"
#include "Content/OGDefinitionLibrary.h"
#include "World/OGItemKnowledgeCharacterRecords.h"
#include "OGInventoryStorageService.generated.h"

class FJsonObject;
struct FOGWorldEvent;

class IOGWorldStore;

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGStorageItemFootprint
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId ItemDefinitionId;
    /** Exact burden of one unit in the dimensions used by this storage type. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TMap<FName,int64> Burden;
};

UCLASS(BlueprintType)
class OFFLINEGAME_API UOGInventoryStorageDefinition : public UOGReusableDefinition
{
    GENERATED_BODY()
public:
    UOGInventoryStorageDefinition() { System=TEXT("inventory_storage"); }
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FText DisplayName;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString OriginalSourceReference;
    /** -1 denotes an explicitly unlimited dimension. Units are authored by the storage type. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TMap<FName,int64> Capacity;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGStorageItemFootprint> ItemFootprints;
    virtual bool ValidateDefinition_Implementation(FString& Error) const override;
    const FOGStorageItemFootprint* FindFootprint(const FOGContentId& Item) const;
};

/** Read-only reflected view of an actual canonical storage review.
 * Confirmation remains a native revalidated service operation.
 */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGInventoryStorageMove
{
    GENERATED_BODY()
    UPROPERTY(BlueprintReadOnly) FOGEntityId RulerId;
    UPROPERTY(BlueprintReadOnly) FOGEntityId ItemId;
    UPROPERTY(BlueprintReadOnly) FOGEntityId OwnerId;
    UPROPERTY(BlueprintReadOnly) FOGEntityId From;
    UPROPERTY(BlueprintReadOnly) FOGEntityId Destination;
    UPROPERTY(BlueprintReadOnly) FString FromName;
    UPROPERTY(BlueprintReadOnly) FString DestinationName;
    UPROPERTY(BlueprintReadOnly) FString Reason;
    UPROPERTY(BlueprintReadOnly) FString ConfirmationToken;
    UPROPERTY(BlueprintReadOnly) int64 Amount=1;
    UPROPERTY(BlueprintReadOnly) bool bCanMove=false;
    UPROPERTY(BlueprintReadOnly) TMap<FName,int64> Before;
    UPROPERTY(BlueprintReadOnly) TMap<FName,int64> After;
    UPROPERTY(BlueprintReadOnly) TMap<FName,int64> Capacity;
};

class OFFLINEGAME_API FOGInventoryStorageService
{
public:
    explicit FOGInventoryStorageService(IOGWorldStore& InStore):Store(InStore) {}
    bool ReadDestinations(const FOGEntityId& Ruler,const FOGEntityId& Item,
        TArray<FOGInventoryStorageMove>& Out,FString& Error,TOptional<int64> AsOfWorldTick = {}) const;
    bool Review(const FOGEntityId& Ruler,const FOGEntityId& Item,const FOGEntityId& Destination,
        FOGInventoryStorageMove& Out,FString& Error,TOptional<int64> AsOfWorldTick = {}) const;
    bool Move(const FOGInventoryStorageMove& Reviewed,const FOGEntityId& Request,int64 Tick,FString& Error);
    /** Replays original delivery without requiring that the recipient still owns it. */
    static bool CheckHarvestItemOrigin(IOGWorldStore& Store, const FOGWorldEvent& Event,
        const FJsonObject& Receipt, const FOGContentId& Definition, FString& Error);
    /** Called by the canonical acquisition inside its WorldStore transaction. */
    bool AcquireStowedItem(const FOGEntityId& Ruler, const FOGEntityId& Owner,
        const FOGContentId& ItemDefinition, const FOGContentId& ContainerType, int32 Units,
        int64 WorldTick, const FOGEntityId& OriginReceiptId, FOGEntityId& OutItem, FOGEntityId& OutCompartment, FString& Error, bool* bCompartmentBlocked = nullptr);
private:
    bool ReviewPlacement(const FOGEntityId& Ruler, const FOGEntityId& Item, const FOGEntityId& Destination,
        int32 UnstowedAmount, FOGInventoryStorageMove& Out, FString& Error,
        TOptional<int64> AsOfWorldTick, bool* bAwaitingHistory = nullptr) const;
    IOGWorldStore& Store;
};
