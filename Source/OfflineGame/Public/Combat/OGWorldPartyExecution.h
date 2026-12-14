#pragma once
#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "Core/OGEntityId.h"
#include "Combat/OGCombatTypes.h"
#include "OGWorldPartyExecution.generated.h"

class UOGWorldPartyRuntimeComponent;
class UOGSharedMotionControllerComponent;
class UOGGameCoreSubsystem;
class APawn;
struct FOGTurnBattleState;

/** Ephemeral view under one local pawn. It is not permission to move a
 * body or spend resources; both operations always use their existing owners. */
struct OFFLINEGAME_API FOGWorldPartyChoiceReview
{
    FOGEntityId Battle,Ruler,Controlled,Member,OutgoingCast;
    int32 Slot=INDEX_NONE;
    int64 KitRevision=-1;
    TArray<FOGEntityId> Members;
    TArray<FOGContentId> Versions;
    TWeakObjectPtr<APawn> PlayerBody,MemberBody;
    TWeakObjectPtr<UOGWorldPartyRuntimeComponent> Party;
    bool bSwitchWindow=false;
    FOGResolvedCombatAction Assist;
    TArray<FOGContentId> AssistTargetVersions;
    bool HasAssist() const { return Assist.SkillId.IsValid() && Assist.SourceUnitId==Member; }
    bool SameMember(const FOGWorldPartyChoiceReview& Other) const;
    bool SameAssist(const FOGWorldPartyChoiceReview& Other) const;
};

/** Native bodies/possession for the existing canonical immediate party. It does
 * not create characters, execute damage, copy kits or manufacture animation contact. */
UCLASS()
class OFFLINEGAME_API UOGWorldPartyExecutionSubsystem : public UTickableWorldSubsystem
{
    GENERATED_BODY()
public:
    virtual void Initialize(FSubsystemCollectionBase& Collection) override;
    virtual void Deinitialize() override;
    virtual void Tick(float DeltaSeconds) override;
    virtual TStatId GetStatId() const override;
    bool EnsureConfigured(UOGWorldPartyRuntimeComponent& Party,FString& Error);
    bool SwitchTo(UOGWorldPartyRuntimeComponent& Party,int32 Slot,FString& Error);
    bool TriggerAssist(UOGWorldPartyRuntimeComponent& Party,int32 Slot,FString& Error);
    bool HasReadyAssist(const UOGWorldPartyRuntimeComponent& Party,int32 Slot) const;
    /** Only the current local party. Re-evaluate the choice after synchronization. */
    bool ReadPlayerChoice(const UOGWorldPartyRuntimeComponent& Party,int32 Slot,FOGWorldPartyChoiceReview& Out) const;
    bool SubmitPlayerChoice(UOGWorldPartyRuntimeComponent& Party,const FOGWorldPartyChoiceReview& Reviewed,
        bool bAssist,FString& Error);
    /** A stack-lifetime proof for the actual reserve body, never a saved or UI flag. */
    bool OwnsPendingAssist(const AActor* Body,const FOGEntityId& Source) const;
    /** Native parking ownership; other body consumers must not restore older flags over it. */
    bool OwnsParkedBody(const AActor* Body,const FOGEntityId& Unit) const;
    UPROPERTY(BlueprintReadOnly) FString Status;
private:
    TWeakObjectPtr<UOGGameCoreSubsystem> Core;
    struct FParkedBody
    {
        TWeakObjectPtr<APawn> Body;
        bool Hidden=false,Collision=false;
        uint8 MovementMode=0,CustomMovementMode=0;
        TWeakObjectPtr<UOGSharedMotionControllerComponent> ExitMotion;
        uint64 ExitGeneration=0;
    };
    TMap<FOGEntityId,FParkedBody> Parked;
    TWeakObjectPtr<AActor> PendingAssistBody;
    FOGEntityId PendingAssistUnit;
    bool bProjecting=false;
    FOGEntityId LastBattle,LastReceipt;
    void BindCore();
    void OnCommitted(const FOGTurnBattleState& State,const FOGEntityId& Receipt);
    void ReleaseRuntime();
    bool ApplyPhysicalParty(const FOGTurnBattleState& State,FString& Error);
    void Park(const FOGEntityId& Id,APawn* Pawn,bool PlayExit);
    void Restore(const FOGEntityId& Id,APawn* Pawn);
    bool BuildAssist(const UOGWorldPartyRuntimeComponent& Party,int32 Slot,
        FOGResolvedCombatAction& Action,APawn*& Body,FString& Error,APawn* ReviewedMember=nullptr) const;
    bool ReadPlayerMember(const UOGWorldPartyRuntimeComponent& Party,int32 Slot,FOGWorldPartyChoiceReview& Out) const;
    bool StartAssist(UOGWorldPartyRuntimeComponent& Party,int32 Slot,const FOGWorldPartyChoiceReview* Reviewed,FString& Error);
};
