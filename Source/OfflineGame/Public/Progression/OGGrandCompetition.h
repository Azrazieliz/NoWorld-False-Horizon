#pragma once

#include "Content/OGDefinitionLibrary.h"
#include "Core/OGEntityId.h"
#include "OGGrandCompetition.generated.h"

/** A Class's actual competitive succession law. A competition is an ordinary
 * native encounter; this definition neither simulates nor chooses its winner. */
UCLASS(BlueprintType)
class OFFLINEGAME_API UOGGrandCompetitionDefinition : public UOGReusableDefinition
{
    GENERATED_BODY()
public:
    UOGGrandCompetitionDefinition() { System=SystemId(); }
    static FName SystemId() { return TEXT("grand_competition"); }
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString OriginalSourceReference;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId ClassId;
    /** Each listed native team has exactly one contender: its actual leader.
     * The encounter may grant that contender companions where its rules permit. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<int32> ContenderTeams;
    /** Crown mastery is always checked separately. This carries the Class's
     * additional capability, recognition and state requirements. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString EligibilityJson;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString MandateStateJson=TEXT("{}");
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bAllowVacantSeat=true;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bRequireIncumbentContender=true;
    virtual bool ValidateDefinition_Implementation(FString& Error) const override;
};

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGGrandCompetitionView
{
    GENERATED_BODY()
    UPROPERTY(BlueprintReadOnly) FOGEntityId BattleId;
    UPROPERTY(BlueprintReadOnly) FOGContentId RuleId;
    UPROPERTY(BlueprintReadOnly) FOGContentId ClassId;
    UPROPERTY(BlueprintReadOnly) FName State;
    UPROPERTY(BlueprintReadOnly) FOGEntityId PreviousBearer;
    UPROPERTY(BlueprintReadOnly) FOGEntityId Winner;
    UPROPERTY(BlueprintReadOnly) FOGEntityId CompletionReceipt;
    UPROPERTY(BlueprintReadOnly) TArray<FOGEntityId> Contenders;
    UPROPERTY(BlueprintReadOnly) int64 UpdatedWorldTick=0;
};

class IOGWorldStore;
class FOGOptionalPackageHost;
class FOGTurnBattle;
struct FOGWorldEvent;

class OFFLINEGAME_API FOGGrandCompetitionService
{
public:
    explicit FOGGrandCompetitionService(IOGWorldStore& InStore):Store(InStore) {}
    bool Read(const FOGEntityId& Battle,bool& Found,FOGGrandCompetitionView& Out,FString& Error) const;
    bool List(const FOGEntityId& Participant,TArray<FOGGrandCompetitionView>& Out,FString& Error) const;
private:
    friend class UOGGameCoreSubsystem;
    /** Only the owning canonical encounter transaction supplies this witness. */
    bool ObserveCommittedBattle(const FOGTurnBattle& Battle,const FOGEntityId& Ruler,
        const FOGWorldEvent& Receipt,bool Opening,FOGOptionalPackageHost* Host,FString& Error);
    IOGWorldStore& Store;
};
