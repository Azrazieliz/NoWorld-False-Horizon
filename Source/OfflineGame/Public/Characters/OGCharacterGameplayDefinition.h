#pragma once
#include "CoreMinimal.h"
#include "Content/OGDefinitionLibrary.h"
#include "Combat/OGCombatTypes.h"
#include "OGCharacterGameplayDefinition.generated.h"

/** Native legacy kit sources are registered by their actual content adapter.
 * This is a read-only definition resolver, not an execution or ownership grant. */
using FOGNativeCharacterKitProvider = TFunction<bool(FOGResolvedSkillSet&, FString&)>;
using FOGNativeCharacterBaseStatsProvider = TFunction<bool(FOGCombatStats&, FString&)>;

/** Shared kit definition. Actual copies, attained progression and inventory remain canonical Store records. */
UCLASS(BlueprintType)
class OFFLINEGAME_API UOGCharacterGameplayDefinition : public UOGReusableDefinition
{
    GENERATED_BODY()
public:
    UOGCharacterGameplayDefinition();
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGContentId IdentityId;
    /** DefinitionId is this Version's stable key; it must equal Skills.CurrentForm. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGResolvedSkillSet Skills;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FString OriginalSourceReference;
    /** Authored unmodified stats; the encounter applies owned gear, development and saved HP. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly,Category="World Encounter") FOGCombatStats EncounterBaseStats;
    /** Zero means this version has no admitted encounter timing source. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly,Category="World Encounter",meta=(ClampMin="0")) int64 EncounterActionDelay=0;
    UPROPERTY(EditAnywhere,BlueprintReadOnly) TArray<FOGDefinitionReference> BattleResources;
    /** Optional shared decision policy for an actual non-player body. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGDefinitionReference TurnPolicy;
    /** Exact Version's default shared body/system composition. Existing canonical
     * individual composition may explicitly override it. No visual inference. */
    UPROPERTY(EditAnywhere,BlueprintReadOnly) FOGDefinitionReference SystemBinding;
    virtual bool ValidateDefinition_Implementation(FString& Error) const override;
    virtual void CollectRequiredDefinitions(TArray<FOGDefinitionReference>& Out) const override;
    virtual bool ValidateResolvedReferences(const FOGDefinitionResolver& Resolve,FString& Error) const override;
    static const UOGCharacterGameplayDefinition* Find(const FOGContentId& Identity,
        const FOGContentId& Version,FString& Error);
    bool MatchesKit(const FOGResolvedSkillSet& Kit) const;

    static bool RegisterNativeKitProvider(const FOGContentId& Identity,const FOGContentId& Version,
        FOGNativeCharacterKitProvider Provider,FOGNativeCharacterBaseStatsProvider StatsProvider={});
    static bool UnregisterNativeKitProvider(const FOGContentId& Identity,const FOGContentId& Version);
    static bool ResolveInstalledKit(const FOGContentId& Identity,const FOGContentId& Version,
        FOGResolvedSkillSet& OutSkills,FString& Error);
    /** Resolve immutable authored base stats without requiring a spawned body. */
    static bool ResolveInstalledBaseStats(const FOGContentId& Identity,const FOGContentId& Version,
        FOGCombatStats& OutStats,FString& Error);
};
