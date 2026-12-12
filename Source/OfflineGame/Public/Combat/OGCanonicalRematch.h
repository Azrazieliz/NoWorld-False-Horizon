#pragma once

#include "Content/OGDefinitionLibrary.h"
#include "World/OGTerritoryStateRecords.h"
#include "Core/OGEntityId.h"
#include "OGCanonicalRematch.generated.h"

/** A real recurrence law. It never respawns a defeated entity or grants the
 * rewards of an earlier victory. Participants must actually be available now. */
UCLASS(BlueprintType)
class OFFLINEGAME_API UOGCanonicalRematchDefinition : public UOGReusableDefinition
{
    GENERATED_BODY()
public:
    UOGCanonicalRematchDefinition() { System=SystemId(); }
    static FName SystemId() { return TEXT("canonical_rematch"); }
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString OriginalSourceReference;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FText DisplayName;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString EligibilityJson;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGProjectResourceCost> Costs;
    virtual bool ValidateDefinition_Implementation(FString& Error) const override;
};

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGCanonicalRematchPreview
{
    GENERATED_BODY()
    UPROPERTY(BlueprintReadOnly) FOGEntityId HistoricalBattleId;
    UPROPERTY(BlueprintReadOnly) FOGContentId EncounterId;
    UPROPERTY(BlueprintReadOnly) FText DisplayName;
    UPROPERTY(BlueprintReadOnly) bool bAvailable=false;
    UPROPERTY(BlueprintReadOnly) FString UnavailableReason;
    UPROPERTY(BlueprintReadOnly) TArray<FOGProjectResourceCost> Costs;
    UPROPERTY(BlueprintReadOnly) FString ConfirmationToken;
};

class IOGWorldStore;
class FOGOptionalPackageHost;
class UOGNativeEncounterDefinition;
struct FOGResolvedEncounterParticipant;
struct FOGTurnBattleState;

class OFFLINEGAME_API FOGCanonicalRematchService
{
public:
    explicit FOGCanonicalRematchService(IOGWorldStore& InStore):Store(InStore) {}
    bool Preview(const FOGEntityId& History,const FOGEntityId& Ruler,int64 Tick,
        FOGCanonicalRematchPreview& Out,FString& Error,FOGOptionalPackageHost* Host=nullptr) const;
private:
    friend class UOGGameCoreSubsystem;
    bool Prepare(const FOGEntityId& History,const FOGEntityId& Ruler,int64 Tick,
        FOGCanonicalRematchPreview& Out,const UOGNativeEncounterDefinition*& Encounter,
        TArray<FOGResolvedEncounterParticipant>& Participants,FString& Error,FOGOptionalPackageHost* Host) const;
    bool Admit(const FOGEntityId& History,const FString& Confirmation,const FOGEntityId& Ruler,
        const FOGTurnBattleState& ActualOpening,int64 Tick,FString& Error,FOGOptionalPackageHost* Host);
    IOGWorldStore& Store;
};
