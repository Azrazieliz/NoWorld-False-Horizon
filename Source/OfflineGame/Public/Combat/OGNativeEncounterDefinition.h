#pragma once
#include "CoreMinimal.h"
#include "Combat/OGTurnBattle.h"
#include "Content/OGSystemBindingComponent.h"
#include "OGNativeEncounterDefinition.generated.h"

USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGEncounterRankBand
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName Channel;
    /** Optional exact Rank selectors; empty preserves legacy gap-only behavior. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId SourceRankId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId TargetRankId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MinimumRankGap=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MaximumRankGap=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MinimumSourceLevel=1;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MaximumSourceLevel=MAX_int32;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MinimumTargetLevel=1;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MaximumTargetLevel=MAX_int32;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MultiplierBps=10000;
};
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGEncounterRankRules
{
    GENERATED_BODY()
    /** Exact source order; never infer ordering from names or lexical comparison. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGContentId> OrderedRanks;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGEncounterRankBand> Bands;
    bool Validate(FString& Error) const;
    bool Resolve(const FOGRankSuppressionQuery& Query,int32& Multiplier,FString& Error) const;
};
UCLASS(BlueprintType)
class OFFLINEGAME_API UOGEncounterRankDefinition : public UOGReusableDefinition
{
    GENERATED_BODY()
public:
    UOGEncounterRankDefinition() { System=TEXT("rank_suppression"); }
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString OriginalSourceReference;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGEncounterRankRules Rules;
    virtual bool ValidateDefinition_Implementation(FString& Error) const override;
};
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGEncounterRolePlan
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName Role;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 TeamIndex=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MinimumParticipants=1;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 MaximumParticipants=-1;
};
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGResolvedEncounterParticipant
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadWrite) FName Role;
    /** Already resolved by the canonical character/stat systems. No new entity is created. */
    UPROPERTY(EditAnywhere,BlueprintReadWrite) FOGCombatUnitState Unit;
    /** Turn formation: lane=index%6, succession depth=index/6. Independent of character identity. */
    UPROPERTY(EditAnywhere,BlueprintReadWrite) int32 FormationIndex=0;
    /** Fresh encounter timeline; retained party snapshots cannot carry an old battle's turn position. */
    UPROPERTY(EditAnywhere,BlueprintReadWrite) int64 OpeningActionValue=0;
    UPROPERTY(EditAnywhere,BlueprintReadWrite) bool bWorldActive=true;
    UPROPERTY(EditAnywhere,BlueprintReadWrite) bool bTeamLeader=false;
};
/** Explicit encounter-requestable transition, with no universal player mode toggle. */
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGEncounterCombatPhaseEdge
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId EdgeId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString OriginalSourceReference;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) EOGCombatExecutionMode From=EOGCombatExecutionMode::Turn;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) EOGCombatExecutionMode To=EOGCombatExecutionMode::World;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId BossIdentityId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId BossVersionId;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId CompletedSkillId;
    /** Original encounter explicitly requests this edge on that skill's committed completion. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bRequestOnNamedSkillCompletion=false;
};

UCLASS(BlueprintType)
class OFFLINEGAME_API UOGNativeEncounterDefinition : public UOGReusableDefinition
{
    GENERATED_BODY()
public:
    UOGNativeEncounterDefinition() { System=TEXT("encounter"); }
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString OriginalSourceReference;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) EOGCombatExecutionMode Mode=EOGCombatExecutionMode::Turn;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGEncounterRolePlan> Roles;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGEncounterCombatPhaseEdge> CombatPhaseEdges;
    /** If present on the defeated protagonist, this exact authored native effect
     * permits companions to continue while the immediate return/death rule resolves. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId WorldRulerDefeatContinuationEffect;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGWorldDisengagementRule> WorldDisengagementRules;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGDefinitionReference RankRules;
    /** Optional genuine Class succession contest, resolved by this encounter's
     * committed combat outcome. Ordinary encounters do not create an office contest. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGDefinitionReference GrandCompetition;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGDefinitionReference CanonicalRematch;
    /** Optional strategic commands granted by this encounter. Slot order is persistent. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGDefinitionReference> RulerCommands;
    /** Canonical NPC fields; an installed AI policy supplies its own exact field contract when present. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName CanonicalIdentityField=FName(TEXT("identity_id"));
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName CanonicalVersionField=FName(TEXT("version_id"));
    virtual bool ValidateDefinition_Implementation(FString& Error) const override;
    virtual void CollectRequiredDefinitions(TArray<FOGDefinitionReference>& Out) const override;
    virtual bool ValidateResolvedReferences(const FOGDefinitionResolver& Resolve,FString& Error) const override;
    bool Assemble(const TArray<FOGResolvedEncounterParticipant>& Participants,const FOGEntityId& BattleId,
        FOGTurnBattleState& Out,FString& Error) const;
};
USTRUCT(BlueprintType)
struct OFFLINEGAME_API FOGWorldEncounterMember
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FName Role;
    /** Empty uses the encounter host. Actor references resolve only when their levels are loaded. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TSoftObjectPtr<AActor> PlacedCharacter;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bUseControlledCharacter=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int32 FormationIndex=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) int64 OpeningActionValue=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bWorldActive=true;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) bool bTeamLeader=false;
};

/** A placed encounter's real actor assignments. The shared definition owns role and team rules. */
UCLASS(ClassGroup=(OfflineGame),meta=(BlueprintSpawnableComponent))
class OFFLINEGAME_API UOGWorldEncounterRosterComponent : public UActorComponent
{
    GENERATED_BODY()
public:
    UPROPERTY(EditAnywhere,BlueprintReadOnly,Category="Encounter") FText InteractionPrompt;
    UPROPERTY(EditAnywhere,BlueprintReadOnly,Category="Encounter") TArray<FOGWorldEncounterMember> Members;
    /** Authored physical ingress, independent of presentation hostility labels. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly,Category="Encounter|Aggression") bool bAllowPhysicalAggression=false;
    UPROPERTY(EditAnywhere,BlueprintReadOnly,Category="Encounter|Aggression") float AggressionRangeCentimeters=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly,Category="Encounter|Aggression") bool bRequireAggressionLineOfSight=true;
    UPROPERTY(EditAnywhere,BlueprintReadOnly,Category="Encounter|Aggression") TEnumAsByte<ECollisionChannel> AggressionVisibilityChannel=ECC_Visibility;
    UPROPERTY(EditAnywhere,BlueprintReadOnly,Category="Encounter|Aggression",meta=(MultiLine=true)) FString AggressionConditionJson=TEXT("{\"constant\":true}");
};

/** A reusable World receiver. Authored script callers may still supply resolved participants. */
UCLASS(ClassGroup=(OfflineGame),meta=(BlueprintSpawnableComponent))
class OFFLINEGAME_API UOGNativeEncounterReceiver : public UOGDefinitionReceiverComponent
{
    GENERATED_BODY()
public:
    UOGNativeEncounterReceiver() { AcceptedSystem=TEXT("encounter"); }
    UPROPERTY(BlueprintReadOnly) FString Status;
    UPROPERTY(BlueprintReadOnly) FOGEntityId LastStartedBattle;
    virtual bool PrepareDefinition_Implementation(UDataAsset*,const FOGDefinitionBindingContext&,FString&) override;
    virtual void ActivateDefinition_Implementation() override { SetActive(true); }
    virtual void ReleaseDefinition_Implementation() override { SetActive(false); }
    UFUNCTION(BlueprintCallable,Category="Encounter")
    bool StartEncounter(const TArray<FOGResolvedEncounterParticipant>& Participants,FString& Error);

    static UOGNativeEncounterReceiver* FindWorldInteraction(AActor* Target,const AActor* Interactor);
    FText GetWorldInteractionPrompt() const;
    FText GetWorldInteractionFeedback() const;
    bool StartFromWorldInteraction(AActor& Interactor,FString& Error);
    static UOGNativeEncounterReceiver* FindPhysicalAggressionTarget(AActor* Interactor,AActor* Focus=nullptr);
    bool CanStartPhysicalAggression(AActor& Interactor,FString& Error) const;
    /** Command ID is exact; ActiveSlot is used only when no explicit command was supplied. */
    UFUNCTION(BlueprintCallable,Category="Encounter|Physical")
    bool StartFromPhysicalAction(AActor* Interactor,FName CommandId,int32 ActiveSlot,FString& Error);

    /** Reconnect existing active participant actors and return the number still missing. */
    static int32 ReconnectParticipantBodies(UWorld* World,const FOGTurnBattleState& State);

private:
    bool BuildWorldParticipants(const AActor& Interactor,TArray<FOGResolvedEncounterParticipant>& Out,FString& Error) const;
    double WorldFeedbackUntil=0.0;
};
