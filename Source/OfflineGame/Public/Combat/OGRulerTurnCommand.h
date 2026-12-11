#pragma once

#include "Content/OGDefinitionLibrary.h"
#include "Combat/OGNativeCombatAbility.h"
#include "Core/OGEntityId.h"
#include "OGRulerTurnCommand.generated.h"

class IOGWorldStore;

UENUM(BlueprintType)
enum class EOGRulerTurnCommandTargets : uint8
{
    SelectedAlly,
    SelectedOpponent,
    ActiveAllies,
    ActiveOpponents,
    SelectedReserveAlly
};

UENUM(BlueprintType)
enum class EOGRulerTurnCommandEffect : uint8
{
    ShiftTimeline,
    RestoreHealth,
    DeployReserve,
    FieldAttack
};

UCLASS(BlueprintType)
class OFFLINEGAME_API UOGRulerTurnCommand final : public UOGReusableDefinition
{
    GENERATED_BODY()

public:
    UOGRulerTurnCommand() { System = SystemId(); }
    static FName SystemId() { return TEXT("ruler_turn_command"); }
    static constexpr int32 SlotCount = 5;

    UPROPERTY(EditAnywhere, BlueprintReadOnly) FText DisplayName;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FString OriginalSourceReference;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FOGContentId RequiredRulerSkill;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FName RequiredSkillState;
    /** Command execution remains in the existing native Ruler command engine. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly) bool bRequiresDomainAuthority=false;
    /** Optional existing Core operation pays authored Reserve/cost/overdraw and records use atomically. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FOGContentId DomainUseOperationId;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FOGEntityId RequiredSecuredLocation;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) EOGRulerTurnCommandTargets Targets = EOGRulerTurnCommandTargets::SelectedAlly;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) EOGRulerTurnCommandEffect Effect = EOGRulerTurnCommandEffect::ShiftTimeline;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) int64 ActionValueDelta = 0;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) int32 RestorationBps = 0;
    /** The original Ruler motion and canonical packet rules for a hostile command. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FName SourceMotion;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) TArray<FOGNativeAbilityPacket> DamagePackets;
    /** A forced deployment can withdraw the occupant of this reserve's exact lane. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly) bool bMayReplaceActive = false;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) bool bRequireAlliedDecision = true;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FOGContentId CostsResource;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) int64 ResourceAmount = 0;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) int32 RechargeTurns = 0;
    /** Zero means there is no separate encounter use limit. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly) int32 MaxUses = 0;
    virtual bool ValidateDefinition_Implementation(FString& Error) const override;
    virtual void CollectRequiredDefinitions(TArray<FOGDefinitionReference>& Out) const override;
    virtual bool ValidateResolvedReferences(const FOGDefinitionResolver& Resolve,FString& Error) const override;
    void CollectRecipientStackEffects(TArray<FOGDefinitionReference>& Out) const;
    bool TryReadClockAdmission(const struct FOGTurnBattleState& State, int32& NextUses,
        int64& NextReadyAt, FString& Reason) const;
    bool IsKnownTo(const IOGWorldStore& Store, const FOGEntityId& Ruler,int64 WorldTick,bool& bKnown,FString& Error) const;
};

struct OFFLINEGAME_API FOGRulerTurnCommandView
{
    FOGContentId Id;
    FString Name, Reason;
    TArray<FOGEntityId> Targets;
    bool bAvailable = false;
};
